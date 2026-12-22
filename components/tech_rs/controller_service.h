// SPDX-License-Identifier: MIT
#pragma once
#include "gateway_event.h"
#include "internet_session.h"
#include "menu_snapshot.h"
#include "passive_monitor.h"
#include "record_audit.h"

/** @brief Coordinates protocol and writes independently of HTTP, MQTT and ESPHome entities.
 * Snapshot/request methods lock internally and may be called by adapter threads.
 * Network/session lifecycle, receive(), observe() and tick() belong to the main loop.
 */
class ControllerService {
  public:
    /**
     * @brief How the gateway takes part in the RS line.
     * Listen never transmits. The module modes replace the controller's Internet module;
     * ModuleReadOnly refuses every setting change.
     */
    enum class Mode { Listen, ModuleReadOnly, ModuleReadWrite };

    /**
     * @brief Creates an independent controller service and connects its session callbacks.
     * @param available_heap Optional main-loop heap reader in bytes. Captured state must outlive
     * the service; an empty callback uses platform defaults.
     */
    explicit ControllerService(std::function<size_t()> available_heap = {});
    /**
     * @brief Accesses the gateway service used by production adapters.
     * @return Reference to the process-wide instance; do not delete it.
     */
    static ControllerService& instance();
    /**
     * @brief Updates the action-validation gate under the internal lock.
     * @param enabled Whether new and pending experimental actions may pass validation.
     * @note Does not execute an action or retract an already dispatched command.
     */
    void set_experimental_actions(bool enabled);
    /**
     * @brief Installs the sink for events worth showing outside the logs.
     * @param sink Synchronous callback on the main loop; replaces any previous sink.
     */
    void set_event_sink(tech_rs_gateway::EventSink sink);
    /**
     * @brief Sets the controller name prefix the configuration expects, for example `L-8`.
     * @param prefix Expected start of the version tile's controller name; empty disables the check.
     * @note When the controller reports another name, every write is refused until it matches.
     */
    void set_expected_controller(const std::string& prefix);
    /**
     * @brief Selects listen or module role and whether writes are allowed.
     * @param mode New role.
     * @param now Current monotonic time in milliseconds.
     * @note Main-loop only. Leaving a module mode stops the session; entering one waits for the
     * adapter's restart() once the network identity is known. Records are kept.
     */
    void set_mode(Mode mode, uint32_t now);

    /**
     * @brief Reports the current role.
     * @return Mode set by the last set_mode() call; ModuleReadWrite initially, as upstream.
     */
    Mode mode() const {
        return mode_;
    }

    /**
     * @brief Sets the module poll period used in module modes.
     * @param interval_ms Poll period in milliseconds.
     */
    void set_poll_interval(uint32_t interval_ms);
    /**
     * @brief Builds the session metadata from the gateway network configuration.
     * @param mac Six MAC-address octets.
     * @param ip Four IPv4 address octets.
     * @param mask Four subnet-mask octets.
     * @param gateway Four gateway-address octets.
     * @param dns Four DNS-server address octets.
     * @note Main-loop only. Supply correctly sized vectors; no connection is opened here.
     */
    void configure_network(const InternetSession::Bytes& mac, const InternetSession::Bytes& ip,
                           const InternetSession::Bytes& mask,
                           const InternetSession::Bytes& gateway,
                           const InternetSession::Bytes& dns);
    /**
     * @brief Begins a new session generation and cancels incomplete writes without replay.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @note Main-loop only. Stored records remain invalid until refreshed in the new session.
     */
    void restart(uint32_t now);
    /**
     * @brief Checks session health and reserves an eligible menu-recovery attempt.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @param heap Currently available heap in bytes.
     * @return true when the main loop should restart the session; always false in Listen mode.
     * @note Main-loop only. An eligible memory-recovery check increments its bounded retry counter.
     */
    bool reconnect_due(uint32_t now, size_t heap);

    /**
     * @brief Tells why reconnect_due() last asked for a new session.
     * @return Reason text, empty before the first reconnect.
     */
    const std::string& reconnect_reason() const {
        return reconnect_reason_;
    }

    /**
     * @brief Tells whether reconnect_due() last asked for a new session because the controller
     * sent nothing for the session timeout.
     * @return true after a no-frame timeout, false after any other reason or before a reconnect.
     */
    bool controller_silent() const {
        return controller_silent_;
    }

    /**
     * @brief Returns the next greeting for a silent controller and counts it.
     * @return Frame and name; greetings alternate as described for InternetSession::greeting().
     * @note Main-loop only. Send it after restart() so the new session can answer the controller.
     */
    InternetSession::Greeting next_greeting();

    /**
     * @brief Processes a UART chunk and routes session events to the locked menu model.
     * @param bytes Received octets; chunks need not be complete frames.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @param send Synchronous packet writer; consume or copy bytes before returning.
     * @param log Synchronous diagnostic sink; consume or copy text during the callback.
     * @note Main-loop only. Ignored in Listen mode; use observe() there.
     */
    void receive(const InternetSession::Bytes& bytes, uint32_t now,
                 const InternetSession::Sender& send, const InternetSession::Logger& log);
    /**
     * @brief Feeds listen-mode bytes from one RS direction; never transmits.
     * @param direction Controller TX or the other module's TX.
     * @param bytes Received octets; chunks need not be complete frames.
     * @param now Current monotonic time in milliseconds.
     * @note Main-loop only. Module-direction bytes are also used to detect another module.
     */
    void observe(tech_rs_gateway::PassiveMonitor::Direction direction,
                 const InternetSession::Bytes& bytes, uint32_t now);
    /**
     * @brief Advances write dispatch, availability, readback deadlines and description recovery.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @note Main-loop only; menu locking is internal. Call regularly even without received bytes.
     */
    void tick(uint32_t now);
    /**
     * @brief Asks the controller to resend its complete description (module modes only).
     * @return true if the `<PW>` command was queued.
     */
    bool request_full_description();
    /**
     * @brief Reports whether another module was heard recently on the monitor input.
     * @param now Current monotonic time in milliseconds.
     * @return true if module-direction frames arrived within timing::FOREIGN_MODULE_MS.
     */
    bool foreign_module_active(uint32_t now) const;

    /**
     * @brief Copies listen-mode frame counters.
     * @return Owned counters for both directions.
     */
    tech_rs_gateway::PassiveMonitor::Stats monitor_stats() const {
        return monitor_.stats();
    }

    /**
     * @brief Reports the controller name from the last version tile.
     * @return Name such as `L-8`, or an empty string before the tile arrived.
     */
    const std::string& controller_name() const {
        return controller_name_;
    }

    /**
     * @brief Reports whether the controller differs from the configured type.
     * @return true while writes are blocked because of a type mismatch.
     */
    bool controller_mismatch() const {
        return mismatch_;
    }

    /**
     * @brief Reports the code answered to the controller's registration request.
     * @return Five-digit local code; meaningful only in module modes.
     */
    uint32_t registration_code() const {
        return session_.registration_code();
    }

    /**
     * @brief Copies connection and operation status under the internal lock.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @return Owned status data with poll age computed at now.
     * @note The online flag reflects the most recent tick(); this call does not advance the
     * session.
     */
    tech_rs_gateway::ControllerStatus snapshot(uint32_t now);
    /**
     * @brief Copies a bounded page of menu rows without exposing mutable model storage.
     * @param group Menu group (MU, MI, MS, SU or LISTWY); an unknown group produces an empty page.
     * @param offset Zero-based row offset within the group.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @return Owned rows, total count, next offset and status. At most limits::MENU_PAGE_SIZE rows
     * are copied.
     */
    tech_rs_gateway::MenuPage page(const std::string& group, size_t offset, uint32_t now);
    /**
     * @brief Copies the next record and its computed capabilities under the internal lock.
     * @param after Exclusive lexicographic menu-key cursor; an empty string starts iteration.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @return Owned record snapshot, or nullopt at the end. The caller can restart with an empty
     * cursor.
     */
    std::optional<tech_rs_gateway::ItemSnapshot> next_item(const std::string& after, uint32_t now);
    /**
     * @brief Copies one record by key under the internal lock.
     * @param key Group and ID, for example `SU:4063` or `LISTWY:121`.
     * @param now Current monotonic time in milliseconds.
     * @return Owned snapshot, or nullopt when the record has not arrived.
     */
    std::optional<tech_rs_gateway::ItemSnapshot> item(const std::string& key, uint32_t now);
    /**
     * @brief Copies every record of one group whose type field equals a value.
     * @param group Group name such as `LISTWY`.
     * @param type Record type (field 2).
     * @param now Current monotonic time in milliseconds.
     * @return Owned snapshots in key order; empty when none arrived.
     */
    std::vector<tech_rs_gateway::ItemSnapshot> records(const std::string& group, int type,
                                                       uint32_t now);
    /**
     * @brief Reports a counter that changes whenever controller records arrive.
     * @return Monotonic revision; compare with a previous value to skip unchanged refreshes.
     */
    uint32_t revision();
    /**
     * @brief Names what a module command changes, as the write events report it.
     * @param text Complete module text, for example `<X|0.0.1|2320,32|2420,30>`.
     * @return Every item the command writes, or nullopt when the text is not a write.
     */
    std::optional<std::string> describe_module_write(const std::string& text);
    /**
     * @brief Validates and stages a write under the service's internal lock.
     * @param key Menu group and item ID, for example MU:101.
     * @param value Integer text in protocol units.
     * @param expected Previous value (or complete raw action record). MQTT scalar
     * commands may omit it for an atomic current-value check.
     * @param now Monotonic time in milliseconds.
     * @param action Request an experimental action rather than a scalar change.
     * @return Structured acceptance/error; acceptance is not controller readback.
     * @note Refused with CommandsDisabled in Listen and ModuleReadOnly modes and while the
     * controller type differs from the configuration.
     * @note A scalar write without @p expected that arrives while another write is in
     * progress is Deferred instead of refused as Busy: the newest value per item waits and is
     * sent once the gateway is idle, so quick changes from Home Assistant end on the last value.
     */
    tech_rs_gateway::OperationResult request_write(const std::string& key, const std::string& value,
                                                   const std::optional<std::string>& expected,
                                                   uint32_t now, bool action = false);

    /**
     * @brief Changes an L-8 zone's mode the way the eModul app does, with a record write.
     * @param zone Zone number from 1, as shown on the controller.
     * @param mode zone_type::MODE_CONSTANT, MODE_TIME_LIMITED, MODE_LOCAL_SCHEDULE or
     * MODE_GLOBAL_SCHEDULE.
     * @param minutes Duration of a time-limited target in minutes; ignored otherwise.
     * @param target Target in tenths of a degree (50–350) for the constant and time-limited
     * modes; ignored for schedules.
     * @param schedule Global schedule index 0–4 for MODE_GLOBAL_SCHEDULE; ignored otherwise.
     * @param now Current monotonic time in milliseconds.
     * @return Queued, Deferred, or the reason for refusal. Readback arrives later as an event.
     * @note Sends `<X|1.2.13|…>` with the zone's mode record and, for schedules, the schedule
     * record, as captured from eModul. Only in ModuleReadWrite mode with a matching controller.
     * @note A change that arrives while another zone write is in progress is Deferred: the newest
     * mode change per zone waits and is sent by tick() once that write has ended, so quick changes
     * from Home Assistant on several zones all reach the controller.
     */
    tech_rs_gateway::OperationResult request_zone_mode(int zone, int mode, int minutes, int target,
                                                       int schedule, uint32_t now);
    /**
     * @brief Switches an L-8 zone off or on the way the eModul app does.
     * @param zone Zone number from 1, as shown on the controller.
     * @param on true to switch the zone on, false to switch it off.
     * @param now Current monotonic time in milliseconds.
     * @return Queued, Deferred, or the reason for refusal. Readback arrives later as an event.
     * @note Sends `<X|1.2.13|ID,-1>` (off) or `<X|1.2.13|ID,-2>` (on) for the zone record. A zone
     * without a room regulator stays off. Only in ModuleReadWrite mode with a matching controller.
     * @note Deferred like request_zone_mode() while another zone write is in progress; the newest
     * on/off change per zone waits.
     */
    tech_rs_gateway::OperationResult request_zone_state(int zone, bool on, uint32_t now);

  private:
    DynamicMenu menu_;
    InternetSession session_;
    tech_rs_gateway::PassiveMonitor monitor_;
    tech_rs_gateway::RecordAudit audit_;
    tech_rs_gateway::EventSink events_;
    std::function<size_t()> available_heap_;
    Mode mode_ = Mode::ModuleReadWrite;
    std::string expected_controller_, controller_name_;
    bool mismatch_ = false, description_requested_ = false;
    uint32_t recovery_exchanges_ = 0, recovery_started_ = 0;
    std::string reconnect_reason_;
    bool controller_silent_ = false;
    unsigned greetings_ = 0;
    tech_rs_gateway::ResultCode last_result_ = tech_rs_gateway::ResultCode::None;

    /// A record write in flight: text to send and the mode record values expected back.
    struct RecordWrite {
        std::string text, key, description;
        size_t field = 0;       ///< Record field checked in the readback.
        int value = 0;          ///< Expected value of that field.
        bool not_equal = false; ///< Accept any value except `value`.
        int target = -1;        ///< Expected mode target, or -1 to skip.
        uint32_t requested = 0;
        bool active = false, queued = false;
    };

    RecordWrite record_write_;

    /// A zone change, validated and waiting for the zone write in progress.
    struct ZoneRequest {
        int zone = 0;
        bool state = false; ///< Switch on or off rather than change the mode.
        bool on = false;
        int mode = 0, minutes = 0, target = 0, schedule = 0;
        uint32_t requested = 0;
    };

    /// The newest waiting change per zone and kind, oldest first; used from the loop only.
    std::vector<ZoneRequest> zone_waiting_;

    /// A scalar write waiting for the one in progress; guarded by the menu mutex.
    struct DeferredWrite {
        std::string key, value;
        uint32_t requested = 0;
    };

    std::vector<DeferredWrite> deferred_;

    tech_rs_gateway::ControllerStatus snapshot_locked(uint32_t now) const;
    void sent(int id, int value, uint32_t now);
    void acknowledged(int id, int value);
    void emit(tech_rs_gateway::GatewayEvent::Level level, const std::string& kind,
              const std::string& message, const std::string& detail = std::string());
    void controller_text(const std::string& text, uint32_t now);
    void module_text(const std::string& text);
    /// Reports the end of a run of recovery exchanges once a transfer arrives again.
    void end_recovery(uint32_t now);
    void binary(tech_rs_gateway::PassiveMonitor::Direction direction,
                const std::vector<tech_rs_gateway::BinaryRecord>& records,
                const InternetSession::Bytes& raw);
    void report_result();
    std::string key_for_id(int id);
    std::string describe_record_write(const std::string& record);
    /// Validates a zone change, then starts it or lets it wait for the zone write in progress.
    tech_rs_gateway::OperationResult request_zone(const ZoneRequest& request, uint32_t now);
    /// Builds and stages the record write of a validated zone change.
    tech_rs_gateway::OperationResult start_zone(const ZoneRequest& request, uint32_t now);
    tech_rs_gateway::OperationResult refuse_zone(int zone, tech_rs_gateway::ResultCode code,
                                                 const std::string& why);
    /// Reports whether the zone records already show what a waiting change asks for.
    bool zone_has(const ZoneRequest& request, uint32_t now);
    std::string describe_zone(const ZoneRequest& request) const;
    /// Starts, skips or drops the oldest waiting zone change once no zone write is in progress.
    void next_zone(bool online, uint32_t now);
    int zone_number(int zone_id);
    void check_record_write(uint32_t now);
};

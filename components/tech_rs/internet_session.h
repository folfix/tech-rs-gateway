// SPDX-License-Identifier: MIT
#pragma once
#include "binary_records.h"
#include "gateway_event.h"
#include "protocol_constants.h"
#include "wire.h"
#include <deque>
#include <functional>
#include <string>

/** @brief Single-threaded Internet-module session; use ControllerService for shared state. */
class InternetSession {
  public:
    using Bytes = tech_rs_gateway::Bytes;
    using Sender = std::function<void(const Bytes&)>;
    using Logger = std::function<void(const char*)>;
    /**
     * @brief Stages of one outgoing transfer; acknowledgment is not setting readback.
     */
    enum class TransferState { Idle, Pending, AwaitingReady, AwaitingAcknowledgment };

    /**
     * @brief Owned session flags and monotonic-millisecond timestamps; no references to buffers.
     */
    struct Snapshot {
        bool active, initialized, receiving;
        TransferState transfer;
        uint32_t started,
            last_frame; ///< Session start and last valid packet times, in milliseconds.
    };

    /**
     * @brief Synchronous session events delivered on the calling service-loop thread.
     * @note Callbacks must not re-enter or mutate the session. Text references are valid for the
     * callback; copy data that must be retained.
     */
    struct Callbacks {
        std::function<void(const std::string&, uint32_t)>
            text;                               ///< Complete block and reception time (ms).
        std::function<void(uint32_t)> poll_ack; ///< Validated poll completion time (ms).
        std::function<void(int, int, uint32_t)>
            sent;                                   ///< Item ID, value and transmission time (ms).
        std::function<void(int, int)> acknowledged; ///< Item ID and value; delivery, not execution.
        std::function<void()>
            restarted; ///< Controller bootstrap detected during an existing session.
        std::function<void(const std::vector<tech_rs_gateway::BinaryRecord>&, uint32_t)>
            binary; ///< Records of a completed controller `0050` transfer and its time (ms).
        tech_rs_gateway::EventSink event; ///< Registration, network and unknown-record events.
    };

    /**
     * @brief Installs event sinks before starting a session.
     * @param callbacks Callbacks copied/moved into the session; empty individual sinks are allowed.
     * @note Call from the main loop before feed(); does not invoke callbacks immediately.
     */
    void set_callbacks(Callbacks callbacks);
    /**
     * @brief Builds emulated module metadata from local network identity.
     * @param mac Six MAC-address octets.
     * @param ip Four IPv4 address octets.
     * @param mask Four subnet-mask octets.
     * @param gateway Four gateway-address octets.
     * @param dns Four DNS-server address octets.
     * @note Does not validate vector sizes or open a connection. Metadata is retained across
     * start(). Also derives the local registration code from the MAC address.
     */
    void configure(const Bytes& mac, const Bytes& ip, const Bytes& mask, const Bytes& gateway,
                   const Bytes& dns);
    /**
     * @brief Sets how often the module asks the controller for its next text record.
     * @param interval_ms Poll period in milliseconds; the ST-507 uses 4500.
     */
    void set_poll_interval(uint32_t interval_ms);
    /**
     * @brief Resets transfer state and starts a new initialization session.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @note Preserves configured metadata and callbacks, clears partial input and cancels queued
     * writes. No packet is emitted until feed().
     */
    void start(uint32_t now);
    /**
     * @brief Stops packet processing and clears outgoing transfer state.
     * @param reason Why the session stopped, kept for stop_reason().
     * @note Does not change controller settings; start() resets the remaining buffered/session
     * state.
     */
    void stop(const char* reason = "Stopped");

    /**
     * @brief Tells why the session last stopped.
     * @return Static text, for example "Transfer timed out"; "Stopped" for a plain stop.
     */
    const char* stop_reason() const {
        return stop_reason_;
    }

    /// Unsolicited line activity for a controller that sends nothing.
    struct Greeting {
        const char* name;    ///< Short static description for logs.
        Bytes data;          ///< Bytes for the controller UART; empty for a line release.
        uint32_t repeat_ms;  ///< How long to repeat data (ms); 0 sends it once.
        uint32_t release_ms; ///< How long to hold TX at the space level (ms); 0 for none.
    };

    /**
     * @brief Chooses a way to wake a controller that has stopped sending.
     * @param attempt Greetings sent so far. They cycle through a line release, a burst of ones
     * and a few seconds of continuous frames.
     * @return What to put on the line.
     * @note Experimental. A MAX3232 holds the controller's RX line at the mark level all the time,
     * while the ST-507 drives it only during a frame and leaves it at the space level in between,
     * the same level as an unplugged cable. The release imitates that.
     */
    static Greeting greeting(unsigned attempt);

    /**
     * @brief Copies current session flags and timestamps.
     * @return Owned session snapshot; access from the same thread as feed().
     */
    Snapshot snapshot() const;
    /**
     * @brief Queues one previously validated controller command.
     * @param item Menu item ID in the range 1–65535.
     * @param value Requested integer in controller protocol units.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @return true if queued; false if disconnected, uninitialized, busy or the ID is invalid.
     * @note Bounds/visibility checks belong to ControllerService. A true result does not mean
     * transmitted or applied.
     */
    bool queue_menu(int item, int value, uint32_t now);
    /**
     * @brief Queues a module-to-controller text command, such as a record write.
     * @param text Complete command including angle brackets, for example
     * `<X|1.2.13|100,3,0,215,0>`.
     * @return true if queued; false when the session is not initialized or the queue is full.
     * @note Validation and readback belong to ControllerService; delivery is not execution.
     */
    bool queue_text(const std::string& text);
    /**
     * @brief Asks the controller to resend its complete description with `<PW>`.
     * @return true if queued; false when the session is not initialized or the queue is full.
     * @note Observed on the L-8 after registration. The description arrives one record per poll.
     */
    bool request_full_description();
    /**
     * @brief Reassembles received chunks and processes complete packets through the shared codec.
     * @param bytes Received octets; may contain partial or multiple frames.
     * @param now Current monotonic time in milliseconds (uint32_t, not wall-clock time).
     * @param send Synchronous packet writer; copy data if retaining it beyond the callback.
     * @param log Synchronous diagnostic sink; text need only remain valid for the callback.
     * @note Single-threaded. Transport expiry stops the session; callbacks must not re-enter it.
     */
    void feed(const Bytes& bytes, uint32_t now, const Sender& send, const Logger& log);

    /**
     * @brief Reports the code answered to a controller registration request.
     * @return Five-digit code derived from the configured MAC; there is no cloud behind it.
     */
    uint32_t registration_code() const {
        return registration_code_;
    }

  private:
    enum class InitStep { Preamble, EndPreamble, Announce, Metadata, EndMetadata, Idle };
    enum class ReadStep { Idle, AwaitingReady, AwaitingAcknowledgment };

    struct ReceiveResult {
        bool acknowledged = false, complete = false, initialized = false;
        size_t count = 0; ///< Bytes of the current incoming transfer to acknowledge.
    };

    /// One module-to-controller transfer: a menu write, a text command or binary records.
    struct Outgoing {
        uint16_t type = tech_rs_gateway::protocol::TEXT_TRANSFER;
        Bytes payload;
        bool menu_write = false;
        int item = 0, value = 0;
    };

    static constexpr size_t MAX_PENDING = 4;

    Callbacks callbacks_;
    tech_rs_gateway::FrameStream stream_;
    bool active_ = false, initialized_ = false, receiving_ = false, text_open_ = false;
    const char* stop_reason_ = "Not started";
    bool incoming_open_ = false;
    uint16_t incoming_type_ = 0;
    size_t incoming_expected_ = 0;
    Bytes incoming_;
    uint32_t started_ = 0, last_frame_ = 0, receive_progress_ = 0, last_read_ = 0, write_at_ = 0;
    uint32_t poll_interval_ = tech_rs_gateway::timing::POLL_INTERVAL_MS;
    uint32_t registration_code_ = 10000;
    InitStep init_step_ = InitStep::Preamble;
    ReadStep read_step_ = ReadStep::Idle;
    TransferState transfer_ = TransferState::Idle;
    bool read_ready_ = false;
    uint32_t announced_at_ = 0; ///< When the current read or write was last announced.
    size_t text_count_ = 0;
    Outgoing current_;
    std::deque<Outgoing> pending_;
    std::string text_;
    Bytes metadata_;

    void respond(const tech_rs_gateway::Frame& frame, uint32_t now, const Sender& send,
                 const Logger& log);
    ReceiveResult receive(uint16_t opcode, const Bytes& data, uint32_t now, const Logger& log);
    Bytes next_message(const Bytes& route, const ReceiveResult& received, uint32_t now);
    Bytes initialization_message();
    Bytes read_message(const Bytes& route, uint32_t now);
    Bytes write_message(const Bytes& route, uint32_t now);
    void handle_binary(const Bytes& payload, uint32_t now);
    bool queue_internal(uint16_t type, Bytes payload);
    void emit(tech_rs_gateway::GatewayEvent::Level level, const char* kind,
              const std::string& message, const std::string& detail = std::string());
};

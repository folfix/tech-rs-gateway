// SPDX-License-Identifier: MIT
#pragma once
#include "esphome/core/defines.h"
#ifdef USE_TECH_RS
#include "controller_service.h"
#include "esphome/components/button/button.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include <deque>
#include <vector>

namespace esphome::tech_rs {
class TechRsHub;

/** @brief An entity that mirrors controller records; the hub refreshes it on the main loop. */
class Binding {
  public:
    virtual ~Binding() = default;
    /**
     * @brief Publishes the current record state if it changed.
     * @param hub Owning hub; outlives the binding.
     * @param now Current monotonic time in milliseconds.
     * @param online Whether the controller line is alive; offline entities publish no value.
     */
    virtual void refresh(TechRsHub* hub, uint32_t now, bool online) = 0;
};

/** @brief "Gateway mode" select: listen, module read-only, module read-write. */
class ModeSelect : public select::Select {
  public:
    /**
     * @brief Connects the select to its hub.
     * @param hub Hub that applies the mode; outlives the select.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

  protected:
    void control(size_t index) override;
    TechRsHub* hub_ = nullptr;
};

/** @brief Button that asks the controller for its full description (`<PW>`). */
class DescriptionButton : public button::Button {
  public:
    /**
     * @brief Connects the button to its hub.
     * @param hub Hub that sends the request; outlives the button.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

  protected:
    void press_action() override;
    TechRsHub* hub_ = nullptr;
};

/** @brief Button that writes the retained action log to the ESP log. */
class DumpButton : public button::Button {
  public:
    /**
     * @brief Connects the button to its hub.
     * @param hub Hub that owns the action log; outlives the button.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

  protected:
    void press_action() override;
    TechRsHub* hub_ = nullptr;
};

/** @brief ESPHome adapter: UART input, gateway mode, entities, action log and HA events.
 * One hub serves one controller (one board per controller). All methods run on the ESPHome
 * main loop.
 */
class TechRsHub : public Component {
  public:
    /**
     * @brief Sets the UART wired to the controller (RX = controller TX, TX through jumper J1).
     * @param uart Initialized UART that outlives the hub.
     */
    void set_controller_uart(uart::UARTComponent* uart) {
        controller_uart_ = uart;
    }

    /**
     * @brief Sets the receive-only UART that listens to the other module's TX line.
     * @param uart Initialized UART that outlives the hub; optional.
     */
    void set_monitor_uart(uart::UARTComponent* uart) {
        monitor_uart_ = uart;
    }

    /**
     * @brief Sets the expected controller name prefix, for example `L-8` or `i-3`.
     * @param prefix Static string from code generation.
     */
    void set_expected_controller(const char* prefix) {
        expected_controller_ = prefix;
    }

    /**
     * @brief Sets the mode used when nothing was saved yet.
     * @param index 0 listen, 1 module read-only, 2 module read-write.
     */
    void set_initial_mode(uint8_t index) {
        initial_mode_ = index;
    }

    /**
     * @brief Sets the module poll period used in module modes.
     * @param interval_ms Milliseconds between polls.
     */
    void set_poll_interval(uint32_t interval_ms) {
        poll_interval_ = interval_ms;
    }

    /**
     * @brief Enables Home Assistant events `esphome.tech_rs_action`.
     * @param enabled Whether actions are sent as events while the API is connected.
     */
    void set_fire_events(bool enabled) {
        fire_events_ = enabled;
    }

    /**
     * @brief Sets how many actions are kept for the dump button and for HA while disconnected.
     * @param size Number of retained actions.
     */
    void set_queue_size(size_t size) {
        queue_size_ = size;
    }

    /**
     * @brief Sets the mode select entity.
     * @param select Select owned by the application.
     */
    void set_mode_select(ModeSelect* select) {
        mode_select_ = select;
    }

    /**
     * @brief Sets the text sensor showing the last action.
     * @param sensor Text sensor owned by the application.
     */
    void set_last_action(text_sensor::TextSensor* sensor) {
        last_action_ = sensor;
    }

    /**
     * @brief Sets the text sensor showing the controller name from its version tile.
     * @param sensor Text sensor owned by the application.
     */
    void set_controller_name(text_sensor::TextSensor* sensor) {
        controller_name_ = sensor;
    }

    /**
     * @brief Sets the text sensor describing the session state.
     * @param sensor Text sensor owned by the application.
     */
    void set_session_state(text_sensor::TextSensor* sensor) {
        session_state_ = sensor;
    }

    /**
     * @brief Sets the sensor counting rejected frames.
     * @param sensor Sensor owned by the application.
     */
    void set_crc_errors(sensor::Sensor* sensor) {
        crc_errors_ = sensor;
    }

    /**
     * @brief Sets the sensor counting events the decoder could not understand.
     * @param sensor Sensor owned by the application.
     */
    void set_unknown_events(sensor::Sensor* sensor) {
        unknown_events_ = sensor;
    }

    /**
     * @brief Registers an entity that mirrors controller records.
     * @param binding Entity owned by the application.
     */
    void add_binding(Binding* binding) {
        bindings_.push_back(binding);
    }

    void setup() override;
    void loop() override;
    void dump_config() override;

    float get_setup_priority() const override {
        // Before Wi-Fi: a controller that powers up together with the gateway sends its bootstrap
        // request about 12 s later and stays silent when nobody answers it.
        return setup_priority::DATA;
    }

    /**
     * @brief Gives entities access to the controller model and write path.
     * @return Service owned by the hub.
     */
    ControllerService& service() {
        return service_;
    }

    /**
     * @brief Applies a mode chosen in Home Assistant, unless another module is on the line.
     * @param index 0 listen, 1 module read-only, 2 module read-write.
     */
    void request_mode(size_t index);
    /**
     * @brief Asks the controller for its full description (module modes only).
     */
    void request_description();
    /**
     * @brief Writes the retained actions to the ESP log.
     */
    void dump_actions();
    /**
     * @brief Stages a setting change; the result arrives as actions.
     * @param key Record key such as `MI:947`.
     * @param value Integer in protocol units.
     */
    void write(const std::string& key, int value);
    /**
     * @brief Changes an L-8 zone's mode; the result arrives as actions.
     * @param zone Zone number from 1.
     * @param mode Zone mode code (1 local schedule, 3 constant, 4 time limit).
     * @param minutes Duration for the time-limited mode.
     * @param target Target in tenths of a degree, or -1 for schedules.
     */
    void zone_mode(int zone, int mode, int minutes, int target);
    /**
     * @brief Switches an L-8 zone off or on; the result arrives as actions.
     * @param zone Zone number from 1.
     * @param on true to switch it on.
     */
    void zone_state(int zone, bool on);

  protected:
    struct Action {
        uint32_t at = 0;
        tech_rs_gateway::GatewayEvent event;
    };

    ControllerService service_;
    uart::UARTComponent* controller_uart_ = nullptr;
    uart::UARTComponent* monitor_uart_ = nullptr;
    const char* expected_controller_ = "";
    uint8_t initial_mode_ = 0;
    uint32_t poll_interval_ = tech_rs_gateway::timing::MODULE_POLL_INTERVAL_MS;
    bool fire_events_ = true;
    size_t queue_size_ = 50;
    ModeSelect* mode_select_ = nullptr;
    text_sensor::TextSensor* last_action_ = nullptr;
    text_sensor::TextSensor* controller_name_ = nullptr;
    text_sensor::TextSensor* session_state_ = nullptr;
    sensor::Sensor* crc_errors_ = nullptr;
    sensor::Sensor* unknown_events_ = nullptr;
    std::vector<Binding*> bindings_;
    std::deque<Action> actions_;
    std::deque<Action> unsent_;
    ESPPreferenceObject mode_preference_;
    uint32_t last_service_ = 0, last_reconnect_ = 0, last_refresh_ = 0, last_diagnostics_ = 0;
    uint32_t last_flush_ = 0;
    uint32_t last_revision_ = 0, unknown_count_ = 0;
    bool last_online_ = false;
    bool network_known_ = false;
    unsigned late_answers_ = 0;
    bool line_released_ = false;
    uint32_t last_transmit_ = 0;
    std::vector<std::string> start_trace_;
    std::string last_status_;

    void apply_mode(size_t index, bool save);
    void on_event(const tech_rs_gateway::GatewayEvent& event);
    /**
     * @brief Sends one action to Home Assistant as an esphome.tech_rs_action event.
     * @param action Action to send.
     * @return true once a connection subscribed to actions took it; false keeps it queued.
     */
    bool send_event(const Action& action);
    void reconnect(uint32_t now);
    /// Writes one module frame to the controller and logs it.
    void transmit(const tech_rs_gateway::Bytes& bytes);
    /// Leaves the controller's RX line at the space level, as an ST-507 or an open socket does.
    void release_line();
    /// Drives the line at the mark level again before a frame.
    void take_line();
    /// Hands the module's MAC and current network settings to the session; zeros before Wi-Fi.
    void update_network();
    /// Keeps the first frames after the gateway's start for dump_config().
    void trace_start(const char* direction, const tech_rs_gateway::Bytes& bytes);
    void publish_diagnostics(uint32_t now);
};
} // namespace esphome::tech_rs
#endif

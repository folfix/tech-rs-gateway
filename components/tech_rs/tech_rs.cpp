// SPDX-License-Identifier: MIT
#include "tech_rs.h"
#ifdef USE_TECH_RS
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::tech_rs {
namespace {
using tech_rs_gateway::GatewayEvent;
using Direction = tech_rs_gateway::PassiveMonitor::Direction;

constexpr uint32_t REFRESH_INTERVAL_MS = 500;
constexpr uint32_t DIAGNOSTICS_INTERVAL_MS = 5000;
constexpr size_t READ_CHUNK = 256;
constexpr size_t STATE_TEXT_BYTES = 250;
constexpr size_t EVENT_DETAIL_BYTES = 1000;
constexpr uint32_t EVENT_RETRY_INTERVAL_MS = 1000;
constexpr size_t START_TRACE_LINES = 40;
constexpr size_t START_TRACE_BYTES = 40;

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
// ESPHome 2026.11 and later report per connection whether it subscribed to actions, so a log
// viewer connected without Home Assistant no longer swallows the events.
template <typename Server>
auto deliver(Server* server, const api::HomeassistantActionRequest& request, int)
    -> decltype(bool((*server->active_clients().begin())->send_homeassistant_action(request))) {
    bool delivered = false;

    for (auto& client : server->active_clients()) {
        delivered |= client->send_homeassistant_action(request);
    }

    return delivered;
}

// Older releases do not say; a connection with a state subscription is taken as Home Assistant.
template <typename Server>
bool deliver(Server* server, const api::HomeassistantActionRequest& request, long) {
    if (!server->is_connected_with_state_subscription()) {
        return false;
    }

    server->send_homeassistant_action(request);
    return true;
}

#endif

const char* log_tag(const std::string& kind) {
    if (kind.rfind("write", 0) == 0) {
        return "tech.write";
    }

    if (kind == "transfer") {
        return "tech.wire";
    }

    if (kind.rfind("unknown", 0) == 0) {
        return "tech.unknown";
    }

    if (kind == "registration" || kind == "dhcp" || kind == "network_scan" ||
        kind.find("metadata") != std::string::npos) {
        return "tech.meta";
    }

    return "tech.session";
}

ControllerService::Mode mode_from_index(size_t index) {
    switch (index) {
    case 1:
        return ControllerService::Mode::ModuleReadOnly;
    case 2:
        return ControllerService::Mode::ModuleReadWrite;
    default:
        return ControllerService::Mode::Listen;
    }
}

size_t index_from_mode(ControllerService::Mode mode) {
    switch (mode) {
    case ControllerService::Mode::ModuleReadOnly:
        return 1;
    case ControllerService::Mode::ModuleReadWrite:
        return 2;
    default:
        return 0;
    }
}

std::string clip(const std::string& text, size_t limit) {
    return text.size() <= limit ? text : text.substr(0, limit);
}

bool read_chunk(uart::UARTComponent* uart, tech_rs_gateway::Bytes& bytes) {
    bytes.clear();
    uint8_t byte;

    while (bytes.size() < READ_CHUNK && uart->available() && uart->read_byte(&byte)) {
        bytes.push_back(byte);
    }

    return !bytes.empty();
}
} // namespace

void ModeSelect::control(size_t index) {
    if (hub_) {
        hub_->request_mode(index);
    }
}

void DescriptionButton::press_action() {
    if (hub_) {
        hub_->request_description();
    }
}

void DumpButton::press_action() {
    if (hub_) {
        hub_->dump_actions();
    }
}

void TechRsHub::setup() {
    service_.set_event_sink([this](const GatewayEvent& event) {
        on_event(event);
    });
    service_.set_expected_controller(expected_controller_);
    service_.set_poll_interval(poll_interval_);
    mode_preference_ = global_preferences->make_preference<uint8_t>(fnv1_hash("tech_rs_mode"));
    uint8_t saved = initial_mode_;

    if (!mode_preference_.load(&saved) || saved > 2) {
        saved = initial_mode_;
    }

    apply_mode(saved, false);
    release_line();

    if (service_.reconnect_due(millis(), esp_get_free_heap_size())) {
        reconnect(millis());
    }
}

void TechRsHub::apply_mode(size_t index, bool save) {
    service_.set_mode(mode_from_index(index), millis());

    if (save) {
        const uint8_t value = uint8_t(index);
        mode_preference_.save(&value);
    }

    if (mode_select_) {
        mode_select_->publish_state(index);
    }
}

void TechRsHub::request_mode(size_t index) {
    const uint32_t now = millis();

    if (index > 0 && service_.mode() == ControllerService::Mode::Listen &&
        service_.foreign_module_active(now)) {
        on_event({GatewayEvent::Level::Warning, "mode_refused",
                  "Another module is active on the line; staying in listen mode. Disconnect it "
                  "and fit jumper J1 first."});

        if (mode_select_) {
            mode_select_->publish_state(size_t(0));
        }

        return;
    }

    apply_mode(index, true);
}

void TechRsHub::request_description() {
    if (!service_.request_full_description()) {
        on_event({GatewayEvent::Level::Warning, "description_request",
                  "Full description can only be requested in an active module session"});
    }
}

void TechRsHub::write(const std::string& key, int value) {
    service_.request_write(key, std::to_string(value), std::nullopt, millis());
}

void TechRsHub::zone_mode(int zone, int mode, int minutes, int target) {
    service_.request_zone_mode(zone, mode, minutes, target, 0, millis());
}

void TechRsHub::zone_state(int zone, bool on) {
    service_.request_zone_state(zone, on, millis());
}

void TechRsHub::loop() {
    const uint32_t now = millis();
    tech_rs_gateway::Bytes bytes;

    if (controller_uart_ && read_chunk(controller_uart_, bytes)) {
        // Raw bytes as they arrive (tag tech.frame); set it to INFO in YAML to silence them.
        ESP_LOGD("tech.frame", "RX controller %s",
                 tech_rs_gateway::hex(bytes, bytes.size()).c_str());
        trace_start("RX", bytes);

        if (service_.mode() == ControllerService::Mode::Listen) {
            service_.observe(Direction::Controller, bytes, now);
        } else {
            service_.receive(
                bytes, now,
                [this](const tech_rs_gateway::Bytes& out) {
                    transmit(out);
                },
                [this](const char* status) {
                    // Session decisions are rare and explain restarts, so every one is logged.
                    last_status_ = status;
                    ESP_LOGI("tech.session", "%s", status);
                });
        }
    }

    if (monitor_uart_ && read_chunk(monitor_uart_, bytes)) {
        ESP_LOGD("tech.frame", "RX monitor %s", tech_rs_gateway::hex(bytes, bytes.size()).c_str());
        service_.observe(Direction::Module, bytes, now);
    }

    if (now - last_service_ >= tech_rs_gateway::timing::SERVICE_INTERVAL_MS) {
        last_service_ = now;
        service_.tick(now);
    }

    const bool connected = wifi::global_wifi_component->is_connected();

    if (connected != network_known_) {
        network_known_ = connected;
        update_network();
    }

    if (!line_released_ && !service_.snapshot(now).online &&
        now - last_transmit_ >= tech_rs_gateway::timing::LINE_RELEASE_AFTER_MS) {
        release_line();
    }

    if (service_.mode() != ControllerService::Mode::Listen &&
        now - last_reconnect_ >= tech_rs_gateway::timing::RECONNECT_INTERVAL_MS) {
        last_reconnect_ = now;

        if (service_.reconnect_due(now, esp_get_free_heap_size())) {
            reconnect(now);
        }
    }

    if (now - last_refresh_ >= REFRESH_INTERVAL_MS) {
        last_refresh_ = now;
        const bool online = service_.snapshot(now).online;

        for (auto* binding : bindings_) {
            binding->refresh(this, now, online);
        }
    }

    if (now - last_diagnostics_ >= DIAGNOSTICS_INTERVAL_MS) {
        last_diagnostics_ = now;
        publish_diagnostics(now);
    }

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
    if (!unsent_.empty() && now - last_flush_ >= EVENT_RETRY_INTERVAL_MS) {
        last_flush_ = now;

        while (!unsent_.empty() && send_event(unsent_.front())) {
            unsent_.pop_front();
        }
    }
#endif
}

void TechRsHub::publish_diagnostics(uint32_t now) {
    const auto stats = service_.monitor_stats();

    if (controller_name_ && controller_name_->state != service_.controller_name() &&
        !service_.controller_name().empty()) {
        controller_name_->publish_state(service_.controller_name());
    }

    if (session_state_) {
        std::string state;
        const bool online = service_.snapshot(now).online;

        if (service_.mode() == ControllerService::Mode::Listen) {
            state = std::string("listen; controller ") + (online ? "active" : "silent") +
                    "; other module " +
                    (service_.foreign_module_active(now) ? "active" : "not heard");
        } else {
            state = std::string(service_.mode() == ControllerService::Mode::ModuleReadOnly
                                    ? "module read-only; "
                                    : "module read-write; ") +
                    (online ? "online" : "connecting");
        }

        if (service_.controller_mismatch()) {
            state += "; CONTROLLER TYPE MISMATCH";
        }

        if (session_state_->state != state) {
            session_state_->publish_state(state);
        }
    }

    if (crc_errors_) {
        crc_errors_->publish_state(stats.rejected[0] + stats.rejected[1]);
    }

    if (unknown_events_) {
        unknown_events_->publish_state(unknown_count_);
    }
}

void TechRsHub::on_event(const GatewayEvent& event) {
    const char* tag = log_tag(event.kind);

    switch (event.level) {
    case GatewayEvent::Level::Debug:
        ESP_LOGD(tag, "%s %s", event.message.c_str(), event.detail.c_str());
        return;
    case GatewayEvent::Level::Info:
        ESP_LOGI(tag, "%s %s", event.message.c_str(), event.detail.c_str());
        break;
    case GatewayEvent::Level::Warning:
        ESP_LOGW(tag, "%s %s", event.message.c_str(), event.detail.c_str());
        break;
    case GatewayEvent::Level::Unknown:
        ++unknown_count_;
        ESP_LOGW(tag, "UNKNOWN %s | %s", event.message.c_str(), event.detail.c_str());
        break;
    }

    Action action{millis(), event};
    actions_.push_back(action);

    while (actions_.size() > queue_size_) {
        actions_.pop_front();
    }

    if (last_action_) {
        last_action_->publish_state(
            clip(std::string(tech_rs_gateway::level_name(event.level)) + ": " + event.message,
                 STATE_TEXT_BYTES));
    }

    if (!fire_events_) {
        return;
    }

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
    if (unsent_.empty() && send_event(action)) {
        return;
    }
#endif

    unsent_.push_back(action);

    while (unsent_.size() > queue_size_) {
        unsent_.pop_front();
    }
}

bool TechRsHub::send_event(const Action& action) {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
    if (!api::global_api_server || !api::global_api_server->is_connected()) {
        return false;
    }

    const std::string service = "esphome.tech_rs_action";
    const std::string level = tech_rs_gateway::level_name(action.event.level);
    const std::string detail = clip(action.event.detail, EVENT_DETAIL_BYTES);
    const std::string age = std::to_string((millis() - action.at) / 1000);
    const std::string controller = service_.controller_name();
    api::HomeassistantActionRequest request;
    // ESPHome 2026.11 turned these fields into ProgmemStringRef with an explicit constructor;
    // building through the field type keeps older releases, where they are StringRef, working.
    request.service = decltype(request.service)(StringRef(service));
    request.is_event = true;
    request.data.init(6);
    const std::pair<const char*, const std::string*> fields[] = {
        {"kind", &action.event.kind},       {"level", &level},
        {"message", &action.event.message}, {"detail", &detail},
        {"controller", &controller},        {"age_s", &age}};

    for (const auto& [key, value] : fields) {
        auto& entry = request.data.emplace_back();
        entry.key = decltype(entry.key)(StringRef(key));
        entry.value = decltype(entry.value)(StringRef(*value));
    }

    return deliver(api::global_api_server, request, 0);
#else
    (void)action;
    return false;
#endif
}

void TechRsHub::dump_actions() {
    const uint32_t now = millis();
    ESP_LOGI("tech.session", "Action log, %u entries, oldest first:", unsigned(actions_.size()));

    for (const auto& action : actions_) {
        ESP_LOGI("tech.session", "  -%us %s %s: %s %s", unsigned((now - action.at) / 1000),
                 tech_rs_gateway::level_name(action.event.level), action.event.kind.c_str(),
                 action.event.message.c_str(), action.event.detail.c_str());
    }
}

void TechRsHub::reconnect(uint32_t now) {
    on_event({GatewayEvent::Level::Info, "session",
              "Starting a new module session: " + service_.reconnect_reason()});
    update_network();
    service_.restart(now);
    ESP_LOGI("tech.session", "Starting Internet-module session");

    if (service_.controller_silent() && controller_uart_) {
        // The controller asks only once after its power-up; the gateway may have missed that.
        transmit(InternetSession::late_answer(late_answers_++));
    }
}

void TechRsHub::transmit(const tech_rs_gateway::Bytes& bytes) {
    ESP_LOGD("tech.frame", "TX module %s", tech_rs_gateway::hex(bytes, bytes.size()).c_str());
    take_line();
    controller_uart_->write_array(bytes.data(), bytes.size());
    last_transmit_ = millis();
    trace_start("TX", bytes);
}

void TechRsHub::release_line() {
    if (line_released_ || !controller_uart_ || service_.mode() == ControllerService::Mode::Listen) {
        return;
    }

#ifdef USE_UART_TX_BREAK
    line_released_ = controller_uart_->set_tx_break(true);
#endif
}

void TechRsHub::take_line() {
    if (!line_released_) {
        return;
    }

#ifdef USE_UART_TX_BREAK
    controller_uart_->set_tx_break(false);
#endif
    line_released_ = false;
    delayMicroseconds(tech_rs_gateway::timing::LINE_LEAD_US);
}

void TechRsHub::update_network() {
    auto* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info{};
    esp_netif_dns_info_t dns{};
    uint8_t mac[6]{};
    uint32_t dns_address = 0;
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    if (netif && esp_netif_get_ip_info(netif, &info) == ESP_OK &&
        esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
        dns.ip.type == ESP_IPADDR_TYPE_V4) {
        dns_address = dns.ip.u_addr.ip4.addr;
    }

    const auto octets = [](uint32_t value) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
        return tech_rs_gateway::Bytes(bytes, bytes + 4);
    };
    service_.configure_network(tech_rs_gateway::Bytes(mac, mac + 6), octets(info.ip.addr),
                               octets(info.netmask.addr), octets(info.gw.addr),
                               octets(dns_address));
}

void TechRsHub::trace_start(const char* direction, const tech_rs_gateway::Bytes& bytes) {
    if (start_trace_.size() < START_TRACE_LINES) {
        start_trace_.push_back("+" + std::to_string(millis()) + " ms " + direction + " " +
                               tech_rs_gateway::hex(bytes, START_TRACE_BYTES));
    }
}

void TechRsHub::dump_config() {
    ESP_LOGCONFIG("tech_rs", "TECH RS gateway:");
    ESP_LOGCONFIG("tech_rs", "  Expected controller: %s",
                  expected_controller_[0] ? expected_controller_ : "(any)");
    ESP_LOGCONFIG("tech_rs", "  Monitor UART: %s", monitor_uart_ ? "yes" : "no");
    ESP_LOGCONFIG("tech_rs", "  Poll interval: %u ms", unsigned(poll_interval_));
    ESP_LOGCONFIG("tech_rs", "  Entities: %u", unsigned(bindings_.size()));
    ESP_LOGCONFIG("tech_rs", "  First frames after the start:");

    for (const auto& line : start_trace_) {
        ESP_LOGCONFIG("tech_rs", "    %s", line.c_str());
    }
}
} // namespace esphome::tech_rs
#endif

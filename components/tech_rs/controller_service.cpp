// SPDX-License-Identifier: MIT
#include "controller_service.h"
#include "binary_records.h"
#include <algorithm>
#include <cstdlib>

using namespace tech_rs_gateway;
using Direction = PassiveMonitor::Direction;

namespace {
const char* direction_name(Direction direction) {
    return direction == Direction::Controller ? "Controller" : "Module";
}

const char* mode_name(ControllerService::Mode mode) {
    switch (mode) {
    case ControllerService::Mode::Listen:
        return "listen";
    case ControllerService::Mode::ModuleReadOnly:
        return "module read-only";
    case ControllerService::Mode::ModuleReadWrite:
        return "module read-write";
    }

    return "listen";
}

/// A temperature in tenths of a degree as the write events show it, for example `21.5 C`.
std::string tenths(int value) {
    return std::to_string(value / 10) + "." + std::to_string(std::abs(value % 10)) + " C";
}
} // namespace

ControllerService::ControllerService(std::function<size_t()> available_heap)
    : available_heap_(std::move(available_heap)) {
    InternetSession::Callbacks callbacks;
    callbacks.text = [this](const std::string& text, uint32_t now) {
        // The same transfer trace as in listen mode (tag tech.wire, DEBUG).
        emit(GatewayEvent::Level::Debug, "transfer", "Controller text", text);
        controller_text(text, now);
    };
    callbacks.poll_ack = [this](uint32_t now) {
        menu_.poll_ack(now);
    };
    callbacks.sent = [this](int id, int value, uint32_t now) {
        sent(id, value, now);
    };
    callbacks.acknowledged = [this](int id, int value) {
        acknowledged(id, value);
    };
    callbacks.restarted = [this] {
        menu_.begin_session();
        description_requested_ = false;
        emit(GatewayEvent::Level::Info, "session", "Controller restarted the session");
    };
    callbacks.event = [this](const GatewayEvent& event) {
        if (events_) {
            events_(event);
        }
    };
    session_.set_callbacks(std::move(callbacks));

    PassiveMonitor::Callbacks observed;
    observed.text = [this](Direction direction, const std::string& text, uint32_t now) {
        // Full transfer trace for decoding new behaviour from logs (tag tech.wire, DEBUG).
        emit(GatewayEvent::Level::Debug, "transfer",
             std::string(direction_name(direction)) + " text", text);
        end_recovery(now);

        if (direction == Direction::Controller) {
            controller_text(text, now);
        } else {
            module_text(text);
        }
    };
    observed.binary = [this](Direction direction, const std::vector<BinaryRecord>& records,
                             const Bytes& raw, uint32_t now) {
        // Polls and the periodic identity record would drown the trace.
        const bool routine = records.size() == 1 && (records[0].tag == binary_tag::POLL ||
                                                     records[0].tag == binary_tag::MAC_SUFFIX);

        if (!routine) {
            emit(GatewayEvent::Level::Debug, "transfer",
                 std::string(direction_name(direction)) + " binary", hex(raw, raw.size()));
        }

        binary(direction, records, raw);
        end_recovery(now);
    };
    observed.session = [this](Direction direction, const char* what, uint32_t now) {
        const auto message =
            std::string(direction_name(direction)) + " started a " + what + " exchange";

        if (std::string(what) != "recovery") {
            emit(GatewayEvent::Level::Info, "session", message);
            return;
        }

        // While the module is silent the controller repeats this every few seconds: report the
        // first one and the end of the run, and only trace the repetitions.
        if (recovery_exchanges_++ == 0) {
            recovery_started_ = now;
            emit(GatewayEvent::Level::Info, "session", message);
        } else {
            emit(GatewayEvent::Level::Debug, "session", message);
        }
    };
    observed.anomaly = [this](Direction direction, const std::string& message, const Bytes& raw) {
        emit(GatewayEvent::Level::Unknown, "unknown_frame",
             std::string(direction_name(direction)) + ": " + message, hex(raw));
    };
    monitor_.set_callbacks(std::move(observed));
}

void ControllerService::end_recovery(uint32_t now) {
    if (recovery_exchanges_ == 0) {
        return;
    }

    emit(GatewayEvent::Level::Info, "session",
         "Session resumed after " + std::to_string(recovery_exchanges_) +
             " recovery exchanges in " + std::to_string((now - recovery_started_) / 1000) + " s");
    recovery_exchanges_ = 0;
}

ControllerService& ControllerService::instance() {
    static ControllerService service;
    return service;
}

void ControllerService::set_experimental_actions(bool enabled) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    menu_.experimental_actions = enabled;
}

void ControllerService::set_event_sink(EventSink sink) {
    events_ = std::move(sink);
}

void ControllerService::set_expected_controller(const std::string& prefix) {
    expected_controller_ = prefix;
}

void ControllerService::set_poll_interval(uint32_t interval_ms) {
    session_.set_poll_interval(interval_ms);
}

void ControllerService::emit(GatewayEvent::Level level, const std::string& kind,
                             const std::string& message, const std::string& detail) {
    if (events_) {
        events_({level, kind, message, detail});
    }
}

void ControllerService::set_mode(Mode mode, uint32_t now) {
    if (mode == mode_) {
        return;
    }

    const Mode previous = mode_;
    mode_ = mode;
    // A run of recovery exchanges seen while listening ends with the mode.
    recovery_exchanges_ = 0;

    if (mode == Mode::Listen) {
        session_.stop();
    }

    monitor_.reset();

    if (previous == Mode::Listen || mode == Mode::Listen) {
        menu_.begin_session();
        description_requested_ = false;
    }

    (void)now;
    emit(GatewayEvent::Level::Info, "mode", std::string("Gateway mode: ") + mode_name(mode));
}

void ControllerService::configure_network(const InternetSession::Bytes& mac,
                                          const InternetSession::Bytes& ip,
                                          const InternetSession::Bytes& mask,
                                          const InternetSession::Bytes& gateway,
                                          const InternetSession::Bytes& dns) {
    session_.configure(mac, ip, mask, gateway, dns);
}

void ControllerService::restart(uint32_t now) {
    menu_.begin_session();
    description_requested_ = false;
    session_.start(now);
}

bool ControllerService::reconnect_due(uint32_t now, size_t heap) {
    if (mode_ == Mode::Listen) {
        return false;
    }

    const auto state = session_.snapshot();
    controller_silent_ = false;

    if (!state.active) {
        reconnect_reason_ = session_.stop_reason();
        return true;
    }

    if (now - state.last_frame > timing::SESSION_TIMEOUT_MS) {
        reconnect_reason_ = "No frame from the controller for " +
                            std::to_string(timing::SESSION_TIMEOUT_MS / 1000) + " s";
        controller_silent_ = true;
        return true;
    }

    if (!state.initialized && now - state.started > timing::INITIALIZATION_TIMEOUT_MS) {
        reconnect_reason_ = "Controller did not initialize the session";
        return true;
    }

    if (!state.receiving && state.transfer == InternetSession::TransferState::Idle &&
        menu_.recovery_due(now, heap)) {
        reconnect_reason_ = "Reloading the menu after an overflow";
        return true;
    }

    return false;
}

InternetSession::Greeting ControllerService::next_greeting() {
    return InternetSession::greeting(greetings_++);
}

void ControllerService::receive(const InternetSession::Bytes& bytes, uint32_t now,
                                const InternetSession::Sender& send,
                                const InternetSession::Logger& log) {
    if (mode_ == Mode::Listen) {
        return;
    }

    session_.feed(bytes, now, send, log);
}

void ControllerService::observe(Direction direction, const InternetSession::Bytes& bytes,
                                uint32_t now) {
    // In module modes the monitor input carries the gateway's own transmissions.
    if (mode_ != Mode::Listen) {
        return;
    }

    monitor_.feed(direction, bytes, now);
}

bool ControllerService::foreign_module_active(uint32_t now) const {
    const auto stats = monitor_.stats();
    return stats.seen[size_t(Direction::Module)] &&
           now - stats.last_frame[size_t(Direction::Module)] < timing::FOREIGN_MODULE_MS;
}

bool ControllerService::request_full_description() {
    if (mode_ == Mode::Listen || !session_.request_full_description()) {
        return false;
    }

    description_requested_ = true;
    emit(GatewayEvent::Level::Info, "description_request",
         "Asked the controller for its full description");
    return true;
}

void ControllerService::controller_text(const std::string& text, uint32_t now) {
    std::vector<GatewayEvent> found;
    const auto name = audit_.inspect(text, found);

    for (const auto& event : found) {
        if (events_) {
            events_(event);
        }
    }

    if (name) {
        if (*name != controller_name_) {
            controller_name_ = *name;
            emit(GatewayEvent::Level::Info, "controller", "Controller reports itself as " + *name);
        }

        const bool mismatch =
            !expected_controller_.empty() && name->rfind(expected_controller_, 0) != 0;

        if (mismatch != mismatch_) {
            mismatch_ = mismatch;
            emit(mismatch ? GatewayEvent::Level::Warning : GatewayEvent::Level::Info,
                 "controller_mismatch",
                 mismatch ? "Configuration expects " + expected_controller_ +
                                " but the controller reports " + *name + "; writes are blocked"
                          : "Controller type matches the configuration again");
        }
    }

    if (text.rfind("<INIT|", 0) == 0) {
        emit(GatewayEvent::Level::Debug, "init", "Controller initialized the session", text);
    }

    menu_.consume(text, now, available_heap_ ? available_heap_() : SIZE_MAX);
    report_result();
    check_record_write(now);
}

std::string ControllerService::key_for_id(int id) {
    std::lock_guard<std::mutex> lock(menu_.mutex);

    for (const char* group : {"MU", "MI", "MS"}) {
        const auto key = std::string(group) + ":" + std::to_string(id);

        if (menu_.items.count(key)) {
            return key;
        }
    }

    return {};
}

int ControllerService::zone_number(int zone_id) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    const auto it =
        menu_.items.find(std::string(text_group::ZONES) + ":" + std::to_string(zone_id));

    if (it == menu_.items.end() ||
        DynamicMenu::field(it->second, menu_field::TYPE) != zone_type::ZONE) {
        return -1;
    }

    return DynamicMenu::field(it->second, zone_field::INDEX) + 1;
}

std::string ControllerService::describe_record_write(const std::string& record) {
    const auto fields = MenuText::split(record, ',');
    int id = 0;

    if (fields.empty() || !DynamicMenu::integer(fields[0], id)) {
        return "unreadable record " + record;
    }

    const auto key = std::string(text_group::ZONES) + ":" + fields[0];
    int type = -1, parent = -1;

    {
        std::lock_guard<std::mutex> lock(menu_.mutex);
        const auto it = menu_.items.find(key);

        if (it != menu_.items.end()) {
            type = DynamicMenu::field(it->second, menu_field::TYPE);
            parent = DynamicMenu::field(it->second, menu_field::PARENT);
        }
    }

    const auto value = [&fields](size_t n) {
        int parsed = 0;
        return n < fields.size() && DynamicMenu::integer(fields[n], parsed) ? parsed : -1;
    };
    const int zone = type == zone_type::ZONE ? zone_number(id) : zone_number(parent);
    const auto prefix = zone > 0 ? "zone " + std::to_string(zone) + " " : std::string();

    if (type == zone_type::ZONE && fields.size() == 2) {
        return prefix + (fields[1] == "-1"   ? "off"
                         : fields[1] == "-2" ? "on"
                                             : "state " + fields[1]);
    }

    if (type == zone_type::MODE && fields.size() == 5) {
        switch (value(1)) {
        case zone_type::MODE_CONSTANT:
            return prefix + "constant " + tenths(value(3));
        case zone_type::MODE_TIME_LIMITED:
            return prefix + "time limit " + std::to_string(value(2)) + " min, " + tenths(value(3));
        case zone_type::MODE_LOCAL_SCHEDULE:
            return prefix + "local schedule";
        case zone_type::MODE_GLOBAL_SCHEDULE:
            return prefix + "global schedule " + std::to_string(value(4) + 1);
        default:
            return prefix + "mode " + fields[1];
        }
    }

    if (type == zone_type::SCHEDULE) {
        return prefix.empty() ? "global schedule record " + fields[0] : prefix + "schedule";
    }

    if (type == zone_type::DESCRIPTION && fields.size() >= 2) {
        std::string name;

        for (size_t i = 0; i + 1 < fields[1].size(); i += 2) {
            name += char(std::strtol(fields[1].substr(i, 2).c_str(), nullptr, 16));
        }

        return prefix + "name \"" + name + "\"";
    }

    const auto rest = record.substr(fields[0].size() + (fields.size() > 1 ? 1 : 0));

    if (type < 0) {
        // Not a zone record the gateway has seen: a menu item (i-3) or a record not yet sent.
        const auto menu = key_for_id(id);
        return (menu.empty() ? "record " + fields[0] : menu) + " = " + rest;
    }

    return key + " = " + rest;
}

std::optional<std::string> ControllerService::describe_module_write(const std::string& text) {
    if (text.rfind(module_text::WRITE_PREFIX, 0) != 0 || text.back() != '>') {
        return std::nullopt;
    }

    const auto parts = MenuText::split(text.substr(1, text.size() - 2), '|');

    if (parts.size() < 3) {
        return std::nullopt;
    }

    std::string message = "Module wrote ";

    if (parts[1] == module_text::MENU_WRITE_VERSION) {
        // One command may carry several items, as the Home Assistant tech integration sends them.
        for (size_t n = 2; n < parts.size(); ++n) {
            const auto comma = parts[n].find(',');
            int id = 0;

            if (comma == std::string::npos ||
                !DynamicMenu::integer(parts[n].substr(0, comma), id)) {
                return std::nullopt;
            }

            const auto key = key_for_id(id);
            message += std::string(n > 2 ? "; " : "") +
                       (key.empty() ? "menu item " + std::to_string(id) : key) + " = " +
                       parts[n].substr(comma + 1);
        }

        return message;
    }

    if (parts[1] == module_text::RECORD_WRITE_VERSION) {
        for (size_t n = 2; n < parts.size(); ++n) {
            message += (n > 2 ? "; " : "") + describe_record_write(parts[n]);
        }

        return message;
    }

    return std::nullopt;
}

void ControllerService::module_text(const std::string& text) {
    if (const auto message = describe_module_write(text)) {
        emit(GatewayEvent::Level::Info, "write_seen", *message, text);
        return;
    }

    if (text == module_text::FULL_DESCRIPTION) {
        emit(GatewayEvent::Level::Info, "description_request",
             "Module asked the controller for its full description", text);
        return;
    }

    emit(GatewayEvent::Level::Unknown, "unknown_text", "Module sent unknown text", text);
}

OperationResult ControllerService::refuse_zone(int zone, ResultCode code, const std::string& why) {
    emit(GatewayEvent::Level::Warning, "write_rejected",
         "Zone " + std::to_string(zone) + " change refused: " + why);
    return {code, "zone " + std::to_string(zone)};
}

std::string ControllerService::describe_zone(const ZoneRequest& request) const {
    const auto prefix = "zone " + std::to_string(request.zone) + " ";

    if (request.state) {
        return prefix + (request.on ? "on" : "off");
    }

    switch (request.mode) {
    case zone_type::MODE_CONSTANT:
        return prefix + "constant " + tenths(request.target);
    case zone_type::MODE_TIME_LIMITED:
        return prefix + "time limit " + std::to_string(request.minutes) + " min, " +
               tenths(request.target);
    case zone_type::MODE_LOCAL_SCHEDULE:
        return prefix + "local schedule";
    default:
        return prefix + "global schedule " + std::to_string(request.schedule + 1);
    }
}

OperationResult ControllerService::request_zone_mode(int zone, int mode, int minutes, int target,
                                                     int schedule, uint32_t now) {
    ZoneRequest request;
    request.zone = zone;
    request.mode = mode;
    request.minutes = minutes;
    request.target = target;
    request.schedule = schedule;
    request.requested = now;
    return request_zone(request, now);
}

OperationResult ControllerService::request_zone_state(int zone, bool on, uint32_t now) {
    ZoneRequest request;
    request.zone = zone;
    request.state = true;
    request.on = on;
    request.requested = now;
    return request_zone(request, now);
}

OperationResult ControllerService::request_zone(const ZoneRequest& request, uint32_t now) {
    const int zone = request.zone;

    if (mode_ != Mode::ModuleReadWrite || mismatch_) {
        return refuse_zone(zone, ResultCode::CommandsDisabled,
                           mismatch_ ? "controller type differs from the configuration"
                                     : std::string("gateway mode is ") + mode_name(mode_));
    }

    if (!request.state) {
        const int mode = request.mode;

        if (mode == zone_type::MODE_GLOBAL_SCHEDULE &&
            (request.schedule < 0 || request.schedule > 4)) {
            return refuse_zone(zone, ResultCode::UnknownOption,
                               "global schedule index outside 0-4");
        }

        if (mode != zone_type::MODE_CONSTANT && mode != zone_type::MODE_TIME_LIMITED &&
            mode != zone_type::MODE_LOCAL_SCHEDULE && mode != zone_type::MODE_GLOBAL_SCHEDULE) {
            return refuse_zone(zone, ResultCode::UnknownOption,
                               "unsupported zone mode " + std::to_string(mode));
        }

        const bool timed = mode == zone_type::MODE_TIME_LIMITED;
        const bool fixed = mode == zone_type::MODE_CONSTANT || timed;

        if (fixed && (request.target < 50 || request.target > 350)) {
            return refuse_zone(zone, ResultCode::OutOfRange, "target outside 5.0-35.0 C");
        }

        if (timed && (request.minutes < 1 || request.minutes > 6000)) {
            return refuse_zone(zone, ResultCode::OutOfRange, "duration outside 1-6000 minutes");
        }
    }

    if (!record_write_.active) {
        return start_zone(request, now);
    }

    // The controller takes one zone write at a time. A thermostat wants its zone to end on the
    // last value, as a Home Assistant number does: keep the newest change for after this write.
    auto waiting =
        std::find_if(zone_waiting_.begin(), zone_waiting_.end(), [&](const ZoneRequest& w) {
            return w.zone == zone && w.state == request.state;
        });
    std::string replaced;

    if (waiting != zone_waiting_.end()) {
        replaced = describe_zone(*waiting);
        *waiting = request;
    } else if (zone_waiting_.size() < limits::MAX_DEFERRED_WRITES) {
        zone_waiting_.push_back(request);
    } else {
        return refuse_zone(zone, ResultCode::Busy, "too many zone changes are waiting");
    }

    emit(GatewayEvent::Level::Info, "write_deferred",
         "Write " + describe_zone(request) + " waits for the zone write in progress" +
             (replaced.empty() ? std::string() : " and replaces " + replaced));
    return {ResultCode::Deferred, "zone " + std::to_string(zone)};
}

OperationResult ControllerService::start_zone(const ZoneRequest& request, uint32_t now) {
    const int zone = request.zone;
    const auto group = std::string(text_group::ZONES);

    if (request.state) {
        std::string zone_id;

        for (const auto& item : records(group, zone_type::ZONE, now)) {
            if (DynamicMenu::field(item.record, zone_field::INDEX) == zone - 1) {
                zone_id = item.record.f[menu_field::ID];
            }
        }

        if (zone_id.empty() || !snapshot(now).online) {
            return refuse_zone(zone, ResultCode::MissingItem, "zone records have not arrived yet");
        }

        // -1 switches a zone off and -2 on; the controller then reports state -1 or its alarm
        // state.
        const std::string text = std::string("<X|") + module_text::RECORD_WRITE_VERSION + "|" +
                                 zone_id + "," + (request.on ? "-2" : "-1") + ">";
        record_write_ = {
            text, group + ":" + zone_id, "", zone_field::STATE, -1, request.on, -1, now, true,
            false};
        record_write_.description = describe_zone(request);
        emit(GatewayEvent::Level::Info, "write_requested", "Writing " + record_write_.description,
             text);
        return {ResultCode::Queued, record_write_.key};
    }

    const int mode = request.mode;
    int zone_id = -1;
    std::optional<ItemSnapshot> mode_record, schedule_record;

    for (const auto& item : records(group, zone_type::ZONE, now)) {
        if (DynamicMenu::field(item.record, zone_field::INDEX) == zone - 1) {
            zone_id = DynamicMenu::field(item.record, menu_field::ID);
        }
    }

    for (const auto& item : records(group, zone_type::MODE, now)) {
        if (DynamicMenu::field(item.record, menu_field::PARENT) == zone_id) {
            mode_record = item;
        }
    }

    for (const auto& item : records(group, zone_type::SCHEDULE, now)) {
        const int parent = DynamicMenu::field(item.record, menu_field::PARENT);
        const int index = DynamicMenu::field(item.record, zone_field::SCHEDULE_INDEX);

        if ((mode == zone_type::MODE_LOCAL_SCHEDULE && parent == zone_id) ||
            (mode == zone_type::MODE_GLOBAL_SCHEDULE && parent != zone_id &&
             index == request.schedule)) {
            schedule_record = item;
        }
    }

    if (zone_id < 0 || !mode_record || !snapshot(now).online) {
        return refuse_zone(zone, ResultCode::MissingItem, "zone records have not arrived yet");
    }

    const bool timed = mode == zone_type::MODE_TIME_LIMITED;
    const bool fixed = mode == zone_type::MODE_CONSTANT || timed;

    if (!fixed && !schedule_record) {
        return refuse_zone(zone, ResultCode::MissingItem, "schedule record has not arrived yet");
    }

    const auto& mode_fields = mode_record->record.f;
    const std::string mode_id = mode_fields[menu_field::ID];
    std::string text = std::string("<X|") + module_text::RECORD_WRITE_VERSION + "|";

    if (fixed) {
        // eModul keeps the current schedule index when it sets a fixed target.
        text += mode_id + "," + std::to_string(mode) + "," +
                std::to_string(timed ? request.minutes : 0) + "," + std::to_string(request.target) +
                "," + mode_fields[zone_field::MODE_SCHEDULE];
    } else {
        // eModul sends the schedule itself (without its index field) before the mode.
        const auto& schedule_fields = schedule_record->record.f;
        text += schedule_fields[menu_field::ID];

        for (size_t n = zone_field::SCHEDULE_INDEX + 1; n < schedule_fields.size(); ++n) {
            text += "," + schedule_fields[n];
        }

        text += "|" + mode_id + "," + std::to_string(mode) + ",0,0," +
                std::to_string(mode == zone_type::MODE_GLOBAL_SCHEDULE ? request.schedule : 0);
    }

    text += ">";
    record_write_ = {text,
                     group + ":" + mode_id,
                     "",
                     zone_field::MODE,
                     mode,
                     false,
                     fixed ? request.target : -1,
                     now,
                     true,
                     false};
    record_write_.description =
        describe_record_write(text.substr(text.rfind('|') + 1, text.size() - text.rfind('|') - 2));
    emit(GatewayEvent::Level::Info, "write_requested", "Writing " + record_write_.description,
         text);
    return {ResultCode::Queued, record_write_.key};
}

bool ControllerService::zone_has(const ZoneRequest& request, uint32_t now) {
    const auto group = std::string(text_group::ZONES);
    std::optional<ItemSnapshot> zone_record;

    for (const auto& item : records(group, zone_type::ZONE, now)) {
        if (DynamicMenu::field(item.record, zone_field::INDEX) == request.zone - 1) {
            zone_record = item;
        }
    }

    if (!zone_record) {
        return false;
    }

    if (request.state) {
        const bool off =
            DynamicMenu::field(zone_record->record, zone_field::STATE) == zone_type::STATE_OFF;
        return request.on != off;
    }

    // A time limit sent again starts its countdown anew, and a schedule may have changed.
    if (request.mode != zone_type::MODE_CONSTANT) {
        return false;
    }

    const int zone_id = DynamicMenu::field(zone_record->record, menu_field::ID);

    for (const auto& item : records(group, zone_type::MODE, now)) {
        if (DynamicMenu::field(item.record, menu_field::PARENT) == zone_id) {
            return DynamicMenu::field(item.record, zone_field::MODE) == zone_type::MODE_CONSTANT &&
                   DynamicMenu::field(item.record, zone_field::MODE_TARGET) == request.target;
        }
    }

    return false;
}

void ControllerService::next_zone(bool online, uint32_t now) {
    if (mode_ != Mode::ModuleReadWrite || mismatch_) {
        zone_waiting_.clear();
        return;
    }

    if (record_write_.active || zone_waiting_.empty()) {
        return;
    }

    const auto& next = zone_waiting_.front();
    const auto waited = "Write " + describe_zone(next);

    if (now - next.requested > timing::DEFERRED_WRITE_MAX_AGE_MS) {
        emit(GatewayEvent::Level::Warning, "write_dropped",
             waited + " dropped: it waited too long for the zone write in progress");
        zone_waiting_.erase(zone_waiting_.begin());
        return;
    }

    // Offline, the change keeps waiting until the session is back or it is too old.
    if (!online) {
        return;
    }

    const auto request = next;
    zone_waiting_.erase(zone_waiting_.begin());

    if (zone_has(request, now)) {
        emit(GatewayEvent::Level::Info, "write_skipped",
             waited + " skipped: the controller already has this value");
        return;
    }

    start_zone(request, now);
}

void ControllerService::check_record_write(uint32_t now) {
    if (!record_write_.active || !record_write_.queued) {
        return;
    }

    const auto item = this->item(record_write_.key, now);

    if (item && item->record.seen >= record_write_.requested &&
        (DynamicMenu::field(item->record, record_write_.field) == record_write_.value) !=
            record_write_.not_equal &&
        (record_write_.target < 0 ||
         DynamicMenu::field(item->record, zone_field::MODE_TARGET) == record_write_.target)) {
        record_write_.active = false;
        emit(GatewayEvent::Level::Info, "write_confirmed",
             "Controller confirmed " + record_write_.description);
    }
}

void ControllerService::binary(Direction direction, const std::vector<BinaryRecord>& records,
                               const InternetSession::Bytes& raw) {
    bool query = false;

    for (const auto& record : records) {
        query |= record.query;

        if (record.query) {
            continue;
        }

        const uint32_t value = little_endian(record.value);

        if (direction == Direction::Controller) {
            if (record.tag == binary_tag::REGISTRATION_REQUEST && value == 1) {
                emit(GatewayEvent::Level::Info, "registration",
                     "Controller asked the module for a registration code");
            } else if (record.tag == binary_tag::DHCP) {
                emit(GatewayEvent::Level::Info, "dhcp",
                     "Controller set DHCP " + std::string(value ? "on" : "off"));
            } else if (record.tag == binary_tag::NETWORK_SCAN) {
                emit(GatewayEvent::Level::Info, "network_scan",
                     "Controller asked for a Wi-Fi network scan");
            } else if (!binary_tag_name(record.tag)) {
                emit(GatewayEvent::Level::Unknown, "unknown_binary",
                     "Controller sent unknown binary record " + std::to_string(record.tag),
                     hex(raw));
            }
        } else if (record.tag == binary_tag::REGISTRATION_CODE) {
            emit(GatewayEvent::Level::Info, "registration",
                 "Module answered registration code " + std::to_string(value));
        } else if (!binary_tag_name(record.tag)) {
            emit(GatewayEvent::Level::Unknown, "unknown_binary",
                 "Module sent unknown binary record " + std::to_string(record.tag), hex(raw));
        }
    }

    if (query) {
        emit(GatewayEvent::Level::Debug, "metadata_request",
             std::string(direction_name(direction)) + " asked for module metadata", hex(raw));
    }
}

void ControllerService::report_result() {
    ResultCode code;
    std::string item;
    int value;

    {
        std::lock_guard<std::mutex> lock(menu_.mutex);
        code = menu_.result.code;
        item = menu_.result.item;
        value = menu_.result.value;
    }

    if (code == last_result_) {
        return;
    }

    last_result_ = code;
    const auto text = item + " = " + std::to_string(value);

    switch (code) {
    case ResultCode::Confirmed:
        emit(GatewayEvent::Level::Info, "write_confirmed", "Controller confirmed " + text);
        break;
    case ResultCode::ActionDelivered:
        emit(GatewayEvent::Level::Info, "write_confirmed", "Controller received action " + text);
        break;
    case ResultCode::Timeout:
        emit(GatewayEvent::Level::Warning, "write_timeout", "No readback for " + text);
        break;
    case ResultCode::Cancelled:
    case ResultCode::Reconnected:
        emit(GatewayEvent::Level::Warning, "write_cancelled",
             std::string("Write cancelled (") + result_code(code) + "): " + text);
        break;
    case ResultCode::Sent:
    case ResultCode::ActionSent:
        emit(GatewayEvent::Level::Debug, "write_sent", "Sent " + text);
        break;
    default:
        break;
    }
}

ControllerStatus ControllerService::snapshot_locked(uint32_t now) const {
    ControllerStatus status;
    status.online = menu_.online;
    status.experimental_actions = menu_.experimental_actions;
    status.overflow = menu_.overflow;
    status.write_state = menu_.write_state;
    status.missing_items = menu_.missing_count();
    status.result = menu_.result;

    if (menu_.last_poll_ack) {
        status.poll_age_ms = now - menu_.last_poll_ack;
    }

    return status;
}

ControllerStatus ControllerService::snapshot(uint32_t now) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    return snapshot_locked(now);
}

MenuPage ControllerService::page(const std::string& group, size_t offset, uint32_t now) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    MenuPage page;
    page.status = snapshot_locked(now);

    for (const auto& [key, item] : menu_.items) {
        if (item.menu != group) {
            continue;
        }

        if (page.total++ >= offset && page.rows.size() < limits::MENU_PAGE_SIZE) {
            page.rows.push_back({key, item.raw, (now - item.seen) / 1000, menu_.visible(item),
                                 menu_.writable(item), menu_.actionable(item)});
        }
    }

    if (offset < page.total && page.total - offset > page.rows.size()) {
        page.next = offset + page.rows.size();
    }

    return page;
}

std::optional<ItemSnapshot> ControllerService::next_item(const std::string& after, uint32_t now) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    const auto it = menu_.items.upper_bound(after);

    if (it == menu_.items.end()) {
        return std::nullopt;
    }

    const auto& item = it->second;
    return ItemSnapshot{it->first,
                        item,
                        menu_.visible(item),
                        menu_.writable(item),
                        menu_.actionable(item),
                        menu_.fresh(item, now)};
}

std::optional<ItemSnapshot> ControllerService::item(const std::string& key, uint32_t now) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    const auto it = menu_.items.find(key);

    if (it == menu_.items.end()) {
        return std::nullopt;
    }

    const auto& item = it->second;
    return ItemSnapshot{it->first,
                        item,
                        menu_.visible(item),
                        menu_.writable(item),
                        menu_.actionable(item),
                        menu_.fresh(item, now)};
}

std::vector<ItemSnapshot> ControllerService::records(const std::string& group, int type,
                                                     uint32_t now) {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    std::vector<ItemSnapshot> result;

    for (const auto& [key, item] : menu_.items) {
        if (item.menu == group && DynamicMenu::field(item, menu_field::TYPE) == type) {
            result.push_back({key, item, menu_.visible(item), menu_.writable(item),
                              menu_.actionable(item), menu_.fresh(item, now)});
        }
    }

    return result;
}

uint32_t ControllerService::revision() {
    std::lock_guard<std::mutex> lock(menu_.mutex);
    return menu_.revision;
}

OperationResult ControllerService::request_write(const std::string& key, const std::string& value,
                                                 const std::optional<std::string>& expected,
                                                 uint32_t now, bool action) {
    if (mode_ != Mode::ModuleReadWrite || mismatch_) {
        emit(GatewayEvent::Level::Warning, "write_blocked",
             "Write " + key + " = " + value + " refused: " +
                 (mismatch_ ? "controller type differs from the configuration"
                            : std::string("gateway mode is ") + mode_name(mode_)));
        return {ResultCode::CommandsDisabled, key};
    }

    OperationResult result;
    std::string replaced;

    {
        std::lock_guard<std::mutex> lock(menu_.mutex);
        auto it = menu_.items.find(key);

        if (it == menu_.items.end()) {
            result = {ResultCode::MissingItem, key};
        } else if (action && !expected) {
            result = {ResultCode::MissingParameter, key};
        } else {
            const auto previous = expected.value_or(
                it->second.f.size() > menu_field::VALUE ? it->second.f[menu_field::VALUE] : "");
            const auto code = action ? menu_.request_action(key, value, previous, now)
                                     : menu_.request(key, value, previous, now);
            result = code == ResultCode::Queued ? menu_.result : OperationResult{code, key};

            // Without an expected value the caller wants the item to end on this value, as a
            // Home Assistant number does: keep the newest one for after the write in progress.
            if (code == ResultCode::Busy && !action && !expected) {
                auto waiting =
                    std::find_if(deferred_.begin(), deferred_.end(), [&](const DeferredWrite& w) {
                        return w.key == key;
                    });

                if (waiting != deferred_.end()) {
                    replaced = waiting->value;
                    waiting->value = value;
                    waiting->requested = now;
                    result = {ResultCode::Deferred, key};
                } else if (deferred_.size() < limits::MAX_DEFERRED_WRITES) {
                    deferred_.push_back({key, value, now});
                    result = {ResultCode::Deferred, key};
                }
            }
        }
    }

    if (result.code == ResultCode::Queued) {
        last_result_ = ResultCode::Queued;
        emit(GatewayEvent::Level::Info, "write_requested", "Writing " + key + " = " + value);
    } else if (result.code == ResultCode::Deferred) {
        emit(GatewayEvent::Level::Info, "write_deferred",
             "Write " + key + " = " + value + " waits for the write in progress" +
                 (replaced.empty() ? std::string() : " and replaces " + replaced));
    } else {
        emit(GatewayEvent::Level::Warning, "write_rejected",
             "Write " + key + " = " + value + " rejected: " + result_code(result.code));
    }

    return result;
}

void ControllerService::sent(int id, int value, uint32_t now) {
    {
        std::lock_guard<std::mutex> lock(menu_.mutex);

        if (menu_.write_state == WriteState::AwaitingReady && menu_.id == id &&
            menu_.value == value) {
            menu_.write_state = WriteState::AwaitingAcknowledgment;
            menu_.sent_at = now;
            menu_.result = {menu_.kind == DynamicMenu::WriteKind::Action ? ResultCode::ActionSent
                                                                         : ResultCode::Sent,
                            menu_.key, value, true};
        }
    }

    report_result();
}

void ControllerService::acknowledged(int id, int value) {
    {
        std::lock_guard<std::mutex> lock(menu_.mutex);

        if (menu_.id != id || menu_.value != value ||
            menu_.write_state != WriteState::AwaitingAcknowledgment) {
            return;
        }

        if (menu_.kind == DynamicMenu::WriteKind::Action) {
            menu_.acknowledge_action(id, value);
        } else {
            menu_.write_state = WriteState::AwaitingReadback;
        }
    }

    report_result();
}

void ControllerService::tick(uint32_t now) {
    const auto session = session_.snapshot();
    bool ask_description = false;
    enum class Next { None, Started, Rejected, Dropped, Unneeded } next_outcome = Next::None;
    DeferredWrite next;
    ResultCode next_code = ResultCode::None;
    bool online = false;

    {
        std::lock_guard<std::mutex> lock(menu_.mutex);

        if (mode_ == Mode::Listen) {
            deferred_.clear();

            const auto stats = monitor_.stats();
            const size_t controller = size_t(Direction::Controller);
            menu_.online = stats.seen[controller] &&
                           now - stats.last_frame[controller] < timing::SESSION_TIMEOUT_MS;

            // A live line keeps observed records fresh; there is no poll of our own.
            if (menu_.online) {
                menu_.last_poll_ack = now;
            }

            if (menu_.write_state != WriteState::Idle) {
                menu_.write_state = WriteState::Idle;
                menu_.result = {ResultCode::Cancelled, menu_.key, menu_.value, true};
            }
        } else {
            menu_.online = session.active && session.initialized &&
                           now - session.last_frame < timing::SESSION_TIMEOUT_MS;

            if (menu_.write_state == WriteState::Pending) {
                auto it = menu_.items.find(menu_.key);
                const bool valid =
                    it != menu_.items.end() &&
                    (menu_.kind == DynamicMenu::WriteKind::Action
                         ? (menu_.actionable(it->second) && it->second.raw == menu_.action_record)
                         : menu_.writable(it->second));

                if (!menu_.online || !valid) {
                    menu_.write_state = WriteState::Idle;
                    menu_.result = {ResultCode::Cancelled, menu_.key, menu_.value, true};
                } else if (session_.queue_menu(menu_.id, menu_.value, now)) {
                    menu_.write_state = WriteState::AwaitingReady;
                }
            }

            if (menu_.write_state != WriteState::Idle &&
                now - menu_.requested_at > timing::READBACK_TIMEOUT_MS) {
                menu_.write_state = WriteState::Idle;
                menu_.result = {ResultCode::Timeout, menu_.key, menu_.value, true};
            } else if (menu_.write_state == WriteState::AwaitingReady &&
                       session.transfer == InternetSession::TransferState::Idle &&
                       !session.active) {
                menu_.write_state = WriteState::Idle;
                menu_.result = {ResultCode::Reconnected, menu_.key, menu_.value, true};
            }

            if (mode_ != Mode::ModuleReadWrite || mismatch_) {
                deferred_.clear();
            }

            // Start the oldest waiting write once the previous one has ended and been reported.
            if (menu_.write_state == WriteState::Idle && menu_.online && !deferred_.empty() &&
                menu_.result.code == last_result_) {
                next = deferred_.front();
                deferred_.erase(deferred_.begin());
                auto it = menu_.items.find(next.key);
                const auto current =
                    it != menu_.items.end() && it->second.f.size() > menu_field::VALUE
                        ? it->second.f[menu_field::VALUE]
                        : std::string();

                if (now - next.requested > timing::DEFERRED_WRITE_MAX_AGE_MS) {
                    next_outcome = Next::Dropped;
                } else if (next.value == current) {
                    next_outcome = Next::Unneeded;
                } else {
                    next_code = menu_.request(next.key, next.value, current, now);
                    next_outcome = next_code == ResultCode::Queued ? Next::Started : Next::Rejected;
                }
            }

            // A resumed session may never resend the description; ask for it once.
            ask_description = menu_.online && !menu_.full_description && !description_requested_ &&
                              now - session.started > timing::DESCRIPTION_WAIT_MS;
        }

        online = menu_.online;
    }

    report_result();
    const auto waited = "Write " + next.key + " = " + next.value;

    switch (next_outcome) {
    case Next::Started:
        last_result_ = ResultCode::Queued;
        emit(GatewayEvent::Level::Info, "write_requested",
             "Writing " + next.key + " = " + next.value + " after the previous write");
        break;
    case Next::Rejected:
        emit(GatewayEvent::Level::Warning, "write_rejected",
             waited + " rejected: " + result_code(next_code));
        break;
    case Next::Dropped:
        emit(GatewayEvent::Level::Warning, "write_dropped",
             waited + " dropped: it waited too long for the write in progress");
        break;
    case Next::Unneeded:
        emit(GatewayEvent::Level::Info, "write_skipped",
             waited + " skipped: the controller already has this value");
        break;
    case Next::None:
        break;
    }

    next_zone(online, now);

    if (record_write_.active && !record_write_.queued && mode_ != Mode::Listen &&
        session_.queue_text(record_write_.text)) {
        record_write_.queued = true;
        emit(GatewayEvent::Level::Debug, "write_sent", "Sent " + record_write_.description,
             record_write_.text);
    }

    if (record_write_.active && now - record_write_.requested > timing::READBACK_TIMEOUT_MS) {
        record_write_.active = false;
        emit(GatewayEvent::Level::Warning, "write_timeout",
             "No readback for " + record_write_.description);
    }

    if (ask_description) {
        request_full_description();
    }
}

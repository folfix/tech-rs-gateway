// SPDX-License-Identifier: MIT
#include "record_audit.h"
#include "menu_text.h"
#include "protocol_constants.h"
#include <charconv>
#include <cstring>

namespace tech_rs_gateway {
namespace {
constexpr size_t EXCERPT_BYTES = 240;

bool to_int(const std::string& text, int& value) {
    if (text.empty()) {
        return false;
    }

    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

std::string excerpt(const std::string& text) {
    if (text.size() <= EXCERPT_BYTES) {
        return text;
    }

    return text.substr(0, EXCERPT_BYTES) + "…";
}

std::string unquote(const std::string& text) {
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        return text.substr(1, text.size() - 2);
    }

    return text;
}

int expected_zone_fields(int type) {
    switch (type) {
    case zone_type::ROOT:
        return 3;
    case zone_type::ZONE:
        return 13;
    case zone_type::MODE:
        return 7;
    case zone_type::SCHEDULE:
        return 25;
    case zone_type::ACTUATOR:
        return 6;
    case zone_type::FLOOR_SENSOR:
        return 11;
    case zone_type::WINDOW_SENSOR:
        return 7;
    case zone_type::DESCRIPTION:
        return 5;
    case zone_type::CONTROLLER_MODE:
        return 7;
    default:
        return -1;
    }
}

int expected_overview_fields(int type) {
    switch (type) {
    case overview_type::TEMPERATURE:
        return 10;
    case 11:
        return 7;
    case overview_type::VALVE:
    case 24:
        return 16;
    case overview_type::VERSION:
        return 10;
    case 6:
    case overview_type::STATE:
    case 60:
        return 0;
    default:
        return -1;
    }
}

bool known_menu_type(int type) {
    switch (type) {
    case menu_type::GROUP:
    case menu_type::NUMBER:
    case menu_type::RAW_NUMBER:
    case menu_type::OTHER_NUMBER:
    case menu_type::MINUTES:
    case 5:
    case menu_type::BOOLEAN:
    case menu_type::CHOICE:
    case menu_type::SCHEDULE:
    case 13:
    case menu_type::CHECKBOXES:
    case menu_type::ACTION:
    case menu_type::CURVE:
    case menu_type::CONTROLLER_CHOICE:
        return true;
    default:
        return false;
    }
}
} // namespace

bool RecordAudit::known_group(const std::string& group) {
    for (const char* name :
         {text_group::USER_MENU, text_group::INSTALLER_MENU, text_group::SERVICE_MENU,
          text_group::OVERVIEW, text_group::ZONES, text_group::INITIALIZE, text_group::STATUS}) {
        if (group == name) {
            return true;
        }
    }

    return false;
}

void RecordAudit::reset() {
    reported_.clear();
}

void RecordAudit::report(std::vector<GatewayEvent>& events, const std::string& signature,
                         const std::string& message, const std::string& detail) {
    if (!reported_.insert(signature).second) {
        return;
    }

    events.push_back({GatewayEvent::Level::Unknown, "unknown_record", message, excerpt(detail)});
}

std::optional<std::string> RecordAudit::inspect(const std::string& text,
                                                std::vector<GatewayEvent>& events) {
    if (text.size() < 2 || text.front() != '<' || text.back() != '>') {
        report(events, "malformed:" + text.substr(0, 8), "Malformed controller text", text);
        return std::nullopt;
    }

    const auto blocks = MenuText::split(text.substr(1, text.size() - 2), '|');
    const auto& group = blocks[0];

    if (!known_group(group)) {
        report(events, "group:" + group, "Unknown text group " + group, text);
        return std::nullopt;
    }

    if (group == text_group::INITIALIZE || group == text_group::STATUS) {
        return std::nullopt;
    }

    if (blocks.size() < 3) {
        report(events, "short:" + group, "Text block without records in " + group, text);
        return std::nullopt;
    }

    std::optional<std::string> name;

    for (size_t n = 3; n < blocks.size(); ++n) {
        const auto& record = blocks[n];
        const auto caret = record.find('^');
        const auto fields =
            MenuText::split(caret == std::string::npos ? record : record.substr(0, caret), ',');
        int type;

        if (fields.size() < 3 || !to_int(fields[2], type)) {
            report(events, "malformed:" + group, "Unreadable record in " + group, record);
            continue;
        }

        if (group == text_group::OVERVIEW) {
            check_overview(fields, record, events);

            if (type == overview_type::VERSION &&
                fields.size() > overview_type::VERSION_NAME_FIELD) {
                name = unquote(fields[overview_type::VERSION_NAME_FIELD]);
            }
        } else if (group == text_group::ZONES) {
            check_zone(fields, record, events);
        } else {
            check_menu(fields, group, record, events);
        }
    }

    return name;
}

void RecordAudit::check_menu(const std::vector<std::string>& fields, const std::string& group,
                             const std::string& record, std::vector<GatewayEvent>& events) {
    int type = -1;
    to_int(fields[2], type);

    if (!known_menu_type(type)) {
        report(events, group + ":type:" + fields[2], "Unknown " + group + " menu type " + fields[2],
               record);
        return;
    }

    const size_t count = fields.size();
    bool expected = true;

    if (type == menu_type::GROUP) {
        // The i-3+ sometimes ends a group record with an empty eighth field.
        expected = count == 7 || (count == 8 && fields.back().empty());
    } else if (menu_type::numeric(type)) {
        expected = count == 12;
    } else if (type == menu_type::BOOLEAN) {
        expected = count == 9;
    } else if (type == menu_type::CHOICE || type == menu_type::CONTROLLER_CHOICE) {
        expected = count >= 9 && (count - 9) % 2 == 0;
    }

    if (!expected) {
        report(events, group + ":type:" + fields[2] + ":fields:" + std::to_string(count),
               group + " menu type " + fields[2] + " has " + std::to_string(count) + " fields",
               record);
    }
}

void RecordAudit::check_overview(const std::vector<std::string>& fields, const std::string& record,
                                 std::vector<GatewayEvent>& events) {
    int type = -1;
    to_int(fields[2], type);
    const int expected = expected_overview_fields(type);

    if (expected < 0) {
        report(events, "SU:type:" + fields[2], "Unknown overview tile type " + fields[2], record);
    } else if (expected > 0 && int(fields.size()) != expected) {
        report(events, "SU:type:" + fields[2] + ":fields:" + std::to_string(fields.size()),
               "Overview tile type " + fields[2] + " has " + std::to_string(fields.size()) +
                   " fields",
               record);
    }
}

void RecordAudit::check_zone(const std::vector<std::string>& fields, const std::string& record,
                             std::vector<GatewayEvent>& events) {
    int type = -1;
    to_int(fields[2], type);
    const int expected = expected_zone_fields(type);

    if (expected < 0) {
        report(events, "LISTWY:type:" + fields[2], "Unknown zone record type " + fields[2], record);
        return;
    }

    if (int(fields.size()) != expected) {
        report(events, "LISTWY:type:" + fields[2] + ":fields:" + std::to_string(fields.size()),
               "Zone record type " + fields[2] + " has " + std::to_string(fields.size()) +
                   " fields",
               record);
        return;
    }

    int value;

    if (type == zone_type::ZONE && to_int(fields[zone_field::STATE], value) &&
        value != zone_type::STATE_NO_ALARM && value != zone_type::STATE_OFF &&
        value != zone_type::STATE_NO_READING) {
        report(events, "LISTWY:state:" + fields[zone_field::STATE],
               "Unknown zone state " + fields[zone_field::STATE], record);
    }

    if (type == zone_type::MODE && to_int(fields[zone_field::MODE], value) &&
        (value < zone_type::MODE_OFF || value > zone_type::MODE_TIME_LIMITED)) {
        report(events, "LISTWY:mode:" + fields[zone_field::MODE],
               "Unknown zone mode " + fields[zone_field::MODE], record);
    }
}
} // namespace tech_rs_gateway

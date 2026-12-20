// SPDX-License-Identifier: MIT
#include "tech_rs_entities.h"
#ifdef USE_TECH_RS
#include "esphome/core/log.h"
#include <climits>
#include <cmath>

namespace esphome::tech_rs {
namespace {
using tech_rs_gateway::ItemSnapshot;
namespace zone_field = tech_rs_gateway::zone_field;
namespace zone_type = tech_rs_gateway::zone_type;

constexpr int MISSING = INT_MIN;
constexpr int OVERVIEW_WORKING_FIELD = 4;

int integer_field(const ItemSnapshot& item, size_t index) {
    return DynamicMenu::field(item.record, index, MISSING);
}

std::string zone_key(int id) {
    return std::string(tech_rs_gateway::text_group::ZONES) + ":" + std::to_string(id);
}

float tenths(int value) {
    return value == MISSING || value == zone_type::NO_SENSOR ? NAN : value / 10.0f;
}

float percent(int value) {
    return value == MISSING || value < 0 ? NAN : float(value);
}
} // namespace

float read_field(const ItemSnapshot& item, const FieldSpec& spec) {
    if (spec.index < 0) {
        return NAN;
    }

    const int value = integer_field(item, size_t(spec.index));

    if (value == MISSING || value == -2000 || value == -2030) {
        return NAN;
    }

    // Overview tiles flag a broken or absent sensor, or a circuit that is off, in their
    // working-status field; only sensor readings are hidden then.
    if (spec.needs_working && item.record.menu == "SU" && spec.index != OVERVIEW_WORKING_FIELD &&
        integer_field(item, OVERVIEW_WORKING_FIELD) == 0) {
        return NAN;
    }

    return value * spec.multiplier;
}

std::optional<ItemSnapshot> RecordBinding::changed(TechRsHub* hub, uint32_t now, bool online) {
    auto item = hub->service().item(key_, now);

    if (!item) {
        return std::nullopt;
    }

    if (published_ && online == last_online_ && item->record.raw == last_raw_) {
        return std::nullopt;
    }

    last_raw_ = item->record.raw;
    last_online_ = online;
    published_ = true;
    return item;
}

void RecordSensor::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (item) {
        publish_state(online ? read_field(*item, spec_) : NAN);
    }
}

void RecordBinarySensor::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (item && online) {
        const int value = integer_field(*item, size_t(spec_.index));

        if (value != MISSING) {
            publish_state(value != 0);
        }
    }
}

void RecordTextSensor::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (!item) {
        return;
    }

    if (spec_.index < 0) {
        publish_state(item->record.raw);
    } else if (size_t(spec_.index) < item->record.f.size()) {
        publish_state(item->record.f[size_t(spec_.index)]);
    }
}

void RecordNumber::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (item) {
        publish_state(online ? read_field(*item, spec_) : NAN);
    }
}

void RecordNumber::control(float value) {
    if (hub_) {
        hub_->write(key_, int(lroundf(value / spec_.multiplier)));
    }
}

void RecordSwitch::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (item && online) {
        const int value = integer_field(*item, size_t(spec_.index));

        if (value != MISSING) {
            publish_state(value != 0);
        }
    }
}

void RecordSwitch::write_state(bool state) {
    if (hub_) {
        hub_->write(key_, state ? 1 : 0);
    }
}

void RecordSelect::refresh(TechRsHub* hub, uint32_t now, bool online) {
    const auto item = changed(hub, now, online);

    if (!item || !online) {
        return;
    }

    const int value = integer_field(*item, size_t(spec_.index));

    for (size_t i = 0; i < values_.size(); ++i) {
        if (values_[i] == value) {
            publish_state(i);
            return;
        }
    }

    ESP_LOGW("tech.unknown", "%s has value %d without a configured option", key_.c_str(), value);
}

void RecordSelect::control(size_t index) {
    if (hub_ && index < values_.size()) {
        hub_->write(key_, values_[index]);
    }
}

void ZoneClimate::set_preset_names(const char* constant, const char* timed, const char* schedule) {
    constant_ = constant;
    timed_ = timed;
    schedule_ = schedule;
    set_supported_custom_presets({constant_, timed_, schedule_});
}

climate::ClimateTraits ZoneClimate::traits() {
    climate::ClimateTraits traits;
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE |
                             climate::CLIMATE_SUPPORTS_ACTION);
    traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);
    traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
    traits.set_visual_min_temperature(5.0f);
    traits.set_visual_max_temperature(35.0f);
    traits.set_visual_target_temperature_step(0.1f);
    traits.set_visual_current_temperature_step(0.1f);
    return traits;
}

void ZoneClimate::control(const climate::ClimateCall& call) {
    namespace zone_type = tech_rs_gateway::zone_type;
    const float requested = call.get_target_temperature().has_value()
                                ? *call.get_target_temperature()
                                : target_temperature;
    const int target = std::isnan(requested) ? -1 : int(lroundf(requested * 10.0f));
    int mode = -1, minutes = 0;

    if (call.has_custom_preset()) {
        const auto preset = call.get_custom_preset();

        if (preset == constant_) {
            mode = zone_type::MODE_CONSTANT;
        } else if (preset == timed_) {
            mode = zone_type::MODE_TIME_LIMITED;
            minutes = time_limit_;
        } else if (preset == schedule_) {
            mode = zone_type::MODE_LOCAL_SCHEDULE;
        }
    } else if (call.get_target_temperature().has_value()) {
        // A target set from Home Assistant is always constant: it replaces a time limit or a
        // schedule, including one started on the controller or on a room regulator.
        mode = zone_type::MODE_CONSTANT;
    }

    if (call.get_mode().has_value() && hub_) {
        const bool on = *call.get_mode() != climate::CLIMATE_MODE_OFF;

        if (on != (this->mode != climate::CLIMATE_MODE_OFF)) {
            hub_->zone_state(zone_, on);
            publish_state();
            return;
        }
    }

    if (mode >= 0 && hub_) {
        hub_->zone_mode(zone_, mode, minutes, target);
    }

    // The controller's readback updates the state; until then show what it reported.
    publish_state();
}

void ZoneClimate::refresh(TechRsHub* hub, uint32_t now, bool online) {
    if (!online) {
        if (last_online_) {
            last_online_ = false;
            last_raw_.clear();
            current_temperature = NAN;
            publish_state();
        }

        return;
    }

    auto& service = hub->service();
    const auto group = tech_rs_gateway::text_group::ZONES;

    if (zone_id_ < 0) {
        for (const auto& item : service.records(group, zone_type::ZONE, now)) {
            if (integer_field(item, zone_field::INDEX) == zone_ - 1) {
                zone_id_ = integer_field(item, tech_rs_gateway::menu_field::ID);
            }
        }
    }

    if (zone_id_ < 0) {
        return;
    }

    if (mode_id_ < 0) {
        for (const auto& item : service.records(group, zone_type::MODE, now)) {
            if (integer_field(item, tech_rs_gateway::menu_field::PARENT) == zone_id_) {
                mode_id_ = integer_field(item, tech_rs_gateway::menu_field::ID);
            }
        }
    }

    const auto zone = service.item(zone_key(zone_id_), now);
    const auto mode_record = mode_id_ >= 0 ? service.item(zone_key(mode_id_), now) : std::nullopt;

    if (!zone) {
        return;
    }

    const std::string raw =
        zone->record.raw + "|" + (mode_record ? mode_record->record.raw : std::string());

    if (last_online_ && raw == last_raw_) {
        return;
    }

    last_raw_ = raw;
    last_online_ = true;
    current_temperature = tenths(integer_field(*zone, zone_field::CURRENT));
    target_temperature = tenths(integer_field(*zone, zone_field::TARGET));
    action = integer_field(*zone, zone_field::RELAY) == 1 ? climate::CLIMATE_ACTION_HEATING
                                                          : climate::CLIMATE_ACTION_IDLE;
    this->mode = integer_field(*zone, zone_field::STATE) == zone_type::STATE_OFF
                     ? climate::CLIMATE_MODE_OFF
                     : climate::CLIMATE_MODE_HEAT;
    int minutes = MISSING;

    if (mode_record) {
        const int code = integer_field(*mode_record, zone_field::MODE);

        if (code == zone_type::MODE_CONSTANT) {
            set_custom_preset_(constant_);
        } else if (code == zone_type::MODE_TIME_LIMITED) {
            set_custom_preset_(timed_);
            minutes = integer_field(*mode_record, zone_field::MODE_MINUTES);
        } else if (code != zone_type::MODE_OFF) {
            set_custom_preset_(schedule_);
        } else {
            clear_custom_preset_();
        }
    }

    publish_state();

    // Any state but no alarm and off is a problem with the room regulator. States -2 and -3 were
    // seen on a regulator whose battery had run out, without a temperature; the L-8 then keeps
    // its last battery and signal report (1 % and 65 %), so show them as unknown, as the
    // temperature is, until the regulator reports normally again.
    const int state = integer_field(*zone, zone_field::STATE);
    const bool problem = state != zone_type::STATE_NO_ALARM && state != zone_type::STATE_OFF;

    if (battery_) {
        battery_->publish_state(problem ? NAN : percent(integer_field(*zone, zone_field::BATTERY)));
    }

    if (signal_) {
        signal_->publish_state(problem ? NAN : percent(integer_field(*zone, zone_field::SIGNAL)));
    }

    if (problem_) {
        problem_->publish_state(problem);
    }

    if (minutes_) {
        minutes_->publish_state(
            minutes == MISSING || minutes == zone_type::NO_TIME_LIMIT ? NAN : float(minutes));
    }
}

climate::ClimateTraits RecordClimate::traits() {
    climate::ClimateTraits traits;
    uint32_t flags = 0;

    if (!current_key_.empty()) {
        flags |= climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE;
    }

    if (!action_key_.empty()) {
        flags |= climate::CLIMATE_SUPPORTS_ACTION;
    }

    traits.add_feature_flags(flags);
    traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);

    if (!switch_key_.empty()) {
        traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
    }

    // The i-3+ mixing-valve range; `visual` in YAML overrides it.
    traits.set_visual_min_temperature(10.0f);
    traits.set_visual_max_temperature(50.0f);
    traits.set_visual_target_temperature_step(1.0f);
    traits.set_visual_current_temperature_step(0.1f);
    return traits;
}

void RecordClimate::control(const climate::ClimateCall& call) {
    if (hub_ && !switch_key_.empty() && call.get_mode().has_value()) {
        const bool on = *call.get_mode() != climate::CLIMATE_MODE_OFF;

        if (on != (this->mode != climate::CLIMATE_MODE_OFF)) {
            hub_->write(switch_key_, on ? 1 : 0);
        }
    }

    if (hub_ && call.get_target_temperature().has_value()) {
        const float target = *call.get_target_temperature();

        if (!std::isnan(target)) {
            hub_->write(target_key_, int(lroundf(target / target_multiplier_)));
        }
    }

    // The controller's readback updates the state; until then show what it reported.
    publish_state();
}

void RecordClimate::refresh(TechRsHub* hub, uint32_t now, bool online) {
    if (!online) {
        if (last_online_) {
            last_online_ = false;
            last_raw_.clear();
            current_temperature = NAN;
            target_temperature = NAN;
            publish_state();
        }

        return;
    }

    auto& service = hub->service();
    const auto target = service.item(target_key_, now);

    if (!target) {
        return;
    }

    const auto on_off = switch_key_.empty() ? std::nullopt : service.item(switch_key_, now);
    const int switched =
        on_off ? integer_field(*on_off, tech_rs_gateway::menu_field::VALUE) : MISSING;

    // Until the switch record arrives the mode is unknown. Publishing earlier would report the
    // climate default, off, and an automation would act on it.
    if (!switch_key_.empty() && switched == MISSING) {
        return;
    }

    const auto current = current_key_.empty() ? std::nullopt : service.item(current_key_, now);
    const auto heating = action_key_.empty() ? std::nullopt : service.item(action_key_, now);
    std::string raw = target->record.raw;

    for (const auto* part : {&on_off, &current, &heating}) {
        raw += "|";

        if (*part) {
            raw += (*part)->record.raw;
        }
    }

    if (last_online_ && raw == last_raw_) {
        return;
    }

    last_raw_ = raw;
    last_online_ = true;
    const int value = integer_field(*target, tech_rs_gateway::menu_field::VALUE);
    target_temperature = value == MISSING ? NAN : value * target_multiplier_;

    this->mode = switch_key_.empty() || switched != 0 ? climate::CLIMATE_MODE_HEAT
                                                      : climate::CLIMATE_MODE_OFF;

    current_temperature = current ? read_field(*current, current_) : NAN;

    if (!action_key_.empty()) {
        const float opening = heating ? read_field(*heating, action_) : NAN;
        action = this->mode == climate::CLIMATE_MODE_OFF ? climate::CLIMATE_ACTION_OFF
                 : !std::isnan(opening) && opening > 0   ? climate::CLIMATE_ACTION_HEATING
                                                         : climate::CLIMATE_ACTION_IDLE;
    }

    publish_state();
}
} // namespace esphome::tech_rs
#endif

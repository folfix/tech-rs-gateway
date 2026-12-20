// SPDX-License-Identifier: MIT
#pragma once
#include "esphome/core/defines.h"
#ifdef USE_TECH_RS
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "tech_rs.h"
#include <string>
#include <vector>

namespace esphome::tech_rs {
/// Which field of a record an entity shows and the scale applied to it.
struct FieldSpec {
    int index = 7;             ///< Zero-based CSV field; -1 means the whole raw record.
    float multiplier = 1.0f;   ///< Applied to the integer value, for example 0.1 for tenths.
    bool needs_working = true; ///< Hidden while an overview tile reports that it is not working.
};

/**
 * @brief Reads one numeric field of a record.
 * @param item Record snapshot.
 * @param spec Field and scale.
 * @return Scaled value, or NaN when the field is absent, not an integer, or marks a missing
 * sensor (-2000, -2030), or when the field needs a working overview tile and the tile reports
 * that it is not working.
 */
float read_field(const tech_rs_gateway::ItemSnapshot& item, const FieldSpec& spec);

/** @brief Common state of record-backed entities. */
class RecordBinding : public Binding {
  public:
    /**
     * @brief Sets the record key, for example `SU:4063` or `MI:947`.
     * @param key Static string from code generation.
     */
    void set_key(const char* key) {
        key_ = key;
    }

    /**
     * @brief Sets the shown field and its scale.
     * @param index Zero-based field; -1 for the raw record (text sensors only).
     * @param multiplier Scale applied to the integer value.
     * @param needs_working Hide the value while an overview tile reports that it is not working.
     */
    void set_field(int index, float multiplier, bool needs_working = true) {
        spec_ = {index, multiplier, needs_working};
    }

  protected:
    std::string key_;
    FieldSpec spec_;
    std::string last_raw_;
    bool last_online_ = false, published_ = false;

    /// Returns the record when it changed since the last publish, or nullopt.
    std::optional<tech_rs_gateway::ItemSnapshot> changed(TechRsHub* hub, uint32_t now, bool online);
};

/** @brief Numeric reading from any record field. */
class RecordSensor : public sensor::Sensor, public RecordBinding {
  public:
    void refresh(TechRsHub* hub, uint32_t now, bool online) override;
};

/** @brief On/off reading: the field is on when it is a non-zero integer. */
class RecordBinarySensor : public binary_sensor::BinarySensor, public RecordBinding {
  public:
    void refresh(TechRsHub* hub, uint32_t now, bool online) override;
};

/** @brief Text reading: one field, or the raw record for diagnostics. */
class RecordTextSensor : public text_sensor::TextSensor, public RecordBinding {
  public:
    void refresh(TechRsHub* hub, uint32_t now, bool online) override;
};

/** @brief Writable menu number (types 1–4); the value is written through `<X>`. */
class RecordNumber : public number::Number, public RecordBinding {
  public:
    /**
     * @brief Connects the entity to its hub for writes.
     * @param hub Owning hub.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

    void refresh(TechRsHub* hub, uint32_t now, bool online) override;

  protected:
    void control(float value) override;
    TechRsHub* hub_ = nullptr;
};

/** @brief Writable menu on/off item (type 10). */
class RecordSwitch : public switch_::Switch, public RecordBinding {
  public:
    /**
     * @brief Connects the entity to its hub for writes.
     * @param hub Owning hub.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

    void refresh(TechRsHub* hub, uint32_t now, bool online) override;

  protected:
    void write_state(bool state) override;
    TechRsHub* hub_ = nullptr;
};

/** @brief Writable menu choice (types 11 and 111) with labels from the configuration. */
class RecordSelect : public select::Select, public RecordBinding {
  public:
    /**
     * @brief Connects the entity to its hub for writes.
     * @param hub Owning hub.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

    /**
     * @brief Sets the protocol value of each option, in option order.
     * @param values Values matching the configured labels.
     */
    void set_values(std::vector<int> values) {
        values_ = std::move(values);
    }

    void refresh(TechRsHub* hub, uint32_t now, bool online) override;

  protected:
    void control(size_t index) override;
    TechRsHub* hub_ = nullptr;
    std::vector<int> values_;
};

/** @brief L-8 zone as a thermostat built from `LISTWY` zone and mode records.
 * Target and preset changes are sent as zone mode record writes, as the eModul app does.
 */
class ZoneClimate : public climate::Climate, public Binding {
  public:
    /**
     * @brief Connects the entity to its hub for writes.
     * @param hub Owning hub.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

    /**
     * @brief Sets the zone number as shown on the controller.
     * @param zone Zone number from 1.
     */
    void set_zone(int zone) {
        zone_ = zone;
    }

    /**
     * @brief Sets the duration used when the time-limited preset is chosen in Home Assistant.
     * @param minutes Duration in minutes.
     */
    void set_time_limit(int minutes) {
        time_limit_ = minutes;
    }

    /**
     * @brief Sets the preset names shown for the zone modes.
     * @param constant Name for a constant temperature.
     * @param timed Name for a time-limited temperature.
     * @param schedule Name for any schedule mode.
     */
    void set_preset_names(const char* constant, const char* timed, const char* schedule);

    /**
     * @brief Sets the optional battery sensor of the zone's room regulator.
     * @param sensor Sensor owned by the application.
     * @note Unknown while the problem sensor would be on: the L-8 then keeps a stale report.
     */
    void set_battery_sensor(sensor::Sensor* sensor) {
        battery_ = sensor;
    }

    /**
     * @brief Sets the optional signal-strength sensor of the zone's room regulator.
     * @param sensor Sensor owned by the application.
     * @note Unknown while the problem sensor would be on: the L-8 then keeps a stale report.
     */
    void set_signal_sensor(sensor::Sensor* sensor) {
        signal_ = sensor;
    }

    /**
     * @brief Sets the optional sensor of minutes left in a time-limited mode.
     * @param sensor Sensor owned by the application.
     */
    void set_minutes_sensor(sensor::Sensor* sensor) {
        minutes_ = sensor;
    }

    /**
     * @brief Sets the optional problem sensor of the zone's room regulator.
     * @param sensor Binary sensor owned by the application.
     * @note On while the zone state is neither 0 (no alarm) nor -1 (off): -2 means no reading
     * from the regulator; -3 was seen on the same regulator and other values are not decoded yet.
     */
    void set_problem_sensor(binary_sensor::BinarySensor* sensor) {
        problem_ = sensor;
    }

    void refresh(TechRsHub* hub, uint32_t now, bool online) override;

  protected:
    climate::ClimateTraits traits() override;
    void control(const climate::ClimateCall& call) override;

    TechRsHub* hub_ = nullptr;
    int zone_ = 1, zone_id_ = -1, mode_id_ = -1;
    int time_limit_ = 120;
    const char* constant_ = "Constant";
    const char* timed_ = "Time limit";
    const char* schedule_ = "Schedule";
    sensor::Sensor* battery_ = nullptr;
    sensor::Sensor* signal_ = nullptr;
    sensor::Sensor* minutes_ = nullptr;
    binary_sensor::BinarySensor* problem_ = nullptr;
    std::string last_raw_;
    bool last_online_ = false;
};

/**
 * @brief Writable menu setpoint shown as a thermostat, for example a mixing-valve circuit.
 * The target is a menu number; an optional on/off menu item gives the off mode, and optional
 * record fields give the current temperature and whether it heats (a field above zero).
 */
class RecordClimate : public climate::Climate, public Binding {
  public:
    /**
     * @brief Connects the entity to its hub for writes.
     * @param hub Owning hub.
     */
    void set_hub(TechRsHub* hub) {
        hub_ = hub;
    }

    /**
     * @brief Sets the menu number that holds the target.
     * @param key Menu key, for example `MU:2320`.
     * @param multiplier Scale from the protocol integer to degrees.
     */
    void set_target(const char* key, float multiplier) {
        target_key_ = key;
        target_multiplier_ = multiplier;
    }

    /**
     * @brief Sets the on/off menu item behind the heat and off modes.
     * @param key Menu key, for example `MU:2301`.
     */
    void set_switch(const char* key) {
        switch_key_ = key;
    }

    /**
     * @brief Sets the record field shown as the current temperature.
     * @param key Record key, for example `SU:4063`.
     * @param index Zero-based field.
     * @param multiplier Scale applied to the integer value.
     * @param needs_working Hide the value while an overview tile reports that it is not working.
     */
    void set_current(const char* key, int index, float multiplier, bool needs_working) {
        current_key_ = key;
        current_ = {index, multiplier, needs_working};
    }

    /**
     * @brief Sets the record field that shows heating while it is above zero.
     * @param key Record key, for example `SU:4063`.
     * @param index Zero-based field, for example the valve opening.
     * @param multiplier Scale applied to the integer value.
     * @param needs_working Ignore the value while an overview tile reports that it is not working.
     */
    void set_action(const char* key, int index, float multiplier, bool needs_working) {
        action_key_ = key;
        action_ = {index, multiplier, needs_working};
    }

    void refresh(TechRsHub* hub, uint32_t now, bool online) override;

  protected:
    climate::ClimateTraits traits() override;
    void control(const climate::ClimateCall& call) override;
    TechRsHub* hub_ = nullptr;
    std::string target_key_, switch_key_, current_key_, action_key_;
    float target_multiplier_ = 1.0f;
    FieldSpec current_, action_;
    std::string last_raw_;
    bool last_online_ = false;
};
} // namespace esphome::tech_rs
#endif

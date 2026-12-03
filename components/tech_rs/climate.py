"""Menu setpoints of TECH controllers shown as thermostats, for example mixing-valve circuits."""

import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv

from . import (
    CONF_TECH_RS_ID,
    FIELDS,
    TechRsHub,
    field_spec,
    item_key,
    menu_item_key,
    tech_rs_ns,
)

DEPENDENCIES = ["tech_rs"]
RecordClimate = tech_rs_ns.class_("RecordClimate", climate.Climate)

CONF_TARGET_ITEM = "target_item"
CONF_TARGET_MULTIPLIER = "target_multiplier"
CONF_SWITCH_ITEM = "switch_item"
CONF_CURRENT_ITEM = "current_item"
CONF_CURRENT_FIELD = "current_field"
CONF_ACTION_ITEM = "action_item"
CONF_ACTION_FIELD = "action_field"

CONFIG_SCHEMA = climate.climate_schema(RecordClimate).extend(
    {
        cv.GenerateID(CONF_TECH_RS_ID): cv.use_id(TechRsHub),
        cv.Required(CONF_TARGET_ITEM): menu_item_key,
        cv.Optional(CONF_TARGET_MULTIPLIER, default=1.0): cv.positive_float,
        cv.Optional(CONF_SWITCH_ITEM): menu_item_key,
        cv.Optional(CONF_CURRENT_ITEM): item_key,
        cv.Optional(CONF_CURRENT_FIELD, default="currentTemp"): field_spec,
        cv.Optional(CONF_ACTION_ITEM): item_key,
        cv.Optional(CONF_ACTION_FIELD, default="openingPercentage"): field_spec,
    }
)


def field_arguments(field):
    """Turn a field name or index into the arguments of the C++ setters.

    Args:
        field: Validated field name or zero-based index.
    Returns:
        Tuple of the index, the scale and whether a tile that is not working hides the value.
    """
    return FIELDS[field] if isinstance(field, str) else (field, 1.0, True)


async def to_code(config):
    """Generate one thermostat bound to a menu setpoint.

    Args:
        config: Validated climate configuration.
    """
    var = await climate.new_climate(config)
    hub = await cg.get_variable(config[CONF_TECH_RS_ID])
    cg.add(var.set_hub(hub))
    cg.add(var.set_target(config[CONF_TARGET_ITEM], config[CONF_TARGET_MULTIPLIER]))

    if CONF_SWITCH_ITEM in config:
        cg.add(var.set_switch(config[CONF_SWITCH_ITEM]))

    if CONF_CURRENT_ITEM in config:
        cg.add(
            var.set_current(config[CONF_CURRENT_ITEM], *field_arguments(config[CONF_CURRENT_FIELD]))
        )

    if CONF_ACTION_ITEM in config:
        cg.add(
            var.set_action(config[CONF_ACTION_ITEM], *field_arguments(config[CONF_ACTION_FIELD]))
        )

    cg.add(hub.add_binding(var))

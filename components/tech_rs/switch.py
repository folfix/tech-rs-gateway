"""Writable on/off menu items of TECH controllers (menu type 10)."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv

from . import RECORD_SCHEMA, bind_record, menu_item_key, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordSwitch = tech_rs_ns.class_("RecordSwitch", switch.Switch)

CONFIG_SCHEMA = (
    switch.switch_schema(RecordSwitch)
    .extend(RECORD_SCHEMA)
    .extend({cv.Required("item"): menu_item_key})
)


async def to_code(config):
    """Generate one writable menu switch.

    Args:
        config: Validated switch configuration.
    """
    var = await switch.new_switch(config)
    hub = await bind_record(config, var, "value")
    cg.add(var.set_hub(hub))

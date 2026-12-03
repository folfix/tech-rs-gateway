"""Writable menu numbers of TECH controllers (menu types 1-3)."""

import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import CONF_MAX_VALUE, CONF_MIN_VALUE, CONF_STEP

from . import RECORD_SCHEMA, bind_record, menu_item_key, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordNumber = tech_rs_ns.class_("RecordNumber", number.Number)

CONFIG_SCHEMA = (
    number.number_schema(RecordNumber)
    .extend(RECORD_SCHEMA)
    .extend(
        {
            cv.Required("item"): menu_item_key,
            cv.Optional(CONF_MIN_VALUE, default=0): cv.float_,
            cv.Optional(CONF_MAX_VALUE, default=100): cv.float_,
            cv.Optional(CONF_STEP, default=1): cv.positive_float,
        }
    )
)


async def to_code(config):
    """Generate one writable menu number.

    Args:
        config: Validated number configuration.
    """
    var = await number.new_number(
        config,
        min_value=config[CONF_MIN_VALUE],
        max_value=config[CONF_MAX_VALUE],
        step=config[CONF_STEP],
    )
    hub = await bind_record(config, var, "value")
    cg.add(var.set_hub(hub))

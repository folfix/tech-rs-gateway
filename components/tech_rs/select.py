"""Writable menu choices of TECH controllers (menu types 11 and 111)."""

import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_OPTIONS

from . import RECORD_SCHEMA, bind_record, menu_item_key, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordSelect = tech_rs_ns.class_("RecordSelect", select.Select)


def _options(value):
    """Validate ``value: label`` pairs of a menu choice.

    Args:
        value: Mapping from protocol value to the label shown in Home Assistant.
    Returns:
        The mapping with integer keys and string labels.
    Raises:
        cv.Invalid: Empty mapping, non-integer key or duplicate label.
    """
    value = cv.Schema({cv.int_: cv.string_strict})(value)
    if not value:
        raise cv.Invalid("at least one option is required")
    if len(set(value.values())) != len(value):
        raise cv.Invalid("option labels must be unique")
    return value


CONFIG_SCHEMA = (
    select.select_schema(RecordSelect)
    .extend(RECORD_SCHEMA)
    .extend({cv.Required("item"): menu_item_key, cv.Required(CONF_OPTIONS): _options})
)


async def to_code(config):
    """Generate one writable menu choice.

    Args:
        config: Validated select configuration.
    """
    options = config[CONF_OPTIONS]
    var = await select.new_select(config, options=list(options.values()))
    hub = await bind_record(config, var, "value")
    cg.add(var.set_hub(hub))
    cg.add(var.set_values(list(options.keys())))

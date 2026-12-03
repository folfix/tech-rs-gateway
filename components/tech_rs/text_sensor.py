"""Text readings from TECH controller records, or whole records for diagnostics."""

from esphome.components import text_sensor

from . import RECORD_SCHEMA, bind_record, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordTextSensor = tech_rs_ns.class_("RecordTextSensor", text_sensor.TextSensor)

CONFIG_SCHEMA = text_sensor.text_sensor_schema(RecordTextSensor).extend(RECORD_SCHEMA)


async def to_code(config):
    """Generate one record-backed text sensor; without a field it shows the raw record.

    Args:
        config: Validated text sensor configuration.
    """
    var = await text_sensor.new_text_sensor(config)
    if "field" not in config:
        config = {**config, "field": -1}
    await bind_record(config, var, "value")

"""Numeric readings from TECH controller records."""

from esphome.components import sensor

from . import RECORD_SCHEMA, bind_record, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordSensor = tech_rs_ns.class_("RecordSensor", sensor.Sensor)

CONFIG_SCHEMA = sensor.sensor_schema(RecordSensor, accuracy_decimals=1).extend(RECORD_SCHEMA)


async def to_code(config):
    """Generate one record-backed sensor.

    Args:
        config: Validated sensor configuration.
    """
    var = await sensor.new_sensor(config)
    group = config["item"].split(":")[0]
    await bind_record(config, var, "temperature" if group == "SU" else "value")

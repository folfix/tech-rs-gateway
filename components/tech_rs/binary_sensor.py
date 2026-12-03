"""On/off readings from TECH controller records."""

from esphome.components import binary_sensor

from . import RECORD_SCHEMA, bind_record, tech_rs_ns

DEPENDENCIES = ["tech_rs"]
RecordBinarySensor = tech_rs_ns.class_("RecordBinarySensor", binary_sensor.BinarySensor)

CONFIG_SCHEMA = binary_sensor.binary_sensor_schema(RecordBinarySensor).extend(RECORD_SCHEMA)


async def to_code(config):
    """Generate one record-backed binary sensor.

    Args:
        config: Validated binary sensor configuration.
    """
    var = await binary_sensor.new_binary_sensor(config)
    group = config["item"].split(":")[0]
    await bind_record(config, var, "status" if group == "SU" else "value")

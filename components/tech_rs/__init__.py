"""ESPHome component for TECH controllers on the RS line (Internet-module protocol).

One board serves one controller. The configuration names the controller type, which the
gateway checks against the controller's own version tile before it allows any write.
"""

import re

import esphome.codegen as cg

# Aliases: the platform files of this package (sensor.py, select.py, …) would otherwise replace
# these names on the package once ESPHome imports them.
from esphome.components import (
    binary_sensor as esp_binary_sensor,
    button,
    climate as esp_climate,
    select as esp_select,
    sensor as esp_sensor,
    text_sensor as esp_text_sensor,
    uart,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_NAME,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_PROBLEM,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_MINUTE,
    UNIT_PERCENT,
)

DEPENDENCIES = ["uart", "wifi"]
AUTO_LOAD = [
    "binary_sensor",
    "button",
    "climate",
    "number",
    "select",
    "sensor",
    "switch",
    "text_sensor",
]

tech_rs_ns = cg.esphome_ns.namespace("tech_rs")
TechRsHub = tech_rs_ns.class_("TechRsHub", cg.Component)
ModeSelect = tech_rs_ns.class_("ModeSelect", esp_select.Select)
DescriptionButton = tech_rs_ns.class_("DescriptionButton", button.Button)
DumpButton = tech_rs_ns.class_("DumpButton", button.Button)
ZoneClimate = tech_rs_ns.class_("ZoneClimate", esp_climate.Climate)

CONF_TECH_RS_ID = "tech_rs_id"
CONF_ITEM = "item"
CONF_FIELD = "field"
CONF_MULTIPLIER = "multiplier"
CONF_CONTROLLER = "controller"
CONF_UART_ID = "uart_id"
CONF_MONITOR_UART_ID = "monitor_uart_id"
CONF_INITIAL_MODE = "initial_mode"
CONF_POLL_INTERVAL = "poll_interval"
CONF_LANGUAGE = "language"
CONF_MODE_SELECT = "mode_select"
CONF_DESCRIPTION_BUTTON = "description_button"
CONF_ACTIONS = "actions"
CONF_EVENT = "event"
CONF_QUEUE_SIZE = "queue_size"
CONF_LAST_ACTION = "last_action"
CONF_DUMP_BUTTON = "dump_button"
CONF_DIAGNOSTICS = "diagnostics"
CONF_CONTROLLER_NAME = "controller_name"
CONF_SESSION_STATE = "session_state"
CONF_CRC_ERRORS = "crc_errors"
CONF_UNKNOWN_EVENTS = "unknown_events"
CONF_ZONES = "zones"
CONF_ZONE = "zone"
CONF_TIME_LIMIT = "time_limit"
CONF_BATTERY = "battery"
CONF_SIGNAL = "signal"
CONF_MINUTES = "minutes"
CONF_PROBLEM = "problem"

# Expected start of the controller name in its version tile.
CONTROLLERS = {"i3": "i-3", "l8": "L-8"}
MODES = {"listen": 0, "module_read_only": 1, "module_read_write": 2}
# Default names of generated entities; every name can also be set in YAML.
LABELS = {
    "en": {
        "modes": ["Listen", "Module read-only", "Module read-write"],
        "mode_select": "Gateway mode",
        "zone": "Zone",
        CONF_BATTERY: "battery",
        CONF_SIGNAL: "signal",
        CONF_MINUTES: "time left",
        CONF_PROBLEM: "regulator problem",
        "presets": ["Constant", "Time limit", "Schedule"],
    },
    "pl": {
        "modes": ["Nasłuch", "Moduł tylko odczyt", "Moduł odczyt i zapis"],
        "mode_select": "Tryb bramy",
        "zone": "Strefa",
        CONF_BATTERY: "bateria",
        CONF_SIGNAL: "sygnał",
        CONF_MINUTES: "pozostały czas",
        CONF_PROBLEM: "problem z regulatorem",
        "presets": ["Stała", "Czasowa", "Harmonogram"],
    },
}
# Named record fields: zero-based CSV position, default scale, and whether the reading is hidden
# while an overview tile reports that it is not working. As in the tech integration, only sensor
# readings are hidden; a valve's opening and pump state stay valid while the circuit is off.
FIELDS = {
    "value": (7, 1.0, True),
    "temperature": (6, 0.1, True),
    "status": (4, 1.0, False),
    "currentTemp": (6, 0.1, True),
    "returnTemp": (7, 0.1, True),
    "setTempCorrection": (8, 1.0, False),
    "openingPercentage": (9, 1.0, False),
    "valvePump": (10, 1.0, False),
    "setTemp": (13, 1.0, False),
    "battery": (7, 1.0, False),
    "signal": (8, 1.0, False),
}
ITEM_PATTERN = re.compile(r"^(MU|MI|MS|SU|LISTWY):\d+$")
MENU_ITEM_PATTERN = re.compile(r"^(MU|MI|MS):\d+$")


def item_key(value):
    """Validate a record key such as ``SU:4063`` or ``MI:947``.

    Args:
        value: Text from YAML.
    Returns:
        The key unchanged.
    Raises:
        cv.Invalid: The key is not GROUP:ID with a known group.
    """
    value = cv.string_strict(value)
    if not ITEM_PATTERN.match(value):
        raise cv.Invalid("item must look like SU:4063, MU:2320, MI:947 or LISTWY:121")
    return value


def menu_item_key(value):
    """Validate a writable menu key (MU, MI or MS).

    Args:
        value: Text from YAML.
    Returns:
        The key unchanged.
    Raises:
        cv.Invalid: The key is not a menu item.
    """
    value = item_key(value)
    if not MENU_ITEM_PATTERN.match(value):
        raise cv.Invalid("only MU, MI and MS items can be written")
    return value


def field_spec(value):
    """Validate a field given as a zero-based index or a known name.

    Args:
        value: Integer index or one of the FIELDS names.
    Returns:
        The validated index or name.
    Raises:
        cv.Invalid: Unknown name or negative index.
    """
    if isinstance(value, int):
        return cv.int_range(min=0, max=64)(value)
    value = cv.string_strict(value)
    if value not in FIELDS:
        raise cv.Invalid(f"unknown field {value}; use an index or one of {', '.join(FIELDS)}")
    return value


def resolve_field(config, default):
    """Turn the ``field`` and ``multiplier`` options into an index and a scale.

    Args:
        config: Validated entity configuration.
        default: Field name used when YAML gives none.
    Returns:
        Tuple of the zero-based index, the multiplier, and whether a tile that is not working
        hides the reading (always for a numeric index).
    """
    field = config.get(CONF_FIELD, default)
    index, multiplier, needs_working = (
        FIELDS[field] if isinstance(field, str) else (field, 1.0, True)
    )
    return index, config.get(CONF_MULTIPLIER, multiplier), needs_working


RECORD_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_TECH_RS_ID): cv.use_id(TechRsHub),
        cv.Required(CONF_ITEM): item_key,
        cv.Optional(CONF_FIELD): field_spec,
        cv.Optional(CONF_MULTIPLIER): cv.float_,
    }
)


async def bind_record(config, var, default_field):
    """Connect a generated entity to its hub and record.

    Args:
        config: Validated entity configuration with RECORD_SCHEMA keys.
        var: Generated entity variable.
        default_field: Field name used when YAML gives none.
    Returns:
        The hub variable.
    """
    hub = await cg.get_variable(config[CONF_TECH_RS_ID])
    index, multiplier, needs_working = resolve_field(config, default_field)
    cg.add(var.set_key(config[CONF_ITEM]))
    cg.add(var.set_field(index, multiplier, needs_working))
    cg.add(hub.add_binding(var))
    return hub


BATTERY_SCHEMA = esp_sensor.sensor_schema(
    unit_of_measurement=UNIT_PERCENT,
    accuracy_decimals=0,
    device_class=DEVICE_CLASS_BATTERY,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)
SIGNAL_SCHEMA = esp_sensor.sensor_schema(
    unit_of_measurement=UNIT_PERCENT,
    icon="mdi:wifi",
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)
MINUTES_SCHEMA = esp_sensor.sensor_schema(
    unit_of_measurement=UNIT_MINUTE,
    icon="mdi:timer-sand",
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
)
# On while the room regulator is not heard (zone state -2) or reports an alarm state.
PROBLEM_SCHEMA = esp_binary_sensor.binary_sensor_schema(
    device_class=DEVICE_CLASS_PROBLEM,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)
ZONE_SENSORS = {
    CONF_BATTERY: BATTERY_SCHEMA,
    CONF_SIGNAL: SIGNAL_SCHEMA,
    CONF_MINUTES: MINUTES_SCHEMA,
    CONF_PROBLEM: PROBLEM_SCHEMA,
}

ZONE_SCHEMA = esp_climate.climate_schema(ZoneClimate).extend(
    {
        cv.Required(CONF_ZONE): cv.int_range(min=1, max=8),
        cv.Optional(CONF_TIME_LIMIT, default="120min"): cv.All(
            cv.positive_time_period_minutes, cv.Range(min=cv.TimePeriod(minutes=1))
        ),
        **{
            cv.Optional(key, default=True): cv.Any(cv.boolean, schema)
            for key, schema in ZONE_SENSORS.items()
        },
    }
)

HUB_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TechRsHub),
            cv.Required(CONF_CONTROLLER): cv.one_of(*CONTROLLERS, lower=True),
            cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_MONITOR_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_INITIAL_MODE, default="listen"): cv.one_of(*MODES, lower=True),
            cv.Optional(CONF_POLL_INTERVAL, default="4500ms"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_LANGUAGE, default="en"): cv.one_of(*LABELS, lower=True),
            cv.Optional(CONF_MODE_SELECT): esp_select.select_schema(
                ModeSelect, entity_category=ENTITY_CATEGORY_CONFIG, icon="mdi:swap-horizontal"
            ),
            cv.Optional(CONF_DESCRIPTION_BUTTON): button.button_schema(
                DescriptionButton, entity_category=ENTITY_CATEGORY_CONFIG, icon="mdi:refresh"
            ),
            cv.Optional(CONF_ACTIONS, default={}): cv.Schema(
                {
                    cv.Optional(CONF_EVENT, default=True): cv.boolean,
                    cv.Optional(CONF_QUEUE_SIZE, default=50): cv.int_range(min=1, max=500),
                    cv.Optional(CONF_LAST_ACTION): esp_text_sensor.text_sensor_schema(
                        icon="mdi:history"
                    ),
                    cv.Optional(CONF_DUMP_BUTTON): button.button_schema(
                        DumpButton,
                        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                        icon="mdi:format-list-bulleted",
                    ),
                }
            ),
            cv.Optional(CONF_DIAGNOSTICS, default={}): cv.Schema(
                {
                    cv.Optional(CONF_CONTROLLER_NAME): esp_text_sensor.text_sensor_schema(
                        entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:chip"
                    ),
                    cv.Optional(CONF_SESSION_STATE): esp_text_sensor.text_sensor_schema(
                        entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:lan-connect"
                    ),
                    cv.Optional(CONF_CRC_ERRORS): esp_sensor.sensor_schema(
                        accuracy_decimals=0,
                        state_class=STATE_CLASS_TOTAL_INCREASING,
                        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                        icon="mdi:alert-circle-outline",
                    ),
                    cv.Optional(CONF_UNKNOWN_EVENTS): esp_sensor.sensor_schema(
                        accuracy_decimals=0,
                        state_class=STATE_CLASS_TOTAL_INCREASING,
                        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                        icon="mdi:help-circle-outline",
                    ),
                }
            ),
            cv.Optional(CONF_ZONES, default=[]): cv.ensure_list(ZONE_SCHEMA),
        }
    ).extend(cv.COMPONENT_SCHEMA),
)


def _fill_defaults(config):
    """Add the default mode select, zone names and zone sensor names.

    Args:
        config: Hub configuration after schema validation.
    Returns:
        The configuration with defaults filled in.
    Raises:
        cv.Invalid: Zones on a controller without zones, or a zone listed twice.
    """
    labels = LABELS[config[CONF_LANGUAGE]]
    if CONF_MODE_SELECT not in config:
        config[CONF_MODE_SELECT] = esp_select.select_schema(
            ModeSelect, entity_category=ENTITY_CATEGORY_CONFIG, icon="mdi:swap-horizontal"
        )({CONF_NAME: labels["mode_select"]})

    zones = config[CONF_ZONES]
    if zones and config[CONF_CONTROLLER] != "l8":
        raise cv.Invalid("zones are only available on the L-8")
    numbers = [zone[CONF_ZONE] for zone in zones]
    if len(numbers) != len(set(numbers)):
        raise cv.Invalid("each zone may be listed only once")

    for zone in zones:
        if not zone.get(CONF_NAME):
            zone[CONF_NAME] = f"{labels['zone']} {zone[CONF_ZONE]}"
        for key, schema in ZONE_SENSORS.items():
            value = zone[key]
            if value is True:
                zone[key] = schema({CONF_NAME: f"{zone[CONF_NAME]} {labels[key]}"})
            elif isinstance(value, dict) and not value.get(CONF_NAME):
                value[CONF_NAME] = f"{zone[CONF_NAME]} {labels[key]}"
    return config


CONFIG_SCHEMA = cv.All(HUB_SCHEMA, _fill_defaults)


async def to_code(config):
    """Generate the hub, its built-in entities and the L-8 zones.

    Args:
        config: Validated hub configuration.
    """
    cg.add_define("USE_TECH_RS")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_controller_uart(await cg.get_variable(config[CONF_UART_ID])))

    # Lets the hub hold TX at the space level; older ESPHome versions have no such switch.
    if hasattr(uart, "request_tx_break"):
        uart.request_tx_break()

    if CONF_MONITOR_UART_ID in config:
        cg.add(var.set_monitor_uart(await cg.get_variable(config[CONF_MONITOR_UART_ID])))
    cg.add(var.set_expected_controller(CONTROLLERS[config[CONF_CONTROLLER]]))
    cg.add(var.set_initial_mode(MODES[config[CONF_INITIAL_MODE]]))
    cg.add(var.set_poll_interval(config[CONF_POLL_INTERVAL]))
    labels = LABELS[config[CONF_LANGUAGE]]

    mode_select = await esp_select.new_select(config[CONF_MODE_SELECT], options=labels["modes"])
    cg.add(mode_select.set_hub(var))
    cg.add(var.set_mode_select(mode_select))

    if CONF_DESCRIPTION_BUTTON in config:
        description = await button.new_button(config[CONF_DESCRIPTION_BUTTON])
        cg.add(description.set_hub(var))

    actions = config[CONF_ACTIONS]
    cg.add(var.set_fire_events(actions[CONF_EVENT]))
    if actions[CONF_EVENT]:
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
    cg.add(var.set_queue_size(actions[CONF_QUEUE_SIZE]))
    if CONF_LAST_ACTION in actions:
        cg.add(
            var.set_last_action(await esp_text_sensor.new_text_sensor(actions[CONF_LAST_ACTION]))
        )
    if CONF_DUMP_BUTTON in actions:
        dump = await button.new_button(actions[CONF_DUMP_BUTTON])
        cg.add(dump.set_hub(var))

    diagnostics = config[CONF_DIAGNOSTICS]
    for key, setter, factory in (
        (CONF_CONTROLLER_NAME, var.set_controller_name, esp_text_sensor.new_text_sensor),
        (CONF_SESSION_STATE, var.set_session_state, esp_text_sensor.new_text_sensor),
        (CONF_CRC_ERRORS, var.set_crc_errors, esp_sensor.new_sensor),
        (CONF_UNKNOWN_EVENTS, var.set_unknown_events, esp_sensor.new_sensor),
    ):
        if key in diagnostics:
            cg.add(setter(await factory(diagnostics[key])))

    for zone in config[CONF_ZONES]:
        climate_var = await esp_climate.new_climate(zone)
        cg.add(climate_var.set_hub(var))
        cg.add(climate_var.set_zone(zone[CONF_ZONE]))
        cg.add(climate_var.set_time_limit(zone[CONF_TIME_LIMIT].total_minutes))
        cg.add(climate_var.set_preset_names(*labels["presets"]))
        for key, setter in (
            (CONF_BATTERY, climate_var.set_battery_sensor),
            (CONF_SIGNAL, climate_var.set_signal_sensor),
            (CONF_MINUTES, climate_var.set_minutes_sensor),
        ):
            if zone[key]:
                cg.add(setter(await esp_sensor.new_sensor(zone[key])))
        if zone[CONF_PROBLEM]:
            problem = await esp_binary_sensor.new_binary_sensor(zone[CONF_PROBLEM])
            cg.add(climate_var.set_problem_sensor(problem))
        cg.add(var.add_binding(climate_var))

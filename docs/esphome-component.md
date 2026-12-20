# Native ESPHome component `tech_rs`

`tech_rs` exposes a TECH controller as ordinary ESPHome entities through the Home Assistant
API, without MQTT. It shares the protocol core with the MQTT and web gateway
(`config/esp32-c3-lpkit.yaml`); both live in `components/tech_rs/`.

- **One board per controller.** Each board has its own YAML file, name and entities. The
  examples share their common part through `packages:`:
  [`config/lolin-s3-common.yaml`](../config/lolin-s3-common.yaml),
  [`config/lolin-s3-i3.yaml`](../config/lolin-s3-i3.yaml) and
  [`config/lolin-s3-l8.yaml`](../config/lolin-s3-l8.yaml).
- **The controller type is part of the configuration** (`controller: i3` or `l8`). The gateway
  compares it with the controller's own version tile and refuses every write while they
  differ, so that IDs of one controller are never written to another.
- **Every entity name comes from YAML**, for example a zone called "Flat 2, left room".

## Gateway modes

| Mode | What the gateway does |
|---|---|
| Listen | Transmits nothing. Decodes the controller's TX and, on the optional monitor input, the other module's TX. Entities are read-only. |
| Module read-only | Replaces the Internet module: answers the session, polls, answers registration. Refuses every write. |
| Module read-write | As above, plus writes through `<X|0.0.1|ID,value>` with readback. |

- The mode is a select entity ("Gateway mode") and is saved in flash. Without a saved value
  the gateway starts in `initial_mode` (default `listen`).
- Switching from listen to a module mode is refused while another module was heard on the
  monitor input during the last minute. Disconnect the other module and fit the TX jumper first.
- A module session that resumes without a complete description asks for one with `<PW>`
  after 30 s. In listen mode the gateway cannot ask; records appear as the controller resends
  them, and all of them after the next session start. The "Request full description" button sends the same command.
- A module session survives what the ST-507 survives: an announcement the controller refuses
  with route `0202 FFFF` or leaves unanswered for 5 s is sent again, and a poll whose
  acknowledgment was lost is dropped. Only a silent controller (15 s) or 30 s of refusals end
  the session; the reason is reported as "Starting a new module session: …".
- While the module is silent the controller sends a recovery frame every 3 s. The first one
  of a run is reported, and the next transfer reports how long the run lasted.

## Actions and unknown data

Everything the gateway sees or does that is worth following becomes an action: writes it
sees from the other module, its own writes and their readback, registration requests, DHCP
changes, mode changes, controller type mismatches and anything it cannot decode.

- **Home Assistant event** `esphome.tech_rs_action` with `kind`, `level`, `message`,
  `detail`, `controller` and `age_s`. Events are queued (`queue_size`, default 50) until a
  connection has subscribed to Home Assistant actions; a log viewer connected without Home
  Assistant does not take them.
- **"Last action" text sensor** with the newest message.
- **Writes one at a time:** the controller takes one setting per transfer. A number, switch
  or select changed while another write is in progress waits, and a newer value for the
  same item replaces the waiting one, so quick changes in Home Assistant end on the last
  value (`Write … waits for the write in progress`). A waiting value the controller already
  has is skipped, and one that could not start within 150 s is dropped with a warning. An
  i-3+ confirms a menu (MI) change only after a description in progress ends, which can
  take minutes; the readback timeout is 120 s. L-8 zone changes queue the same way: when
  several zones are changed at once, each zone keeps its newest target (and its newest on/off
  change) and they are written one after another, about 5 s each
  (`Write zone 2 constant 21.5 C waits for the zone write in progress`).
- **"Dump action log" button**: writes the retained actions to the ESP log.
- **ESP log tags:** `tech.session`, `tech.meta` (registration, DHCP, metadata), `tech.write`
  and `tech.unknown`. `tech.frame` at DEBUG logs the raw bytes received from the controller
  and the monitor input and every frame the gateway sends; set it to INFO to silence it. With `tech.wire: DEBUG` (and `logger: tx_buffer_size: 2048`) every
  decoded transfer of both directions is logged in full, except routine polls. In listen mode
  with the monitor input this replaces a logic analyzer for learning how an app writes a
  setting: the module's command and the controller's readback appear in order.

**Unknown data** has level `unknown` and is counted by the "Unknown events" sensor:
unknown text groups, menu or tile types, zone record types, unexpected field counts, unknown
zone modes or states, unknown binary records and frames that do not fit a transfer. Each
distinct signature is reported once per boot with the raw record in `detail`, so that new
controller behaviour can be decoded later. The bundled i-3+ and L-8 captures produce no
unknown events.

## Entities

| Platform | Keys | Notes |
|---|---|---|
| `sensor` | `item`, `field`, `multiplier` | `field` is an index or a name: `temperature`, `currentTemp`, `returnTemp`, `openingPercentage`, `valvePump`, `setTemp`, `status`, `value`. Overview tiles (`SU`) default to `temperature`, menus to `value`. A tile that reports itself not working publishes no temperature (`temperature`, `currentTemp`, `returnTemp`, `value`, numeric indexes); a valve's opening, pump and set values stay, as in the tech integration. |
| `binary_sensor` | `item`, `field` | On when the field is non-zero; tiles default to `status`. |
| `text_sensor` | `item`, `field` | Without `field` it shows the raw record (diagnostics). |
| `number` | `item`, `min_value`, `max_value`, `step`, `multiplier` | Menu types 1–4; type 4 is minutes, written as raw minutes. |
| `climate` | `target_item`, `target_multiplier`, `switch_item`, `current_item`, `current_field`, `action_item`, `action_field`, `visual` | A menu setpoint as a thermostat, for example a mixing-valve circuit: the target is a menu number (`target_multiplier` scales it, default 1); with `switch_item` the heat and off modes switch an on/off item; `current_item` (default field `currentTemp`) gives the current temperature; `action_item` shows heating while its field (default `openingPercentage`) is above zero. There is no cooling or mode choice beyond heat and off. Nothing is reported until the target and, with `switch_item`, the on/off item are known, so Home Assistant does not see the climate's default off mode after a restart. `visual` sets the range and step shown in Home Assistant (default 10–50 °C in steps of 1). |
| `switch` | `item` | Menu type 10. |
| `select` | `item`, `options` (`value: label`) | Menu types 11 and 111. |

Numbers take ESPHome's own `mode` (`box`, `slider` or `auto`), `device_class` and `step`; a
slider keeps the value within `min_value` and `max_value`, and Home Assistant refuses values
outside them in any mode. Time settings in minutes suit `device_class: duration`.

`item` is the record key as `GROUP:ID`; the IDs are the same as in the eModul app and in the
unique IDs of the Home Assistant `tech` integration, see the controller notes.

Give every numeric sensor that should keep history `state_class: measurement`, valve openings
included, not only temperatures. When the gateway replaces the `tech` integration under the same
entity IDs, Home Assistant keeps the long-term statistics, and a sensor without a state class
gets a repair saying it no longer has one, while its statistics stop.

### L-8 zones

```yaml
tech_rs:
  controller: l8
  zones:
    - zone: 1
      name: Flat 2 left room
    - zone: 2
      name: Flat 3 kitchen and hall
      battery: false        # no battery entity for this zone
```

Each listed zone becomes a `climate` entity (current and target temperature, heating or idle,
the L-8 mode as a preset) plus optional sensors for the room regulator's battery and signal
and for the minutes left in a time-limited mode. While the L-8 has no reading from a zone's
regulator (zone state −2) it keeps the regulator's last battery and signal report; the gateway
then shows both as unknown, like the temperature. A diagnostic `problem` binary sensor
("regulator problem") is on while the zone state is neither 0 (no alarm) nor −1 (off): no reading
from the regulator, or an alarm state not decoded yet. Like the sensors, it can be renamed or
turned off with `problem: false`. Changing the target or the preset sends the same zone mode record write as the eModul app:
constant, time limit (`time_limit`, default 120 minutes) or local schedule. A new target is
always constant: it replaces a running time limit or schedule, also one set on the controller or
a room regulator. The thermostat's off and heat modes switch the zone off and on. The L-8 takes
one zone write at a time; changes to other zones made meanwhile wait and follow in order, so
setting every zone of a flat at once from a dashboard reaches the controller. Until a waiting
change is confirmed, the climate shows what the controller reports. `language: pl` gives Polish
default names to generated entities.

## Diagnostics and board sizing

The controller's records live in RAM, so the controller decides how much memory a board
needs. ESPHome's `debug` component and a template sensor show it:

```yaml
debug:
  update_interval: 30s

sensor:
  - platform: debug
    free: {id: dbg_free, name: Free heap}
    min_free: {id: dbg_min_free, name: Minimum free heap}
    block: {id: dbg_block, name: Largest free block}
  - platform: template
    id: tech_records
    name: Controller records
    entity_category: diagnostic
    update_interval: 30s
    lambda: |-
      const uint32_t now = millis();
      size_t total = 0;
      for (const char *group : {"MU", "MI", "MS", "SU", "LISTWY"}) {
        total += id(tech).service().page(group, 0, now).total;
      }
      return total;
```

Avoid IDs such as `mem_free` that clash with C functions in the build.

Measured on an ESP32-S3 without PSRAM in module mode with an i-3+ (579 records, debug
logging on): free internal heap fell from about 240 KB before the description to about
102 KB after it, with a minimum of 78 KB and a largest free block of 55 KB. That is roughly
250–290 bytes per record. An L-8 sends about 435 records. A board should keep a comfortable
margin above these figures after its own Wi-Fi and API buffers.

## Status LED example

A single addressable LED can show the gateway state from the hub's public service. This
example assumes a WS2812 on GPIO38 (LOLIN S3) and the `unknown_events` sensor with
`id: tech_unknown`:

```yaml
light:
  - platform: esp32_rmt_led_strip
    id: status_led
    internal: true
    pin: GPIO38
    num_leds: 1
    chipset: WS2812
    channel_colors: GRB

interval:
  - interval: 100ms
    then:
      - lambda: |-
          static uint32_t shown = 0xFFFFFFFF;
          const uint32_t now = millis();
          auto &svc = id(tech).service();
          const auto status = svc.snapshot(now);
          float r = 0, g = 0, b = 0;
          if (svc.controller_mismatch()) { r = 1; }                 // wrong controller type
          else if (!status.online) { r = 1; }                        // controller silent
          else if (!wifi::global_wifi_component->is_connected()) { b = 1; }
          else if (svc.revision() == 0) { r = 1; g = 0.8f; }        // no record yet
          else if (id(tech_unknown).state > 0) { r = 0.6f; b = 1; } // undecoded data
          else if (status.busy()) { g = 0.8f; b = 1; }              // write in progress
          else { g = 1; }                                            // all good
          const uint32_t key = (uint32_t(r * 255) << 16) | (uint32_t(g * 255) << 8) | uint32_t(b * 255);
          if (key == shown) return;
          shown = key;
          auto call = id(status_led).turn_on();
          call.set_rgb(r, g, b);
          call.set_brightness(0.3f);
          call.set_transition_length(0);
          call.perform();
```

Set `logger: logs: light: INFO` so that the colour changes do not fill the log.

## Hardware

The examples use a LOLIN S3 V1.0.0: GPIO5 receives the controller's TX through a MAX3232,
GPIO4 transmits through the MAX3232 and a jumper (J1) to the controller's RX, and GPIO6
receives the other module's TX through a second, high-impedance receiver for listen mode.
Logs and the first upload use the USB-C port marked OTG. See [hardware](hardware.md) for the
MAX3232 and the RJ12 cable.

A MAX3232 has two receivers and two drivers, so one module can serve both the main channel
and the listen-only receiver: the second receiver's input goes to the controller's RX line
and its output to GPIO6. Tie the unused driver input to the module's supply. Instead of the
J1 jumper, a two-position switch can connect the controller's RX line either to the main
driver output (module modes) or to the second receiver input (listen mode).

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

## Actions and unknown data

Everything the gateway sees or does that is worth following becomes an action: writes it
sees from the other module, its own writes and their readback, registration requests, DHCP
changes, mode changes, controller type mismatches and anything it cannot decode.

- **Home Assistant event** `esphome.tech_rs_action` with `kind`, `level`, `message`,
  `detail`, `controller` and `age_s`. Events that occur while Home Assistant is disconnected
  are queued (`queue_size`, default 50) and sent on reconnection.
- **"Last action" text sensor** with the newest message.
- **"Dump action log" button**: writes the retained actions to the ESP log.
- **ESP log tags:** `tech.session`, `tech.meta` (registration, DHCP, metadata), `tech.write`
  and `tech.unknown`. With `tech.wire: DEBUG` (and `logger: tx_buffer_size: 2048`) every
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
| `number` | `item`, `min_value`, `max_value`, `step`, `multiplier` | Menu types 1–3. |
| `switch` | `item` | Menu type 10. |
| `select` | `item`, `options` (`value: label`) | Menu types 11 and 111. |

`item` is the record key as `GROUP:ID`; the IDs are the same as in the eModul app and in the
unique IDs of the Home Assistant `tech` integration, see the controller notes.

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
and for the minutes left in a time-limited mode. Changing the target writes the zone's
Changing the target or the preset sends the same zone mode record write as the eModul app:
constant, time limit (`time_limit`, default 120 minutes) or local schedule. A new target keeps a
running time limit. The thermostat's off and heat modes switch the zone off and on. `language: pl` gives Polish
default names to generated entities.

## Hardware

The examples use a LOLIN S3 V1.0.0: GPIO5 receives the controller's TX through a MAX3232,
GPIO4 transmits through the MAX3232 and a jumper (J1) to the controller's RX, and GPIO6
receives the other module's TX through a second, high-impedance receiver for listen mode.
Logs and the first upload use the USB-C port marked OTG. See [hardware](hardware.md) for the
MAX3232 and the RJ12 cable.

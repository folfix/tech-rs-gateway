# TECH i-3+ notes

**Status: observed, not yet run with this gateway.** These notes come from
logic-analyzer captures of a TECH i-3+ (firmware 1.5.3, `i-3+ PL`) talking to its
original ST-507 LAN Internet module (model code 507), and from a comparison with
the eModul cloud data of the same installation. The controller uses the protocol
described in [protocol](../protocol.md); this page lists what differs from the
reference i-1 and what the captures add.

Every complete frame in the captures had a valid CRC. The decoded transfers are in
[`tests/fixtures/i3/`](../../tests/fixtures/i3/README.md).

## Physical layer

- RJ12 6P6C socket, 9600 baud 8N1, inverted logic levels on the cable: the
  controller's TX idles low. Through a MAX3232 no software inversion is needed,
  as described in [hardware](../hardware.md). A raw logic-analyzer capture
  must be decoded inverted.
- The captured contact layout matched the i-1 cable in [hardware](../hardware.md)
  (supply, unused, GND, controller TX, unused, controller RX), except that the
  second contact was also at a constant high level. It has not been confirmed
  by continuity measurement on the i-3+ yet.
- The ST-507 has its own USB supply and does not need the controller's supply contact.
- On the module line, the ST-507 releases the line after each frame; the pull-up
  then looks like one stray `0x00` byte with a framing error. CRC validation drops it.
- An RS-232 receiver input loads a line with 3–7 kΩ. To monitor the module line
  while another module drives it, use a high-impedance tap instead.

## Session behaviour

1. **No bootstrap envelope.** Instead of `1788 0000`, the i-3+ sends the recovery
   form every 3.0 s: a `0400` header declared as 6 bytes (cold start) or 4 bytes
   (after losing the module), followed directly by `1788` data.

   ```text
   02 26 FF F4 04 00 00 06 17 88 00 02 03 02 00 00 02 18 7C 4A
   ```

2. **Pending transfers ride in the recovery form.** When the module disappears
   in the middle of a controller transfer, the recovery frame carries that
   transfer's announcement, for example a 64-byte `0049` (`0101 0000 0049 0040`)
   or a 4-byte `0050`:

   ```text
   02 26 FF F4 04 00 00 06 17 88 00 08 01 01 00 00 00 50 00 04 02 18 6D 94
   ```

   After the module answers the recovery, the controller sends that transfer at
   once. Its frames interleave with the module's own startup transfer: the route
   field acknowledges the other side's transfer while the data field carries the
   sender's own. A module must track the incoming and outgoing transfers independently.
3. **The module's answer to recovery** is the same as this gateway's:
   `0400: 0101 0000 0001 0001`.
4. **Controller-originated `0050` transfers.** The i-3+ sends 4-byte binary records:
   - `0033 = 01` after the module is re-enabled in the controller menu and when
     the user opens the network selection (probably a Wi-Fi scan request; the
     LAN module only acknowledges it and the controller shows an error);
   - `000B = 01` when the user presses **Register**.

   The ST-507 answers the announcement with the ready route `0201 FFFF`, receives
   the 4 bytes and acknowledges them with `04 00 04 03 FFFF`. A module that does
   not acknowledge binary data from the controller risks a stalled session.
5. **Registration.** After `000B`, the ST-507 sends `002B` with `000A = 0`, then
   `000A = 1` with `000C` (the eModul registration code, uint32 little-endian),
   and the controller re-sends `<INIT|6|7|>`. A local gateway can answer `000A = 1`.
6. **Route `0202 FFFF`** is the controller's answer to the module's announcement right
   after a resumption. The ST-507 repeats the announcement. With the gateway as the module
   (2026-12-03) it followed a recovery exchange that a single corrupted controller frame
   had started; waiting for `0201 FFFF` instead stalled the poll until the session timed
   out and the controller began its description again. The gateway now announces again on
   `0202 FFFF`, and also when an announcement stays unanswered for 5 s.
7. **Module disabled in the controller menu.** The controller stops without a
   closing frame and sends nothing at all, not even recovery frames. When the module is enabled again it resumes after about 49 s
   in the middle of the session, without recovery or `INIT`, and starts with a
   controller `0050` (`0033 = 01`).
8. **ST-507 cadence.**
   - It polls every 4.5 s (`0050: 03 1E 00 01`).
   - About every 10 s it sends a separate `0050` with `002B` alone.
   - After DHCP it sends the network records `0002`–`0004` as separate transfers.
   - It sends a `<X>` command right after its poll, at most one per poll cycle.
9. **Text groups.**
   - `<SA|1.0.0|1>` follows the first poll after `INIT`; its meaning is unknown.
   - The MS group was never sent.
   - The first full MU/MI/SU dump after `INIT` takes several minutes, because MI
     on this controller has about 470 items. MI changes made during the dump are
     reported only after it finishes; MU and SU changes arrive within 4.5–9 s.

10. **Power-up with a module attached.** An L-8 holds its TX line at the space level for
    11.8 s after power-up, then sends the bootstrap request `1788 0000` 50 ms later; its ST-507
    returns the same frame within 2 ms. An i-3+ does the same after 13.0 s and repeats the
    request every 3.0 s until it is answered. Its ST-507, which has a supply of its own,
    connects at once whether it was running already or is switched on together with the
    controller (captures of 2026-12-22). A module never speaks first.

    Until 2026-12-22 the gateway answered `1788 0101`, sent its startup data without announcing
    the transfer (`0101 0000 0001 0001`), and opened its session only after Wi-Fi had
    connected. All three are fixed; a replay of the L-8 capture is a host test. A gateway fed
    from the controller's own RJ12 supply also needs its MAX3232 switched on only after the
    controller's start-up, see [converter supply](../hardware.md#converter-supply).
11. **Idle level of the module's line.** The ST-507 drives the controller's RX line only during
    a frame, after 1.4 ms at the mark level, and otherwise leaves it at the space level, as with
    no module. A MAX3232 holds it at the mark level all the time, and the controller accepts
    both.

### The gateway as the module

On 2026-12-03 the gateway replaced the ST-507 on the i-3+ right after the ST-507 was
unplugged, without disabling the module in the controller menu. The controller asked for
metadata, sent `<INIT|6|7|>` and then its full description: 579 records in about
8 minutes, polled every 4.5 s. A menu write (`<X|0.0.1|2520,33>`) was confirmed by the
controller's readback within a second.

## Metadata records

Values sent by the ST-507 (identity and network values anonymized):

| ID | ST-507 value | Meaning |
|---|---|---|
| `0015` | `13 12` | Compatibility or version constant |
| `0014` | `02 00 00 A1 B2 C3 00 00` | MAC followed by two zero bytes |
| `0028` | `06 00 00 00` | Unknown constant |
| `002A` | `FB 01 00 00` | Module model 507 (the gateway sends 505) |
| `001E` | `01` | Same record as the poll request |
| `002B` | `43 A1 B2 C3` | `0x43` followed by MAC bytes 3–5 (the gateway uses MAC bytes 2–5) |
| `0001` | `01` | DHCP enabled |
| `0002`–`0005` | zeros at first, then address, mask, gateway and DNS | IPv4 configuration |
| `000A` | `01`; `00` then `01` during registration | Server connection or registration state |
| `000C` | uint32 little-endian | eModul registration code |
| `0033` (controller) | `01` | Network selection or scan request |
| `000B` (controller) | `01` | Registration request |

## Text records are eModul JSON

The eModul cloud does not transform the records. Every text record lists the
keys of the eModul API JSON for the same item, in the same order. This was checked
against eModul data of i-3+ controllers and against the cloud view of the captured
installation: the cloud's MU menu matched all 61 MU records, and 92 cloud readings
taken during one capture matched the RS values.

- Menu record: `id, parentId, type, access, txtId, wikiTxtId, iconId, params…`.
- Overview (SU) record, called a tile in eModul: `id, parentId, type, visibility, params…`.
- A `^N` suffix on an SU record is the tile's `menuId`: the menu item opened from
  that tile. It is omitted when the tile has no menu item.
- Item IDs are the eModul tile and menu IDs.
- Description codes are the eModul `txtId` text codes; the
  [shared dictionaries](../development.md#shared-compressed-dictionaries) contain them.

### Menu records

Fields 0–6 are common. For the numeric types 1–5 the type is also the value
format; the value stays an integer in protocol units.

| Type | Meaning | Fields from 7 |
|---|---|---|
| 0 | Group | none |
| 1 | Integer | `value, min, max, default, unit txtId` |
| 2 | Tenths (value / 10) | as type 1 |
| 3 | Seconds, shown as mm:ss | as type 1 |
| 4 | Minutes, shown as hh:mm or as a time of day | as type 1 |
| 5 | Hours, minutes and day | as type 1 (not seen on the i-3+) |
| 10 | On/off | `value, default` |
| 11 | Choice | `value, default`, then pairs `option txtId, option value` |
| 12 | Weekly schedule (temperature correction) | `dayId, prevObjId, nextObjId, valueObjId, min, max`; eModul also has `values[24]`, absent from these records |
| 13 | Weekly on/off schedule | `dayId, prevObjId, nextObjId, value` (bit mask), `default, noZones` (48 half-hours), `daySubtitles` |
| 15 | Checkbox (multiple choice) | `value` (bit mask over the options), `default`, then option txtIds |
| 20 | Action dialog | `txtId, subtype, value, blockHide` |
| 30 | Curve | `min, max`, then triples `value, default, position` (outdoor temperature) |

Unit text codes seen: 1035 `°C`, 1044 `%`, 1912 `V`, 1905 hours, 728 degrees.

Examples:

```text
2320,30002,1,1,759,0,87,20,10,50,50,1035          valve 1 set temperature, 20 °C
2690,30017,2,1,790,0,87,198,50,400,198,1035       room set temperature, 19.8 °C
10351,30608,4,1,161,0,81,20,0,240,5,0             pause time, 20 min
2006,0,11,1,814,0,0,0,2,473,0,608,1,587,2,811,3   operating mode, option 0
30407,30406,15,1,3053,0,27,3,0,811,3265           checkbox, both options set
```

### Overview (SU) records

| Type | eModul tile | Fields from 4 |
|---|---|---|
| 1 | Temperature sensor | `workingStatus, txtId, value` (tenths; `-2030` = no sensor), `batteryLevel, signalStrength` (`-1` = none), then one field that is always 1 (not in eModul) |
| 6 | Status with two widgets | `statusId, iconId`, widget 1 `txtId, value, unit, type{p1;p2;p3;p4;p5}`, widget 2 likewise, then one field that is always 0 |
| 11 | Relay | `workingStatus, txtId, iconId` |
| 23 | Built-in valve | `workingStatus, valveNumber, currentTemp` (tenths), `returnTemp` (tenths), `setTempCorrection, openingPercentage, valvePump, boilerProtection, returnProtection, setTemp` (°C), `txtId`, then one field that is always 0 |
| 24 | Additional valve | as type 23 |
| 40 | Text | `statusId` (text of the current option), `headerId, iconId` |
| 50 | Software version | `version, txtId, iconId, companyId, controllerName, mainControllerId` (hexadecimal on RS, decimal in eModul) |
| 60 | Container (group header) | `txtId, iconId` |

- Widget `unit` is the eModul value type: −1 hidden, 6 °C, 7 tenths of °C, 8 %.
- A widget with `unit = -1`, `type = 0` and a non-zero `txtId` is a dry or voltage
  contact. Its state is the tile's `statusId` (field 4), not the widget value.
- In type 23, `returnTemp` comes from the common return sensor (SU 2053 on this
  installation).

Examples:

```text
4063,4630,23,1,1,1,292,286,0,12,1,0,0,20,992,0^2320
4600,4633,6,1,0,167,5320,0,-1,0{0;0;0;0;0},570,0,-1,0{0;0;0;0;0},0^8850
2050,4631,1,1,1,192,280,-1,-1,1
2040,0,50,1,1.5.3,1634,0,6,"i-3+ PL",12345678
```

## Item IDs on the captured installation

IDs follow the controller configuration; another i-3+ can hide or add items.

| ID | Group | Type | Meaning |
|---|---|---|---|
| 2006 | MU | 11 | Operating mode (options 473, 608, 587, 811) |
| 2301 / 2401 / 2501 | MU | 10 | Circuit 1 / 2 / 3: valve on |
| 2320 / 2420 / 2520 | MU | 1 | Circuit 1 / 2 / 3: valve set temperature |
| 2381 / 2481 / 2581 | MU | 30 | Circuit 1 / 2 / 3: heating curve |
| 2390 / 2490 / 2590 | MU | 2 | Circuit 1 / 2 / 3: set room temperature |
| 2601 / 2620 / 2690, 2701 / 2720 / 2790 | MU | 10 / 1 / 2 | Additional circuits 1 and 2 |
| 3200–3226 | MU | various | DHW, anti-legionella, automatic mode |
| 3600 | MU | 10 | Pumps anti-stop |
| 4621 / 4622 / 4676 | MU | 10 / 1 / 1 | Automatic summer mode |
| 8850 / 8851 | MI | 1 | Buffer pump: activation delta / hysteresis |
| 10350 / 10351 | MI | 4 | Circulation pump: operating time / pause time (minutes) |
| 2040 | SU | 50 | Software version |
| 2050 | SU | 1 | CH sensor |
| 2052 / 2053 | SU | 1 | External temperature / return temperature |
| 2054–2057 | SU | 1 | Additional sensors 1–4 |
| 2058–2060 | SU | 1 | Valve 1–3 sensors (same readings as the valve tiles) |
| 4063 / 4064 / 4066 | SU | 23 | Valves 1 / 2 / 3 |
| 4067 / 4068 | SU | 24 | Additional valves 1 / 2 |
| 4600 / 4603 | SU | 6 | Voltage contacts 1 / 2 with their assigned function |
| 4601 / 4602 / 4604 / 4605 | SU | 6 | Potential-free contacts 1 / 2, 0–10 V contacts 1 / 2 |
| 4610–4612 | SU | 11 | Standard room regulator relays 1–3 |
| 4630–4633 | SU | 60 | Containers: heating circuit, sensors, room regulator, additional contact |

## Writes

Commands use `<X|0.0.1|id,value>` with the raw value: tenths for type 2, seconds
for type 3, minutes for type 4 and a bit mask for type 15. Confirmed by
readback in the captures: types 1, 4 and 10; with eModul through the gateway in listen mode
(2026-12-03): types 10, 11, 12, 15 and 30.

- Type 15 (checkbox list): `<X|0.0.1|30407,2>` cleared the first of two options of a
  volt-free contact's activity (3 → 2); the first option is bit 0. The controller echoed the
  same value in item 30731 (0–10 V contact 2) as well.
- Type 30 (curve): eModul sends every point's value in point order, `<X|0.0.1|2310,35,32,30,26>`;
  the readback record keeps `min, max` and the `value, default, position` triples. The gateway
  names these writes but cannot send them yet.
- Type 11 (choice): `<X|0.0.1|2373,1>` writes the option value; the record lists
  `value, default` and then `txtId, value` pairs (`2373,30100,11,1,820,0,0,1,0,1619,1,455,0`).
- Type 12 (day schedule): eModul sends all 24 hourly values, each offset by 20 so that 20
  means no change, `<X|0.0.1|2351,22,20,…,20>` (+2 °C from 00:00 on Monday). The record
  keeps `dayId, previous day, next day, value item, min, max` and the values with trailing
  defaults left out: `2351,30068,12,1,0,0,73,1,2350,2352,2320,-20,20,22`. `dayId` 0 is Sunday.
- One command may carry several items: the Home Assistant tech integration sent
  `<X|0.0.1|2320,32|2420,30|2401,0>`.

- The gateway writes type 4 like type 1, so the circulation pump's run and pause times
  (10350, 10351, minutes) can be changed from Home Assistant.
- One write was read back differently: item 10351 (type 4, range 0–240) written
  as 14 came back as 16. A later write of 20 came back as 20. The cause is unknown.
- Menu (MI) changes are confirmed only after a full description in progress ends: in
  recording 6 the readbacks of 8850 and 10351 came 162–243 s after the writes, while MU
  changes came back within 4–9 s.
- A change made on the controller panel arrives as an ordinary MU record without
  a preceding `<X>`. Comparing records with the commands seen on the line tells
  panel changes from remote ones.

## Open questions

- Route `0202 FFFF`, the `<SA|1.0.0|1>` record and the numbers in `<INIT|6|7|>`.
- Metadata `0015`, `0028`, `001E` beyond polling, and the `0x43` byte in `002B`.
- The constant trailing fields of SU types 1, 6 and 23, and `values[24]` of menu type 12.
- Whether the MS group can be requested, and why the 10351 write came back as 16.
- The supply current available on the RJ12 supply contact.

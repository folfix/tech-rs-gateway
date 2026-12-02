# TECH i-3+ transfer logs

Reassembled transfers from logic-analyzer captures of a TECH i-3+ (firmware 1.5.3)
and its original ST-507 Internet module. Background and record layouts are in
[i-3+ notes](../../../docs/controllers/i-3-plus.md).

| File | Capture |
|---|---|
| `recording-2.transfers` | Module power-up, full session, two writes from eModul and changes on the controller panel |
| `recording-3.transfers` | Module unplugged and back, module disabled and enabled in the menu, network selection, registration |
| `recording-6.transfers` | 385 s starting mid-session: rest of a full MI dump, nine writes, one panel change |

Each line is one transfer:

```text
time_s direction selector payload
```

- `time_s`: seconds from the start of the capture.
- `direction`: `C` controller to module, `M` module to controller.
- `selector`: `0001` startup, `0049` text, `0050` binary records. `END` marks an
  empty transfer end without a matching announcement in the capture.
- `payload`: ASCII text for `0049`, hexadecimal octets otherwise.

The logs keep only transfer contents: routes, acknowledgments and frame bytes are
not included. `tools/decode_kingst_csv.py` produces the same transfer list from a
raw logic-analyzer export.

The module MAC, IPv4 addresses, eModul registration code and controller serial
are replaced with documentation values (`02 00 00 A1 B2 C3`, `192.0.2.x`, 12345,
`12345678`). Everything else is unchanged.

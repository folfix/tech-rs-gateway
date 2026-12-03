# Protocol fixtures

## Envelope vectors

`internet-envelope.hex` contains minimal vectors for the empty Internet bootstrap,
module reset response and controller-ready response. CRC bytes are checked by
the C++ and Python decoders. Corruption, padding and embedded-marker cases are
generated synthetically by the tests.

## Captured write exchange

`write-transport.hex` contains five consecutive frames selected from a project
capture dated 2026-10-26. Packet bytes are unchanged; timestamps, log wrappers
and the rest of the session are omitted. Comments identify direction relative
to the gateway.

The exchange announces a 17-byte text transfer, sends `<X|0.0.1|8307,34>`, receives
a byte-count acknowledgment and closes the transfer. Item ID and value belong
to that record; implementations obtain them from the current controller menu.
The excerpt covers transport delivery, not subsequent setting readback.

## TECH L-8 frame captures

`l8/recording-1.frames` to `l8/recording-5.frames` hold the frames of five captures of a
TECH L-8 with an ST-507 module: a session start with registration, changes made on room
regulators, every kind of change made in the eModul app, the panel, a regulator and
unplugging the module, and a zone switched off and on in eModul. Each line is `time direction hex`: seconds from the start of the capture, `C` for
the controller's TX line or `M` for the module's, and one complete frame. Plain idle frames
are left out.

`tools/anonymize_frames.py` produced them from `tools/decode_kingst_csv.py --frames` output:
network addresses are replaced by 192.0.2.0/24 documentation addresses, the module identity
and MAC-derived values and the controller identifier are zeroed, the registration code is
12345, and every CRC was recomputed. The private values were passed on the command line and
are not stored anywhere in the repository.

## TECH i-3+ transfer logs

`i3/` holds reassembled transfers from three captures of a TECH i-3+ with its
original ST-507 module, anonymized. The format is described in
[i3/README.md](i3/README.md).

The fixtures contain no network addresses, MACs or credentials. `FFF4` denotes
the protocol role. The decoder runs offline:

```sh
python tools/decode_frames.py tests/fixtures/write-transport.hex
```

#!/usr/bin/env python3
"""Turn a decode_kingst_csv.py --frames listing into an anonymized frame fixture.

Keeps only frames with a valid CRC and drops plain idle exchanges. Private values are replaced
by documentation values of the same length (IPv4 192.0.2.0/24, zeroed identities, a fixed
registration code), then the CRC is recomputed. The private patterns are passed on the command
line, so no private value is stored in the repository. Output lines are ``time direction hex``.
"""

import argparse
import importlib.util
from pathlib import Path
import sys

_SPEC = importlib.util.spec_from_file_location(
    "decode_frames", Path(__file__).with_name("decode_frames.py")
)
frame_codec = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(frame_codec)


def parse_replacement(text):
    """Parse one ``private=public`` pair of hexadecimal or quoted-ASCII byte strings.

    Args:
        text: For example ``0a000005=c000020a`` or ``"ABCD1234"="00000000"``.
    Returns:
        Tuple of the private and public byte strings.
    Raises:
        ValueError: The halves have different lengths or the pair is malformed.
    """
    private, public = text.split("=", 1)

    def convert(value):
        if value.startswith('"') and value.endswith('"'):
            return value[1:-1].encode("ascii")
        return bytes.fromhex(value)

    old, new = convert(private), convert(public)
    if len(old) != len(new) or not old:
        raise ValueError(f"replacement must keep the length: {text}")
    return old, new


def anonymize(packet, replacements):
    """Replace private byte patterns in one frame and recompute its CRC.

    Args:
        packet: Complete frame including header, trailer and CRC.
        replacements: Pairs of equal-length private and public byte strings.
    Returns:
        The frame with replacements applied and a valid CRC.
    """
    body = packet[:-2]
    for old, new in replacements:
        body = body.replace(old, new)
    crc = frame_codec.crc16(body[:-2])
    return body + crc.to_bytes(2, "big")


def is_idle(packet):
    """Report whether a frame only acknowledges and idles.

    Args:
        packet: Complete frame.
    Returns:
        True for frames whose data field is the idle opcode ``03 02``.
    """
    try:
        decoded = frame_codec.decode(packet)
    except ValueError:
        return False
    fields = decoded.get("fields", [])
    data = [f for f in fields if f["value"] == "03 02"]
    return len(fields) == 2 and len(data) == 1


def main():
    """Read a frame listing, write the anonymized fixture to stdout.

    Returns:
        Zero on success.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frames", type=Path, help="decode_kingst_csv.py --frames output")
    parser.add_argument("--replace", action="append", default=[], help="private=public bytes")
    args = parser.parse_args()
    replacements = [parse_replacement(text) for text in args.replace]

    for line in args.frames.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) < 5 or parts[0] != "#" or parts[3] != "OK":
            continue
        packet = bytes.fromhex("".join(parts[4:]))
        if is_idle(packet):
            continue
        result = anonymize(packet, replacements)
        frame_codec.decode(result)
        sys.stdout.write(f"{parts[1]} {parts[2]} {result.hex()}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

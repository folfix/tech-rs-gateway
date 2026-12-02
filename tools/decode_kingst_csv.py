#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline decoder for raw logic-analyzer captures of the controller's RJ12 line.

Reads a KingstVIS CSV export (time in seconds, then one column per channel, one row
per level change), recovers both 9600 8N1 UART directions, validates frames and
prints reassembled transfers in the format of ``tests/fixtures/i3/*.transfers``.

The capture is taken on the cable, before any MAX3232, so the levels are inverted
by default. Never connects to a controller. Output is not anonymized.
"""

import argparse
import csv
import importlib.util
import re
from bisect import bisect_right
from pathlib import Path

BAUD = 9600
BIT_S = 1 / BAUD
GLITCH_S = 8e-6
FRAME_GAP_S = 0.004
DATA_TAG = {"C": "1788", "M": "0400"}

_SPEC = importlib.util.spec_from_file_location(
    "decode_frames", Path(__file__).with_name("decode_frames.py")
)
frame_codec = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(frame_codec)


def load_csv(path):
    """Read a KingstVIS CSV export of channel level changes.

    Args:
        path: CSV file with a header row such as ``Time[s], Channel 0, Channel 1``.
    Returns:
        Tuple of row times in seconds and a mapping of column name to 0/1 levels.
        Rows with a different field count than the header (a cut last row) are skipped.
    """
    with open(path, newline="") as handle:
        reader = csv.reader(handle)
        header = [name.strip() for name in next(reader)]
        rows = [row for row in reader if len(row) == len(header)]
    times = [float(row[0]) for row in rows]
    columns = {
        name: [int(row[index]) for row in rows] for index, name in enumerate(header) if index > 0
    }
    return times, columns


def edges(times, levels, glitch_s=GLITCH_S):
    """Turn per-row levels of one channel into level changes without short glitches.

    Args:
        times: Row times in seconds, ascending.
        levels: Channel level for each row.
        glitch_s: Pulses shorter than this are removed as crosstalk or plug noise.
    Returns:
        List of ``(time_s, level)`` changes, starting with the initial level.
    """
    changes = [(times[0], levels[0])]
    for time_s, level in zip(times, levels):
        if level != changes[-1][1]:
            changes.append((time_s, level))

    result = [changes[0]]
    for time_s, level in changes[1:]:
        if len(result) > 1 and time_s - result[-1][0] < glitch_s:
            result.pop()
            continue

        if level != result[-1][1]:
            result.append((time_s, level))

    return result


def decode_uart(changes, inverted=True):
    """Recover 8N1 bytes from the level changes of one line.

    Args:
        changes: Output of ``edges`` for one channel.
        inverted: True for the raw cable, where idle is low and a start bit is high.
    Returns:
        List of ``(start_time_s, byte, stop_bit_ok)``.
    """
    idle = 0 if inverted else 1
    starts = [time_s for time_s, _ in changes]

    def level_at(time_s):
        return changes[max(bisect_right(starts, time_s) - 1, 0)][1]

    result = []
    busy_until = -1.0
    for time_s, level in changes:
        if level == idle or time_s < busy_until:
            continue

        bits = [level_at(time_s + BIT_S * (index + 1.5)) for index in range(8)]
        if inverted:
            bits = [1 - bit for bit in bits]

        value = sum(bit << index for index, bit in enumerate(bits))
        stop_ok = level_at(time_s + BIT_S * 9.5) == idle
        result.append((time_s, value, stop_ok))
        busy_until = time_s + BIT_S * 9.3

    return result


def split_frames(octets, gap_s=FRAME_GAP_S):
    """Group bytes into frames and validate them.

    Args:
        octets: Output of ``decode_uart`` for one direction.
        gap_s: Silence that separates frames.
    Returns:
        List of ``(time_s, packet, decoded)``. ``decoded`` is the
        ``decode_frames.decode`` result, or None when no valid frame was found.
        The last ``02 18`` with a matching CRC ends the frame, since the marker
        can also occur inside values.
    """
    groups = []
    current = []
    last_s = -1.0
    for time_s, value, _ in octets:
        if current and time_s - last_s > gap_s:
            groups.append(current)
            current = []

        current.append((time_s, value))
        last_s = time_s

    if current:
        groups.append(current)

    frames = []
    for group in groups:
        data = bytes(value for _, value in group)
        start = data.find(b"\x02\x26")
        decoded = None
        packet = data[start:] if start >= 0 else data
        if start >= 0:
            for match in re.finditer(b"\x02\x18", data[start:]):
                end = start + match.start() + 4
                try:
                    decoded = frame_codec.decode(data[start:end])
                    packet = data[start:end]
                except ValueError:
                    continue

        frames.append((group[0][0], packet, decoded))

    return frames


def transfers(frames):
    """Reassemble announced transfers from the frames of both directions.

    Args:
        frames: ``(time_s, direction, decoded)`` tuples sorted by time, where
            direction is ``C`` (controller) or ``M`` (module).
    Returns:
        List of ``(time_s, direction, selector, payload)``. ``selector`` is the
        announced transfer type as four hex digits, or ``END`` for an empty
        ``0301`` without an open transfer.
    """
    open_transfers = {}
    result = []
    for time_s, direction, decoded in frames:
        if not decoded:
            continue

        for field in decoded.get("fields", []):
            if field["tag"] != DATA_TAG[direction]:
                continue

            value = bytes.fromhex(field["value"])
            if value[:2] == b"\x01\x01" and len(value) >= 8:
                open_transfers[direction] = [time_s, value[4:6].hex(), b""]
            elif value[:2] == b"\x03\x01" and len(value) == 2:
                current = open_transfers.pop(direction, None)
                if current:
                    result.append((current[0], direction, current[1], current[2]))
                else:
                    result.append((time_s, direction, "END", b""))
            elif value[:2] == b"\x03\x01" and direction in open_transfers:
                open_transfers[direction][2] += value[2:]

    return result


def format_payload(selector, payload):
    """Render a transfer payload the way the fixture logs do.

    Args:
        selector: Transfer type as four hex digits.
        payload: Reassembled transfer bytes.
    Returns:
        ASCII text for printable ``0049`` payloads, hex octets otherwise.
    """
    if selector == "0049" and payload and all(32 <= byte < 127 for byte in payload):
        return payload.decode("ascii")

    return payload.hex(" ")


def main():
    """Decode a capture and print frames (optional) and transfers.

    Returns:
        Zero after printing; summary lines start with ``#``.
    Raises:
        OSError: The CSV file cannot be read.
        KeyError: A requested channel column is missing.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--controller", required=True, help='column of controller TX, "Channel 1"')
    parser.add_argument("--module", help="column of module TX (controller RX), optional")
    parser.add_argument("--frames", action="store_true", help="also print every frame")
    parser.add_argument(
        "--not-inverted", action="store_true", help="capture taken behind a MAX3232"
    )
    args = parser.parse_args()

    times, columns = load_csv(args.csv)
    lines = [("C", args.controller)]
    if args.module:
        lines.append(("M", args.module))

    frames = []
    for direction, column in lines:
        octets = decode_uart(edges(times, columns[column]), not args.not_inverted)
        bad_stops = sum(1 for _, _, ok in octets if not ok)
        print(f"# {direction} [{column}]: {len(octets)} bytes, {bad_stops} stop-bit errors")
        frames += [(t, direction, packet, dec) for t, packet, dec in split_frames(octets)]

    frames.sort(key=lambda frame: frame[0])
    invalid = sum(1 for frame in frames if frame[3] is None)
    print(f"# frames: {len(frames)}, invalid: {invalid}")

    if args.frames:
        for time_s, direction, packet, decoded in frames:
            status = "OK " if decoded else "BAD"
            print(f"# {time_s:.4f} {direction} {status} {packet.hex(' ')}")

    triples = [(time_s, direction, decoded) for time_s, direction, _, decoded in frames]
    for time_s, direction, selector, payload in transfers(triples):
        print(f"{time_s:.2f} {direction} {selector} {format_payload(selector, payload)}".rstrip())

    return 0


if __name__ == "__main__":
    raise SystemExit(main())

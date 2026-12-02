# SPDX-License-Identifier: MIT
"""Consistency checks for the anonymized TECH i-3+ transfer logs."""

from pathlib import Path
import re
import unittest

FIXTURES = Path(__file__).resolve().parent / "fixtures" / "i3"
LINE = re.compile(r"^(\d+\.\d\d) ([CM]) (0001|0049|0050|END)(?: (.*))?$")
MENU_TYPES = {0, 1, 2, 3, 4, 10, 11, 12, 13, 15, 20, 30}
OVERVIEW_TYPES = {1, 6, 11, 23, 24, 40, 50, 60}
METADATA_IDS = {
    0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x000A, 0x000B, 0x000C,
    0x0014, 0x0015, 0x001E, 0x0028, 0x002A, 0x002B, 0x0033,
}  # fmt: skip


def read(name):
    rows = []
    for line in (FIXTURES / name).read_text().splitlines():
        if line.startswith("#"):
            continue
        match = LINE.match(line)
        if not match:
            raise AssertionError(f"{name}: malformed line {line!r}")
        rows.append((float(match[1]), match[2], match[3], match[4] or ""))
    return rows


def metadata(payload):
    data = bytes.fromhex(payload)
    records = []
    position = 0
    while position < len(data):
        length = data[position]
        record_id = int.from_bytes(data[position + 1 : position + 3], "little")
        records.append((record_id, data[position + 3 : position + 1 + length]))
        position += 1 + length
    if position != len(data):
        raise AssertionError(f"metadata overruns payload: {payload}")
    return records


def records(text):
    group, _version, _flag, *items = text[1:-1].split("|")
    return group, [item.split("^")[0].split(",") for item in items]


class I3FixtureTests(unittest.TestCase):
    names = ("recording-2.transfers", "recording-3.transfers", "recording-6.transfers")

    def test_texts_and_record_types_are_known(self):
        for name in self.names:
            for _, direction, selector, payload in read(name):
                if selector != "0049":
                    continue
                if direction == "M":
                    self.assertRegex(payload, r"^<X\|0\.0\.1\|\d+,-?\d+>$")
                    continue
                group, items = records(payload)
                self.assertIn(group, {"MU", "MI", "SU", "INIT", "SA"})
                if group in ("MU", "MI"):
                    for fields in items:
                        self.assertIn(int(fields[2]), MENU_TYPES, fields)
                if group == "SU":
                    for fields in items:
                        self.assertIn(int(fields[2]), OVERVIEW_TYPES, fields)

    def test_binary_records_parse_exactly(self):
        for name in self.names:
            for _, _, selector, payload in read(name):
                if selector == "0050":
                    for record_id, _ in metadata(payload):
                        self.assertIn(record_id, METADATA_IDS)

    def test_controller_requests_registration(self):
        rows = read("recording-3.transfers")
        controller = [metadata(p) for _, d, s, p in rows if d == "C" and s == "0050"]
        self.assertEqual([r[0][0] for r in controller], [0x0033, 0x0033, 0x000B])
        code = [v for _, d, s, p in rows if d == "M" and s == "0050" for i, v in metadata(p)]
        self.assertIn((12345).to_bytes(4, "little"), code)

    def test_writes_are_read_back(self):
        rows = read("recording-6.transfers")
        writes = [
            (t, *map(int, p[9:-1].split(","))) for t, d, s, p in rows if d == "M" and s == "0049"
        ]
        self.assertEqual(len(writes), 9)
        for time_s, item, value in writes:
            readback = None
            for t, direction, selector, payload in rows:
                if t <= time_s or direction != "C" or selector != "0049":
                    continue
                group, items = records(payload)
                found = [f for f in items if group in ("MU", "MI") and f[0] == str(item)]
                if found:
                    readback = int(found[0][7])
                    break
            expected = 16 if (item, value) == (10351, 14) else value
            self.assertEqual(readback, expected, (time_s, item, value))

    def test_identities_are_anonymized(self):
        for name in self.names:
            text = (FIXTURES / name).read_text().lower()
            self.assertNotIn("c0 a8", text)
            self.assertIn("06 2b 00 43 a1 b2 c3", text)
            if name != "recording-6.transfers":
                self.assertIn("02 00 00 a1 b2 c3", text)
            for line in text.splitlines():
                if ',"i-3+ pl",' in line:
                    self.assertIn(',"i-3+ pl",12345678', line)


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: MIT
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("kingst", ROOT / "tools/decode_kingst_csv.py")
kingst = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(kingst)

BIT_S = 1 / 9600


def field(tag, value):
    padding = b"\0" * (-len(value) % 4)
    return bytes.fromhex(tag) + len(value).to_bytes(2, "big") + value + padding


def controller_frame(data):
    body = b"\x02\x26\xff\xf4" + field("0400", bytes.fromhex("04 00 00 00 ff ff"))
    body += field("1788", data)
    return body + b"\x02\x18" + kingst.frame_codec.crc16(body).to_bytes(2, "big")


def inverted_uart(packets, start_s=0.01, gap_s=0.03):
    """Return (time, level) changes of an inverted 8N1 line carrying the packets."""
    changes = [(0.0, 0)]
    time_s = start_s
    for packet in packets:
        for byte in packet:
            bits = [1] + [1 - ((byte >> index) & 1) for index in range(8)] + [0]
            for bit in bits:
                if bit != changes[-1][1]:
                    changes.append((time_s, bit))
                time_s += BIT_S
            time_s += BIT_S
        time_s += gap_s
    return changes


class KingstCsvTests(unittest.TestCase):
    def test_reassembles_controller_text_transfer(self):
        text = b"<A|1>"
        packets = [
            controller_frame(bytes.fromhex("01 01 00 00 00 49 00 05")),
            controller_frame(b"\x03\x01" + text),
            controller_frame(b"\x03\x01"),
        ]
        rows = ["Time[s], Channel 0, Channel 1"]
        rows += [f"{time_s:.7f}, 0, {level}" for time_s, level in inverted_uart(packets)]

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "capture.csv"
            path.write_text("\n".join(rows) + "\n")
            times, columns = kingst.load_csv(path)

        octets = kingst.decode_uart(kingst.edges(times, columns["Channel 1"]))
        self.assertTrue(all(ok for _, _, ok in octets))

        frames = kingst.split_frames(octets)
        self.assertEqual(len(frames), 3)
        self.assertTrue(all(decoded for _, _, decoded in frames))

        result = kingst.transfers([(t, "C", decoded) for t, _, decoded in frames])
        self.assertEqual(len(result), 1)
        self.assertEqual(result[0][1:], ("C", "0049", text))
        self.assertEqual(kingst.format_payload("0049", text), "<A|1>")

    def test_glitches_are_removed(self):
        times = [0.0, 1.0, 1.000002, 2.0]
        levels = [0, 1, 0, 0]
        self.assertEqual(kingst.edges(times, levels), [(0.0, 0)])


if __name__ == "__main__":
    unittest.main()

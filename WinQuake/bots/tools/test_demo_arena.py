# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
"""Synthetic snapshot and movement tests. No retail files required."""
import struct
import tempfile
import unittest
from pathlib import Path

from demo_arena import Bits, CODES, Sample, analyze, movement, packets, quake2, quake3


def packed(*fields):
    """Encode a test message from (value, bit count) fields."""
    data = pos = 0
    for value, width in fields:
        raw = width % 8
        data |= (value & ((1 << raw)-1)) << pos
        pos += raw
        for shift in range(raw, width, 8):
            code = CODES[(value >> shift) & 255]
            length = code.bit_length()-1
            data |= (code ^ (1 << length)) << pos
            pos += length
    return data.to_bytes((pos+7)//8, "little")


class ArenaTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name)/"sample.dm2"

    def test_short_packet(self):
        self.path.write_bytes(struct.pack("<i", 10)+b"xx")
        with self.assertRaises(ValueError):
            list(packets(self.path, False))

    def test_quake2_delta(self):
        start = struct.pack("<BiiB", 12, 34, 1, 1)+b"baseq2\0\0\0Test\0"
        frame = struct.pack("<BiiBBB", 20, 9, -1, 0, 0, 17)
        frame += struct.pack("<H3hIhB", 4, 1600, -800, 0, 2, 90, 18)
        change = struct.pack("<BiiBBBHIhB", 20, 10, 9, 0, 0, 17, 0, 2, 80, 18)
        chunks = [start, b"\x0a\x02score\0"+frame, b"\x0d\x04\x00timer\0"+change]
        self.path.write_bytes(b"".join(struct.pack("<i", len(x))+x for x in chunks)+b"\xff"*4)
        first, last = quake2(self.path, {})
        self.assertEqual((first.health, last.health, last.vx, last.vy), (90, 80, 200, -100))

    def test_quake3_snapshot(self):
        # Fixed bytes from the protocol table, plus a compressed velocity and health.
        self.assertEqual(Bits(b"\x02").read(), 0)
        header = [(0,32), (7,8), (1234,32), (0,8), (0,8), (0,8)]
        fields = [(5,8), (0,4), (1,1), (0,1), (4096+310,13),
                  (1,1), (1,1), (1,16), (100,16)]
        data = packed(*header, *fields)
        self.path = self.path.with_suffix(".dm_68")
        self.path.write_bytes(struct.pack("<ii", 1, len(data))+data+b"\xff"*8)
        sample, = quake3(self.path, {})
        self.assertEqual((sample.ms, sample.vx, sample.health), (1234, 310, 100))
        self.assertEqual(analyze(self.path)["excluded"], "less than two minutes")

    def test_window(self):
        frames = [Sample(t*100, 1, True, 180 if t < 10 else 280, 0,
                         (355+t)%360, 100 if t < 10 else 90, 0, 1, True)
                  for t in range(21)]
        report = movement(frames, False)
        self.assertEqual(report["paired_hits"], 1)
        self.assertEqual(report["median_paired_speed_change"], 100)
        self.assertEqual(report["yaw_deg_s"], 10)
        self.assertEqual(report["median_paired_heading_deg_s_change"], 0)
        frames[11].live = False
        self.assertEqual(movement(frames, False)["paired_hits"], 0)
        frames[11].live = True
        frames[11].health = 80
        self.assertEqual(movement(frames, False)["paired_hits"], 0)


if __name__ == "__main__":
    unittest.main()

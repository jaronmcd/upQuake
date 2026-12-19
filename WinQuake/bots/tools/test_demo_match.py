# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
import struct
import tempfile
import unittest
from pathlib import Path

import demo_match
import demo_routes


class DemoTest(unittest.TestCase):
    def test_partial_demo_block(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "live.dem"
            block = struct.pack("<i3fBf", 5, 0, 0, 0, 7, 12.5)
            path.write_bytes(b"-1\n" + block[:-1])
            cursor = demo_match.clock(path, 0, 0)
            self.assertEqual(cursor, (3, 0))
            with path.open("ab") as stream:
                stream.write(block[-1:])
            self.assertEqual(demo_match.clock(path, *cursor), (24, 12.5))

    def test_missing_observations(self):
        metric = "shot_err_rl"
        result = demo_match.compare([{metric: 5}, {metric: 10}], [{}, {metric: 12}])
        self.assertEqual(result[metric]["bot_n"], 1)
        self.assertEqual(result[metric]["status"], "high")
        self.assertEqual(result[metric]["human"], 7.5)

    def test_run_breaks(self):
        run = [(i / 20, (15*i, 0, 24), (), (), 100, 0, 1, True, False) for i in range(27)]
        self.assertEqual(len(list(demo_routes.legs(run))), 1)
        for index, value in [(4, 0), (1, (800, 0, 24)), (0, 1.5)]:
            cut = list(run)
            cut[12] = list(run[12])
            cut[12][index] = value
            self.assertFalse(list(demo_routes.legs(cut)))

    def test_three_distinct_recordings(self):
        pair = ((0, 0, 0), (300, 0, 0))
        records = {1: pair, 2: pair}
        votes = {("dm4", (0, 0, 0), (1, 0, 0)): records}
        self.assertEqual(len(list(demo_routes.generate(votes))), 1)
        records[3] = pair
        self.assertEqual(len(list(demo_routes.generate(votes))), 2)


if __name__ == "__main__":
    unittest.main()

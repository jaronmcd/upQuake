# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
import json
from pathlib import Path
import tempfile
import unittest

import demo_routes
import demo_train


class TrainingTest(unittest.TestCase):
    def test_exit_legs_require_continuous_travel(self):
        run = [(i / 20, (12*i, 0, 24), (), (), 100, 0, 1, True, False) for i in range(51)]
        self.assertEqual(list(demo_routes.legs(run, True)), [((0, 0, 24), (600, 0, 24))])
        self.assertFalse(list(demo_routes.legs(run[:25] + run[32:], True)))

    def test_training_rejects_lost_progress(self):
        with tempfile.TemporaryDirectory() as tmp:
            profile = dict(name="test", career=dict(matches=2, evolution=dict(
                periods=2, accepted=0, style=[500]*4, trialKnob=-1)))
            folder = Path(tmp)
            (folder / "test.json").write_text(json.dumps(profile))
            self.assertEqual(demo_train.careers(folder, 2)["test"]["periods"], 2)
            with self.assertRaises(RuntimeError):
                demo_train.careers(folder, 3)

    def test_status_and_unmatched_map(self):
        line = "arrived 2, stuck 1, failed plans 3, confined 4  following route\n"
        counts = demo_train.navigation(line*4)
        self.assertEqual(counts, dict(arrivals=8, stuck=4, failed=12, confined=16))
        with self.assertRaises(RuntimeError):
            demo_train.navigation(line*3)
        row = dict(map="dm1", navigation=counts, bots=4, humans=0, metrics={})
        summary = demo_train.summarize([row, row])["dm1"]
        self.assertEqual(summary["navigation"]["confined"], 32)
        self.assertEqual(summary["metrics"], {})


if __name__ == "__main__":
    unittest.main()

# Copyright (C) 2026 the upQuake developers
# Licensed under GPL version 2 or later. See LICENSE.
import unittest

from demo_habits import habits, movement


def record(name, **changes):
    row = dict(player=name, map="dm6", team=False, contact_s=120, strafe_reversals=.5,
               contact_jumps=10, radial_s=60, closing=.5, choice_rl_s=10, choice_lg_s=10,
               encounters=50, waiting=5, armor_on_time=4, armor_returns=10)
    return dict(row, **changes)


class HabitsTest(unittest.TestCase):
    def test_no_matched_peer(self):
        rows = [record("A"), record("B", team=True, closing=1), record("C", map="dm4", closing=0),
                record("A", closing=.8)]
        self.assertEqual(habits(rows, "A"), [1, 1, 0, 1, 1, 1])

    def test_jump_estimates(self):
        self.assertAlmostEqual(movement([], "A")[0], .06)
        self.assertEqual(movement([], "A")[1], 1.)
        sample = dict(kind="nq", team=False, map="dm4", alive_s=600, contact_s=60,
                      rocket_launches=0, jump_count=30, quick_jumps=0)
        rows = [dict(sample, player="A", quick_jumps=10, rocket_launches=3), dict(sample, player="B")]
        quick, detour = movement(rows, "A")
        self.assertGreater(quick, .06)
        self.assertLess(detour, 1.)

    def test_directions_and_bounds(self):
        rows = [record("A", strafe_reversals=1.5, contact_jumps=100, closing=.9,
                       choice_lg_s=0, waiting=30, armor_on_time=10), record("B")]
        hold, hop, press, rockets, wait, timing = habits(rows, "A")
        self.assertAlmostEqual(hold, .77)
        self.assertAlmostEqual(hop, 1.32)
        self.assertAlmostEqual(press, .09)
        self.assertGreater(rockets, 1)
        self.assertGreater(wait, 1)
        self.assertGreater(timing, 1)

    def test_missing_weapon_choice_and_timing_are_neutral(self):
        rows = [record("A", choice_rl_s=0, choice_lg_s=0, armor_returns=0, armor_on_time=0),
                record("B", choice_lg_s=0, armor_on_time=9)]
        for player in ("A", "B"):
            self.assertEqual(habits(rows, player), [1, 1, 0, 1, 1, 1])


if __name__ == "__main__":
    unittest.main()

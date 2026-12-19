# Bot habits

Try `botmatch 8 dm4 spectate` and then `changelevel dm6`. Each character keeps
its habits across maps and career updates. The game needs no demo files or
Python at runtime. The four saved style settings still evolve independently.

The common movement model uses NetQuake and QuakeWorld recordings. For
individual habits we use only NetQuake recorder views, which include the
player's inventory and pickup messages. Each measurement compares the
recorder with other names on the same map, separating team games from
duels and free-for-alls. A segment needs two minutes alive and twenty seconds
with an opponent visible. The original sample has six qualifying segments for
Thresh, two each for Reload and Unholy, and one for each remaining character.

| Observed difference | Effect in play |
| --- | --- |
| More lateral reversals per second in contact | Shorter planned strafes |
| More takeoffs per minute in contact | More frequent spells of jumping |
| More time closing than retreating, relative to peers | More forward pressure during strafes |
| More rocket use when holding either weapon with both loaded at 180–480 units | Higher rocket preference relative to lightning |
| More encounters preceded by at least 0.4 seconds stationary after a second out of sight | Longer stays at chosen ambush spots |
| More consecutive red or yellow armor pickups of the same color 20–32 seconds apart | Higher priority for remembered respawns |

These are estimates. Waiting can happen for reasons besides ambushing, and
armor of the same color can come from different locations. The generator
adds neutral observations and caps the adjustments. Missing comparisons
leave that behavior unchanged. Movement safety checks still apply.

## Rebuilding the profiles

From the repository root, substitute the directories containing the game
PAKs and demos. Review the segment counts before replacing the shipped file.

```sh
python3 WinQuake/bots/tools/demo_combat.py --data "/path/to/id1" --people "/path/to/demos" --json /tmp/combat.json
python3 WinQuake/bots/tools/demo_habits.py /tmp/combat.json > /tmp/QuakeBotHabits.inl
diff -u WinQuake/bots/QuakeBotHabits.inl /tmp/QuakeBotHabits.inl
python3 WinQuake/bots/tools/test_demo_habits.py
```

To measure movement in another set of recordings, run
`WinQuake/bots/tools/demo_input.py` with Python and NumPy, the same
`--data` and `--people` options and optionally `--bots` pointing to a
directory of bot POV recordings.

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

The player’s share of jumps within 50 ms of landing sets the chance of
trying a follow-up hop. A high launch within 150 ms of the recorder's own
rocket shot is a proxy for rocket jumping. Frequent launches lower the
detour needed to justify trying a rocket jump. Both moves still require
the usual safety checks.

These are estimates. Waiting can happen for reasons besides ambushing, and
armor of the same color can come from different locations. The generator
adds neutral observations and caps the adjustments. Missing comparisons
leave that behavior unchanged. Movement safety checks still apply.

## Rebuilding the profiles

From the repository root, substitute the directories containing the game
PAKs and demos. Review the segment counts before replacing the shipped file.

```sh
python3 WinQuake/bots/tools/demo_combat.py --data "/path/to/id1" --people "/path/to/demos" --json /tmp/combat.json
python3 WinQuake/bots/tools/demo_input.py --only nq --jobs 4 --data "/path/to/id1" --people "/path/to/demos" --json /tmp/people.json
python3 WinQuake/bots/tools/demo_habits.py /tmp/combat.json /tmp/people.json > /tmp/QuakeBotHabits.inl
diff -u WinQuake/bots/QuakeBotHabits.inl /tmp/QuakeBotHabits.inl
python3 WinQuake/bots/tools/test_demo_habits.py
```

To measure movement in another set of recordings, run
`WinQuake/bots/tools/demo_input.py` with Python and NumPy, the same
`--data` and `--people` options and optionally `--bots` pointing to a
directory of bot POV recordings.

## Map tactics

On DM2, DM3, DM4 and DM6 the bots use short runs observed in at least
three distinct recordings. The data includes 20 runs per map. A bot can
patrol a busy area, watch an exit, or favor a known major pickup near the
end of a run. When an opponent disappears, a nearby run in the direction
they were moving can guide the chase for two seconds. A predicted exit is
a navigation goal. The bot still has to find a route through the level.

The extractor groups the start and end of 1.25 seconds of travel into
256 × 256 × 128 unit cells. Each recording votes once per pair. It selects
an actual run near the center of each group. To inspect a new set, run
`python3 WinQuake/bots/tools/demo_routes.py "/path/to/demos" > /tmp/routes.inl`
and compare the result to `WinQuake/bots/QuakeBotRoutes.inl`.

## Automated comparison

With the software build, Python 3 and NumPy, make a reference once, then
record a match for each build and map you want to compare. Run these
commands from the repository root.

```sh
python3 WinQuake/bots/tools/demo_input.py --only nq --jobs 4 \
  --data "/path/to/id1" --people "/path/to/demos" --json /tmp/people.json
python3 WinQuake/bots/tools/demo_match.py --data "/path/to/id1" \
  --reference /tmp/people.json --map dm4 --bots 4 --skill 3 \
  --seconds 480 --output /tmp/dm4-match
```

The runner copies the two original PAKs to a temporary game directory,
starts an offline dedicated server and advances the game at a fixed
50 ms per tick. It stops by demo time. The new output directory holds
the server log, each bot's POV and a JSON report. Use `--engine` to test
a different executable or `--recorded` to analyze an existing directory
of bot demos without launching a server.

The report compares medians across qualifying segments on one map.
A segment needs 120 seconds alive and 20 seconds of visible contact.
Team games inferred from player colors are excluded. Duels and free-for-all
matches share a group, so player count and weapon availability can still
affect results. Maps with only team recordings need more reference demos.
Each metric includes its sample counts and the human 10th and 90th
percentiles. A shot angle measures how far the view points from the
nearest visible enemy. It includes intentional lead and splash shots.
Treat small samples as clues and repeat matches before drawing conclusions.

# Mash Up implementation plan

## What players get

In the Multiplayer match setup, add **Map rotation** with Normal (default),
Random (the selected level's game) and Mash Up (all installed games).
Normal keeps today's behavior. Random and Mash Up pick the first arena
automatically. Show the eligible games and map count. Keep gameplay
independent so Mixed works with any rotation. Support playing and spectating.

Each arena is a fresh round. The first enabled frag or time limit reached
ends it. Show standings and the next arena, then advance automatically,
including when spectating without input. Keep the roster, skill, gameplay
settings and limits. Reset scores, clocks and map-local state. Leave the
longer continuous-score playlist in the roadmap for later.

## Implementation order

1. Build a seedable rotation from the map list used by the level selector
   in `WinQuake/menu.c`. Combine Q1 BSP discovery with the installed Q2
   and Q3 arena lists. Preserve qualified names
   like `q2:q2dm1` and `q3:q3dm17`. Deduplicate, validate installed data,
   supported gameplay and deathmatch starts, and exclude incompatible maps.
2. Shuffle each game's pool independently. Shuffle the order of nonempty
   games each pass and draw one from each. Exhaust all maps before refilling.
   When pools differ in size, finish the remaining games. Avoid repeating
   the last map across refills whenever another is available. Repeat a lone
   valid map. Report an empty pool without starting a match.
3. Expose the three rotation modes through a console variable.
   Keep rotation state with `GMatch`. Use the same picker at match start
   and when QuakeC requests the next level through `pr_cmds.c`. Preserve
   training's priority, ordinary map changes and the existing changelevel
   lifecycle. An explicit starting map counts as played. Queue the next
   choice once per transition. Log and skip rejected maps with bounded
   retries. Clear state on match exit, manual map replacement or game switch.
4. Wire the menu to that same setting. Avoid passing the highlighted
   `--map` when starting a shuffled rotation from the menu. Add 30 seconds,
   1 minute and 2 minutes to match setup alongside the existing choices.
   Check that `timelimit 0.5` survives formatting and actually ends the
   round after 30 seconds. Keep zero as unlimited and show when both
   limits are off. Document the controls in `docs/console.md`.

## Acceptance tests

Add deterministic tests to `make -C WinQuake check` for uneven pools,
missing games, duplicates, refill boundaries, failed loads and explicit
starts. Add a Mash Up case to the mixed-match smoke suite.
Exercise both time and frag limits, including a spectator run with no input.
Verify actual loaded maps and roster slots through Q1, Q2, Q3 and back.
Check normal and training modes still advance as before.

For a quick test, select Mash Up, a mixed roster of 15, spectator mode,
a 30-second time limit and no frag limit. Document an equivalent command
line for unattended testing.

Log the seed, pool size, round number, map and reason for advancing.
Run an unattended full cycle plus the first map of the next cycle.
Check for repeated maps, hangs at intermission, roster changes, crashes
and memory growth. With all games available, expect five players from each.

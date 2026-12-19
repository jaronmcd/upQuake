# Deathmatch comparison

Each map had one eight-minute match per build with four skill 3 bots and
no saved careers or navigation memory. The baseline was commit `37a1c84`.
The same map and lineup were used in each pair. The two matches can
unfold differently, including which player gets each weapon.

Each value is a median across qualifying POV segments. The number in
parentheses is the number of segments that supplied that metric. Shot
angles use the nearest visible enemy's bearing, so leading a target
contributes to the angle. A lower angle does not establish a higher hit
rate. Turn corrections count a second movement within 150 ms of a turn
of 20 degrees or more. The jump rate uses minutes of visible contact.

The reference is drawn from the recordings used for tuning. Human
duels and free-for-all games are grouped together. These comparisons
show how close the measurements came in this run. More matches and
independent human recordings would be needed to judge generalization.
See [Bot habits](bot-habits.md) for the reproduction commands.

## DM2

| Measure | Human | Baseline | Updated |
| --- | ---: | ---: | ---: |
| Turn speed in degrees/s | 24.986 (4) | 52.695 (4) | 36.148 (4) |
| Turn correction share | 0.499 (4) | 0.595 (4) | 0.541 (4) |
| Share of corrections reversing direction | 0.530 (4) | 0.689 (4) | 0.612 (4) |
| Reaction in seconds | 0.050 (4) | 0.137 (4) | 0.150 (3) |
| Rocket angle in degrees | 7.792 (4) | 5.998 (2) | 4.470 (2) |
| Blind rocket and grenade share | 0.676 (4) | 0.331 (2) | 0.157 (4) |
| Jumps per minute | 13.170 (4) | 2.979 (4) | 1.096 (4) |
| Shots per minute alive | 15.601 (4) | 16.340 (4) | 13.945 (4) |

## DM4

| Measure | Human | Baseline | Updated |
| --- | ---: | ---: | ---: |
| Turn speed in degrees/s | 47.301 (7) | 51.456 (4) | 47.946 (4) |
| Turn correction share | 0.513 (7) | 0.570 (4) | 0.557 (4) |
| Share of corrections reversing direction | 0.594 (7) | 0.642 (4) | 0.687 (4) |
| Reaction in seconds | 0.125 (5) | 0.225 (4) | 0.188 (4) |
| Rocket angle in degrees | 8.996 (7) | 5.719 (3) | 5.785 (4) |
| Lightning angle in degrees | 8.436 (6) | 3.894 (2) | 5.906 (3) |
| Blind rocket and grenade share | 0.582 (7) | 0.231 (3) | 0.254 (4) |
| Jumps per minute | 8.994 (7) | 1.255 (4) | 0.919 (4) |
| Shots per minute alive | 19.985 (7) | 14.820 (4) | 14.110 (4) |

## DM6

| Measure | Human | Baseline | Updated |
| --- | ---: | ---: | ---: |
| Turn speed in degrees/s | 21.742 (10) | 53.823 (4) | 50.311 (4) |
| Turn correction share | 0.503 (10) | 0.617 (4) | 0.544 (4) |
| Share of corrections reversing direction | 0.562 (10) | 0.667 (4) | 0.653 (4) |
| Reaction in seconds | 0.050 (9) | 0.187 (4) | 0.175 (4) |
| Rocket angle in degrees | 7.478 (10) | 6.416 (4) | 5.726 (4) |
| Lightning angle in degrees | 7.106 (10) | — | 8.986 (1) |
| Blind rocket and grenade share | 0.606 (10) | 0.155 (4) | 0.190 (4) |
| Jumps per minute | 3.569 (10) | 5.117 (4) | 4.872 (4) |
| Shots per minute alive | 20.287 (10) | 21.749 (4) | 24.143 (4) |

## Interpretation

Turn speed and correction frequency moved closer to the human median on
all three maps. Rocket angles moved farther away on DM2 and DM6. Bots
jumped much less often than people on DM2 and DM4. The landing and lava
checks were kept in place.

DM2 also produced repeated navigation failures. The baseline logged 43
failed plans across the four bots and the updated build logged 45.
Reload spent 3,518 frames flagged as confined in the updated match.
Those frames can affect both movement and combat rates.

## Loop recovery and self-play

A separate navigation check used eight five-minute matches per map per
build with all 16 characters across four groups. The baseline was
`d547dc8`. Each group started with fresh careers and alternated between
DM1 and DM2. Both builds used the same 50 ms game tick and the existing
confinement detector. Totals below cover all bots in each set of matches.

| Map | Build | Confined frames | Failed plans | Stuck routes abandoned |
| --- | --- | ---: | ---: | ---: |
| DM1 | Baseline | 641 | 7 | 2 |
| DM1 | Updated | 516 | 5 | 3 |
| DM2 | Baseline | 21,457 | 397 | 3 |
| DM2 | Updated | 16,107 | 275 | 10 |

DM1 had no map-specific demo hints. Both maps showed less confinement
and fewer failed plans. The updated bots also abandoned more stuck routes,
particularly on DM2. A failed plan means the planner found no destination.
An abandoned route means a selected path stopped making progress.
A longer retry delay after a failed plan can reduce the number of attempts,
so confinement time is the more direct measure of movement.

The separate training run covered 200 matches of 210 game seconds each,
50 per map. It used the loop recovery changes before the final shelf-drop
probe was added. All 16 careers completed 50 learning periods each.
Honus accepted three adjustments and sCary accepted one. Eleven careers
had an unfinished trial. The following figures compare the median share
of turns followed by a correction during visible contact.

| Map | Human segments | Human median | Median of match medians | Matches in human 10th–90th percentile |
| --- | ---: | ---: | ---: | ---: |
| DM2 | 4 | 49.9% | 49.2% | 45/50 |
| DM4 | 7 | 51.3% | 49.4% | 50/50 |
| DM6 | 10 | 50.3% | 50.5% | 50/50 |

DM1 had no qualifying human reference. Similarity on one measure does
not establish an overall human likeness or a competitive improvement.

## Gate exits, combat jumps and predictive rockets

The baseline was `9cbec3b`. Each build played 100 matches of 210 game
seconds, 25 on each map. The four groups of four skill 3 bots each started
with fresh careers. Careers carried over between matches within a group.
The runs used the same lineups, map rotation and 50 ms tick. Games diverge
after changes to movement or firing. We used these maps during development,
so this is a tuning comparison. DM1 has no recorded route hints.

| Map | Confined frames before → after | Failed plans before → after | Lava deaths before → after |
| --- | ---: | ---: | ---: |
| DM1 | 1,091 → 1,464 | 29 → 24 | 1 → 0 |
| DM2 | 45,595 → 10,326 | 466 → 601 | 27 → 21 |
| DM4 | 2,923 → 2,360 | 39 → 43 | 9 → 5 |
| DM6 | 2,246 → 3,289 | 21 → 14 | 0 → 0 |
| Total | 51,855 → 17,439 | 555 → 682 | 37 → 26 |

Most of the reduction came from DM2. Bots in a loop can now check for
a button-operated gate even when the navigation graph has no link through
it. The planner checks the floor behind the player for short buttons that
move toward them. There are no DM2 coordinates in the decision logic.

To check this particular exit, we counted live POVs leaving the red armor
shelf through its west end. We counted a crossing when at least 20 consecutive
samples inside 2260 < x < 2616, −2032 < y < −1950, |z − 120| < 10 were
followed by x ≤ 2260. There was one crossing before and 42 after. This
counts passages, including those where somebody else opened the gate.
Unsuccessful planning attempts rose on DM2 even as time confined fell.

The table below gives medians of match medians from the same runs. Jumps
are per minute of visible contact. The last column includes rockets and
grenades fired with no visible opponent, using the qualifying POVs in
`demo_input.py`. The human reference is the same as above.

| Map | Jumps before → after (human) | Out-of-sight share before → after (human) |
| --- | ---: | ---: |
| DM2 | 2.30 → 4.64 (13.17) | 25.0% → 24.0% (67.6%) |
| DM4 | 1.01 → 1.42 (8.99) | 22.7% → 23.6% (58.2%) |
| DM6 | 5.64 → 6.20 (3.57) | 16.7% → 19.2% (60.6%) |

All 25 matches per map contributed jumps. For out-of-sight fire, 17, 20
and 25 baseline matches qualified on DM2, DM4 and DM6 respectively, and
17, 18 and 25 updated matches qualified. Bots still jump too often on
DM6 and too little on DM2 and DM4.

As a separate check across all 300 POVs per build on those three maps,
the baseline fired 4,416 rockets with 898 out of sight. The update fired
4,649 with 1,052 out of sight. Server logs recorded 682 and 709 rocket
kills respectively. Kills per 100 rockets went from 15.4 to 15.3.
This includes all rocket kills, so the effectiveness of individual
predictions remains uncertain.

To repeat either run, use the corresponding binary and a new output folder.

```sh
python3 WinQuake/bots/tools/demo_train.py --engine WinQuake/build/quake \
  --data "/path/to/id1" --reference /tmp/people.json \
  --output WinQuake/build/comparison-run --rounds 25 --seconds 210 \
  --maps dm2 dm4 dm6 dm1
```

The runner reports navigation, POV medians and server obituary totals in
`summary.json`. Lava deaths are included in self or world deaths. The shelf
crossings and pooled rocket counts above are separate demo checks.

## Opponent learning and loop recovery

Using the 25-round command above, each build played 100 matches at
skill 3. Each pair below shows the result for `b4758ea` followed by
the build with opponent learning, pickup contention and loop recovery.

| Map | Confined frames | Failed plans | Stuck routes |
| --- | ---: | ---: | ---: |
| DM1 | 1,464 → 1,042 | 24 → 30 | 1 → 1 |
| DM2 | 10,326 → 9,226 | 601 → 518 | 10 → 15 |
| DM4 | 2,360 → 1,559 | 43 → 31 | 21 → 23 |
| DM6 | 3,289 → 2,984 | 14 → 13 | 15 → 18 |
| Total | 17,439 → 14,811 | 682 → 592 | 47 → 57 |

Confinement fell 15% overall and failed plans fell 13%. More routes
ended stuck, and lava deaths rose from 26 to 28. Total self or world
deaths rose from 37 to 38. A separate trial that delayed drops until
sustained confinement and changed camping and respawn behavior recorded
15,848 confined frames, 63 stuck routes and 29 lava deaths. Those
changes were left out. The trial changed several behaviors together,
so it cannot isolate the effect of drop timing.

The selected build recorded 17 learned pursuit plans, 49 contested
pickup plans and 4,415 recognized weapon sounds across listeners.
These counts show when bots used the new information. Judging how
human the resulting decisions look still needs gameplay review.

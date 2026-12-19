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

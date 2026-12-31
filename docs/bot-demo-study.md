# Quake II and III duel movement

The first pass through 13 public recordings yielded **74 minutes 47 seconds**
of live movement from five direct player views. These are observations of
specific matches. They do not establish how a player usually behaves or what
a steering gain should be.

## What happened after damage?

For each hit we compared the same player's movement before and after it.
The numbers below are medians of the paired changes. Positive values mean
faster movement or quicker turns after damage. Speed is horizontal speed in
game units per second. Turn rates are in degrees per second.

| View and source | Map | Live seconds | Hit pairs | Speed change | View turn change | Travel turn pairs | Travel turn change |
|---|---|---:|---:|---:|---:|---:|---:|
| [PELE, Q2](https://quake2.com.ru/demo/11822/) | q2dm1 | 1,215 | 36 | −33.3 | −5.0 | 26 | +48.8 |
| [PURRI, Q2](https://quake2.com.ru/demo/11823/) | q2dm1 | 605 | 28 | +44.2 | −10.3 | 21 | −19.9 |
| [Damiah, Q2](https://quake2.com.ru/demo/11841/) | q2duel5 | 876 | 62 | +26.7 | −2.3 | 47 | −12.6 |
| [Fatal1ty, Q3](https://www.esreality.com/post/1212207/fatal1ty-vs-zero4/) | pro-q3dm6 | 910 | 73 | −14.4 | −3.7 | 62 | +47.9 |
| [LeXeR, Q3](https://www.esreality.com/post/1391280/lexer-vs-daler/) | pro-q3dm6 | 882 | 98 | +18.5 | +1.4 | 74 | +2.2 |

PELE and Fatal1ty changed travel direction faster while their view turn rates
changed little. PURRI and Damiah gained speed with fewer changes of heading.
On q2dm1 alone, PELE spent 25% of live time above 320 units per second and
PURRI spent 43%. Keep aim and steering separate. Test whether some characters
should hold a line under pressure while others turn away. Compare bots and
people on the same map at similar sample rates before changing the defaults.

## How to reproduce it

Download the match recordings from the linked pages. Use the demo files
only. The LeXeR download contains a PK3 inside the ZIP. Open that PK3 as a
ZIP and take the recording from its demos directory. No launcher or mod is
needed. The local study uses an ignored build directory. From WinQuake run

```sh
python3 -B bots/tools/test_demo_arena.py
python3 -B bots/tools/demo_arena.py build/bot-demos/*.dm* > build/bot-demos/report.json
```

The reader uses Quake II [protocol 34](https://github.com/id-Software/Quake-2/blob/master/qcommon/qcommon.h)
and [player state deltas](https://github.com/id-Software/Quake-2/blob/master/client/cl_ents.c),
and the [Quake III message layout](../WinQuake/thirdparty/quake3/qcommon/msg.c)
for protocols 67 and 68. It reads the first map segment and stops at the next
game state. PURRI's file contains such a boundary. The recorder's name comes
from the initial player configuration, which can differ from the archive title.

- Count time between consecutive live player states at most 150 ms apart.
  Follow-camera intervals are excluded from direct views. Discard recordings
  with missing delta bases, multiple active players or less than two minutes
  of live movement. This includes downtime between fights but excludes deaths.
- For Q2, flag a drop of at least five combined health and armor points.
  This can miss chip damage or damage masked by a pickup. For Q3, use changes
  in the damage event counter. Both can include self and environmental damage.
- Compare the 400 ms intervals 200–600 ms before and after each hit.
  Require at least 350 ms of samples per side. Stop at another hit, a death
  or a gap. For travel turns, require at least 250 ms on each side with
  consecutive horizontal speeds of at least 100. Measure angular travel
  between velocity vectors independently of the view's yaw.
- The result includes knockback, air control, geometry and changes in opponent
  position. It cannot identify the player's inputs or isolate a panic response.
  The 297 paired events, including 230 usable for travel turns, came from
  only five matches. They are not independent samples of 297 players.

Three [CZM vs. Cooller recordings](https://www.esreality.com/post/1813889/czm-vs-cooller/)
set the spectator-follow flag throughout live play. They are reported separately.
Two Q2 observer cameras, a protocol 31 file, a [short Q2 clip](https://quake2.com.ru/demo/596/)
and a [short Q3 clip](https://sst13.net/downloads/) also failed the direct-view criteria.

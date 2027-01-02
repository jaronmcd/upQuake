# Bot habits

Try `botmatch 8 dm4 spectate` and then `changelevel dm6`. Each character keeps
its habits across maps and career updates. The game needs no demo files or
Python at runtime. The four saved style settings still evolve independently.

## Rosters by game

A bot slot draws from the game selected by `sv_botgameplay`. Changing maps
keeps the lineup as long as the slots keep the same games. New matches
favor characters with fewer matches. With `sv_botgameplay mixed`, each
game gets an equal share of slots to within one bot, and ties between
characters are broken at random. Other modes break ties by less time
played, then by roster order.

The default `sv_botprofiles 2` saves careers, including results by map,
head-to-head kills and deaths, and changes to the four evolving style
settings. A bot can meet the same rival in a later session. Their past
score is a record only. [Tactical observations](#learning-opponents-during-a-match)
expire during play. Use `sv_botprofiles 1` to read careers without saving
changes, or `sv_botprofiles 0` to draw in roster order with the starting
styles.

- **Quake** keeps all 16 original characters and their existing career files.
- **Quake II** has 16 original characters using the shared brain's Quake II
  movement, weapon timing and pickup rules. RailJunkie prefers range,
  GibSocket presses in close and NullRoute favors holding a vantage.
- **Quake III** reads up to 32 names from `scripts/bots.txt` in the
  installed game. The shared brain uses the skill 4 block of each
  `botfiles/bots/*_c.c` profile as a personality preset. Aggression and
  camping influence pursuit and patience. Jumping and weapon jumping
  influence hops and route choice. Self-preservation, attack skill and
  view factor set preferred range, composure and steering response.
  Match skill still controls aim and reaction time. The engine reads the
  values as data and runs its own AI. If the roster has fewer than 16
  usable entries, numbered Orbit bots fill the gaps.

Fifteen characters start from aggression, patience, range and rocket values
learned in [training](bot-training.md) instead: see
[`QuakeBotLearnedStyles.inl`](../WinQuake/bots/QuakeBotLearnedStyles.inl).

To request particular characters, add
`-QuakeBotCharacters=Thresh,RailJunkie,Xaero` to the command line.
Each game takes matching names first. A character never fills another
game's slot. For training, the character pool indices are 0–15 for Q1,
16–31 for Q2 and 32 onward for Q3.

See the [Quake II and III duel study](bot-demo-study.md) for measured
changes in movement after damage. Those measurements are separate from
the current character presets.

## Quake demo habits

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

## Rocket jumps, strafe jumps, double jumps and leaving the water

From skill 2, bots of all three games rocket jump. Each reckons the jump
with its own game's rocket, blast and air control, at four frame rates,
and tries it only if it comes down on the chosen floor every time. It
needs at least three rockets, enough health for the blast and nobody in
sight. In a local game, `sv_botrocket <entity>` has a bot look for one
from where it stands. With `developer 1` it says how that went.

Bots playing as Quake III's players also strafe jump along straight
stretches of their routes, from above skill 1 and nearly always at skill 3.
Each jump is flown ahead with id's air control and taken only if all of it
is clear, over dry floor and lands beside the route with room to stop. One
jump reaches about 480 units a second and two in a row about 600, where a run
is 320. Most routes bend too soon for a third. Characters who like to jump
do it more. They don't start one with an opponent in sight. Quake II holds
off the next jump after a landing, so its bots don't try.
`make check` compares the prediction with id's own movement code.

Bots playing as Quake II's players double jump from skill 2. In Quake II
a jump made while still rising onto a box or step adds to the speed left
from the first, so a player reaches ledges up to about 150 units high,
where a jump from the floor gets 63. The other two games' movement isn't
used for this, so their bots don't try. People playing as Quake II's
players can do it too. The jumps are found while a map's routes are made,
each flown through id's own movement code from 36 starts and frame rates
before it's kept. Only ledges with no other way up, or a long one, get
them. Maps with a ready-made navigation file, such as dm4 and dm6, have
none, and bots don't use them unless `sv_gravity` is 800. In a local game,
`sv_botdouble <entity> <n>` puts a bot at the start of the map's nth one,
from 0, and with `developer 1` it says how that went.

To leave the water, each game wants a wall at the swimmer's waist and open
air above it, at different heights. A bot swims up to where its own
game's check passes. Quake lets a player onto a bank up to about 28 units
above the water, Quake II 21 and Quake III 19. Bots don't try for higher
ones. `make check` tests climbs from many depths and distances through
id's own movement code for Quake II and III.

These are estimates. Waiting can happen for reasons besides ambushing, and
armor of the same color can come from different locations. The generator
adds neutral observations and caps the adjustments. Missing comparisons
leave that behavior unchanged. Movement safety checks still apply.

## Character steering

Each character has four steering and panic settings between 0 and 1 in
[QuakeBotCharacters.cpp](../WinQuake/bots/QuakeBotCharacters.cpp).
Higher `SteeringResponse` turns sooner. Higher `SteeringDamping` settles
the turn more gradually. These stay with the character when its combat
skill or career changes. The presets are experimental and independent of
the demo measurements.

Fresh damage raises panic, including damage absorbed by armor. Higher
`Composure` takes more damage to reach full panic (50 to 100 points).
Repeated hits build on the remaining panic. Higher `PanicRecovery` shortens
the time to calm down from three seconds to two after the last hit. Death
clears panic. The bot uses its own damage feedback, so environmental and
self-inflicted damage can also startle it.

At full panic the steering response frequency rises by 45% and the damping
ratio by 15%. Smaller reactions scale both increases proportionally. This
changes how fast the bot turns its movement toward a new direction. It
leaves top speed, aim, decision timing and emergency dodges alone.

To try a change for one launch, add this argument to the game command line.

```sh
-QuakeBotStyleOverride=Thresh.SteeringResponse=0.9,Thresh.SteeringDamping=0.6,Thresh.Composure=0.8,Thresh.PanicRecovery=0.7
```

Use the character's name from the roster. Quote the whole argument for
names containing spaces. Omit the name and dot to set a value for all
bots. Settings apply from left to right.

During ordinary ground movement a proportional–derivative controller
smooths changes in the requested velocity and corrects sideways drift.
Each game's movement has its own response rate. The first step and stops
take effect immediately. Dodges, jumping, swimming, wall rounding and
recovery keep their own commands. Steering also gives way near waypoints,
on the final approach to a pickup and when a bot is confined. The ledge
check runs after steering.

In `botstatus`, `steering` shows base response/damping and `panic` runs
from 0 (calm) to 1 (full panic). The two `reversals`
counts compare requests with controller outputs during the same walks.
A reversal is a turn over 120 degrees within 100 ms between commands of
at least 100 units per second. Check arrivals and confinement too. Fewer
command reversals alone cannot tell you how smoothly a bot actually moved.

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

## Getting out of loops

The bot checks its own recent ground movement on every level. If it keeps
travelling inside a small area, it gives leaving that area priority over
nearby detours. A bot at 40 health or less can still look for emergency
supplies. The bot can ask the navigator for an outward destination even
on maps with no demos. After repeated failed plans from nearly the same
position, it asks the shared scout for a connection and changes its walking
direction if the floor is clear.
On a shelf the bot can also try a simulated drop to a dry landing. It
checks the drop again as it approaches the edge.

On maps with human data, the bot can also try the end of a recorded run.
These longer runs cover 400 to 960 horizontal units in about 2.5 seconds.
Two distinct recordings must support the same start and end cells.
The bot still checks reachability during play. Only DM2, DM3, DM4 and DM6
have these hints in the shipped table. To generate hints for another map,
include its name in the list below and provide multiplayer recorder demos.

```sh
python3 WinQuake/bots/tools/demo_routes.py "/path/to/demos" --exits \
  --maps dm2 dm3 dm4 dm6 > /tmp/exits.inl
diff -u WinQuake/bots/QuakeBotExits.inl /tmp/exits.inl
```

## Accelerated self-play

Run from the repository root with the reference JSON from the automated
comparison above. Give each run a new output directory.

```sh
python3 WinQuake/bots/tools/demo_train.py --data "/path/to/id1" \
  --reference /tmp/people.json --output WinQuake/build/selfplay \
  --maps dm2 dm4 dm6 dm1 --seconds 210 --rounds 50
```

Four groups of four characters play 50 matches each. Use `--jobs 1` to run
the groups one at a time. Each group carries its careers from one match to
the next. The engine tests small changes to aggression, patience, spacing
and weapon preference against each character's own previous performance.
It scores frags minus deaths per minute relative to the lobby. A trial
lasts four three-minute periods. It must beat the baseline by a margin
that accounts for ordinary variation. Short matches still need a complete
period for learning, so the runner requires at least 190 game seconds.

The human comparisons are diagnostics. They do not determine which trials
the engine accepts. Every match has its own demos, profiles, server log
and report. The top-level `summary.json` combines the navigation counters
and human comparisons by map. A map without matching human data still
produces navigation counts. The runner uses temporary game directories
and does not carry navigation memory between games.

To play using the combined output without changing your normal careers,
use an absolute profile directory and read-only mode. The settled option
leaves unfinished trials out of play.

```sh
WinQuake/build/glquake -basedir "/path/to/Quake" \
  -QuakeBotProfileDir="$PWD/WinQuake/build/selfplay/profiles" \
  -QuakeBotProfiles=1 -QuakeBotSettled +botmatch 4 dm2 spectate
```

The build directory is disposable. Copy the `profiles` folder somewhere
permanent before cleaning the build if you want to keep the trained careers.

## Health, armor and powerups

Quake II bots seek cells for a screen or shield even without a cell
weapon. They value a short detour for three or more visible shards on
the same floor. A bot with a useful gun normally waits for a quarter
second of contact before using Quad. It can use it sooner when badly hurt.

Quake II megahealth starts wearing off after five seconds. The 20-second
respawn timer starts when a check finds no excess health left. A bot
that heard itself take a remembered megahealth revises its estimate
using its own health. For another Quake II player it budgets the full
100 points of decay. Seeing the pickup again overrides the estimate.
Quake III players start a 35-second timer on pickup.

Quake III bots weigh the armor they expect to have room for when a
timed pickup returns. With Regeneration running they can save a medkit
while safe. A visible enemy, recent damage, an unprotected burn or
health at 25 or below can make them use it immediately. A Battle Suit
or Haste can encourage a chase, but critical health still prompts retreat.

Run `make -C WinQuake check` for the combat and resource decisions.
The focused opponent tests below cover pickup clocks and shard groups.

## Controlling a map's items

From skill 2, Quake II and III bots also control the big items: armor,
megahealth, powerups and guns they lack. Quake's own bots don't change.

**Quake III bots run rounds.** Before setting out, a bot weighs what else
will be there, or nearly back, by the time it has taken the first item. It
looks up to three items and 30 seconds ahead, and counts on each later one
a little less, since someone else may get there first. A near item that
leads nowhere can lose to a farther one that starts a good round.

**Quake II bots hold the way in.** With 75 health and a fair gun, and
nothing better to fetch, a bot can wait for an item due within 20 seconds.
It steps off the item to a spot that sees an entrance to the room, watches
that, and goes back in time to take the item as it returns. If it has seen
someone come for the item before, it watches the side they came from.
Patient characters do this more. Seeing an opponent ends the wait.

Bots only know of a return if they saw the item gone or heard it taken.
With `developer 1`, the console prints `goes round` and `holds`.
[Unit tests](../WinQuake/tests/bot_control.cpp) in `make check` cover both
choices, and the mixed bot tests watch them in a match.

## Fighting for position

From skill 2, Quake II and III bots use where an opponent is, not only how
far. Quake's own bots don't change.

**They catch landings.** In those two games a player can hardly turn in the
air, so a bot with a rocket launcher works out where someone comes down, as
far as a three second jump pad flight. It holds its rocket, aimed at the
floor there, and fires so that it arrives as they do. If there's time to
reload before then, it fires one at them in the air first. Quake's players
can turn in the air, so bots don't wait for them. Nor do they wait with
either BFG, or for someone they've noticed in a Battle Suit: its wearer takes
nothing from the blast, so the rocket goes at their body.

**They push people over drops.** Beside a void, lava or slime, a rocket
or a shot from Quake III's BFG goes on the floor on the other side of an opponent from the drop, so the
blast throws them in. Where the shot already pushes them that way, the bot
fires as usual and leans toward a gun that hits hard at once. A fall onto a
floor below is no reason to do either.

**They keep back from a void** behind them in a fight, as from lava: they
don't back toward it, and don't hop where a hit could throw them in.

With `developer 1`, the console prints `catches the landing of` and `to push
it over the drop`. Run `make -C WinQuake check` for the arcs, the timing and
where the rocket goes; the mixed bot tests watch them on `q3dm17`.

## Judging a fight

At skill 2 and above, bots of all three games weigh what each gun would do
in the next two seconds, along with what they already liked about it:

- **Accuracy.** A bot counts what it fires and what lands, for each gun at
  four distances and three heights. It starts from what skill 3 bots
  usually land. A few misses change little. This is forgotten at the end
  of the level, and a Quad's extra damage isn't counted as better aim.
- **Time and ammunition.** Changing guns costs Quake II's and III's bots
  the time it takes, and a gun with two rounds left is worth two rounds.
  If the target is about to run behind something, a bot seldom changes.
- **Who it can see.** Only targets in view are judged, by how they're
  already moving.

Dodging weighs every missile the bot has noticed: one at skill 0, up to
three at skill 1 and up to six from skill 2. It tries eight ways to run and
picks the one where all of them together would do least, so it doesn't step
out of one rocket's way into another's. If running on as it was is nearly as
good, it does that.

When someone goes out of sight, the bot follows the map's walkways a
second's run ahead from where it last saw them, the way they had been
getting along. Strafing from side to side doesn't count as going anywhere.
Someone it only heard is looked for where the sound was. Guessing further
ahead, or toward items due back, was tried and missed by more.

To compare bots with and without all of this, start a match with
`-QuakeBotFightTrial=a` or `b`. That half of the bots uses it and the other
half doesn't, and dodges only the most pressing missile. Repeat with the
other letter, as the halves start in different places. In `botstatus`,
`forecasts` counts chases that began with such a guess, and `shots` shows
how many landed out of how many were fired.

## Learning opponents during a match

At skill 2 and above, bots use sightings to learn where individual
opponents tend to go. When a player disappears along a familiar route,
a bot can try to cut them off or adjust a corner shot. Recent rushing,
weaving and recognizable rocket or lightning sounds affect combat decisions.
A bot associates a sound with a player only near a recent sighting.
Quake II and III bots can take a low-health pain sound as a reason to
switch to the railgun for up to 1.5 seconds. Hearing a health or armor
pickup can end that guess early.

Quake II and III bots also read what a person there could see or hear:

| Cue | How a bot learns it | What it does |
| --- | --- | --- |
| Reloading | Hears the railgun, or Quake II's shotguns, grenade launcher or rocket launcher | Closes in with lightning, a spinning chaingun or a double-barrel shotgun until the next shot is due |
| Power screen or shield | Sees the sparks when a hit lands | Is less keen to fight, and doesn't count on one rail to finish a player with a shield |
| Quad Damage or invulnerability | Sees the glow, which is the same for both | Keeps away and won't chase, unless it has one of its own |
| Battle Suit | Sees it | Favors guns without a blast, and aims rockets at the body |
| Regeneration | Sees one of its flashes, a tenth of a second long and a second apart | Chases sooner, before the player heals |
| Off the ground | Sees a Quake II or III player in the air | Trusts its lead more, and follows the fall with other missiles as it already did with rockets |

Seeing a cue takes the bot's reaction time, counted from the first hit it
saw spark or from when the powerup first showed. A hit made while the player
was out of sight doesn't count, however briefly. It remembers power armor for
six seconds and a powerup for three. Nothing shows on an invisible player.
Haste isn't drawn on other players here, so bots aren't told about it.
Bots playing as Quake don't use these cues. With `developer 1`, the console
prints each cue as a bot notices it, apart from players in the air.

These observations age out during play and stay out of saved careers.

When the same player repeatedly takes an item near its respawn time,
bots give it extra priority and can watch the likely approach while
waiting. A recent approach can also raise interest in a major pickup.
The bot still checks travel time and can prioritize retreat.

Use `botstatus` to inspect each bot. The `intercepts` and `contests`
counters count pursuit and pickup plans. They do not establish whether
the opponent was caught or the item secured. The `heard shots` counter
counts recognized weapon sounds per listener. Multiple bots can hear
the same shot.

`make -C WinQuake check` includes the opponent test. To run the focused
tests by themselves, start from the repository root after building the engine.
On macOS, use `-Wl,-dead_strip` in place of `-Wl,--gc-sections`.

```sh
python3 -m unittest discover -s WinQuake/bots/tools
cd WinQuake
g++ -std=gnu++23 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -Ibots -Ibots/core -include CoreMinimal.h bots/tools/test_opponent.cpp \
  bots/QuakeBotPickups.cpp bots/core/CorePlatform.cpp -o build/test_opponent
build/test_opponent
```

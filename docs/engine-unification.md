# One upQuake engine for three games

**Proposed roadmap for local play.** Choose a game, map and rules from one
installation of upQuake. Preserve the existing Quake 1 experience throughout.
The first playable milestone is **a complete Quake 1 bot match on The Edge
(`q2dm1`)** using the player's own Quake and Quake II data.

## What counts as support

| Mode | Required data | Local play target |
| --- | --- | --- |
| Quake 1 | Original or 2021 Quake data | Preserve campaigns, mission packs, mods, demos, saves and bot matches |
| Q1 rules on other maps | Q1 plus the source map and its dependencies | Q1 movement, weapons and upQuake bots on supported Q2 and Q3 arenas |
| Mixed deathmatch (proposed) | Q1, Q2 and Q3 data for the full mix | One local match across all three games' arenas, with shared weapons and independent player physics |
| Quake II | Original `baseq2` alone | Base campaign with Q2 movement, weapons, enemies, objectives, unit transitions and saves |
| Quake III Arena | Original `baseq3` alone | Arena matches with Q3 movement, weapons, items, bots, scoring and tier progression |

Keep Q1 working in software, classic GL and enhanced GL. Target OpenGL first
for foreign maps and native Q2 and Q3. Explain unsupported combinations
before starting a session. Track the Q2 rerelease, expansions and third-party
game modules separately.

The later goal is **any level with any gameplay**: in single player, the player
picks Quake, Quake II or Quake III movement, weapons and HUD for whichever
level they choose. In multiplayer the server decides. [Step 8](#8-let-the-player-choose-the-gameplay)
covers it. Steps 5 and 7 leave room for it.

[Mixed deathmatch](#12-mixed-deathmatch-with-bots) goes one step further.
Players with different movement physics can fight in the same arena and
use any of the three games' weapons. Prove that locally with upQuake bots
before moving the mode to Quake III networking.

## One enhanced renderer and a classic mode for each game

**Y changes presentation during play.** Preserve the current map, player,
bots, weapons, physics, objectives, saves and individual effect settings.
Switching back must restore the same enhanced settings, including effects
the player individually disabled. Test both directions without a reload.

Keep QuakeC for Q1, the Q2 game module for its campaign and Arena's own
rules, bots and progression for standalone Q3. Cross-game matches remain
an explicit choice. Loading a Q3 map with adapted rules and playing a
native Arena match are separate tests of the same visual effects.

- Keep enhanced effects and their controls in upQuake. Map readers supply
  geometry, materials and authored lighting. Native renderers supply the
  current view, visibility and events, and retain their classic drawing
  paths. Keep the adapters outside the imported sources where possible.
- Start with water. Change swell, texture filtering, caustics, wet banks
  and refraction once in the shared renderer. Check Q1, Q2 and Q3 maps
  and standalone Arena with only its own data. Compare each classic view
  with that game's own output. Use the original surface when the host
  cannot render a material or a view.
- Use [World_PointContents](../WinQuake/world.c) for liquid boundaries.
  A Quake III visibility leaf can contain both air and liquid. Its original
  collision brushes locate the surface for impacts, wakes and damage.
- The [Arena water adapter](../WinQuake/gl_q3water.c) reads player
  positions and collision bounds from snapshots. The shared simulation
  uses the same pressure calculation for all players, even with ragdolls
  disabled. Next, pass weapon impacts and flashes to the simulation,
  cover water in portal views and audit authored fog, slime and lava.
- Audit the existing native lighting, body and weapon hooks. Move effect
  decisions out of the imported renderer and client into the host as each
  interface becomes available. Follow with shadows, mist, particles,
  marks and shells. Check that Y bypasses each effect and that native
  gameplay and progression still pass with enhancements both on and off.

## Engine boundaries

Choose the map reader and the game rules independently. For example, The
Edge under Q1 rules uses Q2 geometry and collision with Q1 player dimensions,
physics and weapons. Translate the map's entities explicitly for this mode.
Native Q2 receives its original entities.

| Shared engine services | Game or format responsibilities |
| --- | --- |
| SDL, input, audio output, timing and launcher | Startup assets, HUD, controls, settings and saves |
| Asset lookup, validation and lifetime | Archive readers, palettes, models and materials |
| Scene submission, lighting, shadows and graphics settings | Geometry decoding, authored lighting, animation and surface behavior |
| Visibility, contents, ray and swept-box queries | Q1 hulls, Q2 brushes and area portals, Q3 brushes and curved surfaces |
| Local session lifecycle and event delivery | Spawning, simulation timing, movement, weapons, AI and game state |

Keep two sides of each game apart, so that step 8 can pair them freely:

- **The level's side:** entities, movers, triggers, enemies, keys, objectives
  and unit transitions. It follows the map.
- **The player's side:** movement, player size, weapons, ammunition, damage
  dealt, view effects, HUD and sounds. It follows the chosen gameplay.

Preserve Q1's existing QuakeC path. Prototype a separate source-built shared
library for each native game that needs one, starting with Q2. Give each
library a small, versioned C interface with explicit ownership of memory,
callbacks and handles. Hide internal symbols to avoid collisions. Load only
reviewed modules shipped with upQuake. Verify the interface and packaging
on all three platforms before committing both games to it.

## 1. Build one map inspector and a regression suite

**First change.** Extract the checks in
[BotSV_MapEntityRange](../WinQuake/sv_botglue.c#L554) into a reader in the
[common build](../WinQuake/Makefile). Accept bounded reads relative to the
map's start, including inside archives. Read enough bytes for the detected
format. Validate the section directory against the map length and return
the format and entity text range without starting a server or renderer.

| Reader | Accepted header | Reference |
| --- | --- | --- |
| Q1 | Version 29, `BSP2`, `2PSB` | [upQuake BSP definitions](../WinQuake/bspfile.h) |
| Q2 | `IBSP` version 38 | [Q2 file formats](https://github.com/id-Software/Quake-2/blob/master/qcommon/qfiles.h#L202) |
| Q3 | `IBSP` version 46 | [Q3 file formats](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/qfiles.h#L290) |

- Use the inspector in both [bot map discovery paths](../WinQuake/bots/BotBridge.cpp#L1344).
  Give the menu separate results for recognized, playable, unsupported and
  malformed maps. Check translated spawn eligibility before offering a match.
- Route menu and console map requests through the inspector before
  [disconnecting or tearing down the current map](../WinQuake/host_cmd.c#L952).
  Cover level changes, restarts and save loading too. Check the renderer,
  available data and rules before committing the switch. Extend these checks
  with required map features as each format becomes playable.
  Handle unsupported versions in both [software](../WinQuake/model.c#L1361)
  and [GL](../WinQuake/gl_model.c#L1652) loaders without exiting the program.
- Add a CI job for generated fixtures on ordinary changes. Cover all five
  headers, short reads, invalid ranges, integer overflow, unknown versions
  and a map at a nonzero archive offset. Keep these tests independent of
  retail data. Extend this job with collision and translation fixtures later.

**Pass when** the menu and both builds agree on format, a rejected map
leaves a running game playable, and Q1 [smoke tests](../WinQuake/smoke.py),
demo playback and bot navigation still work. Record representative Q1
screenshots, loading times, peak memory and frame times before changing rendering.

## 2. Isolate game data and restart on rules changes

- Treat installation roots as read-only inputs. Write configs, saves, demos,
  profiles and caches under a per-user upQuake directory separated by game
  and mod. Audit [configuration writes](../WinQuake/host.c#L268) and other
  users of `com_gamedir`. Import existing Q1 settings and saves only when
  the destination is empty. Leave the originals intact. Preserve `-basedir`,
  `-game`, mod precedence and rerelease discovery.
- Extend [file lookup](../WinQuake/common.c) for Q2 PAK and Q3 PK3. Replace
  the fatal 2,048-entry PAK limit with bounded allocation after validating
  the directory. Test up to [Q2's 4,096 entries](https://github.com/id-Software/Quake-2/blob/master/qcommon/qfiles.h#L44)
  and clean rejection beyond supported limits. Normalize paths and bound
  decompression. Keep foreign lookups separate from Q1 registration checks.
- Give the launcher its own redistributable font and minimal artwork. Select
  the game before [startup](../WinQuake/host.c#L961) requests Q1's `gfx.wad`,
  palette, colormap or `quake.rc`. Extend [Host_RestartIn](../WinQuake/host_cmd.c#L131)
  to relaunch with the selected rules, data roots and validated map choice.
- When only the map source changes, stay in process. Mount foreign assets
  for that map only. Retain Q1 code, configs and model palette alongside the
  Q2 palette used for WAL textures. Release map resources on transition.

**Pass when** the launcher works without Q1 installed, read-only roots remain
unchanged after a session, and identical asset names resolve to the intended
game. Verify Q1 settings and saves survive a round trip through another game.

## 3. Prove collision without a renderer

Build a headless test executable and generated Q2 rooms before drawing The
Edge. Include a minimal Q3 brush and patch case now to test the interface.

### One world, independent queries

- Preserve Q1 trace results as a baseline. Share immutable map collision
  data between [server movement](../WinQuake/world.c) and the
  [bot workers](../WinQuake/bots/BotBridge.cpp#L479) that currently use
  copies of Q1 hulls. Supply moving brush transforms and area states as
  snapshots. Keep each world and its snapshots alive until outstanding
  queries finish. Discard stale worker results after map changes.
- Give each trace its own working storage, including visited brushes and
  patches. Remove writes to shared trace state when adapting
  [Q2 collision](https://github.com/id-Software/Quake-2/blob/master/qcommon/cmodel.c#L1115)
  and [Q3 collision](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/cm_trace.c#L235).
- Audit direct hull, leaf and node access throughout the client. Exercise
  chase and spectator cameras, particles, marks, litter, ragdolls, liquids,
  lighting and [sound occlusion](../WinQuake/snd_world.c). Compare an optional
  Q2 hull-zero adapter against native point queries before using it. Q3
  [point contents](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/cm_test.c#L214)
  must test the brushes containing the point.

### Contents and trace policy

Keep the source contents bits and choose a mask for each query. Specify these
cases in fixtures before mapping results to Q1 contents and movement flags.

| Feature | Required checks |
| --- | --- |
| Solid, window and grate | Test player, camera, projectile, sight and sound independently |
| Player clip and monster clip | Use the actor's collision mask. A bot controlling a player uses the player mask |
| Water, slime and lava | Check entry, exit, depth, damage, camera tint and sound |
| Ladder | Identify required climbs. Provide a tested Q1 route or mark the map unsupported |
| Doors, lifts and rotating brushes | Test transformed traces, moving bounds and area visibility. Q1's [rotation code](../WinQuake/world.c#L709) is conditional |

**Pass when** serial and concurrent runs agree on hit fraction, endpoint,
normal, contents and start/all-solid flags for the same inputs. Include
stairs, corners, liquid boundaries, moving brushes and a map switch with
workers active. Check known expected results as well as agreement between
consumers. Run a thread sanitizer build where supported.

## 4. Play The Edge under Q1 rules

1. Inventory `q2dm1` and a second arena, initially `q2dm2`, from a local
   installation. Report contents, entity classes, flags, movers and missing
   assets. Resolve unsupported required features before enabling each map.
2. Decode faces, WAL textures, RGB lightmaps, inline models, visibility and
   area portals. Verify authored lighting, animated surfaces and water
   boundaries before applying enhanced lighting.
3. Translate entities through an allowlist before [QuakeC dispatch](../WinQuake/pr_edict.c#L1026).
   Define keys, flags, origin adjustments, bounds, target links and inline
   model references per class. Include worldspawn, starts, pickups, movers,
   triggers and teleporters. Never dispatch by a matching foreign classname
   alone. Report skipped decorations and reject missing required behavior.
4. Test centered [Q2 pickups](https://github.com/id-Software/Quake-2/blob/master/game/g_items.c#L862)
   against the active Q1 game code. Verify placement near walls and after
   dropping to the floor. Use the [bundled QuakeWorld code](../qw-qc/items.qc#L298)
   as a reference and verify actual pickup bounds in play. Document weapon substitutions.
5. Generate [bot routes](../WinQuake/bots/QuakeBotRoster.cpp) with Q1 player
   dimensions. Namespace [prebuilt navigation files](../WinQuake/bots/QuakeBotNavigation.cpp#L240)
   by source game and rules, retaining the legacy path for Q1 maps. Preserve
   the existing BSP, graph and movement hashes for learned routes. Include
   the translation revision when it changes traversal.

**Pass when** a player and bots can fight, reach major items, use lifts,
enter and leave water, respawn and finish a frag-limit match on both maps.
Verify a return to Q1 restores its palette, sounds and navigation. Keep
mixed matches local and preserve ordinary Q1 sessions.

## 5. Run native Quake II

Reuse the Q2 renderer and collision tests. Connect the original
[game interface](https://github.com/id-Software/Quake-2/blob/master/game/g_main.c#L104)
to local input, simulation, scene and sound output. Start with `base1`.
Verify Q2 movement, enemy AI, MD2 animation, weapon timing, effects,
inventory, objectives, keys, HUD and death.

Route damage, pickups, keys and player movement through the module interface
instead of letting level code reach into the Q2 player. Step 8 depends on it.

Use versioned, explicitly sized save fields and stable identifiers for
callbacks and monster moves. Replace the original
[binary-relative offsets](https://github.com/id-Software/Quake-2/blob/master/game/g_save.c#L253).
Test a save made with an active mover and a thinking monster across rebuilds.
Report missing identifiers or incompatible versions before replacing live state.

**First part done:** the campaign plays in `glquake` with id's own game code.
It's a separate library, [q2game.c](../WinQuake/q2game.c), behind the versioned
interface in [q2game.h](../WinQuake/q2game.h). The engine's side is
[sv_q2native.c](../WinQuake/sv_q2native.c), and
[cl_q2native.c](../WinQuake/cl_q2native.c) draws it. The library owns the
player, damage, pickups and keys. Its entities are drawn directly, not sent as
Quake's, so there are no demos or remote players.

[Saves](../WinQuake/q2save.c) name every field, callback, monster move and item,
and are checked whole before the running game is touched: the file's sum, each
level against its map as installed, and what the game's code can't do without.
Models, sounds and pictures are matched by name, so a build that numbers them
differently still loads them. An optimized build's saves have loaded in a
sanitizer build. [Tests](../WinQuake/tests/native_smoke.py)
cover a fight, a level change and revisit, death, restart, refused saves, and
playing and saving briefly on all 39 levels.

**Second part done:** [films](../WinQuake/q2_film.c), music, powerup shells and
the ending play. `glquake` starts from `baseq2` alone, making
[stand-ins](../WinQuake/standin.c) for what the engine wants of Quake's: menu
pictures from Quake II's own, and game code that does nothing.

`native_smoke.py --walk` goes through every way out of every level: it stands
the player at each exit and lets the game change level, with the films, unit
changes and revisits. All work. Only `boss1` to `boss2` is changed by command,
as both bosses have to die first.

[A second test](../WinQuake/tests/quake2_alone_smoke.py) starts from a small
generated `baseq2`, with no Quake there. The
[package check](../.github/check-package-gameplay.py) runs it, so the next
package builds will test this on Linux, Windows and macOS. It has passed only on
Linux so far.

Still to do: those package runs, and a person playing the campaign through.

| Level | Outstanding issue |
| --- | --- |
| All | Fights, puzzles and keys haven't been played in full. Tests move the player to each exit |
| `boss1` | Its exit hasn't been opened by killing both bosses |
| `boss2` | The ending has been reached by its button, not by killing the Makron |

**Pass when** a packaged build runs from `baseq2` alone, loads a compatible
save from another build, handles unit transitions and revisits, and completes
the base campaign. Record outstanding issues per map.

## 6. Play Q3 arenas under Q1 rules

Load indexed triangles, curved patches, visibility clusters, lightmaps and
light grids. Support sky, transparency, scrolling and emissive materials used
by the test maps. Report missing shader stages. Compare the drawn curves
against [patch collision](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/cm_patch.c).

Start with `q3dm17`. Resolve each [jump pad's target](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_trigger.c#L148)
and compute the required launch velocity under Q1 gravity. Translate direction
and speed using the active Q1 trigger semantics. Check the actual landing,
including off-center starts. Add directed jump links for upQuake bots, then
test missed launches, void deaths and respawns. Use `q3dm6` for indoor
visibility, multi-level routes and curved surfaces.

**Done:** Quake III's arenas play in `glquake` with Quake's rules and bots.
[map_quake3.c](../WinQuake/map_quake3.c) converts a map,
[q3_shader.c](../WinQuake/q3_shader.c) reads its materials and
[gl_quake3.c](../WinQuake/gl_quake3.c) draws it. All 36 maps in the test
installation convert, and `mapinfo` reports what each loses.

- **Curves:** on every solid curve in those maps, what's drawn is within 16
  units of what's solid. That is as near as Quake III's own collision comes.
- **Jump pads:** a pad's speed carries a player from its middle to its target
  under Quake's gravity. Quake's air control cancelled throws when a player held
  forward, so a thrown player has Quake III's until they land. On both test
  maps, throws from the middle reach their targets, and so do nearly all from
  16 units off it. One start on `q3dm6` catches on the ledge above.
- **Bots:** routes include the pads: 11 of 13 on `q3dm17` and all 3 on `q3dm6`.
  The other two throw straight up or catch a player in mid-flight.
- **Matches:** matches run to a frag limit on `q3dm17` and to a time limit on
  `q3dm6`, and the next arena follows. Deaths in the void and respawns work.

[Generated maps](../WinQuake/tests/map_quake3.c) check the converter, damaged
files included, in `make check`. Given real maps, the same program compares
their curves. [The game test](../WinQuake/tests/quake3_smoke.py) covers pads,
the void, waves in the Q3DM12 channel, shallow lava damage in Q3DM7,
whole matches and the rotation below, with and without bots.

Not played: the maps' sounds and music, and items with no like in Quake. A person
hasn't played a whole match against the bots yet, and it has run only on Linux.

**Pass when** both maps support complete local matches. Rotate Q1 → Q2 → Q3
→ Q1 maps under Q1 rules in one process without stale assets, lighting,
collision, trigger state or routes.

## 7. Run native Quake III Arena

Integrate the [game](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_main.c#L186),
[client game](https://github.com/id-Software/Quake-III-Arena/blob/master/code/cgame/cg_main.c#L41)
and UI through reviewed source builds. Audit all native calls and callbacks
for pointer truncation. Use pointer-sized values for native addresses and
explicit widths for serialized fields. Test 64-bit argument round trips.

Add MD3 attachments and animation, Q3 movement, weapon timing, item rules,
scoreboards and tier progression. Use Q3 botlib and its
[Area Awareness System files](https://github.com/id-Software/Quake-III-Arena/blob/master/code/botlib/be_aas_file.c#L334)
for native bots. Reserve upQuake navigation for Q1 rules. Report missing
or incompatible `.aas` files before offering a bot match.

**Done:** `glquake` plays Quake III Arena by itself, from `baseq3` alone. See
[Quake III Arena by itself](console.md#quake-iii-arena-by-itself).

It runs id's own engine, not upQuake's: the client, server, renderer and botlib
are one library, and the game, client game and menus are three more. That keeps
MD3 animation, movement, weapon timing, items, scoreboards and tiers exactly as
id wrote them. Of upQuake's enhancements it has the
[lighting](#9-unify-lighting-across-q1-q2-and-q3) and the
[bodies](#10-bring-upquake-enhancements-to-q2-and-q3). The interface
is [q3game.h](../WinQuake/q3game.h). upQuake's side is
[q3native.c](../WinQuake/q3native.c): the window, input, sound, files and
launcher. The source's revision, licences and every change are in
[README.quake](../WinQuake/thirdparty/quake3/README.quake).

- **Addresses:** calls between the engine and modules carry pointer-sized
  values. [A test](../WinQuake/tests/quake3_calls.py) makes all 360 calls the
  modules can, with values that a 32-bit argument would cut. It runs in
  `make check`.
- **Matches:** [the game test](../WinQuake/tests/quake3_native_smoke.py) plays
  bots to the end of a free-for-all, tournament, team and capture-the-flag
  match. It covers a tied match's overtime, a flag brought home, an arena won
  and still won after a restart, and the return to the launcher.
- **Maps:** bots have played for a few seconds on each of the installation's
  other arenas, under the address and undefined-behavior sanitizers.
- **Bot files:** a missing, damaged or mismatched `.aas` file is explained before
  a match, and bots are refused.

The [package check](../.github/check-package-gameplay.py) loads the four
libraries and starts them from a nearly empty `baseq3`, since there's no free
Quake III data. A Linux package made by hand passed the whole game test. The
workflows' own builds haven't run with this yet.

Still to do: those builds, Windows and macOS included, and a person playing it through
with a mouse, a controller and sound.

**Pass when** a packaged build starts with `baseq3` alone. Complete local
free-for-all, tournament, team and capture-the-flag matches. Test overtime,
bot objectives, saved tier progress and returning to the launcher.

## 8. Let the player choose the gameplay

Add a **Gameplay** choice beside the level in single player:

- **Authentic** (default): each level plays as its own game. In a rotation that
  mixes games, movement, weapons and HUD change with the level.
- **Quake**, **Quake II** or **Quake III**: that gameplay on every level.

Offer only combinations whose data is installed and whose translation is
tested, and say why others are unavailable. Save the choice with the game and
change it only between levels.

| Levels | Under another game's gameplay | Main work |
| --- | --- | --- |
| Arenas from any game | Matches against bots | Item and weapon tables, movement-specific bot routes. Steps 4 and 6 supply the Q1 column |
| Q1 campaign | Q2 or Q3 player against Q1 monsters | Connect QuakeC damage, pickups, keys and runes to the chosen player |
| Q2 campaign | Q1 or Q3 player against Q2 monsters | Connect the Q2 module the same way. Keep its inventory for keys and objectives |

- Port id's released GPL code for each player instead of imitating it, so
  that timing, speeds and damage match. Take models, sounds and HUD art from
  the player's own installation.

| Gameplay | Movement | Weapons and damage | HUD |
| --- | --- | --- | --- |
| Quake | Existing [player physics](../WinQuake/sv_user.c) | The installed game's QuakeC | Existing [status bar](../WinQuake/sbar.c) |
| Quake II | [pmove.c](https://github.com/id-Software/Quake-2/blob/master/qcommon/pmove.c) | [p_weapon.c](https://github.com/id-Software/Quake-2/blob/master/game/p_weapon.c), [g_weapon.c](https://github.com/id-Software/Quake-2/blob/master/game/g_weapon.c) and [g_combat.c](https://github.com/id-Software/Quake-2/blob/master/game/g_combat.c) | [p_hud.c](https://github.com/id-Software/Quake-2/blob/master/game/p_hud.c) |
| Quake III | [bg_pmove.c](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/bg_pmove.c) | [g_weapon.c](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_weapon.c), [g_missile.c](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_missile.c) and [g_combat.c](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_combat.c) | [cg_draw.c](https://github.com/id-Software/Quake-III-Arena/blob/master/code/cgame/cg_draw.c) |

- Define one table per pairing for weapons, ammunition, armor, health and
  powerups. Extend the [pickup substitutions](console.md) from step 4.
- Keep every weapon's damage as id made it, in every pairing. Q3 weapons were
  never tuned against monsters, so test the balance in play.
- Check each level's required jumps, ladders, crouch spaces and swims against
  the chosen movement. Provide a tested route or refuse the pairing.
- Keep keys, objectives and messages visible in every HUD. Q3's has no place
  for keys, so add one.
- Under Authentic, start each level with its own game's normal loadout when
  the game changes. Carry weapons and health over only within one game.
- For multiplayer, let the server choose from the same list. Announce the
  gameplay when a client joins and at each level change, and refuse a client
  that lacks its data. Ignore the client's own choice.

Start with Q2 gameplay on The Edge, then Q1 gameplay on `base1`, then Q2
gameplay on `e1m1`. Add Q3 gameplay to arenas before either campaign.

**First two parts done:** Q2 gameplay on Q2 maps and on Q1 maps in `glquake`,
chosen with `gameplay` or in the Single Player and Bot Match menus. Authentic
is the default. It has all of Q2's weapons,
held powerups, power armor, player models and saves. On Q1 maps, one table in
[gameplay.c](../WinQuake/gameplay.c) pairs Quake's pickups with Q2's, and
QuakeC keeps the level, monsters, keys and runes. An automatic player has
finished `e1m1`; nobody has played the campaign through. [The console guide](console.md#quake-iis-gameplay) lists the limits.

**Third part done:** Q1 gameplay in Q2's campaign. `gameplay quake` puts Q1's
player, weapons, sounds and status bar in Q2's own game, which keeps the
enemies, keys, objectives and saves. The pairing is in
[q2quake.c](../WinQuake/q2quake.c). An automatic player has gone through every way
out of every level; nobody has played it through.

**Fourth part done:** Q3 gameplay in the arenas of all three games, and as
Authentic in Q3's own. id's `bg_pmove.c` runs unchanged in the library
`q3player`, and one table in [gameplay.c](../WinQuake/gameplay.c) pairs the other
games' pickups with Q3's. A test collects each kind of pickup, saves, loads and
fights bots on maps of all three games, uses every jump pad on `q3dm6` and
`q3dm17`, and plays a Q1, a Q2, a Q3 and a Q1 map in turn under Authentic. A
change of game begins a level with that game's loadout. A server announces its
gameplay, and refuses a client without the files.
[The console guide](console.md#quake-iiis-gameplay) lists the limits.

**Fifth part done:** Q3 gameplay in both campaigns. In Q1's, QuakeC keeps the
level and the monsters. In Q2's, Q2's own game does, with Q3's player in
[q2quake3.c](../WinQuake/q2quake3.c). Both use the pairing table the arenas do
and keep Q3's original weapon damage. Every level of both has been played a little, saved
and loaded, and every exit taken but the one to Q1's `end`. Q3's player was
compared with Q2's in crawl spaces, on ladders and in currents, and a test keeps
one of each. An automatic player has finished `e1m1`; nobody has played either
campaign through.
[The console guide](console.md#quake-iiis-gameplay) lists the limits.

**Sixth part done:** Q2 gameplay in Quake's two mission packs, in the 1997 and
rerelease editions. Each pack has a short table of its own in
[gameplay.c](../WinQuake/gameplay.c), looked in before Quake's.
[sv_quake2.c](../WinQuake/sv_quake2.c) writes what the player has in the item bits
and ammo fields each pack's QuakeC reads, obeys the gravity it sets, and lets
gremlins steal. A test in both editions collects the packs' pickups, saves, loads,
changes level, begins an episode and is robbed. Every level has loaded and
restored a save, every exit has been taken, and both endings have played. Nobody
has played either through. Q3 gameplay in the packs isn't offered, and the menu
says so. [The console guide](console.md#in-the-mission-packs) has the tables.

**Seventh part done:** upQuake's bots play the chosen game on every map it's
offered on, with its movement, weapons, pickups and looks. A bot is a player like
any other to [sv_quake2.c](../WinQuake/sv_quake2.c) and
[sv_quake3.c](../WinQuake/sv_quake3.c), and sends them ordinary input. What it makes
of each game's weapons is in one table each in
[QuakeBotArms.cpp](../WinQuake/bots/QuakeBotArms.cpp). They don't rocket jump or throw
Q2's hand grenades. Tests check which game's weapons they carry on maps of all
three games and in the mission packs.

**Later idea, not started:** A choice between upQuake's bots and Quake III's own.

It's ported from id's [Quake 2 source](https://github.com/id-Software/Quake-2/tree/372afde46e7defc9dd2d719a1732b8ace1fa096e)
at revision `372afde`, under GPL version 2 or later:

| upQuake | From |
| --- | --- |
| [q2_pmove.c](../WinQuake/q2_pmove.c) | `qcommon/pmove.c` |
| [sv_quake2.c](../WinQuake/sv_quake2.c) | `game/p_weapon.c`, `g_weapon.c`, `g_combat.c`, `g_items.c`, `p_view.c` and `p_client.c` |
| [cl_quake2.c](../WinQuake/cl_quake2.c) | `client/cl_scrn.c`, `client/cl_fx.c`, `game/p_view.c` and `g_spawn.c` |

Q3's is from id's [Quake III Arena source](https://github.com/id-Software/Quake-III-Arena/tree/dbe4ddb10315479fc00086f08e25d968b4b43c49)
at revision `dbe4ddb`, under GPL version 2 or later:

| upQuake | From |
| --- | --- |
| [q3player.c](../WinQuake/q3player.c) | Runs `game/bg_pmove.c`, `bg_slidemove.c` and `bg_misc.c`, unchanged |
| [sv_quake3.c](../WinQuake/sv_quake3.c) | `game/g_weapon.c`, `g_missile.c`, `g_combat.c`, `g_items.c` and `g_active.c` |
| [q2quake3.c](../WinQuake/q2quake3.c) | The same, for Q2's campaign |
| [cl_quake3.c](../WinQuake/cl_quake3.c) | `cgame/cg_draw.c`, `cg_view.c`, `cg_weapons.c`, `cg_localents.c` and `cg_playerstate.c` |
| [gl_q3model.c](../WinQuake/gl_q3model.c) | `renderer/tr_model.c`, `tr_mesh.c`, `cgame/cg_players.c`, `cg_weapons.c` and `cg_ents.c` |

**Pass when** each offered pairing completes its test level, a save restores
the same gameplay, and Authentic behaves exactly as each game does alone.
Rotate Q1 → Q2 → Q3 → Q1 levels under Authentic without stale weapons, HUD,
movement or sounds.

## Bring graphics improvements back to Q1 throughout

Run these experiments alongside the relevant loader work. Keep independent
toggles in enhanced GL and compare the same camera paths with classic GL.

| Experiment | Q1 check |
| --- | --- |
| Q2 RGB lighting and flowing surfaces | Check animated panels in E2M1 and test a map with a `.lit` file for color and fullbright changes |
| Q3 light grid interpolation | Blend samples from [our model lighting](../WinQuake/gl_enhance.c) as a monster crosses a doorway. Check for light leaking through walls |
| Q3 material stages and local fog | Test moving teleporter layers and bounded mist above a pool in DM3. Keep nearby rooms clear and opponents readable |

**Done:** Each has its own setting, and `r_enhanced 0` turns them all off.

- `.lit` color, fullbrights and E2M1's lit panels were already in. No Quake or
  mission pack map tried has flowing faces or currents, so flow wasn't brought
  back. Q2's own flowing faces are still drawn still.
- `r_modelblend`: a model's light goes smoothly from one sample to the next. The
  samples are taken where the model has been, not on a grid as Q3's are, so none
  comes from behind a wall.
- `r_teleportlayers`: two more turning swirls over a teleporter's own.
- `r_poolmist`: mist bounded by the pool under it, in
  [gl_mist.c](../WinQuake/gl_mist.c). It never hides more than 42% of what's
  behind it.

Use [matched views](../WinQuake/tests/lighting_baseline.py) of all three
games' maps from before and after a change,
[lighting checks](../WinQuake/tests/lighting_smoke.py), the
[flash checks](../WinQuake/tests/flash_smoke.py), the
[lamp shadow checks](../WinQuake/tests/lamp_smoke.py), the
[environment checks](../WinQuake/tests/environment_smoke.py), the
[weapon effect checks](../WinQuake/tests/weapon_effects_smoke.py) and the
[benchmark](../WinQuake/benchmark.py). Compare image quality in motion,
frame time, memory and load time. Keep decorative geometry separate from
gameplay collision and preserve the original look with enhancements off.

## 9. Unify lighting across Q1, Q2 and Q3

**Done, except for timings on other machines.** Use [upQuake's enhanced lighting](../WinQuake/gl_enhance.c)
as the shared foundation. Keep each map's authored lightmaps and materials.
Build the lighting interface before porting the remaining graphics effects.
Ragdolls and living rigs can proceed in parallel.

1. **Separate map input from rendering.** Have each loader describe the
   world's static lighting, animated lights, sky and emissive surfaces to
   one lighting system. Start with Q1 lightmaps, `.lit` colors and lightstyles.
   Keep the Q1 software renderer working throughout.
   **Done for lightmaps, `.lit` colors and lightstyles:** the loaders fill in
   [one description](../WinQuake/maplight.h), and both renderers, the enhanced
   light and the bots read it. Q2's lightmaps already arrive through it. Q2's
   sky, emissive surfaces and light entities do too, and so do Q3's, with its
   sun. Q1's lamps, sky and glowing walls have no list in the map. The
   [enhanced bake](../WinQuake/gl_enhance.c) works them out from its entities
   and pictures, and is the only thing that needs them.
2. **Bring in Q2.** Read RGB lightmaps and surface emission. Check that
   adding bounce and dynamic lights doesn't count baked light twice.
   [The loader](../WinQuake/map_quake2.c) lists the lamps, glowing faces
   and sky that lit the map. The [enhanced bake](../WinQuake/gl_enhance.c)
   uses them for Q2 walls and Q1 and Q2 models, including light from lava,
   slime and reflections. Q3 models use the visible lamps to estimate how
   much of the original light comes from each direction.
   The bake scales toward the map's average brightness within a limited
   range. `r_bakedquake2` sets how much original light stays in the mix, and
   where that is darker the new light is held back, as on Q1 and Q3 maps
   ([dark_smoke.py](../WinQuake/tests/dark_smoke.py)).
   Maps without lamp data keep their original lightmaps.
3. **Bring in Q3.** Read light grids and shader stages, including animated,
   emissive and transparent materials. Combine directional sampling from
   nearby probes with `r_modelblend` over time. Reject samples across walls.
   Use the same queries for players, monsters, weapons and ragdolls.
   **Done for the light grid:** [every model on a Q3 map](../WinQuake/gl_lightgrid.c)
   takes its direction and color, Q3's own always and by id's formula, Q1's
   and Q2's with enhanced lighting on. That also leaves out samples behind
   walls. Q3 players receive lamp shadows on Q1 maps, and with
   enhanced lighting take the direction of their light from the bake there and on
   Q2 maps. In the original look it still comes from a fixed direction.
   The [enhanced bake](../WinQuake/gl_quake3bake.c) now runs in the
   background for walls, curves and vertex-lit map geometry. It preserves
   the original lightmap layout so existing shader stages can use the new
   light. It also keeps the original's spread from dark to bright, or bounced
   light and soft shadows fill in the dark and look washed out. Light on walls
   goes to twice their own color, as in id's renderer; on map models lit by
   their corners it stops at their own. When the source images for glowing materials are missing, the
   bake estimates their strength and hue from the saved lightmaps.
   `r_bakedquake3` sets how much original light stays in the mix. Glowing
   surfaces and surfaces with overlapping lightmap regions keep their
   original light.
   The bake also works out a new light grid, in the layout of the map's own,
   for every game's players, monsters and items. Places where the map's grid
   has light and the bake finds almost none keep the original. Bots still
   see by the map's own grid, so the setting doesn't change how they play.
   Lamps that blink, flicker or fade take the light they cast with them
   (`r_lamppulse`). Their materials' stages say how, and up to eight different
   rhythms a map are told apart. Each gets a light style past Quake's own, which
   the walls, models, lamp shadows and water follow. Only surfaces in view are
   worked out again. A lamp whose color changes keeps its average color, and
   the glowing surfaces themselves keep the map's light.
4. **Share lights and shadows.** Route muzzle flashes, projectiles,
   explosions and moving lights through one interface regardless of gameplay.
   Apply dynamic and contact shadows, bounce, sunlight and sky lighting
   consistently across world surfaces and models.
   **Done for flashes and their bounce, contact shadows, lamps and the sun:** muzzle flashes, projectiles and
   explosions of all three games use one list of lights. With enhanced
   lighting on, they [cast shadows](../WinQuake/gl_shadow.c) on Q2 and Q3 maps
   as on Q1's, keep their own color, and don't light models through walls. The
   shooter doesn't block their own light. Contact shadows run on every map.
   Moving objects cast shadows from lamps and sunlight. Q1 and Q2 use
   the bake. On Q3 maps the renderer estimates the blocked lamp's share
   of the compiled lightmap and uses the light grid to preserve ambient light
   ([lamp checks](../WinQuake/tests/lamp_smoke.py)).
   Those shadows fall on players, monsters and items too, whichever game they
   come from, and a model can shade itself. Only the light a model gets from
   one side is taken off. What reaches it from all round stays. The gun in
   hand isn't shaded, and neither are spent shells and other litter.
   Flashes, rockets and explosions
   [bounce off the walls](../WinQuake/gl_bounce.c) on Q2 and Q3 maps as on
   Q1's, in the walls' own colors, onto the map and the models in it. What
   each place can see is computed during the bake on Q1 and Q2 maps and
   [in the background](../WinQuake/gl_bouncemap.c) on Q3 maps.
   Q3's items, and its players that aren't on rigs, cast too, on every game's
   maps, and so do its rockets and grenades. Plasma and the BFG's ball are only
   light, and cast none. Four flashes and up to eight lamps at a time have
   shadows. On Q2 maps those four flashes look somewhat brighter than lights
   without, and one inside a lamp's shadow is dimmed along with it.
5. **Light the environment.** Connect water, lava, caustics, underwater
   lighting, sun shafts and pool mist. Respect authored fog volumes on Q3
   maps and keep effects bounded by the rooms and liquids they belong to.
   **Done, except as below:** Q3 maps' own
   [fog volumes](../WinQuake/gl_fogvol.c) are drawn, in Classic too, since
   they're part of the map (`r_fogvolumes`). They fade what's in them whichever
   game it's from. Q3's sun has shafts where the sky lets it in, but not inside
   that fog. Q2 maps with emissive sky faces use a fixed sun direction
   and derive the light's color and intensity from those faces. Pool mist
   lies over Q2's and Q3's water and slime, and never in authored fog. On Q3
   maps its light follows the walls' as that fades in and as lamps pulse. Q2's
   liquids already had the enhanced surfaces, caustics and view from inside. On Q3 maps,
   caustics fall on what's inside a brush of water, and the view from inside
   takes that water's own color. Lamps, flashes and the lightning gun's pulse
   [light the inside of water](../WinQuake/gl_waterlight.c) on Q2 and Q3 maps
   too. Q2 uses the bake and Q3 traces lamps in the background
   ([environment checks](../WinQuake/tests/environment_smoke.py)).
   Q3 maps' water and slime have the enhanced surface too, with refraction,
   waves, foam, wet edges and the light inside the water seen from above. The
   [map converter](../WinQuake/map_quake3.c) writes their tops as Quake faces,
   and each one's color comes from [its own shader](../WinQuake/gl_quake3.c).
   With `r_liquids 0` or `r_enhanced 0` they're drawn by that shader, as before.
   Q3 maps' lava has the enhanced surface as well, except in authored fog. The
   light along the lightning beam works on every map and turns a deeper blue
   with Quad Damage. Lamps have [a faint glow](../WinQuake/gl_flare.c) (`r_lightflares`):
   Q3 maps' own flares, Q2's glowing faces, and Q1's fires and lit panels.
6. **Integrate native Q3.** Connect its separate renderer to the same
   lighting interface. Verify it with `baseq3` alone, independently of Q3
   arenas loaded by upQuake.
   **Done for the walls, vertex-lit geometry and light grid.** The library asks
   the program to light its map again ([gl_q3relight.c](../WinQuake/gl_q3relight.c)),
   which runs the same bake in the background and hands back lightmaps, corner
   colors and a grid in the layout of the map's own. The library fades them in.
   The switch is in Quake III's own Game Options. On four maps the new light
   came 1.5 to 5 seconds after it was asked for
   ([native checks](../WinQuake/tests/quake3_native_smoke.py)). Curves lit by
   their corners are relit too, and lamps that pulse take their light with them
   (`r_lamppulse`). Mirrors, portals, fog and flares there are id's own.
   For water the [Arena adapter](../WinQuake/q3video.c) passes visible
   planar surface numbers and the main view to the host. The host uses
   the converted map and the same [liquid renderer](../WinQuake/gl_liquid.c)
   as Q1 and Q2. Arena draws its original surfaces until the map is ready,
   in classic mode and when enhanced liquids are disabled. Shadows from
   flashes, their bounce, mist and lit particles still need integration.

**Bring the gains back to Q1.** Test Q2-style colored emission and flowing
surfaces and Q3-style directional probes, layered materials, local fog,
flares and portal reflections on original Q1 assets. Use existing texture
and entity information where possible. Leave surfaces unchanged when the
map gives no reliable indication of flow or reflection. Check that dynamic
lights affect fog, water and particles consistently.

Colored emission, layered teleporters, pool mist and the views teleporters
show were already in for Q1, and flares are now. Q1 maps give no sign of which
surfaces flow, beyond the currents in its liquids, so none are made to.

### Lighting modes and graphics presets

Keep three lighting modes. Graphics presets select a starting mode and
effect settings across the renderer.

| Mode | Lighting |
| --- | --- |
| Classic | Each game's original lighting, with shared enhancements off |
| Enhanced | Authored lighting plus selected upQuake effects |
| Advanced | Full shared lighting, dynamic shadows, indirect light and atmosphere |

Use **Classic** to bypass optional enhancements, **Balanced** for Enhanced
lighting at modest cost and **Full** for Advanced lighting. Show **Custom**
when the user changes individual settings. The master switch (`r_enhanced`)
must restore the classic appearance without erasing the user's settings.
Keep each game's authored lighting, fog and material animation in Classic.

### Independent controls for steps 9 and 10

Give each optional effect its own menu and console control wherever supported,
including native Q3. Save choices between sessions. Apply changes immediately
where possible and indicate when a rebake or reload is needed. Explain missing
features and dependencies. Disabling a parent effect must preserve child
settings. Apply the same rules to ragdolls, living rigs, particles, debris and
environmental interactions. Visual settings must never change gameplay,
collision or bot decisions.

Reuse existing controls and ranges. Names for new controls are proposals.

| Effect | Existing upQuake control |
| --- | --- |
| Enhanced lighting, automatic color, emissive surfaces | `r_enhancedlighting`, `r_lamphue`, `r_glowlights` |
| Smooth model lighting, dynamic shadows | `r_modelblend`, `r_dynshadows` |
| Pool mist, teleporter layers | `r_poolmist`, `r_teleportlayers` |

| Proposed control | What it became |
| --- | --- |
| `r_lightflares` | Added, 0–2 |
| `r_lightprobes` | `r_modellight` |
| `r_indirectlight` | `r_bounce` and `r_flashbounce` |
| `r_volumetricfog` | `r_fogvolumes` and `r_sunshafts` |
| `r_materiallayers` | `r_teleportlayers` |
| `r_reflections` | Added, 0–2, for Q3's [mirrors and portals](../WinQuake/gl_portal.c). Water's are part of `r_liquids`. |
| `r_flowing` | Not needed, as above |

The **Graphics preset** row has Classic, Balanced, Full and Custom. Classic
only turns `r_enhanced` off, so the player's settings come back after it.

**Y** (`toggleenhanced`) turns the master switch in every game, native Q3
included, to compare the enhancements with id's look at any time. No
game's own config uses Y. On seven maps from all three games, the look after a toggle matches one that was classic from the start
([checks](../WinQuake/tests/classic_smoke.py)).

**Control checks.** Toggle each effect separately through both interfaces.
Verify that the menu and console agree, Custom survives a restart and cycling
the master switch restores the same settings. Repeat on each supported
renderer and with unmodified game data.

**Pass when** matched camera runs on Q1, Q2 and Q3 maps preserve the
classic appearance with enhancements off. Check animated lights, doorway
transitions, shadowing and fog boundaries in motion. Fire the same weapon
on maps from all three games and check that its light follows the shot.
Rotate Q1 → Q2 → Q3 → Q1 without stale lights, probes or shadows. Compare
frame time, memory and map load time across modes and report native Q3
results separately.

## 10. Bring upQuake enhancements to Q2 and Q3

**Done.** Quake II's player, bots and campaign monsters fall as
ragdolls, react to hits and stay on living rigs, and so do Quake III's player
and bots, in upQuake and in native Q3. Marks, shells and the other effects work
on all three games' maps.
Track the player model, the map and the renderer separately.
Quake's player on a Q3 map can use a Quake rig. That doesn't give Sarge a
rig. Native Q3 runs its own renderer and game modules, so test it separately
from Q3 gameplay in upQuake.

1. **Q2 bodies.**
   - **Players and bots: done.** The MD2 body gets an
     [automatic rig](../WinQuake/gl_autorig.c), with its gun as a separate
     piece. It falls from the pose last shown, with the speed and hit that killed
     it, on Q1, Q2 and Q3 maps and in the campaign. The original death animation
     plays when `cl_ragdolls` or `r_enhanced` is off.
     [Tests](../WinQuake/tests/ragdoll_smoke.py) cover death, gibbing, respawn
     and body removal, and compare the player's game state with ragdolls on and off.
   - **Q3 maps** have no faces that say what's solid. Bodies there land on a mesh
     made from [the collision brushes and curves](../WinQuake/collide_patch.c),
     which also stops Quake's own bodies falling through the floor.
   - **Movers.** Doors, lifts and fans carry and push bodies as they slide and
     turn, including the campaign's rotating doors.
   - **Campaign monsters: done.** `Killed` reports what each monster's own `die`
     did (`DieTold` in [q2game.c](../WinQuake/q2game.c)), so id's gib limits
     stand. A body gives way when a medic raises it or the game removes it. Only
     soldiers drop a gun, as the others' are built in. These keep id's own
     deaths: flyers and floaters, which explode, the supertank, hornet, Jorg and
     Makron, whose deaths are scripted, and prisoners on a cross.
   - Bodies get no push from Quake II weapons once they're down, short of gibbing.
2. **Q3 bodies.**
   - **Players and bots: done**, with Q3's gameplay on Q1, Q2 and Q3 arenas and
     in both campaigns. [gl_q3model.c](../WinQuake/gl_q3model.c) joins the MD3
     legs, torso and head at their tags into one mesh, in 30 poses, and the
     automatic rig is worked out from those. A body starts from the pose last
     shown, with the speed and hit that killed it, and is drawn with Q3's own
     shaders and light. The gun falls from the hand as a separate piece.
     [Tests](../WinQuake/tests/ragdoll_smoke.py) cover the same cases as Q2's.
   - Shots leave no wounds on these bodies, as wounds are painted on a skin and
     theirs is a shader. Team games show Quake's body, and its ragdoll.
   - Four bodies in view added about 0.3 ms a frame on the development machine.
   - **Native Q3: done.** Every player model falls, bursts, reacts and stands on
     a living rig. [gl_q3bodies.c](../WinQuake/gl_q3bodies.c) runs
     [gl_ragdoll.c](../WinQuake/gl_ragdoll.c) on the map that its lighting reads
     and on shapes made from the MD3s it's handed.
     [q3bodies.h](../WinQuake/q3bodies.h) is what passes between them. id's game
     tells of hits, deaths, blasts and bodies that make way for a respawn
     ([g_bodies.c](../WinQuake/thirdparty/quake3/game/g_bodies.c)). Its client
     game gives everyone's pose and gets back who's drawn how
     ([cg_bodies.c](../WinQuake/thirdparty/quake3/cgame/cg_bodies.c)). Its
     renderer draws them with their own skins, team colors, power-up shells and
     light, in mirrors too
     ([tr_body.c](../WinQuake/thirdparty/quake3/renderer/tr_body.c)). Nothing goes back
     to id's game, so hits, damage and bots don't change. Until the map has been
     read, a second or so after it starts, and where a body can't be made, id's
     animation plays. [The test](../WinQuake/tests/quake3_native_smoke.py)
     covers a hit, a death, the respawn and the corpse's end, with `cl_ragdolls`
     on and off.
     With eight bots on `q3tourney2` and `q3dm17` the bodies added 0.2 and 0.5 ms
     a frame on the development machine.
3. **Living rigs.** Add hit reactions, foot placement, leaning and weapon
   inertia to supported rigs. Check model wounds, the kill camera and how
   falling bodies move loose objects. Keep these effects cosmetic.
   - **Quake II hit reactions: done**, for players and bots on every game's maps
     and for the campaign's player and monsters. id's pain frames are the guide:
     a rig follows them, the hit pushes it off them, and it fades out once it's
     back. `T_Damage` reports each hit after armor (`TellHit` in
     [q2game.c](../WinQuake/q2game.c)), and pellets of one frame count as one.
     Knockdowns play as id drew them, and other pains lean toward the hit.
     The MD2 parts slide on each other as they move, so the rig is steered where
     its joints can reach and drawn with the pieces closed up.
     The supertank, hornet, Jorg, Makron and prisoners on a cross have none.
   - **Quake II living rigs: done.** `cl_liverigs` keeps Quake II's players,
     bots and campaign monsters on their rigs, except those with no hit
     reactions. `Q2Motion` in [gl_ragdoll.c](../WinQuake/gl_ragdoll.c) adds foot
     placement, stepping round after a turn, leaning, landing, a weapon that
     trails a turn, and banking to id's frames. It finds legs and feet from each
     model's standing pose and rig, and takes the rest from how the body travels
     and turns, so arenas and the campaign share it. Weapons all trail alike:
     none is heavier than another yet.
   - **Quake III hit reactions and living rigs: done**, for its player and bots
     on Q1, Q2 and Q3 arenas and in Quake II's campaign. `R_Q3LivePose` in
     [gl_q3model.c](../WinQuake/gl_q3model.c) gives the rig the joined body as
     Q3's animation has it, and `Q2Motion` does the rest. Q3's torso and legs
     already wait and then swing round after a turn, so the feet take no steps of
     their own and the gun trails the torso's swing. Q3 has no pain frames for
     the body: a hit bends it the way it went, further for a harder one. The gun
     follows the hand, and power-up shells, muzzle flashes and spinning barrels
     are Q3's own. One rig serves every weapon. Bodies on rigs also cast
     shadows, unless they're invisible.
     In a five-bot match on `dm4`, with about two on rigs at a time, frames took
     about 0.6 ms more CPU time on the development machine, over half of it for
     those shadows.
4. **Maps and effects.** Use the [shared lighting system](#9-unify-lighting-across-q1-q2-and-q3)
   for Q3 model shadows and lighting on living rigs and ragdolls. Add spent
   shells for Q3 weapons.
   Check marks, liquid effects, debris and positional audio per game before
   deciding what else needs porting.
   - **Shells: done.** Every game's shotguns and machineguns throw out what's
     spent, and so do Quake II's campaign monsters'.
   - **Marks: done on Q3 maps.** They have no Quake faces to paint, so
     [gl_marks.c](../WinQuake/gl_marks.c) lays sheets over the map's triangles,
     curves and movers. Surfaces in authored fog get none.
   - **Debris and sound: done.** Litter, splashes, ragdolls' effects and sounds
     muffled by walls meet Q3 maps' detail brushes and curves, not only the walls
     that shape the map. Blasts of every game move litter.

**Pass when** the same hit, death and respawn scenarios work with each
supported body in local play and bot matches, with enhancements on and off.
Check that damage, collision, saves and bot decisions stay the same. Record
frame time with several bodies active and list native Q3 coverage separately.

## 11. Choose weapon effects independently of gameplay

**Done.** Every weapon keeps the damage and the effects id gave it, on
any map and in any match. When players from different Quakes meet in a bot
match, each one's weapons look and hit as they do in their own game.
**upQuake** is the one override: a single look for all three games' weapons.

In the menu and console (`r_weaponfx`), there are two choices.

- **id's own**, the default, uses each firing game's stock effects.
- **upQuake** replaces them all with effects that blend the best of the
  three games.

One game's effects are never put on another game's weapons. Native Q3 has the
same choice under **Setup**, **Game Options**.

Under **id's own**, what upQuake adds goes too: wall marks, spent shells and
left nails from Q1's and Q2's weapons, and light along Q1's lightning. Q3's
weapons keep marks and brass, which id gave them. Splashes and moving litter
have their own settings, as they're how the world reacts and not how a weapon looks.

### upQuake effects

Start from the enhanced effects already built for Q1's weapons. Move them
under **upQuake**, and return Q1's weapons to stock under **id's own**. Then
extend them to Q2's and Q3's weapons, taking the best of each game.

Start with rocket and grenade explosions. Give each blast depth with a
short-lived expanding shell, sparks and tumbling debris that spread from the
detonation point. Let walls hide parts of the burst as the player moves
around it. Then add shaped muzzle flashes, trails that follow the
projectile's path, 3D beams, impact fragments that scatter from the surface
and scorch marks that conform to it.

Keep each weapon recognizable by its color, shape and timing. Use
engine-generated visuals so the effects work with only one game installed.
Under load, reduce particle counts and geometry detail first.

The effects are in [upfx.c](../WinQuake/upfx.c), which knows nothing of any
renderer. [gl_upfx.c](../WinQuake/gl_upfx.c) draws them in upQuake, and
[cg_upfx.c](../WinQuake/thirdparty/quake3/cgame/cg_upfx.c) in native Q3. There
the marks, brass and lights stay id's.

### Effects by damage

The enhanced renderer scales splashes and wall marks by weapon damage across
all three games. It uses Q1 as the reference, with 4 damage for a pellet,
30 for lightning and 120 for a rocket or grenade. Splash strength and blast
height scale with the square root of relative damage. Blast reach and mark
width scale with the cube root. Quad Damage increases both splashes and
marks. Q2 and Q3 weapons now disturb the water
([checks](../WinQuake/tests/weapon_effects_smoke.py)).

These marks belong to **upQuake** effects, except Q3's weapons', which are there
with both. Native Q2 effects use estimated damage where the event omits the weapon
or shooter. They omit the Quad multiplier. The blaster and hyperblaster
share an impact event and leave the same mark under both Q2 implementations.

### Shared behavior and checks

Use the firing game's muzzle, trajectory, hit point and timing. Replace the
visual effect once, including its light, so a single blast never produces
two flashes. The choice never changes sounds, damage, blast radius, knockback
or bots.

**Pass when** each weapon's damage matches id's source in every mode, and each
game's weapons show their stock effects under **id's own** and the shared look
under **upQuake**. Verify the same shots across map changes and restarts, with
only one game installed, and in native Q3 separately. Watch a blast from the
front, side and above, near a corner and underwater. Test overlapping blasts,
and confirm that switching back restores every stock effect.

<a id="12-all-weapons-deathmatch-on-existing-maps"></a>

## 12. Mixed deathmatch with bots

**First part done:** bots of all three games play one match, each with its own
physics, weapons and looks. `sv_botgameplay` or **Bots play** in the Bot Match
menu chooses them ([the console guide](console.md#mixed-bots)).
`Gameplay_Of` in [gameplay.c](../WinQuake/gameplay.c) says what each player
plays, and [QuakeBotMapNavigation.cpp](../WinQuake/bots/QuakeBotMapNavigation.cpp)
keeps a navigation for each kind of movement.
[Tests](../WinQuake/tests/mixed_bots_smoke.py) play mixed matches on maps of all
three games and change maps between them. They check that each bot plays its
own game, gets somewhere and keeps its name, that every pairing of attacker
and target takes the right damage, armor and push, and that bots look for
what only their game has. A wounded Quake III bot must get off the shelf
by the stairs on `q2:q2dm1`. On `q3:q3dm17`, a player of each game fires a
rocket at a bot of another game, then dies or switches weapons before
impact. The tests check the kill message and score. They don't compare
movement against id's for the same inputs.

A pickup gives each player their own game's equivalent for now.

### What's next, in order

1. **Stabilize mixed play.** Scouts use their own game's movement. Quake II's
   energy shots treat Quake's armor as Quake does. Item timers follow whoever
   took the item, and bots seek what only their own game has. When checking
   a way out beside a wall, Quake III bots allow 15 units on each side on
   Quake II and III maps and 16 on Quake maps. After two seconds without
   progress, a retreating bot on dry ground tries a safe drop before another
   short walk. On Quake II maps, a player falling almost parallel to a
   wall can now slide down it without getting stuck inside it. The
   [collision tests](../WinQuake/tests/collide.c) cover that case.
   In mixed matches Quake's kill message credits the rocket even if its
   owner has since changed weapons.
2. **Teach the shared brain each game.** Keep the personalities, careers and
   learning. Add what each game's players know:

   | Knowledge | Quake II | Quake III |
   | --- | --- | --- |
   | Combat | Chaingun spin-up, rail finishing, BFG charge | Lightning tracking, rail cooldown, plasma suppression |
   | Resources | Power armor cells, held powerups, mega decay, rows of shards | Armor timing, Haste, Regeneration, Battle Suit |
   | Movement | Double jumps, rocket jumps, water exits | Strafe jumping, rocket jumps, jump-pad flights |
   | Opponents | Weapon sounds, power armor, reloads | Weapon sounds, powerups, exposure in the air |
   | Map control | Holding entrances, intercepting resources | Timed rounds, catching landings, pressure near the void |

   **First combat pass.** Quake II bots favor a spinning chaingun and wait
   for a steady target before charging the BFG. With power armor on they
   budget ten extra cells for a BFG shot and favor other guns when the
   hyperblaster would spend the last ten. Quake III bots track a crossing
   target with the lightning gun and give ground as the railgun recovers.
   At skill 2 and up they can finish a plasma burst at the last visible
   point for up to 0.18 seconds after losing sight.

   At those skills, bots of either game can favor a rail shot after hearing
   a low-health cry, or close in with lightning or a spinning chaingun
   after hearing a rail shot. They must have seen the player near the
   sound. Only their own weapon timers are available to them.

   **Opponent cues.** They also notice power armor from its sparks, the
   pause after a slow gun's shot, the glow of a powerup, and a player who
   can't turn in the air
   ([what each one changes](bot-habits.md#learning-opponents-during-a-match)).
   [Combat tests](../WinQuake/tests/bot_combat.cpp) in `make check` cover
   these choices and compare tracking on the same moving target.

   **First resource pass.** Quake II bots seek cells for power armor,
   save spare powerups while an effect lasts and favor an approach that
   crosses several visible armor shards. After taking megahealth, they
   update the predicted return as their own excess health falls.
   Quake III bots account for armor decay and Regeneration when planning
   a return to a pickup. Haste and Battle Suit affect which fights they
   take. Both games' bots know when their equipment lets them breathe
   underwater. See [bot habits](bot-habits.md#health-armor-and-powerups)
   for the timing rules and tests.

   [Separate rosters](bot-habits.md#rosters-by-game) keep the original 16
   characters in Quake, add 16 original Quake II opponents and read Quake
   III personalities from the installed game. Each uses the shared brain.

   Ordinary ground movement now uses [character steering](bot-habits.md#character-steering).
   Hits briefly increase steering response and damping according to each
   character's composure and recovery. Check reversals alongside progress
   and confinement in mixed matches.

   **First movement pass.** Bots leave the water by their own game's rules
   and rocket jump with its launcher
   ([how](bot-habits.md#rocket-jumps-strafe-jumps-double-jumps-and-leaving-the-water)).
   Tests run the climbs through id's movement code and check that rocket
   jumps on The Edge land where they were meant to. Quake III's bots now
   strafe jump along straight routes too, and Quake II's double jump off
   boxes and steps to ledges they had no short way up to.

   **First map control pass.** Quake III's bots run rounds of the big items
   and Quake II's hold the way in to one that's nearly back
   ([how](bot-habits.md#controlling-a-maps-items)).

   **Second map control pass.** Both games' bots time rockets to where
   someone in the air comes down, push opponents beside a deadly drop over
   it, and keep back from a void themselves
   ([how](bot-habits.md#fighting-for-position)). Jump-pad flights were done
   with the arenas' routes: bots plan over pads and steer in the air.

   Brainworks, JABot and the Quake III to Quake II bot backport are design
   references. Check each one's license before using any of its code.
3. **Improve fighting.** Learn accuracy by weapon, distance and height.
   Estimate the damage a firing chance offers, with switching time and
   ammunition left. Weigh several incoming projectiles at once. Predict
   where opponents are going from what was seen or heard. Keep human
   reaction times and senses.

   **First fighting pass.** All four are in for the three games' bots,
   mostly from skill 2 up ([how they work](bot-habits.md#judging-a-fight)).
   [Tests](../WinQuake/tests/bot_gunnery.cpp) in `make check` cover them.
   Items 4 to 6 wait until later.
4. **Share weapons between games,** as below. Keep movement, weapon and
   defense separate, so a bot moving as in Quake II can use a Quake III
   weapon on a Quake opponent.
5. **Playlist and lasting roster,** as below, with a game chosen for each bot
   in the menu.
6. **Learn from people's demos** of Quake II and III, as is done for Quake's.
   The [first movement study](bot-demo-study.md) covers five direct views.
   Compare more players and matched bot recordings before tuning steering.
   Measure on DM2, DM4 and DM6, Q2DM1, Q2DM2 and Q2DM8, and Q3DM6, Q3DM7 and
   Q3DM17. For each game, measure accuracy, weapon variety, pickup timing,
   movement, evasion, self-kills, confinement and combat results.

Finish 1 to 3 before sharing weapons, or faults in damage, timing and
tactics become much harder to tell apart.

**The whole plan, for local Bot Match in `glquake`.** Start on Q1's `dm4` with
Q1 movement, race a Q2 bot to a rocket crate and fire the Q3 launcher at
a Q3 bot. Take the same opponents and score to The Edge, then to
`q3:q3dm17`. Any of you can use any weapon on any of those maps.

Keep this mode opt-in. Ordinary Bot Match and **Authentic** keep the
single gameplay choice described in section 8. Use upQuake's existing
bots throughout, including when a bot moves like a Q3 player.

An optional [breakable lights rule](breakable-lights.md) lets players and
bots shoot out individual fixtures to darken part of the arena. Prove it
in a local match on `dm3` first. The rest of mixed deathmatch can proceed
independently.

### Mash Up map rotation

[Mash Up](mash-up.md) is in. Each round ends at its own time or frag limit
and advances automatically to a shuffled arena from the installed games. Set
**Map rotation** in Bot Match or
[`sv_maprotation`](console.md#map-rotation). Scores start again with each
round. One score across them is the playlist below.

### One match across three games' levels

In **Bot Match**, let the host build an ordered or shuffled playlist
from the installed deathmatch arenas. Show each map's game and keep its
qualified name. Start with `dm4` → `q2:q2dm1` → `q3:q3dm17` → `dm4`.
Load one unedited map at a time. Check the required game data, starts
and routes for the chosen roster before play. Identify any unsupported
pairing so the host can change the map or roster.

Give each arena a play time. At the change, show the standings and next
map. Keep one scoreboard, the match clock, roster, movement choices and
weapon preferences. Pause the clock during loading. Respawn everyone
with their starting gear and clear projectiles, dropped items, powerups,
pickup timers and routes from the previous level. The match ends at the
overall frag or time limit, with sudden death on a tie. A one-map match
stays on that map until it ends.

### Each player has their own physics

Choose **Quake**, **Quake II** or **Quake III** for the local player and
for each bot slot. Offer a **Mixed** roster that spreads bots across the
three games automatically. Show each choice in the roster and scoreboard.
Keep it through deaths and map changes. A weapon pickup never changes it.

| Who decides | What follows that choice |
| --- | --- |
| Player or bot | Movement, acceleration, friction, air control, jumping, crouching, swimming, collision hull, starting gear and HUD |
| Equipped weapon | Ammo cost, firing cadence, spread, projectile speed, damage, splash radius and knockback impulse |
| Current level | Geometry, collision surfaces, hazards, movers, teleport destinations, jump-pad targets and pickup locations |
| Match server | Simulation clock, pickup ownership, health and armor rules, respawns, scoring and level changes |

Run each participant's movement code on the same server clock. Preserve
each game's movement timing and trace its own hull against the same world
and the other players. A jump pad supplies the launch needed to reach its
target under that player's gravity. Test the landing with each movement
style. A hit applies the weapon's impulse once, then the target's physics
govern the flight and landing. The same rule covers rocket jumps.

Today [Gameplay_Choose](../WinQuake/gameplay.c) sets `sv_gameplay` for
the map. In mixed matches, store the movement choice per participant and
dispatch movement by player in [sv_user.c](../WinQuake/sv_user.c),
[sv_quake2.c](../WinQuake/sv_quake2.c) and
[sv_quake3.c](../WinQuake/sv_quake3.c). Give each weapon a stable identity
using its source game and weapon ID. Keep that identity and the shooter's
identity on a projectile until impact, even if the shooter switches guns
or dies. Resolve damage, armor, death and frag credit once for all pairings.

### Shared weapons and pickups

A player who knows where the rocket launcher is can still go there for
rockets. Which launcher they get depends on the match setting.

At map load, use the pickup tables from section 8 to group weapons by
family and assign them to the map's existing weapon spots. Offer two ways
to share a spot.

- **Crates** give the player every variant in the family in one pickup.
  A rocket crate gives all three launchers. The player can cycle between
  them on the rocket key.
- **Random rotation** puts one visible weapon at the spot. Shuffle the
  variants and offer a different one on each respawn until the spot has
  offered them all. Leave the weapon in place until someone takes it.

For weapons without a direct counterpart, use a spot of comparable
power. If a map lacks a whole family, share an existing spot so every
enabled weapon can still appear. Keep the map's pickup positions and
respawn times. Give compatible variants a shared ammo pool so one crate
doesn't triple the ammo supply.

Every weapon keeps the damage and effects of the game it came from, as section
11 has it, unless the player turns on **upQuake** effects. The server chooses the
pickups so everyone sees the same weapon and only one player can win a
race to it. Show the selected weapon and its ammo on every HUD.

### Weapon selection and remembered variants

The [armed free camera](console.md#armed-free-camera) prototypes these
controls in local bot matches. [arsenal.c](../WinQuake/arsenal.c) groups
the 28 base weapons and remembers each family's preferred variant. The
camera has unlimited ammo and can use any installed game's weapons.
Player and bot inventories, ammo checks and shared pickups remain future work.

Give each weapon family one slot in the wheel and remember each player's
preferred variant separately for every family. A player can scroll from
their Q1 rocket launcher to their Q3 lightning gun and back in two wheel
steps, even if they own all three rocket launchers.

| Input | Action |
| --- | --- |
| Mouse wheel | Move to the next or previous family with a usable weapon and equip its preferred variant. |
| Shift + mouse wheel | Cycle usable variants within the current family in either direction. |
| Number key | Select that family. Press it again while equipped to cycle variants. |
| Direct weapon bind | Equip a specific variant, such as the Q2 rocket launcher. |

Keep the controls rebindable. Briefly show the family and owned variants
on the HUD when switching. Highlight the equipped variant and dim any
that are out of ammo.

Save a preference when the player explicitly cycles to a variant or
successfully selects it with a direct bind. Keep it across deaths, map
changes and restarts. If the preferred variant is missing or out of ammo,
use another usable variant in that family without changing the preference.
Pickups never overwrite it or force a switch back. Restore the preferred
variant the next time the player selects the family and it is usable.

### Perfect the local match first

1. **Mix movement on one map.** Start on `dm4` with one bot of each
   game and a common weapon. Replace the roster-wide movement setting in
   [BotBridge.cpp](../WinQuake/bots/BotBridge.cpp) and
   [QuakeCUserMove.cpp](../WinQuake/bots/QuakeCUserMove.cpp) with the
   acting bot's choice. Compare movement against the same inputs under
   each game's ordinary rules. Verify that changing one slot leaves the
   others' movement unchanged.
2. **Mix weapons in the same fight.** Extend
   [QuakeBotArms.cpp](../WinQuake/bots/QuakeBotArms.cpp) to evaluate all
   owned variants by range, ammo, trajectory and splash risk. Bots use
   the same pickup and firing rules as humans. Test all nine combinations
   of movement game and weapon game against each target type. Include a
   delayed kill, a suicide, a contested crate and an empty ammo pool.
3. **Play through the playlist.** Extend the
   [rotation tests](../WinQuake/tests/quake3_smoke.py) to finish mixed
   matches with both pickup settings, playing and spectating. Key routes
   by map and movement, and check the required weapon and ammo before a
   bot takes a rocket-jump route. Verify lifts, pads, water exits, void
   deaths, respawns and the return to `dm4`. Check that scores survive
   each transition and that the match declares one winner.
4. **Tune with bots.** Repeat matches with the same lineup, skill and
   pickup seed, swapping movement choices between bots. Compare frags,
   self-kills, pickup access, weapon use and time stuck by map and movement.
   Watch close contests and investigate unreachable pickups or persistent
   advantages before changing weapon balance.

**Pass when** every movement style can collect, select, fire and resupply
every enabled weapon on unedited Q1, Q2 and Q3 arenas, even where a family
has no matching spawn. Switching back to regular deathmatch restores the
usual movement, pickups, scoring and map rotation.

Test both wheel directions with a full arsenal. Each family should appear
once per pass. Select Q1 rockets, respawn with only Q2 rockets, then pick
up Q1 rockets. Confirm Q2 stays equipped until the player switches away
and returns to rockets. Repeat after a restart and check that another
family's preference is unchanged.

## 13. Networked deathmatch over Quake III

**Later, once the local matches pass.** Use Quake III's networking as
the backbone for listen and dedicated servers. Keep the same mixed match
simulation and let remote players replace bot slots. The server approves
each player's movement choice and owns the playlist, pickups, damage and
scores. Keep the current local mode playable throughout.

Use Q3 user commands and snapshots to carry inputs and authoritative state.
Version the mixed-mode protocol so clients can identify each player's
physics, weapon variants, ammo, active projectiles and match standings.
Predict movement with the local player's rules and reconcile with server
updates. Check protocol support and required game data before joining.

**Pass when** two remote players with different physics and a third style
of bot can finish the same playlist. Test latency, packet loss, joining
mid-match, reconnecting and changing maps. Everyone must agree on who
took a pickup, where a shot landed, the score and the winner.

## Release checks

- Verify Q1 regressions, both mixed-map milestones and native Q2 and Q3
  local play on Linux, Windows and macOS. Test each game independently,
  then with all three installed. Record renderer limitations.
- Run generated fixtures in CI. Use player-supplied installations for retail
  map tests. Keep commercial data out of source and release archives.
- Record the upstream revision, files, licenses and dependencies for each
  port. Extend [packaging](../.github/package-build.py) to include the
  required modules, runtime dependencies, notices and corresponding source.
  Launch each game from the extracted package and rebuild from its source.
  Follow the [contribution and release checks](../CONTRIBUTING.md).

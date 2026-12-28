# One upQuake engine for three games

**Proposed roadmap.** Make Quake, Quake II and Quake III Arena playable locally
from one installation of upQuake. Let players choose a game, then a map and
rules. Keep existing Quake gameplay and networking working throughout.
Defer new networking features until all three games meet the local play targets.

The first playable milestone is **a Quake 1 bot match on Quake II's The Edge
(`q2dm1`)** using the player's own game files. It exercises loading, rendering,
collision, game rules and navigation together. A successful flythrough only
proves the rendering part.

## What counts as support

| Mode | Data the player supplies | Local play target |
| --- | --- | --- |
| Quake 1 | Original or 2021 Quake data | Preserve campaigns, mission packs, mods, demos, saves and bot matches |
| Quake 1 rules on other maps | Quake 1 plus the source map and its dependencies | Quake 1 movement, weapons and bots on supported Q2 and Q3 arenas |
| Quake II | Original `baseq2` | Base campaign with Q2 movement, weapons, enemies, objectives, unit transitions and saves |
| Quake III Arena | Original `baseq3` | Local arena matches with Q3 movement, weapons, items, bots, scoring and tier progression |

Target the original PC releases of Q2 and Q3 first. Track the Q2 rerelease,
expansions, third-party game modules and additional rules combinations
separately. Keep Q1 working in software, classic GL and enhanced GL. Bring
up Q2 and Q3 in OpenGL first. Report unsupported renderer combinations in
the menu before starting a session.

## Engine boundaries

| Shared by the three games | Owned by each game or format |
| --- | --- |
| SDL, input, audio output, timing, console and launcher | Startup data, controls, HUD, game settings and save format |
| Asset lookup, validation and resource lifetime | Archive readers, image and model formats, material definitions |
| Scene submission, lighting, shadows and graphics settings | Geometry decoding, authored lighting, animation and surface behavior |
| Queries for visibility, contents, point and swept-box traces | Q1 hulls, Q2 brush and area queries, Q3 brush and curved surface collision |
| Local session lifecycle and event delivery | Entity spawning, simulation timing, movement, weapons, AI and game state |

Keep the **map format** independent of the **rules**. A Q2 arena running Q1
rules uses Q2 geometry and collision, Q1 player dimensions and physics, and
an explicit entity translation table. Native Q2 play reads the original
entities. Never rewrite the player's BSP or reduce every world to Q1
clipnodes. Keep game-specific data available behind the shared queries.

## 1. Establish the baseline and identify maps

**First change.** Add a small, renderer-independent map inspector to the
[common build](../WinQuake/Makefile). Detect the format from the header,
validate the section directory against the file length and return the
entity text range without loading textures or starting a server.

| Reader | Accepted header | Reference |
| --- | --- | --- |
| Q1 | Version 29, `BSP2`, `2PSB` | [upQuake BSP definitions](../WinQuake/bspfile.h) |
| Q2 | `IBSP` version 38 | [id's Q2 file formats](https://github.com/id-Software/Quake-2/blob/master/qcommon/qfiles.h#L202) |
| Q3 | `IBSP` version 46 | [id's Q3 file formats](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/qfiles.h#L290) |

Use generated headers to test truncation, invalid lengths, overflow, unknown
versions and a BSP at a nonzero archive offset. Compare the Q1 results with
[bot map inspection](../WinQuake/sv_botglue.c) and both existing loaders
([software](../WinQuake/model.c), [GL](../WinQuake/gl_model.c)). Only route
playable formats to a loader. Keep Q1's automatic protocol selection intact.

**Pass when** both builds identify all five variants, unsupported maps return
a useful error, and [smoke tests](../WinQuake/smoke.py), demo playback and
bot navigation still work. Save representative screenshots, load times,
peak memory and frame times from the current Q1 build for later comparison.

## 2. Separate installations and session startup

- Extend [file lookup](../WinQuake/common.c) with independent roots for
  `id1`, `baseq2` and `baseq3`. Preserve Q1's `-basedir`, `-game`, mod
  precedence and rerelease discovery. Add Q2 PAK and Q3 PK3 lookup with
  bounded reads, normalized paths and limits on decompressed size.
- Select the game before [host startup](../WinQuake/host.c) requests
  `gfx.wad`, the palette, colormap or `quake.rc`. Separate the shared menu
  from these Q1 dependencies. In mixed play, only map assets come from the
  foreign root. Load game code and configuration from the chosen rules.
- Keep saves, configs, profiles and caches separate. Key navigation by game,
  map content, rules and movement version. Clear cached assets, audio, bots
  and simulation state between sessions.

**Pass when** each root can be indexed on its own, identically named assets
stay separate, and switching back to Q1 restores the original appearance,
bindings and saves. Missing data should identify the required game.

## 3. Play The Edge under Q1 rules

1. Decode Q2 faces, texture coordinates, WAL images, RGB lightmaps, inline
   models and visibility. Render an authored-lighting reference view before
   adding enhanced lighting. Check water boundaries and animated surfaces.
2. Implement [Q2 brush traces](https://github.com/id-Software/Quake-2/blob/master/qcommon/cmodel.c)
   behind the same queries used by [server movement](../WinQuake/world.c),
   projectiles and bots. Test stairs, ceilings, underwater contents, moving
   brushes, corners and sight lines. Account for doors that change area visibility.
3. Adapt [server startup](../WinQuake/sv_main.c) to translate spawns,
   pickups, lifts, doors and teleporters before Q1 QuakeC spawns entities.
   Preserve target links and inline model indices. Document substitutions
   for unmatched weapons. Report unsupported entities and block play if a
   required route or spawn is missing.
4. Generate [bot navigation](../WinQuake/bots/QuakeBotRoster.cpp) from the
   active world. Check routes with the Q1 player hull. Flag unreachable
   items for a map-specific adjustment instead of changing global physics.

**Pass when** a player and bots can spawn, fight, reach the major pickups,
enter and leave water, respawn, finish a frag-limit match and return to a
Q1 map. Repeat on a second arena to expose assumptions specific to The Edge.

## 4. Play Q3 arenas under Q1 rules

Add indexed triangle surfaces, curved patches, lightmaps, light grids and
visibility clusters. Support the material stages needed by the test maps,
including sky, transparency, scrolling and emissive surfaces. List missing
stages in diagnostics. Match curved rendering to [patch collision](https://github.com/id-Software/Quake-III-Arena/blob/master/code/qcommon/cm_patch.c).

Start with `q3dm17` for jump pads, airborne navigation, void deaths and
respawns. Verify each launch reaches the intended landing with Q1 physics.
Use `q3dm6` for indoor visibility, multi-level routes and curved surfaces.
Add directed jump links to navigation and verify bots can recover after
missing a landing.

**Pass when** both maps support complete local matches and a Q1 → Q2 → Q3
→ Q1 map rotation under Q1 rules leaves no stale materials, lights or routes.

## 5. Run the original games locally

Route each session through game-specific initialization, input, simulation,
scene and sound output, and shutdown. Keep Q1's QuakeC path. Use an in-memory
handoff for local Q2 and Q3 game state. Preserve each game's tick timing and
events without designing a shared wire protocol.

### Quake II

Integrate the original [game interface](https://github.com/id-Software/Quake-2/blob/master/game/g_main.c#L104)
with Q2 movement, MD2 animation, effects, sounds, inventory and HUD. Start
with `base1`. Exercise enemy AI, objectives, keys, moving machinery, death,
save and reload. Then verify transitions between maps in a unit, revisits
and campaign completion. Keep Q2 saves versioned and separate from Q1.

### Quake III Arena

Integrate the [game](https://github.com/id-Software/Quake-III-Arena/blob/master/code/game/g_main.c#L186)
and [client game](https://github.com/id-Software/Quake-III-Arena/blob/master/code/cgame/cg_main.c#L41)
interfaces using reviewed source builds. Add MD3 attachments and animation,
Q3 movement and weapon timing, item rules, scoreboards, bot navigation and
match progression. Exercise free-for-all first, then tournament, team play
and capture the flag. Verify bot matches, overtime and saved tier progress.

**Pass when** each game starts with only its own data installed and completes
its local play tests. Check that switching games resets all game-specific
state. Keep a per-map list of verified features and outstanding issues.

## Bring graphics improvements back to Q1 throughout

Run these experiments alongside the relevant loader work. Keep independent
toggles in enhanced GL and compare the same camera paths with classic GL.

| Experiment | Q1 check |
| --- | --- |
| Q2 RGB lighting and flowing surfaces | Check animated panels in E2M1 and test a map with a `.lit` file for color and fullbright changes |
| Q3 light grid interpolation | Blend samples from [our model lighting](../WinQuake/gl_enhance.c) as a monster crosses a doorway. Check for light leaking through walls |
| Q3 material stages and local fog | Test moving teleporter layers and bounded mist above a pool in DM3. Keep nearby rooms clear and opponents readable |

Use [lighting checks](../WinQuake/tests/lighting_smoke.py) and the
[benchmark](../WinQuake/benchmark.py). Compare image quality in motion,
frame time, memory and load time. Keep decorative geometry separate from
gameplay collision and preserve the original look with enhancements off.

## When to resume networking

- Verify Q1 regressions, both mixed-map milestones and native Q2 and Q3
  local play on Linux, Windows and macOS. Check dedicated Q1 startup and
  existing client compatibility. Record renderer limitations.
- Run generated fixtures in CI. Use local game installations for commercial
  map tests. Keep retail data out of source and release archives. For each
  source port, record the upstream revision, files, license and dependencies.
  Follow [contribution and release checks](../CONTRIBUTING.md).
- Once all three games meet the local targets, review the plan on the
  `networking-improvements` branch against the actual game interfaces.
  Decide separately which original network protocols to support and test
  each against independent clients and servers before claiming compatibility.

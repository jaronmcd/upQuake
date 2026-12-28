# Collision audit

Step 3 of [the engine plan](engine-unification.md#3-prove-collision-without-a-renderer)
asks who in the engine reads a map's hulls, leafs or nodes directly, and what
each will get from a Quake II or III map. [collide.h](../WinQuake/collide.h) is
the interface; `make check` proves it on one generated room built as a map of
each game.

## Who shares what

| User | Before | Now |
| --- | --- | --- |
| Server moves and point contents (`world.c`) | The model's hulls, and one static box hull | The shared world. Each move builds a box hull of its own |
| Bot workers (`BotBridge.cpp`) | A copy of the hulls, and a copy of the arithmetic | The same world, held until the worker lets go |
| Client line and point tests | `SV_RecursiveHullCheck` and `SV_HullPointContents` on the client's model | The same arithmetic, on the client's own model, as a client may have no server |

Bot tasks are dropped at a map change by `CancelNavigationTasks`. Their
results are never read, and the last holder frees the old world.
`Collide_Serial` tells one world from another where a result does come back.

## Direct access in the client

| Question | Asked by | On a Quake II map | On a Quake III map |
| --- | --- | --- | --- |
| Line through hull 0 | `chase.c`, `cl_spectate.c`, `gl_liquidfx.c`, `gl_liquidsim.c`, `gl_litter.c`, `gl_marks.c`, `gl_ragdoll.c`, `gl_rlight.c`, `gl_waterlight.c`, `gl_test.c` | `Collide_Hull (world, model, 0)` | `Collide_TraceWorld`. There is no hull |
| Point in hull 0 | `cl_spectate.c`, `gl_litter.c`, `gl_marks.c`, `gl_part.c`, `gl_ragdoll.c` | The same hull | `Collide_WorldContents`, which asks the brushes |
| A leaf's contents | `cl_main.c`, `gl_enhance.c`, `gl_liquid.c`, `gl_liquidfx.c`, `gl_liquidsim.c`, `gl_part.c`, `gl_ragdoll.c`, `gl_relief.c`, `gl_rlight.c`, `gl_rmain.c`, `gl_shadow.c`, `gl_waterblood.c`, `gl_waterlight.c`, `snd_world.c`, `sv_main.c` | Right once the loader stores `Collide_QuakeContents` in each leaf | Wrong: a leaf there doesn't say what's in it |
| A leaf's visibility or ambient sound | `gl_atmosphere.c`, `gl_rmain.c`, `gl_rsurf.c`, `gl_shadow.c`, `gl_waterblood.c`, `r_misc.c`, `snd_dma.c`, `pr_cmds.c` | Needs clusters. Not collision | Needs clusters. Not collision |
| Its own walk down the nodes | `gl_enhance.c`, `gl_litter.c`, `gl_marks.c`, `gl_refrag.c`, `gl_rlight.c`, `gl_rsurf.c`, `gl_shadow.c`, `r_bsp.c`, `r_efrag.c`, `r_light.c`, `snd_world.c`, `sv_botglue.c`, `sv_main.c`, `sv_phys.c` | Works on loaded nodes, but see sky and windows below | Faces hang on leafs, not nodes: each needs work |
| The server's own | `gl_ragdoll.c`, `gl_ragreview.c` | Follows `SV_Move` | Follows `SV_Move` |

The Quake II hull 0 gives the same contents as the native query at every
point tried. Lines agree too, but for a few that graze an edge.

## Settled now that Quake II maps are drawn

`glquake` turns a Quake II map into a BSP2 as it loads
([map_quake2.c](../WinQuake/map_quake2.c)), so everything above reads Quake's
own structures. The server moves things by the map's own brushes.

- **Sky.** The solid space behind sky faces becomes `CONTENTS_SKY` leafs, in
  hull 0 too, so the code that looks for it finds it. Moves stop at the
  sky's surface, just short of it, and `SkyStruck` finds the sky face there:
  a rocket vanishes in `q2dm1`'s sky and explodes on its walls.
- **Windows.** Glass is drawn unlit after the solid world, as in Quake II. It
  casts no shadow and takes no marks. It stops players and shots. Hull 0 is
  solid at a window, so it also stops the spectator camera, the sight of bots
  and the effects that test light with a line. To pass those through, use
  `Collide_Mask (format, CLIP_SIGHT)` and a native trace.
- **Grates.** None of id's masks stops at one unless it is solid too. Only
  one brush in the original Quake II maps isn't.
- **Clip brushes.** `SV_ClipMoveToBrushes` picks the mask: a client's box is a
  player's, a monster's a monster's, and lines and everything else a
  projectile's.
- **Ladders.** `q2dm1` has none too tall to jump and `q2dm2` has seven. A
  flood of `q2dm2` with a Quake-sized player who walks, jumps, swims and rides
  its lifts and trains reaches every start, the top of every ladder and all
  but one box of shells, so it needs no climbing.
  A player put beside each pickup in the engine can take it, on both maps.
- **Areas.** Portals between areas count as open, so what's behind a shut door
  is drawn too. Neither arena has any.
- **Bots.** They trace the same brushes as the server. A box trace there
  doesn't say whether it met water, so `FQuakeBspCollision::TraceModel` looks at
  its end. On these maps the route maker also tries falls of up to 512 and
  running jumps between parts that no walk joins. It leaves Quake's maps
  alone, as a changed graph would make bots forget what they learned there.
  Raise `Q2_TRANSLATION` when a map comes out different to walk around.
  Bots don't yet ride trains there or reach what only a train or a shut door
  leads to.

## Movers and pickups

`map_quake2.c` writes each entity it knows as one of Quake's, and drops the
rest: the same class or flag can mean something else there. Quake's code calls
`objerror`, which ends the game, over links Quake II lets pass, so the
converter follows them first.

- **Trains.** Every corner must lead to another, for good. Otherwise the train
  stands still at its first corner. Corners that jump the train also stop it.
- **Doors.** Quake opens doors that touch as one, and ends the game unless each
  in the group touches all the others. Doors with a target name are kept apart
  with Quake's flag 4. A group that mixes the two, or is irregular, stands still.
- **Teleporters** need an arrival point of the right kind. Quake's trigger is a
  point, 16 above Quake II's origin.
- **Pickups** are 32 wide and 56 high in Quake, 30 cubed in Quake II. Each is
  moved up to 24 units, never through a wall, until it fits. Quake removes what
  has no floor within 256 units, so those start near the floor they'd reach.
  One box of shells in `q2dm2` needs that.
- **Hurt triggers** strike ten times a second in Quake II, once in Quake, so
  their damage is multiplied by ten.
- **Still missing:** turning and secret doors, turning brushes, moving water,
  timers, breakable walls, triggers that start off, and the doors a train
  opens as it passes. Quake II also doubles door speed in deathmatch.

## Authored light

Quake II's lightmaps are used as they are, in color, with the enhanced bake
off (`E_NewMap`). A wall's brightness is texture times light times two, as in
Quake's. Quake II's GL renderer also cut a texture's doubled brightness off at
white before lighting it, so its brightest textures in half light were a
little darker than here.

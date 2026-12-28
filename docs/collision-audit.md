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

## To settle when a Quake II map is first drawn

- **Sky.** Quake marks sky as a kind of space. Quake II marks it on a solid
  brush's surface. `snd_world.c` (how much of a room is open), the bots' hazard
  lines in `sv_botglue.c`, `cl_spectate.c`, `gl_enhance.c`, `gl_part.c`,
  `gl_ragdoll.c`, `gl_relief.c` and `pr_cmds.c` all look for `CONTENTS_SKY`,
  and won't find it. Read `surfaceflags` from the trace instead.
- **Windows.** Hull 0 is solid at a window, as a camera needs. Sight and light
  should pass, so spectator sight lines and light tests need
  `Collide_Mask (format, CLIP_SIGHT)` and a native trace.
- **Grates.** None of id's masks stops at one unless it is solid too. Only
  one brush in the original Quake II maps isn't.
- **Clip brushes.** Hull 0 has none. A player or monster move must use a
  native trace with its own mask, never hull 0.
- **Ladders.** `Collide_Ladders` lists those taller than Quake's jump. It can't
  tell whether there is another way up. `q2dm1` has none; `q2dm2` has seven.
- **Movers.** The server still traces its own edicts. `Collide_Trace` with a
  snapshot is for workers, and for maps with turning brushes or area portals.

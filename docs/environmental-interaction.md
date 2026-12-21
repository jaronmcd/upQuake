# Environmental interaction roadmap

Start with a simple scene. Fire a shotgun beside a pool, let the shells settle, then land a rocket nearby. A few shells skip along the stone. One goes over the edge, makes a small ripple and sinks. A nail buried in the wall stays put. During the fight the player can still follow the next rocket.

Keep the world still until something acts on it. No airborne dust, ambient debris, screen effects, additional flashes or camera movement. Preserve Quake's palette, silhouettes, timing and sounds. All new reactions are cosmetic, local to enhanced GL rendering and independently switchable. Leave game physics, QuakeC, bot perception, saves, network messages and demo formats alone.

## 1. Scatter loose litter with explosions

Ship this first as one small PR. Use the existing litter simulation. Start with ordinary rocket and grenade explosions (`TE_EXPLOSION`). Review tar and colored mod explosions separately since their appearance alone doesn't establish their force.

### What moves

- Loose shotgun shells skitter and tumble. Loose nails slide a shorter distance. Start with the exposed piece on each pile. Never pull embedded nails out of walls.
- Favor sideways travel along the floor with a short hop. Reduce impulse with distance. Directly above the blast, pick a stable sideways direction. Cap lift even with Quad. Leave distant pieces still.
- Walls, closed doors and intervening floors block the impulse. Test near-wall impacts where the reported origin can sit inside stone. Underwater blasts move litter along the bed with reduced lift. A piece entering water or slime uses its existing ripple and sinking behavior.
- Keep the first pass silent. Preserve normal weapon ejection even when many explosions overlap.

### Implementation order

1. In [gl_litter.c](../WinQuake/gl_litter.c), retain the resting center passed through `Land` and an explicit loose or embedded state. The GPU buffer holds the geometry. Avoid reading it back. A negative cell alone cannot distinguish an embedded nail from a landing that ran out of pile cells.
2. Use the archived `r_litterblast` toggle alongside `r_shells` and `r_nails`. Respect each kind's visibility. Hook [cl_tent.c](../WinQuake/cl_tent.c) once beside `R_LiquidExplosion`, using the existing Quad result. Use the client event so demos and spectators can see the effect without also applying a server impulse.
3. Queue a bounded number of blast origins for `R_LitterFrame`. Clear pending events on map changes or disable. Process after normal ejections and before `MoveFlyers`. Do no extra searches on idle frames. Use squared distance and pile membership before tracing a short list against the world and moving brushes with `R_TraceSolid`. Resolve overlapping hits once per piece using the strongest reachable impulse.
4. Reserve a free flyer before changing a resting item. The current `Launch` calls `Drop` on overflow, which could move a piece even when there is no capacity. Leave unselected items untouched. Detach a selected item from both its pile and GPU slot, update the remaining top layer, and reuse the normal flight, bounce, liquid, lighting and landing paths. Check ring-buffer reuse so a relanding piece cannot unnecessarily evict unrelated litter.
5. Use stable cosmetic variation independent of gameplay randomness. Extend `r_litterinfo` with recent candidate, trace, moved and skipped counts. Keep diagnostics out of normal play.

### Initial tuning for playtests

| Control | Starting point |
| --- | --- |
| Ordinary reach | 96 Quake units, fading smoothly to zero |
| Peak hop on flat ground | 8 units for shells, 4 for nails |
| New launches | Ordinary blasts move up to 6 pieces each and 8 per frame. Quad raises both limits to 12 and reaches 160 units. |
| Obstruction tests | At most 16 across a frame |
| Capacity | Leave 8 of the existing 32 flyer slots free for ordinary ejections |
| Repeated explosions | Redirect up to two airborne pieces per frame within the same limits, preserving vertical speed and lifetime |

These are proposed starting values. Tune against gameplay footage. Under load, skip excess reactions immediately so they never play late. If frame rate changes the result substantially, budget over client event time and retain a hard frame ceiling.

## 2. Connect existing physical effects

Add one interaction at a time, in this order. Each should pass the same readability and performance checks before the next begins.

| Trigger | Response | Limit |
| --- | --- | --- |
| Another blast near a falling shell | Redirect its existing flight | Clamp total speed and lift. Never multiply pieces. |
| Submerged explosion | Roll loose litter along the pool bed with strong drag | Require a connected liquid path. Avoid duplicate splashes. |
| Falling body strikes a pile | Nudge the nearest pieces away from the contact | One impulse on a hard landing. Ignore resting joints. |
| Player or monster steps through shells | Roll one shell aside at foot contact | Start with grounded actors and confirmed contacts. No continuous pushing or added footstep sound. |
| A door sweeps through debris | Push loose pieces to the accessible side | Bound work to the moving brush. Never affect door travel or damage. |
| A lift carries debris | Keep settled litter on its support, then drop it when support is lost | Track support in brush-local coordinates. Test reversals, stops and disappearing brushes. |

Use the same litter movement code for each trigger. Keep only the parts that visibly improve a scene at normal speed. Avoid adding a general physics body for every piece.

## 3. Leave brief traces of contact

- **Rocket flybys.** A passing rocket can move one loose piece near its path. Embedded nails remain fixed. No dust or additional trail.
- **Water and blood.** Water drops thin existing stains. Blast scorch thins the blood it covers. Underwater blasts redistribute blood between connected cells.
- **Lightning.** Reuse beam lighting on existing shaded particles and water. No new flash or emitter.
- **Quiet settling.** Only after a silent playtest, audition one low-volume landing tick for a nearby cluster on hard material. Reuse an appropriate existing sample if available. Suppress it during weapon fire and keep it outside gameplay hearing logic. Drop this feature if it resembles an incoming shot or pickup.

Water already responds to explosions and falling litter. Bodies and ledges already drip. [Ragdolls](../WinQuake/gl_ragdoll.c) already receive blast impulses. Verify these interactions together before adding any new emitters.

## Review before enabling by default

1. **Repeatable scene.** Record a short local demo with a pile, an embedded nail, a closed door, steps and a pool edge. Replay with the feature off and on at 30, 72 and 144 FPS. Check the reaction at normal speed first. Inspect slow motion for clipping, double launches and hovering.
2. **Combat readability.** Repeat with rapid rockets, Quad and several bots. Track a target through the blast. Reject effects that compete with projectiles, enemy silhouettes, pickups or hit feedback. Reduce count and lift first.
3. **State integrity.** Test empty piles, a partly depleted tall pile, a full flyer pool, repeated ring wrap, toggles, pause, map restart and demo playback. Account for every moved piece across resting and airborne counts, allowing for normal disposal. Check that shell ejection still works.
4. **Cost.** Compare repeated runs of [benchmark.py](../WinQuake/benchmark.py) with the same settings and its burst case. Also measure the recorded pile scene because a generic explosion may hit no litter. Compare median and worst 1% frame times, trace counts and buffer updates. Record hardware and baseline variation before setting a release budget.
5. **Compatibility.** Build both executables. Verify enhanced mode with each litter kind disabled separately, classic GL and software rendering. Run the existing smoke suite. Confirm the same demo events and gameplay outcomes with reactions on and off.

The first milestone is complete when a nearby explosion visibly redistributes a small pile, leaves protected pieces alone, and lets the room settle back to stillness without drawing attention away from combat.

See the [broader modernization roadmap](modernization.md) for audio, rendering, first-person controls, interface improvements and further world reactions.

## Underwater pressure and body wakes

With enhanced liquids and splashes enabled, detonate a grenade near a submerged ragdoll and sinking brass. Watch for a delayed outward kick after the initial explosion. Shells respond more strongly than steel nails. Debris already scattered from the bottom keeps its existing launch impulse. A solid wall or air gap in the world blocks the extra pressure kick. Compare with `cl_corpsedamage 0` or `r_litterblast 0`.

A fast submerged torso sheds bubbles. Within 64 units of the surface it drives a wake when moving sideways, pulls the surface down when sinking and lifts it when rising. The wake fades with depth. These effects run on the enhanced client and leave server damage and projectile motion unchanged.

## Underwater gibbing

In a local enhanced game with `cl_ragdolls 1` and `cl_corpsedamage 1`, a rocket crossing a submerged corpse breaks it apart even if the rocket continues to a wall. Nearby blasts accumulate 90 points of damage after distance falloff while the body's center is underwater. Dry blasts still need 90 points in one hit. Fragments sink immediately and ignore extra water pressure for half a second after breakup.

To reproduce on the original E1M1, enable `developer 1` and god mode, then use `sv_setpos 592 928 -320 0 0` and `sv_testkill near 0 672 928 -326`. Fire the rocket launcher ahead. For a separate test, repeat with a fresh body and use `cl_ragtest blast 70` twice instead. Check for one underwater breakup message and a small release of bubbles.

## Map currents

In open water, a tagged current pulls ragdolls, released weapons, fragments, sinking shells and loose nails toward the same 24 units per second flow that carries bubbles. Compare a shell falling in still water with one falling in a horizontal current. The shell should drift downstream as it sinks. The slow background drift of particles in ordinary water leaves solid objects alone. This change does not affect player movement or server projectiles.

Horizontal flow uses the existing water grid to check up to four cells ahead and behind. At a wall, watch for flow turning toward an opening, slower drift behind the wall and a small return current near a free edge. The effect follows static map geometry. Vertical currents keep their original direction. If the grid is unavailable, the original uniform flow applies.

## Loose objects in water

With enhanced mode and `sv_liquiddrag 1`, dropped backpacks sink and settle on the bottom. Weapons released from ragdolls also sink, slowing as more of the weapon enters the water. Placed weapon pickups keep their map positions.

Underwater radius damage sends a pressure front through water at 500 units per second. A standard 120-damage blast reaches 160 units. It can dislodge dropped packs, grenades and loose body parts. Solid walls and air gaps block the kick. Server motion uses the existing QuakeC radius damage event and adds no damage. Released ragdoll weapons use the client pressure effect with enhanced liquids, splashes and corpse damage enabled.

## Submerged ragdoll contact

After a blast, watch a submerged body slide along the bed and settle. Each part switches to lower contact friction above 16 horizontal units per second and regains normal grip below 6 or on leaving water. Jolt applies this to all contacts of that part, including walls and other bodies.

A torso, limb or released weapon moving broadside through water slows faster than one moving end first. The drag calculation uses the area facing the relative flow, so rotating a stationary object in still water adds no linear drag. Orientation does not change density.

## Crossing the waterline

Compare a slow wade, a fast plunge and swimming back up. The player presses down harder on entry and lifts a crest on exit. Contact tapers near the feet and head and uses the player hull so animation poses alone do not pump the surface.

## Underwater visibility

From below the waterline, compare the light toward the surface and toward the bottom. Deeper sightlines lose contrast faster and distant geometry dims with depth. Nearby objects retain their detail. The existing `r_murk` setting controls the base haze. Slime, lava and classic rendering keep their existing appearance.

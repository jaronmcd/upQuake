# Breakable lights in deathmatch

**Proposed Bot Match option, off by default.** Shoot out a ceiling panel
before crossing a lit corridor. The panel goes dark, the floor and players
under it lose its light, and the next lamp still works. A bot at the far end
has a harder time spotting you until you fire and give away your position.

Start with one local Q1 match in enhanced GL. Expand to
[mixed deathmatch](engine-unification.md#12-mixed-deathmatch-with-bots)
once humans and bots can use the same lights. Leave campaigns, ordinary
matches, original demos and the map files untouched.

## First playtest on `dm3`

The original map has two `tlight01` panels centered at `(304, 592, 152)`
and `(512, 368, 152)`. Each has a `light_fluoro` entity 16 units below
it. Check the pairing in game and use one as the target and the other
as a control. They share a texture, so changing that texture globally
would immediately fail the test.

| Proposed starting rule | What happens |
| --- | --- |
| A fixture has 20 health | Five ordinary Q1 shotgun pellets can break it. A solid rocket hit breaks it immediately. |
| A hit leaves it standing | Show a small crack or scorch on that panel. Keep its light steady. |
| Health reaches zero | Give one brief spark and a glass snap. Stop the glow, light and any hum belonging to that fixture. The casing stays solid. |
| A player dies | Broken lights stay out. Award no frags for fixtures. |
| The arena restarts or changes | Restore all fixtures, including when the playlist returns to the same map. |

Try lasting damage first. If the opening minute of every match becomes
a race to destroy every lamp, compare it with a 30-second repair timer.
Keep enough ambient light to read exits, ledges and hazards in either case.

## Which lights can break

Start with exposed glass lamps and fluorescent panels fixed to the world.
Give each physical fixture one hit area and a stable ID within that map.
Group faces split by the map compiler, and keep repeated panels on a
single face separate. Aim at the visible glass. A shot into the surrounding
trim or through the invisible light origin misses.

Match the glass to the lights it actually controls using distance, facing
and an unobstructed path. Inspect candidates in a developer view showing
the hit area, ID, linked sources and health. Allow a map-specific override
keyed by map checksum for ambiguous pairs. Leave uncertain fixtures intact.
Exclude sunlight, sky, lava, portals, glowing pickups, decorative trim,
invisible fill lights and anything wired into a switch, puzzle or objective.

## Implementation order

1. **Prove the lighting change.** Toggle just the first panel by ID.
   [Q1's enhanced bake](../WinQuake/gl_enhance.c) groups glowing faces
   and combines lights by style. Separate the candidate before grouping.
   Cache its contribution to nearby surfaces and switch its visible glow
   per instance. Recombine affected samples from the intact baseline before
   brightness limits. Switching a shared style would darken unrelated lamps.
   Check player models, shadows, reflected light and water for residual light.
   A break should never trigger a full map bake.
2. **Let weapons break it.** The local server owns fixture health. Use the
   weapon's actual hit point and damage, including Quad. Start with Q1
   pellet traces, then add nails, lightning and explosions. Count each
   pellet once. For splash, use the firing game's falloff and test the path
   to the glass against walls and moving doors. Apply the stronger of direct
   and splash damage from one explosion to each fixture. Preserve projectile
   paths, player damage and map triggers. Client marks and sounds consume
   the break event once.
3. **Give bots the same darkness.** Update
   [BotSV_LightPoint](../WinQuake/sv_botglue.c) with the lost light at the
   sampled position, using server data independent of the camera and graphics
   settings. Check the next [target scan](../WinQuake/bots/QuakeBotBrain.cpp)
   and [cover choice](../WinQuake/bots/QuakeBotCamp.cpp). Preserve line of
   sight, muzzle flashes and sound cues. Start with incidental bot hits.
   Later let a bot spend ammo to darken an exposed crossing when it has
   time and no immediate target.
4. **Extend to Q2 and Q3.** Test Q2 and Q3 weapons on the same two panels
   before changing maps. On Q2 maps, associate the glass with its
   [map lamps](../WinQuake/maplight.h) before the enhanced bake groups
   nearby panels. Account for the original light retained by `r_baked`
   and `r_bakedquake2` on Q1 and Q2 maps respectively. On Q3 maps, use
   [lamp shadow calculations](../WinQuake/gl_shadow.c) to estimate the
   fixture's share of the compiled lightmap. Remove that share once, even
   when the lamp also cast a shadow. Update model lighting and
   [underwater light](../WinQuake/gl_waterlight.c) independently of the
   current shadow budget. Enable only verified fixtures on each map.
5. **Add Q3 networking later.** Include the map revision, fixture IDs and
   remaining health in the initial match state. Send changes with the
   server tick. Late joiners and spectators must see existing damage
   without replaying old break effects. Discard updates from prior levels.

## Acceptance checks

- Capture both panels, a nearby player and an unaffected area before and
  after a hit. The targeted area darkens after the sparks fade. The other
  panel keeps its glow. A muzzle flash briefly lights the dark area.
- Repeat with a miss, a closed door shielding a blast, two simultaneous
  lethal hits and a shot at an already broken panel. Count one break.
- Replay the same bot encounter with the lamp intact and broken. Compare
  first detection at range, then fire from the dark. Check that a wall
  still blocks sight and a nearby opponent remains visible.
- Break every eligible light, respawn, rotate maps and return. Check for
  readable routes, stale light, frame stalls and state leaking across maps.
  With the option off, compare lighting, bot decisions and weapon impacts
  against an ordinary Bot Match.

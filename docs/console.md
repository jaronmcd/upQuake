# Console commands

Press the backtick or tilde key to open the console with the default bindings.
Press Enter to run a command and Tab to complete a name. Enter a setting's
name by itself to see its current value, or use `cvarlist r_` to see settings
whose names start with `r_`. An asterisk marks settings saved to `config.cfg`.

## Playing

| Command | What it does |
| --- | --- |
| `sv_aim 1` | Disable auto-aim (default). Use `sv_aim 0.93` for classic aim assistance. The server controls this setting. |
| `map e1m1` | Start a new game on the named map. |
| `mapinfo q2:q2dm1` | Show a map's format and whether upQuake can play it. `q2:` and `q3:` look in an installed Quake II or Quake III Arena. Also list what an arena holds and what is left out. |
| `map q2:q2dm1` | Play a Quake II map (`glquake` only), with Quake II's movement, weapons and status bar unless `gameplay` says otherwise. Campaign levels play with [Quake II's own game](#quake-iis-campaign), enemies and all. |
| `campaign` / `campaign 2` | Start Quake II's campaign with its opening film (`glquake` only), at the current skill or one from 0 to 3. |
| `map q3:q3dm17` | Play a [Quake III arena](#quake-iiis-arenas) (`glquake` only), with Quake III's movement, weapons and status bar unless `gameplay` says otherwise. |
| `map q2:base1` | Start the campaign without the film. |
| `film ntro` | Show one of Quake II's films. `film` alone passes over the one that's on, as any key does. |
| `gameplay authentic` | Choose how you play from the next map on. `authentic` (default) plays each map as its own game, `quake` plays Quake everywhere, `quake2` plays Quake II everywhere and `quake3` plays Quake III everywhere. See [Quake II's gameplay](#quake-iis-gameplay) and [Quake III's](#quake-iiis-gameplay). On someone else's server, theirs counts. |
| `gameplay_info` | Say which gameplay the current map is using and, for Quake II's and Quake III's, what you carry. |
| `sv_botgameplay mixed` | Choose what a bot match's bots play, from the next map on. `same` (default) is what you play, `mixed` shuffles and balances the available games, and `quake`, `quake2` or `quake3` gives them all that one. A list such as `"quake3 same"` goes round the bots in order. See [mixed bots](#mixed-bots). |
| `game` / `game hipnotic` | List available game folders or restart into an installed game such as Scourge of Armagon. |
| `launcher` | Restart into the launcher to choose another installation, game or map. |
| `path` | List the folders and archives in use, and where settings and saves are written. |
| `save mysave` / `load mysave` | Save or load a single-player game. |
| `botmatch 4 dm4` | Start a local free-for-all on `dm4` with four bots. |
| `botmatch 4 q2:q2dm1` | Start a match in a Quake II arena (`glquake` only). You and the bots play as `gameplay` says. When it ends, the next arena follows. Bots take a few seconds to find their way round a new one. Multiplayer > Bot Match lists the arenas after Quake's maps. Quake III's work the same way: `botmatch 4 q3:q3dm17`. |
| `botmatch 4 dm4 spectate` | Watch the same match. |
| `sv_maprotation mashup` | Choose how a bot match goes from map to map: `normal` (default), `random` or `mashup`. See [map rotation](#map-rotation). |
| `botmatch 6 q3:q3dm12 armed` | Start a local bot match in the armed free camera. |
| `spectate armed` | Arm the free camera in a running local bot match. |
| `camweapon` | List available weapons and show which one is equipped. |
| `camweapon q2:railgun` | Equip the Quake II railgun. Bind a variant with `bind r "camweapon q2:railgun"`. |
| `spectate 0` | Rejoin the match with the normal spawn loadout. |
| `cd info` / `cd play 2` | Check which music tracks are available or play track 2. On a Quake II map these are Quake II's tracks. Use `cd stop` to stop playback. |

In **Follow** mode, move the mouse to orbit the player. After two seconds without mouse movement, the camera eases back behind the player, adjusting for walls. Switching players resets the angle. Use the wheel to switch players and Space or F6 to change cameras.

After a local bot match, `map` restores the previous game mode and player
limit. Use `changelevel` to take the bots to another map instead.

Bot matches need a map with a deathmatch start. Omit the bot count to use
`sv_bots`, initially `8`. Set `sv_botmemory` to `0` to ignore learned routes,
`1` to use existing routes, or `2` to use and save them. The default is `2`.
The `brain` folder beside the program contains routes for stock arenas from
classic Quake, Quake II and Quake III Arena. The game adds compatible routes
to your own when the map and movement settings match. `native_botmemory_clear`
forgets your saved routes for a map.

See [Bot habits](bot-habits.md) for how recorded players influence combat movement, weapon choices and item timing.

### Armed free camera

For the repeatable Linux weapons test, run `./test-weapons.sh` from
`WinQuake`. It starts enhanced on `q3:q3dm12` with the Q1 shotgun, six bots
in fixed Q1, Q2, Q3 order and one-minute rounds. Mash Up uses seed 7. The
map sequence repeats with the same installed maps. The fights can still
play out differently.

The script uses your Steam games and copies your usual settings into a
separate `weapon-test` profile on first launch. It sets Quake II gameplay,
skill 1 and plain bots with learning off. It resets the shotgun preference
on launch. Other weapon preferences persist in the test profile.

Press **F8** in free flight to arm or disarm. Fire shoots with unlimited ammo and can kill bots and change the score. **F7** flies to another player. **F6** or Jump switches cameras. Returning to free flight restores the gun, including across rounds. To rejoin, use `spectate 0` or disarm, release Fire and press it again. During training, F8 still marks issues.

In a base-game bot match, `glquake` offers all 28 weapons when all three games and the Q3 player library are available. It skips missing games. Mission packs keep their own weapon controls.

| Input | Command | Action |
| --- | --- | --- |
| Wheel | `camweapon next` / `camweapon prev` | Switch families. |
| Shift + wheel | `camweapon variantnext` / `camweapon variantprev` | Switch variants in the current family. |
| 1–9 or 0 | `camweapon 7` for rockets | Select a family. Press again to cycle variants. |

Slots 1–8 follow Quake's order with melee, shotguns, double shotguns, rapid fire, heavy rapid fire, grenades, rockets and energy weapons. **9** selects railguns and **0** selects BFGs. Slot 6 includes Q2 hand grenades. Slot 8 includes the lightning guns, blaster, hyperblaster and plasma gun.

A direct pick or a variant change saves the preference for that family across restarts. For example, select `camweapon q3:rocket`, scroll to energy weapons, then scroll back to get the Arena launcher again.

### Captured weapons

Use `sv_weapondrops 1` in a local mixed base-game bot match. The default
is `0`. To test in the same match as the armed camera, start
`./test-weapons.sh` from `WinQuake`, open the console and enter

```text
sv_weapondrops 1
spectate 0
```

Kill an opponent holding another game's weapon and walk over their
backpack. Only the killer can claim that gun. The pickup leaves your
current weapon and saved preferences alone. You keep your own movement,
armor and normal map pickups. Bots can claim guns too.

Use `lootweapon` to list usable weapons and ammo. The star marks the
equipped gun. While carrying a captured weapon, use the same number keys,
wheel and Shift + wheel as the camera. For example, tap **7** again to
cycle launchers or use `lootweapon q3:rocket` to select a captured Arena
launcher directly. `gameplay_info` shows who currently has a captured
gun equipped.

The gun comes with up to 5 rockets, grenades or slugs, 10 shells, 30
rapid-fire or energy rounds, 50 Q2 BFG cells or 3 Q3 BFG shots, limited
by what was left. Melee weapons and the blaster need no ammo. Only
another drop of the same gun can refill it, up to the same limit. Running
out returns you to your own weapons. Death, spectating, changing maps or
switching the option off clears captured guns.

## Map rotation

**Map rotation** in Multiplayer > Bot Match, or `sv_maprotation`, sets where a
bot match goes when a round ends.

| Setting | Next map |
| --- | --- |
| `normal` (default) | The one the level names, as before |
| `random` | Any map of one game: the selected map's in the menu, the starting map's in the console |
| `mashup` | Any map of any installed game |

A shuffled rotation plays every map once before any comes back, and takes one
from each game in turn while each has some left. Only maps with a deathmatch
start that can be played here are included. The menu shows how many there are.
In `glquake` that takes in Quake II's and Quake III's arenas. The same rotation
works with any `gameplay` and `sv_botgameplay`, playing or spectating.

Each map is a round of its own. It ends at `fraglimit` or `timelimit`, whichever
comes first. The standings and the next map are shown for a few seconds, and
the next round starts by itself with scores and clock at zero. The bots, skill
and settings stay. With both limits at `0`, only a level's own exit ends a round,
where it has one.

`timelimit` is in minutes: `timelimit 0.5` is 30 seconds. The clock runs while
bots find their way round a new arena. That usually takes under ten seconds, but
it can take nearly 30 on a few (`q3:q3ctf2`), so give rounds 2 minutes or more
if every one should be a fight.

- `botmatch 15` starts on a map the rotation chooses. `botmatch 15 q3:q3dm17`
  starts there, and that map counts as played.
- `sv_maprotation` can be changed during a match. It counts from the round's end.
- `changelevel dm4` plays `dm4` next and the rotation goes on from there. `map`
  ends the match and the rotation.
- A map that can't be loaded is passed over for the rest of the match. If none
  is left, the match ends.
- Bot training keeps its own order, whatever the rotation.
- `sv_maprotationseed 7` gives the same order again with the same maps installed.
  `0` (default) is another order each match.

To leave a mixed match of 15 running through every game's maps:

```
glquake +sv_maprotation mashup +sv_botgameplay mixed +fraglimit 0 +timelimit 0.5 +botmatch 15 spectate
```

The console names the seed, the number of maps, each round's map, why it ended
and what's next. `-condebug` keeps that in a file.

## Water appearance

In `glquake`, open **Options → Enhanced video → Water Quality** and use the
arrow keys. Changes apply immediately and persist across restarts.

| Level | Console command | Wave updates per second | Light samples per ray | Surface detail |
| --- | --- | ---: | ---: | --- |
| Low | `r_waterquality 0` | 60 | 0 | Waves, transparency and refraction |
| Medium | `r_waterquality 1` | 90 | Up to 6 | Adds foam, visible wake trails and underwater lighting |
| High (default) | `r_waterquality 2` | 120 | Up to 12 | Adds caustics and screen-space reflections |
| Ultra | `r_waterquality 3` | 180 | Up to 20 | Adds finer nearby ripples in reflections |

Balanced selects Medium and Full selects High. The graphics presets also
set individual effects, including turning off Light in water on Balanced.
Moving only the water slider preserves those settings. The rates above are
targets for active liquid surfaces. Ultra increases time resolution while
keeping the same spatial grid. Swimming, buoyancy and blast pressure stay
the same at every level.

Sun shafts (`r_sunshafts`) have a separate sample budget. From Low through
Ultra, rays entering water use up to 4, 8, 12 or 16 samples. Underwater
views use up to 6, 10, 16 or 20. Short rays use fewer samples. As the camera
moves, the renderer projects each visible point into the previous view
and blends shaft lighting where the depths agree. Camera cuts, field of
view changes and crossing the waterline reset the blend.

With dynamic shadows enabled, up to four nearby submerged objects dim
the shafts and caustics. The renderer approximates each object with a
sphere, so shadows soften with distance and omit fine silhouette details.

On drivers that support glints, `r_glints` also controls reflections from
dynamic lights with shadow maps, including rockets and explosions.

Enhanced water sizes its pixels to each surface texture's resolution.
At the default `r_waterpixels 1`, a 64×64 texture has 64 pixels across each
repeat and a 256×256 texture has 256. The pixels move with the surface
texture and soften in the distance.
Reflections, refraction and underwater lighting stay smooth at every setting.

For a chunkier texture, try the following in `glquake`.

```text
r_enhanced 1
r_liquids 1
r_waterpixels 2
```

Use `0` for ordinary texture filtering or `2` through `4` for larger pixels.
This setting affects enhanced water in all three games and resets to `1`
at startup. **Y** restores the classic surface without changing the setting.

On maps loaded with `map q3:`, enhanced water, slime and lava take their
colors from Quake III's materials. Use `r_liquids 0` to restore the original
surfaces. Liquids in authored fog always keep Quake III's surface.

In both standalone Arena and `map q3:`, enhanced clear water uses one
surface texture that moves with the waves. When the material multiplies
several ripple textures together, their combined average brightness and
the map's lightmap still light the pool. Setting `r_watertexture 0`
removes the surface detail while keeping that lighting. Classic mode
keeps the original scrolling layers.

Longer views through water lose warm colors first. Deeper water also takes
on more of the texture’s color. Use `r_murk` to adjust fog density separately.

- `r_watertexture` controls surface texture strength from `0` to `1`.
  `r_waterwaves` controls surface swell from `0` to `2`.
- With `r_waterlight` enabled, nearby lamps and flashes light the inside of
  water in all three games' maps, and affect the strength
  of caustics and the brightness of drifting sediment. On maps loaded
  with `map q3:`, `r_waterlightinfo` reports whether lamp tracing is still in progress.
  Use `r_waterlightinfo wait` to finish tracing before inspecting the results
  or taking a screenshot on the next frame. Use `r_caustics` to
  adjust the patterns on submerged walls and floors and the moving light
  reflected onto nearby walls and low ceilings. Both patterns bend with
  the surface swell, wakes and splashes. Caustic highlights soften with
  depth and fade into the shadows under ledges. All three map formats
  use the same strength setting. With `r_dynshadows` enabled,
  up to four nearby submerged models can interrupt the light patterns.
  With `r_weaponfx 1`, and `r_beamlight` and `r_waterlight` enabled, a lightning gun hit sends
  a brief blue pulse through nearby water. With `r_splashes` enabled,
  the lightning gun throws a spray of Quake particles where the beam
  crosses water or slime. The spray catches the light at the surface.
- `r_poolmist` controls the mist lying over pools of water and slime in
  all three games' maps, from `0` for none to `2`. It ends at the pool's edge, shows
  only where the room is lit, and never hides more than about two fifths of
  what's behind it. There's none where a Quake III map has fog of its own.
  The Balanced preset turns it off.
- `r_lightflares` controls the faint glow round lamps, from `0` for none to `2`.
  Quake III's maps say where theirs belong. On Quake II's maps it's round
  glowing panels, and on Quake's round fires and lit wall panels. It fades up
  close, from the side and behind walls, and lights nothing. The Balanced
  preset turns it off.
- `r_fogvolumes 0` hides the fog Quake III's maps are made with. It's part of
  the map, so it's drawn with `r_enhanced 0` too.
- `r_teleportlayers` controls two more swirls turning over a teleporter's own,
  from `0` for none to `2`. `r_teleportviews 0` hides the place it leads to.
- `r_wetrim` controls the damp band along liquid edges from `0` to `1`.
  With enhanced lighting, the wet surface above water catches highlights
  as the viewing angle changes. The same setting controls the sheen on
  monsters and weapons as they dry after leaving the water.
- `r_shorefoam` controls foam along walls and in wakes from `0` to `2`.
  Players have a thin foam ring only where they cross the surface.
  Submerged swimming still moves the water.
  `r_splashes 0` disables wakes and suspended sediment along with splashes.
  The more damage a weapon does, the harder it splashes, whichever game it's
  from.
  Larger bodies leave wider wakes. Underwater blasts stir sediment.
  A rocket or grenade pressure wave pushes bubbles outward as it passes,
  then they resume rising. Shallow blasts lift a broader patch of water
  before it settles into ripples. With `r_weaponfx 1`, underwater rocket and
  grenade blasts are a bubble of fire, with silver and blue bubbles that rise
  and dark grit that sinks. With `r_weaponfx 0` they're the game's usual fireball.
  Hard entries throw a curved sheet of water.
  Underwater rockets leave a short blue-white glow among the bubbles.
  The impact flash expands and fades while the bubbles drift with the
  current. Bubbles can split as they rise. Small surface
  contacts and drips from overhead stone bend reflections without waking
  the whole pool.
  Disturbed water spreads reflected light until the waves settle.
- `snd_underwater` controls how much sound is muffled from `0` to `1`.
  High frequencies fade further as the listener dives deeper. When both
  the listener and the explosion are underwater, `snd_underwater` and
  `snd_reverb` also control two low echoes. Set either to `0` to mute them.
- `r_waterwarp` controls underwater distortion and the brief ripple across
  the view when you surface. Bubble motion and surface waves continue
  with `r_waterwarp 0`.

Sediment, bubbles and blood follow the map's water currents. In still
water they drift gently. This effect leaves player movement unchanged.

## Enhanced video settings

Press **Y** during play or demos to switch between classic and enhanced video.
It works in all three games, native Quake III included, and keeps your settings.
Use **Options → Customize controls → enhanced video** to change the key, or
type `bind y toggleenhanced` in the console to restore it. In native Quake III
it's under **Setup → Controls → Misc**.
Set `r_enhanced 1` to enable enhancements or `r_enhanced 0` for classic mode.
Choose **Classic**, **Balanced** or **Full** with the **Graphics preset** row in
**Options → Enhanced video**. **Classic** is the same as `r_enhanced 0`. It keeps
your other settings, and they're back when you leave it. **Custom** shows when
they match neither of the others. The menu shows the settings available in your
build. Use `0` for off and `1` for on where the table says **Toggle**. Ranges
show the lowest and highest menu choices. The macOS menu omits **Every light
live**, **Light once a texel**, and **Glints**.

### Lighting and surfaces

| Menu label | Setting | Values |
| --- | --- | --- |
| Lighting | `r_enhancedlighting` | Toggle |
| Auto Color | `r_lamphue` | `0` off, `0.6` default, up to `1.2` for stronger color |
| Fire flicker | `r_fireflicker` | `0` off, `1` default, up to `2` |
| Pulsing lamps | `r_lamppulse` | `0` steady, up to `1` default. Quake III maps only. |
| Mirrors and portals | `r_reflections` | `0` off (black), `1` drawn at half size, `2` whole, the default. Quake III maps only. |
| Sunlight | `r_sun` | `0` to `1.6` |
| Sky light | `r_skylight` | `0` to `2` |
| Light on models | `r_modellight` | Toggle |
| Smooth model light | `r_modelblend` | Toggle |
| Shadows | `r_dynshadows` | `0` off, `1` on, `2` finer |
| Shadowed lights | `r_shadowlights` | `0`, `2`, `4`, `6`, `8`. On macOS use `0`, `1`, or `2`. |
| Every light live | `r_livelights` | Toggle |
| Light once a texel | `r_texellight` | Toggle. Requires OpenGL 4.3 and cube-map arrays. |
| Contact shadows | `r_contactshadows` | `0` off, `1` default, up to `2` |
| Shadows of flashes | `r_flashshadows` | Toggle |
| Bounce of flashes | `r_flashbounce` | `0` to `2` |
| Bounce off doors | `r_bouncemovers` | Toggle |
| Sun shafts | `r_sunshafts` | `0` to `2` on maps with sunlight. |
| Quake III's fog | `r_fogvolumes` | Toggle |
| Glow round lamps | `r_lightflares` | `0` off, `1` default, up to `2` |
| Relief | `r_relief` | `0` to `2` |
| Joint relief | `r_reliefjoints` | `0` to `2` |
| Worn edges | `r_wornedges` | `0` to `2` |
| Rock relief | `r_rockrelief` | `0` off, `1` default, `2` deeper |
| Roundness | `r_reliefround` | `0` square, `1` round, `2` rounder, `3` roundest |

**Stone and brick** use the mortar in the original texture to locate
individual blocks. Each block can tilt and stand out from its neighbors
while staying within the original wall. Roundness controls how far its edges roll into the mortar.
Worn edges controls chips at mortar lines and broader patches of erosion
on exposed corners and ledges. Set `r_wornedges 0` to keep the original
outline. Set `r_reliefjoints 0` to disable the joints as well.
When the map reaches its wall triangle budget, additional walls still
use the block shapes for lighting. Collision stays unchanged.

**Rock relief** follows dark veins in rock textures on steep, dry walls.
It cuts shallow facets into the surface and varies the width of worn
rock corners. Set `r_rockrelief 0` to keep only the usual edge wear.
Cliffs can use up to a quarter of the existing wall triangle budget.
Changing the setting rebuilds the geometry and shadows.

**Auto Color** gives uncolored map lights a tint from nearby fixtures,
lava, slime and walls. Small patches of glow have less influence than
a nearby light panel. The slider also controls how much local material
color appears in reflected light. Explicit light colors and the colors
of torches, flames and fluorescent lights stay fixed. Leaving the menu
rebuilds the lighting once, which may briefly pause the game.

Animated wall panels cast light onto nearby surfaces. The brightest frame
sets the source position and hue. The current frame controls brightness,
and indirect lighting uses the cycle average. Set `r_glowlights 0` to turn
off light cast by glowing walls while keeping the bright pixels visible.

Use `r_lightinfo 8` to inspect the eight nearest lights and their color
sources, and how the enhanced light compares with the map's own. Set
`r_walltint 0` to ignore wall tint when choosing lamp colors.

Quake II's maps get enhanced lighting too, from the lamps, glowing panels
and sky their makers placed. `r_bakedquake2` sets how much of the map's own
light stays in the mix, from `0` to `1` (default `0.6`). `r_baked` does the
same for Quake's maps (default `0.4`). Where the map's own light is darker,
the enhanced light is held back and the map's own takes its place, so shadows
stay black; the higher these are, the more that holds, and at `0` nothing is
held. Flashes, rockets and other passing lights still light the dark.

`r_contrast` deepens the darks of the enhanced look (default `1.2`; `1` is
none). Quake II's maps have deep ones already, so there it counts half.

On Quake III maps, light from lamps, glowing surfaces, fog, sky and sun
bounces off the walls. The engine calculates this in the background while
you play. The original lighting stays visible until the new light fades in.
Glowing surfaces and surfaces that share lightmap pixels keep their original
lighting. Players, monsters and items take their light from the same
calculation, so they match the walls.

`r_bakedquake3` sets how much of the original lighting to keep. Use `0` for
the new lighting alone or `1` for the map's own lighting (default `0.4`).
It applies to models too. At any setting, as much of the map is as dark or as
bright as its makers had it, and where the map's own light is black the new
hardly adds to it unless this is `0`, so shadows stay
deep and highlights bright. As in Quake III, strong light can take a wall to
twice its own color, with the enhanced look on or off.
On these maps, `r_lightinfo 0` waits for the new lighting, finishes the
fade and compares the two, with how dark the
darkest tenth of each is and how bright the brightest. There 255 is a wall's
own color, and 510 the most its light can show. This can pause play for several seconds.

Some of their lamps blink, flicker or fade in and out: warning lights, jump
pads, torches. With the new lighting, the light they cast on walls, players
and water goes up and down with them. `r_lamppulse` sets how far, from `0`
for steady light to `1` (default). The original lighting that stays in the
mix doesn't change, so a higher `r_bakedquake3` makes the effect weaker, and
`1` turns it off. The way bots see is the same at every setting.

Set `r_enhancedlighting 0` to see a map's own light alone.

Torch and flame lights spread their light more evenly within their original
radius. Fire flicker varies each flame independently and smooths the two
standard Quake flicker patterns. White flames and flames with a map-defined
color keep their hue. Set `r_fireflicker 0` to keep the softer falloff and
use only the map's own animation. Switches and custom sequences keep their
original timing at every setting.

With Smooth model light enabled, the light on a monster, player or weapon
changes over about a tenth of a second as it moves between lit and dark
places. Set `r_modelblend 0` to have it change in steps.

For world lighting, `r_pixellight 1` shades on the texture grid and
`r_pixellight 0` gives smooth shading.

`r_shadowsourceradius 4` (default) softens moving shadows from map lights.
Edges stay sharper near the object casting the shadow. The filter spans
at most one source radius on either side of an edge to preserve narrow
gaps. Doors, lifts and crushers dim the whole lamp only as they cross
its source radius plus a one-unit allowance for shadow clipping. When a
moving surface clears the lamp, the light returns over up to 0.2 seconds.
Set the radius to `0` for sharper shadows and fewer shadow samples.

`r_flashbounce` sets how much of the light of muzzle flashes, rockets and
explosions comes back off the walls on all three games' maps. Quake and
Quake II calculate visibility during the lighting bake. On Quake III maps,
the engine calculates visibility in the background. `r_bounceinfo` waits
for that work to finish and shows what bounced in the last frame.

On Quake II's and III's maps, players, monsters, items, doors, rockets
and grenades cast shadows from lamps and sunlight. They need enhanced
lighting and `r_dynshadows`. `r_shadowlights` sets how many lamps cast
at once. The shadows fall on the map and on players, monsters and items,
but not on the gun in your hand. On Quake III maps the light grid limits
how much ambient light a shadow can remove.

With `r_flashshadows` enabled, rockets, muzzle flashes and explosions
share up to four shadow maps (one on macOS). Close calls favor lights
already selected. When a stronger light takes over, the outgoing shadow
fades out and the incoming shadow fades in. The light itself stays on
for the duration of the effect. This works on Quake II and Quake III maps
too. On Quake III's, `r_maplights` sets how bright the flashes are.

With enhanced lighting, `r_liquids` and `r_dynshadows` on, bridges and other
solid overhangs shade lava and its banks. The hottest streaks keep most of
their glow. The engine checks for overhead cover when the map loads, so
the shade stays visible when you look away from the bridge. Moving objects
don't affect this calculation.

On every game's maps, contact shadows gently darken visible corners and
places where objects meet the floor or a wall. They use the current view's depth buffer, so
objects outside the view have no effect. The Full preset sets them to
`1` and Balanced turns them off to save GPU time.

With Every light live enabled, lights close to moving surfaces get priority
for dynamic shadows, even when viewed from a distance. Highlights and
texture relief on moving surfaces follow the lights that reach them.

With Bounce off doors enabled, reflected light blends as doors and lifts
move. The warm glow on nearby walls also follows how much lava the moving
floor exposes. `r_lavalight` controls the strength of the glow and defaults
to `1`. Rotating doors and platforms update reflected light on their faces and nearby walls as they turn.
Set `r_bouncemovers 0` to skip the background updates during movement.

### Liquids

With enhanced liquids on, cutaway views from inside solid geometry tint
submerged walls, floors, pickups and characters. The haze builds gradually
below the waterline, with less red at depth. It uses the pool's color and
`r_murk` density and works with caustics off.

| Menu label | Setting | Values |
| --- | --- | --- |
| Water | `r_liquids` | Toggle enhanced liquid rendering |
| Caustics | `r_caustics` | `0` to `2` |
| Light in water | `r_waterlight` | `0` to `2` |
| Blood in water | `r_waterblood` | `0` to `2` |
| Glints | `r_glints` | `0` to `2` on compatible drivers |
| Splashes | `r_splashes` | Toggle |
| Slowed in liquids | `sv_liquiddrag` | Toggle drag on thrown objects in liquids |

### Combat and animation

| Menu label | Setting | Values |
| --- | --- | --- |
| Particles | `r_particles` | `0` classic, `1` enhanced |
| Particle size | `r_particlescale` | `0.25` to `2`, default `1` |
| Weapon effects | `r_weaponfx` | `0` for id's own, the default. Every weapon looks as it did in its own game. `1` for upQuake's, one look for all three games' weapons. Damage and sounds stay the same. |
| Weapon marks | `r_marks` | `0` to `2`. The more damage a weapon does, the larger its mark. On every game's maps. With id's own weapon effects, only Quake III's weapons leave marks, as in their own game. |
| Pellet mark size | `r_impactmarkscale` | `0.25` to `2`, default `1`. Applies to new marks. |
| Blood amount | `r_blood` | `0` to `2` |
| Blood stays | `r_bloodtime` | `60`, `120`, `300`, or `600` seconds. Use `0` for always. |
| Wounds | `r_wounds` | Toggle |
| Nails left | `r_nails` | Toggle. Needs upQuake's weapon effects. |
| Spent shells | `r_shells` | Toggle the shells and bullet casings that guns of all three games throw out, and Quake II's soldiers' and machinegunners'. With id's own weapon effects, only Quake III's guns throw them. |
| Blast moves litter | `r_litterblast` | Rocket and grenade blasts scatter nearby loose shells and nails on dry ground and along submerged floors. A second blast can redirect up to two airborne pieces without adding lift. Embedded nails stay put. Default on. |
| Rocket wake | `r_litterrockets` | Passing rockets nudge loose litter within 20 units. Default on. |
| Bodies move litter | `r_litterland` | A hard ragdoll landing nudges up to two loose pieces within 24 units on dry ground. Default on. |
| Steps move litter | `r_littersteps` | A moving player or monster with animated foot contacts nudges one loose piece as the foot comes down. Default on. |
| Doors and lifts | `r_litterbrush` | Sliding doors push loose pieces and translating platforms carry them. Rotating brushes are excluded. Default on. |
| Ragdolls | `cl_ragdolls` | Toggle |
| Hit reactions | `cl_hitreactions` | Toggle |
| Living bodies | `cl_liverigs` | `0` only when hit, or up to `4`, `8`, `12`, or `16` living rigs |
| Kill cam | `cl_killcam` | Toggle |
| Smooth animation | `r_lerpmodels` | Toggle |
| Smooth movement | `r_lerpmove` | Toggle |

Water drops thin blood where they hit a stained surface. Scorch marks clear some blood beneath them. Underwater explosions push existing blood into neighboring water cells. With enhanced particles enabled, shaded particles catch nearby lightning using the beam’s current color and brightness.

Quad explosions can move up to 12 pieces within 160 units, compared with six within 96 units for ordinary blasts. They give litter 50% more sideways speed with the same lift. With enhanced particles on, Quad adds up to 96 brief sparks in air or 48 extra particles underwater, subject to the available particle pool. Use `r_litterinfo` to inspect the most recent reaction.

`cl_ragdolls` covers Quake II's and Quake III's players and bots too, on every game's maps, and the player and monsters in Quake II's campaign. Bodies follow doors, lifts and fans that slide or turn. Campaign monsters that explode and its largest bosses keep their own deaths. In [Quake III Arena by itself](#quake-iii-arena-by-itself) everyone falls as one too. A body in a saved game loads as Quake II's own corpse.

`cl_hitreactions` covers them as well. id's animation stays in charge, and the hit pushes the body off it: the part struck gives way, the torso leans with the blow, and the body returns to the animation in about a second. A shotgun blast lands as one blow. A monster killed while it flinches falls from that pose. The supertank, hornet, Jorg, Makron and prisoners on a cross keep id's own pain frames, and so do you unless you're seen from outside (`chase_active 1`). Quake III has no frames of pain for its players' bodies, so theirs bend the way the hit went and straighten again.

`cl_liverigs` keeps Quake II's players, bots and campaign monsters, and Quake III's players and bots, on their rigs while they live, nearest first. id's frames still lead. Added to them, each foot finds the floor beneath it and holds its place, stepping round after a turn. The body leans into a change of speed, the shoulders and weapon trail a turn, and the knees give on landing. Flyers bank, and a barracuda's tail follows its turns. Players use `cl_playerlean`, `cl_playerfeet` and `cl_playerland`; monsters use `cl_monstermotion`. In Quake II's campaign, only Quake II's own bodies and Quake III's player have this. The bodies that keep id's pain frames have none of it. Quake III's legs and torso already step and swing round after a turn, so on its players only the weapon trails.

In locally hosted OpenGL games, `cl_monstermotion 1` (default) adds terrain contact, turning and landing motion to supported monsters. Dogs place four paws independently and Vores place three feet. Spawns stretch in flight and compress on landing. Scrags bank and Rotfish trail their tails through turns. Use `cl_monstermotion 0` to compare the original live rigs. Smooth animation, ragdolls, hit reactions and a positive `cl_liverigs` budget are needed for continuous motion.

With Smooth animation on, the OpenGL renderer advances the player's axe and gun run cycles by horizontal distance traveled. Walking slows the steps and backpedaling reverses the walking cycle. As movement stops, the player settles into the standing pose with both feet down. In locally hosted games, grounded players and bots with active living rigs start blending toward standing below 128 units per second, even during brief changes of direction. Full-speed running keeps the original timing. This changes only how the player looks.

The stock third-person player also blends between firing poses. Each shot starts immediately, with slight variation in how quickly the player recoils and settles. Aim, firing rate and first-person weapon animations stay unchanged.

In locally hosted games, `cl_playerlean 1` (default) adds a small upper-body lean and shoulder lag during acceleration, braking and turns. The head follows small changes in view direction first. The shoulders follow the turn and rotate slightly opposite the leading leg during a walk. Sideways and diagonal steps follow the direction of travel. Steps shorten when backing up or reversing direction. The hips shift toward the foot closest to its own patch of ground. During slow turns, the feet take short steps to catch up with the shoulders. With `cl_painturn 1`, the chest and head turn together during a flinch, preserving the neck motion of the original gun or axe animation. Players briefly lean against heavy hits as they regain balance. This applies to grounded players and bots with active living rigs. Enable Smooth animation, Ragdolls and Hit reactions, and set Living bodies above zero. Use `cl_playerlean 0` to turn off just this motion.

On the same live player rigs, `cl_playerfeet 1` (default) checks the floor under each boot while standing or walking, including on moving platforms. Each leg can reach down seven units or lift nine. When both boots are low, the pelvis tilts slightly toward the lower tread. The adjustment fades out between 200 and 280 units per second, preserving the full-speed run. On fixed ground, a low boot can hold its place for up to 0.16 seconds during a step, turn or stop. Lifting the foot or reaching more than four units releases the hold. On a sudden reversal the lower boot can plant again before the next swing. Moving platforms keep terrain adjustment alone. Use `cl_playerfeet 0` to disable both effects.

`cl_playerjoints 1` (default) adds a small knee bend as a walking player takes weight and lifts the trailing foot. Elbows adjust as the hands follow the weapon. The effect eases out at rest and fades away at full running speed. Set `cl_playerjoints 0` to compare with the original joint motion while keeping the other player effects. See the [locomotion notes](locomotion.md) for the movement references and comparison steps.

`cl_playeridle 1` (default) lets the player settle into the original standing animation before adding a small breath and weight shift. The feet stay planted and the head keeps its angle. After sustained running or swimming, the first breaths are slightly deeper and quicker. The player returns to the original pose between breaths. Use `cl_playeridle 0` for the original idle cycle throughout.

With a local server and live player rigs, `cl_playeraim 1` (default) aims the third-person gun along the firing direction for players and bots. It uses the game's aim result when available and otherwise follows the view. Each gun has its own kick and recovery, with slight variation between shots. The lightning gun keeps the barrel steady while the shoulder absorbs the pulse. A hit can interrupt recoil until the next shot. An arm hit interrupts more of the kick than a leg hit. Grounded players keep stepping or plant their feet as they slow down during fire. Looking steeply down moves the grip forward to clear the hip. While standing or walking, the boots stay level as the player looks up or down. The gun keeps its shape as it returns across the chest. Use `cl_playeraim 0` to return to the stock firing poses with the existing interpolation. This setting only affects visuals. It leaves shot spread, projectile paths, bot decisions and first-person controls unchanged.

On these rigs, `cl_playerinertia 1` (default) lets the joint motors finish abrupt changes between actions. With lean enabled, the head and hands follow changes in speed with a slight delay. Heavier guns ride lower and closer across the chest during a walk and trail farther through turns. The grip relaxes slightly with each idle breath. Both hands move with the grip. Switching to a gun briefly lowers the hands while standing or walking. Firing immediately takes priority. After a hit the rig eases back to the animated pose as muscle control returns. Full-speed running keeps the original head angle. The firing arm and gun still reach the shot pose immediately. When a player dies on a live rig, the limbs carry some of their motion into the ragdoll. The extra speed and spin from a flinch are limited separately from the killing blow. Use `cl_playerinertia 0` to compare with the original transitions while keeping your lean setting.

`cl_playerland 1` (default) bends the knees at push-off, draws the legs up in midair and extends them on descent. The boots trail the hips briefly at takeoff. The hips lower on landing. Jump timing stays unchanged. Faster descents produce a deeper bend, up to four units. Recovery takes 0.14 to 0.30 seconds depending on impact speed. Use `cl_playerland 0` to disable it.

`cl_playerswim 1` (default) blends from wading to alternating kicks at waist depth. Players rise and fall slightly with each stroke, lean into dives and straighten as they surface. Passive sinking keeps the slower treading rhythm. The model dips slightly on fast entries. When wading out, the feet settle before the shoulders. Jumping out lets the last kick fade into the airborne pose. Stroke timing and weapon handling vary slightly by player slot. The knees bend as the heels trail each kick. The feet trail through turns. Both hands stay on the gun, while an axe leaves the free arm available to paddle. Firing and axe swings retain their upper-body poses. Use `cl_playerswim 0` to restore the original underwater animation.

### Sound

| Menu label | Setting | Values |
| --- | --- | --- |
| Sound voices | `snd_voices` | `8`, `16`, `32`, or `64` simultaneous dynamic sounds |
| Sounds follow | `snd_follow` | Toggle |
| Muffled by walls | `snd_occlusion` | `0` to `1` |
| Dulled by water | `snd_underwater` | `0` to `1` |
| Room reverb | `snd_reverb` | `0` to `2` |
| Doppler | `snd_doppler` | `0` to `4` |
| Rocket motors | `snd_rockets` | `0` to `1` |
| Splash sounds | `snd_splashes` | Toggle enhanced splash sounds |

## Gamepad

Use `joystick 1` to re-enable the gamepad. In the **Custom** stick layout, run
`joyadvancedupdate` after changing any `joyadvaxis` mappings. Use `cvarlist joy`
to find the separate yaw and pitch sensitivity and dead-zone settings.

## Launch options for installed games

| Option | What it does |
| --- | --- |
| `-basedir <folder>` | The folder that holds `id1` or `rerelease`. |
| `-game <folder>` | A mod's folder inside it. |
| `-userdir <folder>` | Where settings, saves and everything else upQuake writes go. |
| `-rules quake2` | Play [Quake II by itself](#without-quake), in `glquake`. |
| `-rules quake3` | Play [Quake III Arena by itself](#quake-iii-arena-by-itself), in `glquake`. |
| `-quake2dir <folder>` / `-quake3dir <folder>` | The folders that hold `baseq2` and `baseq3`. Without these, upQuake uses the ones added in the launcher, then looks beside Quake. |
| `-launcher` | Open the launcher even when Quake is found. |

## Mixed bots

With `sv_botgameplay mixed`, or **Bots play** set to **balanced random mix**
in Multiplayer > Bot Match, bots of
all three games play one match (`glquake` only). Each has its own game's movement,
weapons, health and armor rules, and looks. `gameplay` still says what you play.

- **Pickups** look like the game you play. Each player gets their own game's
  equivalent, so one rocket launcher on the map is Quake's to one bot and Quake
  III's to another. No one carries another game's weapons.
- **Who's who:** the rankings show Q1, Q2 or Q3 beside each name, and so does
  `botstatus`. Bots keep their game through deaths and map changes.
  Each game has [its own roster](bot-habits.md#rosters-by-game). Try
  `sv_botgameplay mixed` followed by `botmatch 15 q2:q2dm1 spectate` for
  five bots from each game when all three are installed.
- **Navigation** is made for each game's movement, and what bots learn of a map
  is saved for each. On a map with none ready, that can take a few seconds more.
- Each new match shuffles the available games once per group of bots.
  With all three installed, each group of three has one Q1, one Q2 and
  one Q3 bot. Eight bots split 3/3/2, with a random game getting two.
  Adding or removing bots keeps the counts within one of each other.
  To repeat a fixed order, use `sv_botgameplay "quake quake2 quake3"`.
- `bottrain auto` measures the routes of the first bot's game only.

## Quake II's gameplay

On Quake II maps you get Quake II's own movement, weapons, armor, pickups,
sounds and status bar, taken from id's released source and your installed
copy of the game. Set **Gameplay** in Single Player or in Multiplayer > Bot
Match, or `gameplay` in the console, to play them as Quake instead, or to
[play Quake's maps as Quake II](#quake-iis-gameplay-on-quake-maps).

| Key | Weapon |
| --- | --- |
| 1 | Blaster |
| 2, 3 | Shotgun, super shotgun |
| 4, 5 | Machinegun, chaingun |
| 6 | Grenade launcher |
| 7 | Rocket launcher |
| 8 | Hyperblaster |
| 9 | Railgun |
| 0 | BFG10K |
| G | Hand grenades: hold Fire to cook one, release to throw |

Powerups wait until you use them, as in Quake II. The last one you picked up
is selected, and its picture is at the right of the status bar.

| Key | Item | To bind it elsewhere |
| --- | --- | --- |
| Q | Quad damage | `impulse 16` |
| I | Invulnerability | `impulse 17` |
| E | Environment suit | `impulse 18` |
| B | Rebreather | `impulse 19` |
| S | Silencer | `impulse 20` |
| P | Power armor on or off. It runs on cells | `impulse 21` |
| ] and [ | Select the next or previous item | `impulse 22`, `impulse 23` |
| Enter | Use the selected item | `impulse 24` |

These letters and brackets, Enter, 9, 0 and G work only if they aren't bound to
something else. Quake binds Enter to jump, and many players bind E, Q or S to
moving, so bind the impulse to a free key there: `bind f "impulse 24"`. The
BFG10K is `impulse 15`, hand grenades `impulse 14` and the railgun `impulse 9`.

You can hold two of each powerup on Normal, one on Hard and Nightmare, and
any number on Easy.

In single player, `give a` hands out every weapon and full ammo. `give 1` to
`give 9` hand out one weapon, and `give 0` the BFG10K. `give p` hands out the
powerups and power armor. `give s 50` sets shells, and `b`, `r`, `g`, `c` and
`l` set bullets, rockets, grenades, cells and slugs.

Saved games keep all of this, and load with Quake II's gameplay whatever
`gameplay` says. Older versions of upQuake refuse them.

Not there yet:

- A choice of player. Others see Quake II's male grunt with the weapon in hand,
  or Quake's player in team games, where its colors tell the teams apart.
- Bots' hand grenades.
- Quake II's gameplay in the software renderer.
- A playthrough of Quake's mission packs. In tests every level loads, saves and
  gives up its new pickups, every way out works, and both endings play. Nobody
  has played them through.

## Quake III's gameplay

In Quake III's arenas you get Quake III's own movement, weapons, armor,
pickups, sounds and status bar, taken from id's released source and your
installed copy of the game. Set **Gameplay** to Quake III in Multiplayer > Bot
Match, or type `gameplay quake3`, to play Quake's and Quake II's deathmatch maps
that way too: `gameplay quake3`, then `botmatch 4 dm4`. Set it in Single Player
to play Quake's campaign, or
[Quake II's](#quake-ii-campaign-gameplay), as Quake III's player.

| Key | Weapon |
| --- | --- |
| 1 | Gauntlet |
| 2, 3 | Machinegun, shotgun |
| 4, 5 | Grenade launcher, rocket launcher |
| 6, 7 | Lightning gun, railgun |
| 8 | Plasma gun |
| 9 | BFG10K |
| Enter | Use the medkit or personal teleporter you carry (`impulse 24`) |

Enter and 9 work only if they aren't bound to something else. Quake binds Enter
to jump: `bind f "impulse 24"` puts it on a free key.

What you find on the other games' maps becomes:

| Quake | Quake II | Quake III |
| --- | --- | --- |
| Double-barrelled shotgun | Shotgun, super shotgun | Shotgun |
| | Machinegun | Machinegun |
| Nailgun | Hyperblaster | Plasma gun |
| Super nailgun | Railgun | Railgun |
| Grenade and rocket launchers | The same | The same |
| Thunderbolt | Chaingun | Lightning gun |
| | BFG10K | BFG10K |
| Green, yellow and red armor | Jacket, combat and body armor, power screen and shield | Combat or body armor, for less if it was worth less |
| Megahealth | Mega health | Mega health |
| | Adrenaline | Medkit |
| Quad damage | Quad damage | Quad damage |
| Biosuit | Invulnerability, environment suit | Battle suit |
| Ring of Shadows | | Invisibility |

Ammo and health follow the same pairs. In single player, `give a` hands out
every weapon, `give 1` to `give 9` one of them, and `give p` the powerups and a
medkit. Saved games keep all of this, and load with Quake III's gameplay whatever
`gameplay` says. Older versions of upQuake refuse them.

In Quake's campaign the levels, monsters, doors, keys and runes stay Quake's, and
the status bar has a place for keys and runes. You begin with the gauntlet, the
machinegun and 100 bullets. Weapons and ammo go with you to the next level, where
the machinegun has at least 100 again, and an episode's end takes them away.
Quake's shells hold bullets too, as only Quake II's levels have a machinegun to
find. Weapons do as much damage to monsters as they do to players.

A dedicated `glquake` server, or one started with `-listen`, chooses the gameplay
for everyone and says which when you join and at each new map. If you don't
have that game's files, it tells you so and you leave.

Not there yet:

- A playthrough of either campaign. In tests every level plays, saves and loads,
  and every way out leads where it should, but for the one to Quake's last level,
  which hasn't been tried with all four runes. Nobody has played them through.
- A choice of player. Others see Sarge, or Quake's player in team games.
- Quake III's gameplay in the software renderer, or in Quake's mission packs.

## Quake II's campaign

In `glquake`, choose **Single Player > Quake II** and a skill, or type
`campaign`. Quake II's own game code runs the levels: enemies, weapons, items,
objectives, secrets and level changes. The weapon and item keys are those above.

Its films play at the start, between units and at the end. Press any key to
skip one. Music comes from `track02.ogg` to `track21.ogg` in a `music` folder:
the one the 2023 rerelease installs is found by itself.

| Key | What it does |
| --- | --- |
| F1 | Objectives, kills, goals and secrets |
| Tab | What you carry. `]`, `[` and Enter choose and use |

Console commands are Quake II's: `use Railgun`, `use Quad Damage`, `drop`,
`give all`, `god`, `notarget`, `noclip` and `kill`. Set `skill` from 0 to 3 before
starting. When you die, press Fire to begin the level again with what you
brought into it.

`save` and `load` work anywhere you're alive. A save holds the levels you've left
in this unit too, and loads in other versions of upQuake that know everything
it names. If something in it is unknown or damaged, upQuake says what and the
game you're playing goes on.

<a id="quake-ii-campaign-gameplay"></a>
With `gameplay quake`, you play these levels as Quake's player, with Quake's
movement, weapons, sounds and status bar. Quake II's pickups become Quake's,
[matched as in its arenas](#pickups-in-quake-ii-maps) but for the shotgun, which
is Quake's own, and its keys and objectives show over the status bar.

With `gameplay quake3`, you play them as Quake III's, with the weapons and keys
[above](#quake-iiis-gameplay) and pickups matched by the same table. You climb
ladders, fit where Quake II's player crouches, and are carried by currents and
conveyor belts as they are. Crouched, you're lower than in Quake III. The
rebreather works as soon as you touch it, and the silencer is left where it is.

A save goes on with the player it was made with. With more than one player, or `q2game` missing from beside `glquake`, the
levels play without enemies.

Not there yet:

- Demos, cooperative play and the software renderer.
- A playthrough from start to finish. In tests every level plays and saves, and
  every way out of every level leads where it should, but nobody has played the
  whole campaign.

### Without Quake

Quake II's campaign needs none of Quake's files. Point `-basedir` at the folder
that holds `baseq2`, or choose Quake II in the launcher.

```sh
./glquake -basedir "/path/to/Quake II"
```

With both games installed, `-rules quake2` starts Quake II by itself. Its
settings and saves are kept apart, in `quake2/baseq2` in
[your own folder](../README.md#settings-and-saves). To load a campaign save made
with Quake there too, copy the `.sav` file across.

Arenas, bots and playing with others still need Quake beside it.

## Quake II's gameplay on Quake maps

Set **Gameplay** to Quake II in Single Player, or `gameplay quake2` in the
console, and start a new game. The levels, monsters, doors, keys and secrets
stay Quake's. You move, shoot and carry as in Quake II.

You begin with the shotgun, 25 shells and the blaster. What you find becomes:

| Quake | Quake II |
| --- | --- |
| Double-barrelled shotgun | Super shotgun |
| Nailgun | Machinegun |
| Super nailgun | Chaingun |
| Grenade launcher, rocket launcher | The same |
| Thunderbolt | Hyperblaster |
| Shells (20, 40) | Shells (10, 20) |
| Nails (25, 50) | Bullets (25, 50) |
| Rockets (5, 10) | As many rockets and as many grenades |
| Cells (6, 12) | Cells (10, 20) |
| Health (15, 25), megahealth | The same amount |
| Green, yellow and red armor | Jacket, combat and body armor |
| Quad damage, pentagram, biosuit | Quad damage, invulnerability, environment suit, to use when you like |

- Ammo is worth about as much damage as Quake's was.
- Keys, runes and the Ring of Shadows work as in Quake. Your status bar shows
  them.
- Quake's own rules for its monsters hold: explosives do half damage to
  shamblers, and only 60 damage at once finishes a zombie.
- Firing wakes monsters. With the silencer it doesn't.
- The railgun, BFG10K and power armor aren't in Quake's own levels, but
  [the mission packs](#in-the-mission-packs) have some of them. `give` has them all.
- Crouching doesn't fit you into lower places than standing does.
- You run a little slower than in Quake, 300 units a second against 320, and
  can't bunny-hop as far. A few of the longest jumps may be out of reach.

### In the mission packs

Both packs play this way too, in their 1997 and rerelease editions. Start one
with **Gameplay** set to Quake II. What each adds becomes:

| Scourge of Armagon | Quake II |
| --- | --- |
| Laser cannon | Railgun |
| Mjolnir | BFG10K |
| Proximity gun | Grenade launcher |
| Cells (6, 12) | Cells (10, 20) and slugs (2, 4) |
| Wetsuit | Rebreather |
| Empathy shields | Power shield |

| Dissolution of Eternity | Quake II |
| --- | --- |
| Lava nails (25, 50) | Bullets (40, 80) |
| Multi-rockets (5, 10) | Rockets and grenades (8, 16 of each) |
| Plasma (6, 12) | Cells (35, 70) |
| Power shield | Power shield, which runs on cells |

- The Horn of Conjuring, the anti-grav belt, and deathmatch's spheres and random
  powerups work as in Quake.
- A gremlin steals the weapon in your hand and some of its ammo, but not the
  blaster, shotgun or BFG10K. Kill it to get them back.
- You start again with a shotgun where the pack has you do so: at each episode of
  Scourge of Armagon, and at the second of Dissolution of Eternity.
- In Capture the Flag you have no grappling hook.

## Pickups in Quake II maps

With `gameplay quake`, Quake's own weapons and items
stand in for Quake II's, matched by the ammo they use:

| Quake II | Quake |
| --- | --- |
| Shotgun, super shotgun | Double-barrelled shotgun |
| Machinegun | Nailgun |
| Chaingun | Super nailgun |
| Grenade launcher | Grenade launcher |
| Rocket launcher | Rocket launcher |
| Hyperblaster, railgun, BFG10K | Thunderbolt |
| Shells | Shells |
| Bullets | Nails |
| Grenades, rockets | Rockets |
| Cells, slugs | Cells |
| Health (10) | Health (15) |
| Large health (25) | Health (25) |
| Mega health | Megahealth |
| Jacket, combat and body armor | Green, yellow and red armor |
| Quad damage | Quad damage |
| Invulnerability | Pentagram of Protection |
| Environment suit | Biosuit |

Armor shards, small health, the ammo pack, bandolier, adrenaline, silencer,
rebreather, power screen and power shield appear only with Quake II's
gameplay. Everything else is left out. Where Quake II takes turns between several items in one
place, only the first appears. `mapinfo` lists what a map loses.

## Quake III Arena by itself

`glquake` plays Quake III Arena by its own rules, with or without Quake
installed. You get its single player tiers, skirmishes, bots, menus, films and
settings, from id's released source and your installed copy. Choose it in the
launcher, or start it with `-rules quake3`. If only `baseq3` is in the folder
`-basedir` names, it starts without that.

| Command | What it does |
| --- | --- |
| `glquake -rules quake3 +map q3dm17` | Start on a map. Anything after a `+` is a Quake III command. |
| `addbot sarge 3` | Add a bot, at a skill of 1 to 5. In a team game, add `red` or `blue`. |
| `launcher` | Go back to upQuake's list of games. **Other Games** in the main menu does the same. |
| `r_mode -2` | Keep the window as it is. **Setup > System** has sizes to choose from. |

- Settings, progress, demos and screenshots go in `quake3/baseq3` in
  [your own folder](../README.md#settings-and-saves). An existing `q3config.cfg`
  isn't read. To bring yours over, copy it there.
- `-width`, `-height`, `-window`, `-fullscreen`, `-novsync` and `-nosound` work
  as for Quake. Alt+Enter switches to full screen and back.
- Quake III draws itself, with upQuake's [enhanced lighting](#lighting-and-surfaces)
  on its walls, players and items. The map starts in its own light, and the new
  light fades in a few seconds later. Lamps that pulse take their light with them,
  as far as `r_lamppulse` says. **Setup > Game Options > Enhanced Lighting** turns it on and off at
  any time, as `r_enhancedlighting` does, and `r_bakedquake3` sets how much of the
  map's own light stays, from `0` to `1` (default `0.4`). With `r_vertexLight 1`
  there's none.
- Players and bots fall as [ragdolls](#combat-and-animation), flinch where they're
  hit and find their footing while they live. **Setup > Game Options > Ragdolls** turns
  the ragdolls on and off, as `cl_ragdolls` does. `cl_hitreactions` (`0` or `1`),
  `cl_liverigs` (how many at once, default `8`), `cl_corpsedamage` (shots and
  blasts move the dead) and `cl_corpsetime` (seconds a body outlasts Quake III's own
  corpse, default `0`) work in its console too. With `cl_ragdolls 0` it's all id's
  animation. A body sinks into the ground when Quake III's own corpse would. Hits and
  damage are the same with them on or off.
- Standalone Arena uses upQuake water in the main view once the map is
  ready. Try `r_waterwaves`, `r_waterpixels`, `r_watertexture`, `r_caustics`,
  `r_waterquality`, `r_waterlight` and `r_wetrim`. Player movement stirs
  the surface with `r_splashes 1`. Use `r_liquids 0` for Arena's own water
  or **Y** for the whole classic look. Portal views, surfaces in authored
  fog, slime and lava keep Arena's materials. Arena still supplies splash
  particles. Weapon impacts and flashes do not yet drive the shared water.
- Shadows from flashes, mist, marks and spent shells aren't shared here.
  Quake III has its own marks and shells. To play its arenas with those
  effects, use [`map q3:q3dm17`](#quake-iiis-arenas) from Quake.
  upQuake's console commands and bots aren't used here either.
- You play against bots only. There's no network play, and no Team Arena or
  other mods.
- Bots find their way by a map's `.aas` file. If it's missing, or was made for
  another version of the map, the menus say so and offer no bots.

## Quake III's arenas

With Quake and Quake III Arena installed, `glquake` plays Quake III's maps with
[Quake III's movement, weapons and status bar](#quake-iiis-gameplay) and upQuake's
bots, who play by them too: `map q3:q3dm17`, or `botmatch 4 q3:q3dm17` for a match. Multiplayer > Bot Match lists them after
Quake's maps. When a match ends, the next arena by name follows. If Quake III
isn't found, name its folder with `-quake3dir`.

Jump pads throw you where they do in Quake III. With `gameplay quake` you fall as in Quake.
Until you land you can steer as Quake III lets you. Bots use the pads too, and
take a few seconds to find their way round a new arena.

With `gameplay quake`, Quake's own weapons and items stand in:

| Quake III | Quake |
| --- | --- |
| Shotgun | Double-barrelled shotgun |
| Plasma gun | Super nailgun |
| Grenade launcher, rocket launcher, lightning gun | The same |
| Railgun, BFG10K | Thunderbolt |
| Shells | Shells |
| Bullets, plasma cells | Nails |
| Grenades, rockets | Rockets |
| Lightning, slugs, BFG ammo | Cells |
| Health (25, 50) | Health (25) |
| Mega health | Megahealth |
| Combat and body armor | Yellow and red armor |
| Quad damage | Quad damage |
| Battle suit | Biosuit |
| Invisibility | Ring of Shadows |

Armor shards, small health, held items and the other powerups are there only with
Quake III's gameplay. Flags are left out, with the maps' own sounds and music. With `gameplay quake2` you play the arenas with
Quake II's movement and weapons instead, and these pickups become Quake II's as
they do [on Quake's maps](#quake-iis-gameplay-on-quake-maps). Mirrors reflect the
room and you in it, and portals show where they lead (`r_reflections`).
`mapinfo` lists what a map loses.

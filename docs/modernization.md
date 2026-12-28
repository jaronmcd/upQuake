# Modernizing upQuake

Keep the original maps, models, sounds, palette and combat rhythm recognizable. Give players control over presentation. Keep classic rendering available and leave the default controls familiar. No airborne dust, extra camera shake or effects that compete with a target.

## Current priority

Follow the [engine unification plan](engine-unification.md) to support Quake,
Quake II and Quake III Arena. Start with map detection and a Quake 1 regression
suite. The first playable target is a local Quake 1 bot match on a Quake II
map. Evaluate graphics improvements on original Quake maps throughout.
Defer new networking work until the [unification checks](engine-unification.md#when-to-resume-networking) pass.

## 1. Environmental interaction

Begin with [explosions scattering loose shells and nails](environmental-interaction.md). Then connect litter to water, bodies, footsteps, doors and lifts. The detailed plan includes budgets, test scenes and the order for each change. Reuse those interactions in the later work below.

## 2. Audio

Start with a listening test around a corner. Put a looping source in the next room, walk past the doorway, then close the door. [World audio](../WinQuake/snd_world.c) already samples around obstructions and models room reflections. Check whether the apparent direction follows the opening and whether closing the door sounds convincing.

- Try steering part of a blocked sound toward a reachable opening. Crossfade as the listener moves. Keep direct sounds precise and cap the work per audio update.
- Try directional early reflections for loud impacts in long halls. Keep the original dry sample prominent.
- Reuse grounded contact events for optional material footsteps and a single quiet settling sound per debris cluster. Skip samples that could be mistaken for enemies or pickups. Avoid duplicating sounds from mods.
- Evaluate optional headphone HRTF separately. Compare front, rear and overhead localization with ordinary stereo at matched loudness.

Keep these changes in playback. Bot hearing and game events stay unchanged.

## 3. Rendering

Start with matched captures of a dim stone corridor, a glowing panel and a rocket crossing water. Compare software, classic GL, enhanced GL and each experiment separately.

- Try a palette strength control for the enhanced world image. At full strength, favor Quake's original color ramps. Preserve readable shadow detail and unlit fullbrights. Leave the HUD untouched.
- Test optional ordered dithering in dark gradients. Watch a slow pan for crawling or distracting patterns before keeping it.
- Separate world resolution from UI resolution. Offer 640×360 and 960×540 examples for 16:9 displays. Preserve aspect ratio and sharp text at other sizes.
- Check distant floors during movement. Reduce texture shimmer without blurring nearby texels or undoing per-texel lighting.
- Inspect gaps beneath pickups, feet and corpses before adding short contact shadows. Verify animated glow follows the current texture frame before adding any new light sources. Measure each change separately.

## 4. First-person presentation and controls

Start with a small optional weapon-only response to quick turns, landing speed and swimming. Account for [existing bob and recoil](../WinQuake/view.c). Keep the camera, crosshair, firing origin, attack timing and movement unchanged. Reset offsets on teleport, respawn and camera changes.

- Check [existing player shadows](../WinQuake/gl_shadow.c) with each held weapon. Correct mismatches first. Prototype visible legs separately and test steep stairs, swimming, moving platforms and looking straight down.
- Offer adjustable weapon rumble and opt-in gyro aiming independently. Include a quick way to disable both. Test controller reconnects, menu navigation and drift at rest.

Compare the same recorded movement at several frame rates. Reject weapon motion that hides a target or makes aiming feel delayed.

## 5. Interface and convenience

Start with independent integer scaling for the status bar, menus and console. Use the original glyphs and artwork. Check long labels, split lines and widescreen placement at small and large window sizes.

- Add crosshair size, shape and color choices plus separate controls for view roll and screen flashes. Retain feedback for damage and powerups.
- Add optional save thumbnails as separate files. Keep old saves loadable and show the ordinary text entry when an image is missing. Keep rotating quicksaves and level-entry autosaves separate from manual slots, with a bounded history per game folder.
- Add demo pause and speed controls, then a timeline and seeking. Verify that seeking restores sounds, effects and entity state by comparing against uninterrupted playback.
- Extend map browsing with local previews and per-campaign records for kills, secrets and time. Separate practice runs from ordinary completions. Keep the original menu layout usable without previews.

## 6. World reactions

Build on the first milestone. Check existing responses before adding another effect to the same event.

- Test blasts beside corpses and litter together. Preserve the existing ragdoll impulse and let a hard landing disturb nearby shells once.
- Follow one shell into a pool. Use its existing ripple. Check water entry, submerged settling and later displacement together.
- Test a wet blood mark at a moving waterline. Fade the wetted portion locally without spawning spray.
- Try subtle head or torso tracking only for monsters already responding to a known disturbance. Preserve attack poses, QuakeC decisions and the information available to the player.
- Check lightning and rocket light on water and existing particles. If a response is missing, try a brief local change to an existing surface or particle. Never add dust, a smoke trail, a new flash or a screen overlay for this.

## Suggested order for the presentation changes above

1. Ship the litter reaction alone after the combat and performance checks in the environmental plan.
2. Use the same test rooms to review water, corpse and doorway audio interactions. Start UI scaling independently.
3. Review palette and resolution experiments with matched screenshots and moving footage. Review weapon feel separately so changes are easy to attribute.
4. Add convenience features individually. Keep more experimental changes such as headphone spatialization and visible legs optional.

For each change, record the baseline, a repeatable test, the observed cost and the reason to keep it. If an interaction is only convincing in slow motion or makes combat harder to read, leave it out.

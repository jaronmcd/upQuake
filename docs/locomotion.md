# Locomotion references

## Swimming

With `sv_swimsteer 1` (default), each stroke redirects your momentum toward the requested swim velocity. To compare, swim straight at full speed underwater, then release forward and hold strafe. Repeat with `sv_swimsteer 0` for classic steering. Both steering modes use the same top speed. With steering enabled, releasing the controls underwater also gives a longer horizontal glide.

With `sv_swimfloat 1` (default), release movement controls with your eyes above water and your torso immersed to tread water. Dive fully under and you still sink. Fast plunges carry through the surface. Set both `sv_swimfloat 0` and `sv_swimsteer 0` on the server for classic swimming. Neither setting affects slime or lava.

With enhanced liquids, splashes and shore foam enabled, watch a player swim across a pool for a trailing foam wake. Compare a short drop with a high dive for a wider entry wave. A running dive carries spray forward. Floating ragdolls respond to outgoing impact waves and their first reflections from nearby banks. The CPU estimates these waves for two seconds, caps displacement at four units and checks paths against the water grid. It approximates banks along the grid axes and omits repeated reflections.

## Player rig

Walking has two useful moments of knee flexion. The first cushions the transfer of weight after foot contact. The second helps the swinging foot clear the ground. The leg straightens between them. See [knee motion during the gait cycle](https://pmc.ncbi.nlm.nih.gov/articles/PMC2953341/) and [muscle function during gait](https://pmc.ncbi.nlm.nih.gov/articles/PMC3838524/).

The player model already supplies the stride. The rig uses short sole contacts to time a small compression, then increases the knee correction as the ankle rises. The elbows follow the same geometric principle with a different bend direction. The [two-bone IK target and hint](https://docs.unity.cn/Packages/com.unity.animation.rigging%401.0/manual/constraints/TwoBoneIKConstraint.html) are useful concepts here. The wrist or ankle sets the endpoint, and the original pose guides which way the joint folds. The correction is deliberately partial because the stock mesh changes proportions from frame to frame.

For a visual comparison, follow a player in a local match with `cl_playerjoints 1` and switch to `cl_playerjoints 0`. Watch the leading knee at footfall, the trailing knee at toe-off and both elbows as the gun comes back down. Check the barrel and the soles at the same time. Full-speed strides and settled idle poses should look the same in both modes.

### Player checks

- Spectate a local DM3 match with `cl_liverigs 16` and `botmatch 15 dm3 spectate`. Only recently visible players need persistent rigs. Use F6 to change cameras and F7 to switch players.
- Follow a slow turn across the yaw wrap. The head should follow the view, the shoulders should catch up, and firing should put the barrel on aim immediately. Compare with `cl_playerlean 0`.
- Stop on a step and on a lift. Check that the belt follows uneven treads and that the lift carries the boots with it. Compare with `cl_playerfeet 0`.
- Run or swim for several seconds, then stand still on dry ground. Look for a quiet pause before the first deeper breath and a gradual return to the normal rhythm. Compare with `cl_playeridle 0`.
- Check remote clients and demo playback separately. The additional posture effects use the local server's movement and weapon state. Ordinary network and demo playback still use the existing model animation path.

## Monster checks

Use a locally hosted OpenGL game with `cl_liverigs 16`. Compare `cl_monstermotion 1` and `0` on the same encounter. The stock frames set the gait and attack timing. The engine checks model names, vertex and frame counts, and the current animation before adding motion. Remote clients and demos lack the local movement flags used for these adjustments.

- Try `map e1m1` and watch a Grunt turn, stop and fire. Look for foot sliding, especially when a hit interrupts a step.
- Check the Ogre’s saw and the Fiend’s tail during a hit. Neither should act as a foot. Watch the Fiend land after a leap.
- Check the Vore’s rear foot separately from its front pair. On moving platforms, feet should follow the platform without sticking to a fixed point in the world.
- Watch a Spawn jump and land. It should stretch during vertical travel and briefly flatten on impact without acquiring foot contacts.

| Movement | What to look for | In-game check |
| --- | --- | --- |
| Grounded quadruped | The fraction of a stride spent on the ground and the relative timing of fore and hind contacts distinguish gaits. [Mammalian locomotion review](https://pmc.ncbi.nlm.nih.gov/articles/PMC9159344/) | Track four paw contacts separately on the dog. Check a turn, a stop and the first airborne frame of a leap. Release every paw when airborne. |
| Swimming | In steady undulatory swimming, a bend travels toward the tail and typically increases in amplitude. [Fish swimming kinematics](https://pmc.ncbi.nlm.nih.gov/articles/PMC3851150/) | Keep the fish's head relatively steady during a slow cruise. Check that turns propagate down the body and the tail finishes the turn last. |
| Flying or hovering | A flapping animal can still generate lift at zero forward speed. Hovering stroke patterns vary across species. [Hovering flight in bats](https://pmc.ncbi.nlm.nih.gov/articles/PMC4535406/) | For a wingless floating creature, use the existing idle cycle and a small bank through turns. Keep floor contacts disabled. Reserve wing motion for models that have wings. |

Choose movement from anatomy and the current action. A leap, a dive and a landing need different contact rules even on the same model.

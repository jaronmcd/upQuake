/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-20 for submerged contact friction.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// gl_physics.h -- C interface to the rigid body world (gl_physics.cpp, Jolt)
//
// Everything here is in Quake units and seconds: positions, extents,
// velocities, impulses (kg * units/s).  Rotations are quaternions
// {x, y, z, w}; angles are radians.  Bodies and constraints are small
// integer handles; -1 means none.
//
// Rigs collide with the map, pushers and each other, though a rig's part
// not with the one it hangs from, nor any it overlaps as it's made, and
// living rigs not with each other.  A box on its own (PHYS_CreateBox)
// collides with the map and pushers only.

#ifdef __cplusplus
extern "C" {
#endif

void	PHYS_Init (void);
void	PHYS_Shutdown (void);

// drop every body and constraint, and the map with them
void	PHYS_Clear (void);

// the map's static geometry: triangles wound so they face open space
void	PHYS_SetWorldMesh (const float *verts, int numverts, const int *tris, int numtris);

// doors, lifts and other moving brushes: moved to where the game puts them
// and turned to before each step, pushing whatever lies in the way.  *still is
// kept for each: whether it's at rest with its velocity cleared, false at first
int		PHYS_CreatePusher (const float *verts, int numverts, const int *tris, int numtris, const float origin[3], const float quat[4]);
void	PHYS_MovePusher (int body, const float origin[3], const float quat[4], float dt, int *still);

// advance the world with the current downward gravity in Quake units/s^2
void	PHYS_Step (float dt, float gravity);

// Jolt's worker threads, beside the thread that steps it (which takes its
// jobs too while it waits): below 0, one fewer than the CPUs, 8 at most
void	PHYS_SetWorkers (int workers);

int		PHYS_CreateBox (const float center[3], const float quat[4], const float halfextents[3], float mass,
			float lineardamping, float angulardamping);
void	PHYS_DestroyBody (int body);
void	PHYS_GetTransform (int body, float pos[3], float quat[4]);
void	PHYS_SetTransform (int body, const float pos[3], const float quat[4]);	// moved there at once
void	PHYS_SetVelocity (int body, const float linear[3], const float angular[3]);
float	PHYS_GetMass (int body);
void	PHYS_GetVelocity (int body, float linear[3], float angular[3]);
void	PHYS_AddImpulse (int body, const float impulse[3], const float point[3]);
void	PHYS_AddForce (int body, const float force[3]);
void	PHYS_SetGravityFactor (int body, float factor);
void	PHYS_SetWetSliding (int body, int sliding);
void	PHYS_SetRestitution (int body, float restitution);
int		PHYS_IsActive (int body);
void	PHYS_Wake (int body);

void	PHYS_DestroyConstraint (int constraint);

// joint motors: drive body2 to the rotation "quat" relative to body1, in
// their own frames (body2 = body1 * quat), like a spring of the given
// frequency (Hz) and damping ratio; a frequency of 0 turns the motor off.
// Given "last", the target dt seconds before, the motor also turns at the
// target's own speed, so it keeps up instead of trailing.  With "widen",
// the joint's limits grow (never shrink) as far as needed for the target
// to be reached.
void	PHYS_SetMotor (int constraint, float frequency, float damping);
void	PHYS_SetMotorTarget (int constraint, const float quat[4], const float last[4], float dt, int widen);

// a ball joint's rotation (as for the motor) brought inside the limits it
// was made with, or on each axis as far as "drawn" (another rotation, which
// the joint is known to reach) goes; true if it had to be.  Hinges are left
// as they are.
int		PHYS_ClampToLimits (int constraint, float quat[4], const float drawn[4]);

// a rig: its parts made together as one jointed body.  Each part hangs from
// its parent by a hinge or a swing-twist joint, the root by none.  A
// joint's frames are given in world space as the rig is made, one on each
// body, and they line up at the joint's zero pose, the middle of its
// limits: so that needn't be the pose it's made in.  Masses are evened out along the
// rig's chains, so they come out a little different from those given.
// A living rig's parts go on their own layer.  Fills each part's body and
// joint (-1 for the root); false if it can't be made.  Its bodies go one at a time with PHYS_DestroyBody, its joints
// with PHYS_DestroyConstraint.
typedef struct
{
	int		parent;						// part it hangs from, -1 the root
	float	center[3], quat[4], half[3];	// its box
	float	mass;
	int		hinge;						// its joint: a hinge, else a swing-twist
	float	anchor[3];
	float	axis1[3], normal1[3];		// in the parent's frame
	float	axis2[3], normal2[3];		// in its own
	float	lo, hi;						// a hinge's limits
	float	normalcone, planecone, twistlo, twisthi;	// a swing-twist's
} physpart_t;

int		PHYS_CreateRig (int numparts, const physpart_t *parts, float lineardamping, float angulardamping,
			int living, int *bodies, int *joints);

// a body that may never sleep, for one driven every frame
void	PHYS_SetAllowSleeping (int body, int allow);

// debugging
float	PHYS_RayTest (const float start[3], const float end[3]);	// fraction to the first hit, 1 for none
int		PHYS_NumBodies (void);

#ifdef __cplusplus
}
#endif

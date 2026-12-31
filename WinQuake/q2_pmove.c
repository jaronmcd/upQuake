/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-27 and 2026-12-31.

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

/*
q2_pmove.c -- Quake II's player movement

id's qcommon/pmove.c, from https://github.com/id-Software/Quake-2 at revision
372afde46e7defc9dd2d719a1732b8ace1fa096e.  What it works out is as it was.
What differs: it asks the caller what's in the level, a frame lasts as long as
it does and not a whole number of milliseconds, positions aren't held to within
4096 of the middle, pm_time runs by the clock at any frame rate, and only a
living player's moves are here, as Quake's code has the dead.
*/

#include <math.h>
#include <string.h>
#include "q2_pmove.h"

typedef float	vec3_t[3];
typedef int		qboolean;

enum {false, true};
enum {PITCH, YAW, ROLL};

#define	DotProduct(x,y)			(x[0]*y[0]+x[1]*y[1]+x[2]*y[2])
#define	VectorCopy(a,b)			(b[0]=a[0],b[1]=a[1],b[2]=a[2])
#define	VectorClear(a)			(a[0]=a[1]=a[2]=0)
#define	VectorScale(a,s,b)		(b[0]=(a[0])*(s),b[1]=(a[1])*(s),b[2]=(a[2])*(s))
#define	VectorMA(a,s,b,c)		(c[0]=(a[0])+(s)*(b[0]),c[1]=(a[1])+(s)*(b[1]),c[2]=(a[2])+(s)*(b[2]))

static const vec3_t	vec3_origin = {0, 0, 0};

static void CrossProduct (const vec3_t v1, const vec3_t v2, vec3_t cross)
{
	cross[0] = v1[1]*v2[2] - v1[2]*v2[1];
	cross[1] = v1[2]*v2[0] - v1[0]*v2[2];
	cross[2] = v1[0]*v2[1] - v1[1]*v2[0];
}

static float VectorNormalize (vec3_t v)
{
	float	length = sqrt (DotProduct (v, v));

	if (length)
		VectorScale (v, 1/length, v);
	return length;
}

static void AngleVectors (const vec3_t angles, vec3_t forward, vec3_t right)
{
	float	sy = sin (angles[YAW] * (M_PI*2 / 360)), cy = cos (angles[YAW] * (M_PI*2 / 360));
	float	sp = sin (angles[PITCH] * (M_PI*2 / 360)), cp = cos (angles[PITCH] * (M_PI*2 / 360));
	float	sr = sin (angles[ROLL] * (M_PI*2 / 360)), cr = cos (angles[ROLL] * (M_PI*2 / 360));

	forward[0] = cp*cy;
	forward[1] = cp*sy;
	forward[2] = -sp;
	right[0] = -1*sr*sp*cy + -1*cr*-sy;
	right[1] = -1*sr*sp*sy + -1*cr*cy;
	right[2] = -1*sr*cp;
}

#define	STEPSIZE	18

// all of the locals will be zeroed before each
// pmove, just to make damn sure we don't have
// any differences when running on client or server

typedef struct
{
	vec3_t		origin;			// full float precision
	vec3_t		velocity;		// full float precision

	vec3_t		forward, right;
	float		frametime;


	int			groundflags;
	int			groundcontents;

	int			previous_origin[3];
	qboolean	ladder;
} pml_t;

static __thread pmove_t	*pm;		// the bots' threads run it too, working out where to jump
static __thread pml_t	pml;


// movement parameters
static const float	pm_stopspeed = 100;
static const float	pm_maxspeed = 300;
static const float	pm_duckspeed = 100;
static const float	pm_accelerate = 10;
static const float	pm_airaccelerate = 0;
static const float	pm_wateraccelerate = 10;
static const float	pm_friction = 6;
static const float	pm_waterfriction = 1;
static const float	pm_waterspeed = 400;

/*

  walking up a step should kill some velocity

*/


/*
==================
PM_ClipVelocity

Slide off of the impacting object
returns the blocked flags (1 = floor, 2 = step / wall)
==================
*/
#define	STOP_EPSILON	0.1

static void PM_ClipVelocity (vec3_t in, vec3_t normal, vec3_t out, float overbounce)
{
	float	backoff;
	float	change;
	int		i;

	backoff = DotProduct (in, normal) * overbounce;

	for (i=0 ; i<3 ; i++)
	{
		change = normal[i]*backoff;
		out[i] = in[i] - change;
		if (out[i] > -STOP_EPSILON && out[i] < STOP_EPSILON)
			out[i] = 0;
	}
}


/*
==================
PM_StepSlideMove

Each intersection will try to step over the obstruction instead of
sliding along it.

Returns a new origin, velocity, and contact entity
Does not modify any world state?
==================
*/
#define	MIN_STEP_NORMAL	0.7		// can't step up onto very steep slopes
#define	MAX_CLIP_PLANES	5
static void PM_StepSlideMove_ (void)
{
	int			bumpcount, numbumps;
	vec3_t		dir;
	float		d;
	int			numplanes;
	vec3_t		planes[MAX_CLIP_PLANES];
	vec3_t		primal_velocity;
	int			i, j;
	pmtrace_t	trace;
	vec3_t		end;
	float		time_left;

	numbumps = 4;

	VectorCopy (pml.velocity, primal_velocity);
	numplanes = 0;

	time_left = pml.frametime;

	for (bumpcount=0 ; bumpcount<numbumps ; bumpcount++)
	{
		for (i=0 ; i<3 ; i++)
			end[i] = pml.origin[i] + time_left * pml.velocity[i];

		pm->trace (pm->context, pml.origin, pm->mins, pm->maxs, end, &trace);

		if (trace.allsolid)
		{	// entity is trapped in another solid
			pml.velocity[2] = 0;	// don't build up falling damage
			return;
		}

		if (trace.fraction > 0)
		{	// actually covered some distance
			VectorCopy (trace.endpos, pml.origin);
			numplanes = 0;
		}

		if (trace.fraction == 1)
			 break;		// moved the entire distance

		// save entity for contact
		if (pm->numtouch < PM_MAXTOUCH && trace.ent >= 0)
		{
			pm->touchents[pm->numtouch] = trace.ent;
			pm->numtouch++;
		}

		time_left -= time_left * trace.fraction;

		// slide along this plane
		if (numplanes >= MAX_CLIP_PLANES)
		{	// this shouldn't really happen
			VectorCopy (vec3_origin, pml.velocity);
			break;
		}

		VectorCopy (trace.normal, planes[numplanes]);
		numplanes++;

//
// modify original_velocity so it parallels all of the clip planes
//
		for (i=0 ; i<numplanes ; i++)
		{
			PM_ClipVelocity (pml.velocity, planes[i], pml.velocity, 1.01);
			for (j=0 ; j<numplanes ; j++)
				if (j != i)
				{
					if (DotProduct (pml.velocity, planes[j]) < 0)
						break;	// not ok
				}
			if (j == numplanes)
				break;
		}

		if (i != numplanes)
		{	// go along this plane
		}
		else
		{	// go along the crease
			if (numplanes != 2)
			{
//				Con_Printf ("clip velocity, numplanes == %i\n",numplanes);
				VectorCopy (vec3_origin, pml.velocity);
				break;
			}
			CrossProduct (planes[0], planes[1], dir);
			d = DotProduct (dir, pml.velocity);
			VectorScale (dir, d, pml.velocity);
		}
		//
		// if velocity is against the original velocity, stop dead
		// to avoid tiny occilations in sloping corners
		//
		if (DotProduct (pml.velocity, primal_velocity) <= 0)
		{
			VectorCopy (vec3_origin, pml.velocity);
			break;
		}
	}

	if (pm->pm_time)
	{
		VectorCopy (primal_velocity, pml.velocity);
	}
}

/*
==================
PM_StepSlideMove

==================
*/
static void PM_StepSlideMove (void)
{
	vec3_t		start_o, start_v;
	vec3_t		down_o, down_v;
	pmtrace_t		trace;
	float		down_dist, up_dist;
//	vec3_t		delta;
	vec3_t		up, down;

	VectorCopy (pml.origin, start_o);
	VectorCopy (pml.velocity, start_v);

	PM_StepSlideMove_ ();

	VectorCopy (pml.origin, down_o);
	VectorCopy (pml.velocity, down_v);

	VectorCopy (start_o, up);
	up[2] += STEPSIZE;

	pm->trace (pm->context, up, pm->mins, pm->maxs, up, &trace);
	if (trace.allsolid)
		return;		// can't step up

	// try sliding above
	VectorCopy (up, pml.origin);
	VectorCopy (start_v, pml.velocity);

	PM_StepSlideMove_ ();

	// push down the final amount
	VectorCopy (pml.origin, down);
	down[2] -= STEPSIZE;
	pm->trace (pm->context, pml.origin, pm->mins, pm->maxs, down, &trace);
	if (!trace.allsolid)
	{
		VectorCopy (trace.endpos, pml.origin);
	}

	VectorCopy(pml.origin, up);

	// decide which one went farther
    down_dist = (down_o[0] - start_o[0])*(down_o[0] - start_o[0])
        + (down_o[1] - start_o[1])*(down_o[1] - start_o[1]);
    up_dist = (up[0] - start_o[0])*(up[0] - start_o[0])
        + (up[1] - start_o[1])*(up[1] - start_o[1]);

	if (down_dist > up_dist || trace.normal[2] < MIN_STEP_NORMAL)
	{
		VectorCopy (down_o, pml.origin);
		VectorCopy (down_v, pml.velocity);
		return;
	}
	//!! Special case
	// if we were walking along a plane, then we need to copy the Z over
	pml.velocity[2] = down_v[2];
}


/*
==================
PM_Friction

Handles both ground friction and water friction
==================
*/
static void PM_Friction (void)
{
	float	*vel;
	float	speed, newspeed, control;
	float	friction;
	float	drop;

	vel = pml.velocity;

	speed = sqrt(vel[0]*vel[0] +vel[1]*vel[1] + vel[2]*vel[2]);
	if (speed < 1)
	{
		vel[0] = 0;
		vel[1] = 0;
		return;
	}

	drop = 0;

// apply ground friction
	if ((pm->groundentity >= 0 && !(pml.groundflags & Q2_SURF_SLICK) ) || (pml.ladder) )
	{
		friction = pm_friction;
		control = speed < pm_stopspeed ? pm_stopspeed : speed;
		drop += control*friction*pml.frametime;
	}

// apply water friction
	if (pm->waterlevel && !pml.ladder)
		drop += speed*pm_waterfriction*pm->waterlevel*pml.frametime;

// scale the velocity
	newspeed = speed - drop;
	if (newspeed < 0)
	{
		newspeed = 0;
	}
	newspeed /= speed;

	vel[0] = vel[0] * newspeed;
	vel[1] = vel[1] * newspeed;
	vel[2] = vel[2] * newspeed;
}


/*
==============
PM_Accelerate

Handles user intended acceleration
==============
*/
static void PM_Accelerate (vec3_t wishdir, float wishspeed, float accel)
{
	int			i;
	float		addspeed, accelspeed, currentspeed;

	currentspeed = DotProduct (pml.velocity, wishdir);
	addspeed = wishspeed - currentspeed;
	if (addspeed <= 0)
		return;
	accelspeed = accel*pml.frametime*wishspeed;
	if (accelspeed > addspeed)
		accelspeed = addspeed;

	for (i=0 ; i<3 ; i++)
		pml.velocity[i] += accelspeed*wishdir[i];
}

static void PM_AirAccelerate (vec3_t wishdir, float wishspeed, float accel)
{
	int			i;
	float		addspeed, accelspeed, currentspeed, wishspd = wishspeed;

	if (wishspd > 30)
		wishspd = 30;
	currentspeed = DotProduct (pml.velocity, wishdir);
	addspeed = wishspd - currentspeed;
	if (addspeed <= 0)
		return;
	accelspeed = accel * wishspeed * pml.frametime;
	if (accelspeed > addspeed)
		accelspeed = addspeed;

	for (i=0 ; i<3 ; i++)
		pml.velocity[i] += accelspeed*wishdir[i];
}

/*
=============
PM_AddCurrents
=============
*/
static void PM_AddCurrents (vec3_t	wishvel)
{
	vec3_t	v;
	float	s;

	//
	// account for ladders
	//

	if (pml.ladder && fabs(pml.velocity[2]) <= 200)
	{
		if ((pm->viewangles[PITCH] <= -15) && (pm->forwardmove > 0))
			wishvel[2] = 200;
		else if ((pm->viewangles[PITCH] >= 15) && (pm->forwardmove > 0))
			wishvel[2] = -200;
		else if (pm->upmove > 0)
			wishvel[2] = 200;
		else if (pm->upmove < 0)
			wishvel[2] = -200;
		else
			wishvel[2] = 0;

		// limit horizontal speed when on a ladder
		if (wishvel[0] < -25)
			wishvel[0] = -25;
		else if (wishvel[0] > 25)
			wishvel[0] = 25;

		if (wishvel[1] < -25)
			wishvel[1] = -25;
		else if (wishvel[1] > 25)
			wishvel[1] = 25;
	}


	//
	// add water currents
	//

	if (pm->watertype & Q2_MASK_CURRENT)
	{
		VectorClear (v);

		if (pm->watertype & Q2_CONTENTS_CURRENT_0)
			v[0] += 1;
		if (pm->watertype & Q2_CONTENTS_CURRENT_90)
			v[1] += 1;
		if (pm->watertype & Q2_CONTENTS_CURRENT_180)
			v[0] -= 1;
		if (pm->watertype & Q2_CONTENTS_CURRENT_270)
			v[1] -= 1;
		if (pm->watertype & Q2_CONTENTS_CURRENT_UP)
			v[2] += 1;
		if (pm->watertype & Q2_CONTENTS_CURRENT_DOWN)
			v[2] -= 1;

		s = pm_waterspeed;
		if ((pm->waterlevel == 1) && (pm->groundentity >= 0))
			s /= 2;

		VectorMA (wishvel, s, v, wishvel);
	}

	//
	// add conveyor belt velocities
	//

	if (pm->groundentity >= 0)
	{
		VectorClear (v);

		if (pml.groundcontents & Q2_CONTENTS_CURRENT_0)
			v[0] += 1;
		if (pml.groundcontents & Q2_CONTENTS_CURRENT_90)
			v[1] += 1;
		if (pml.groundcontents & Q2_CONTENTS_CURRENT_180)
			v[0] -= 1;
		if (pml.groundcontents & Q2_CONTENTS_CURRENT_270)
			v[1] -= 1;
		if (pml.groundcontents & Q2_CONTENTS_CURRENT_UP)
			v[2] += 1;
		if (pml.groundcontents & Q2_CONTENTS_CURRENT_DOWN)
			v[2] -= 1;

		VectorMA (wishvel, 100 /* pm->groundentity->speed */, v, wishvel);
	}
}


/*
===================
PM_WaterMove

===================
*/
static void PM_WaterMove (void)
{
	int		i;
	vec3_t	wishvel;
	float	wishspeed;
	vec3_t	wishdir;

//
// user intentions
//
	for (i=0 ; i<3 ; i++)
		wishvel[i] = pml.forward[i]*pm->forwardmove + pml.right[i]*pm->sidemove;

	if (!pm->forwardmove && !pm->sidemove && !pm->upmove)
		wishvel[2] -= 60;		// drift towards bottom
	else
		wishvel[2] += pm->upmove;

	PM_AddCurrents (wishvel);

	VectorCopy (wishvel, wishdir);
	wishspeed = VectorNormalize(wishdir);

	if (wishspeed > pm_maxspeed)
	{
		VectorScale (wishvel, pm_maxspeed/wishspeed, wishvel);
		wishspeed = pm_maxspeed;
	}
	wishspeed *= 0.5;

	PM_Accelerate (wishdir, wishspeed, pm_wateraccelerate);

	PM_StepSlideMove ();
}


/*
===================
PM_AirMove

===================
*/
static void PM_AirMove (void)
{
	int			i;
	vec3_t		wishvel;
	float		fmove, smove;
	vec3_t		wishdir;
	float		wishspeed;
	float		maxspeed;

	fmove = pm->forwardmove;
	smove = pm->sidemove;

//!!!!! pitch should be 1/3 so this isn't needed??!

	for (i=0 ; i<2 ; i++)
		wishvel[i] = pml.forward[i]*fmove + pml.right[i]*smove;
	wishvel[2] = 0;

	PM_AddCurrents (wishvel);

	VectorCopy (wishvel, wishdir);
	wishspeed = VectorNormalize(wishdir);

//
// clamp to server defined max speed
//
	maxspeed = (pm->pm_flags & PMF_DUCKED) ? pm_duckspeed : pm_maxspeed;

	if (wishspeed > maxspeed)
	{
		VectorScale (wishvel, maxspeed/wishspeed, wishvel);
		wishspeed = maxspeed;
	}

	if ( pml.ladder )
	{
		PM_Accelerate (wishdir, wishspeed, pm_accelerate);
		if (!wishvel[2])
		{
			if (pml.velocity[2] > 0)
			{
				pml.velocity[2] -= pm->gravity * pml.frametime;
				if (pml.velocity[2] < 0)
					pml.velocity[2]  = 0;
			}
			else
			{
				pml.velocity[2] += pm->gravity * pml.frametime;
				if (pml.velocity[2] > 0)
					pml.velocity[2]  = 0;
			}
		}
		PM_StepSlideMove ();
	}
	else if ( pm->groundentity >= 0 )
	{	// walking on ground
		pml.velocity[2] = 0; //!!! this is before the accel
		PM_Accelerate (wishdir, wishspeed, pm_accelerate);

// PGM	-- fix for negative trigger_gravity fields
//		pml.velocity[2] = 0;
		if(pm->gravity > 0)
			pml.velocity[2] = 0;
		else
			pml.velocity[2] -= pm->gravity * pml.frametime;
// PGM

		if (!pml.velocity[0] && !pml.velocity[1])
			return;
		PM_StepSlideMove ();
	}
	else
	{	// not on ground, so little effect on velocity
		if (pm_airaccelerate)
			PM_AirAccelerate (wishdir, wishspeed, pm_accelerate);
		else
			PM_Accelerate (wishdir, wishspeed, 1);
		// add gravity
		pml.velocity[2] -= pm->gravity * pml.frametime;
		PM_StepSlideMove ();
	}
}


/*
=============
PM_CatagorizePosition
=============
*/
static void PM_CatagorizePosition (void)
{
	vec3_t		point;
	int			cont;
	pmtrace_t		trace;
	int			sample1;
	int			sample2;

// if the player hull point one unit down is solid, the player
// is on ground

// see if standing on something solid
	point[0] = pml.origin[0];
	point[1] = pml.origin[1];
	point[2] = pml.origin[2] - 0.25;
	if (pml.velocity[2] > 180) //!!ZOID changed from 100 to 180 (ramp accel)
	{
		pm->pm_flags &= ~PMF_ON_GROUND;
		pm->groundentity = -1;
	}
	else
	{
		pm->trace (pm->context, pml.origin, pm->mins, pm->maxs, point, &trace);
		pml.groundflags = trace.surfaceflags;
		pml.groundcontents = trace.contents;

		if (trace.ent < 0 || (trace.normal[2] < 0.7 && !trace.startsolid) )
		{
			pm->groundentity = -1;
			pm->pm_flags &= ~PMF_ON_GROUND;
		}
		else
		{
			pm->groundentity = trace.ent;

			// hitting solid ground will end a waterjump
			if (pm->pm_flags & PMF_TIME_WATERJUMP)
			{
				pm->pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND);
				pm->pm_time = 0;
			}

			if (! (pm->pm_flags & PMF_ON_GROUND) )
			{	// just hit the ground
				pm->pm_flags |= PMF_ON_GROUND;
				// don't do landing time if we were just going down a slope
				if (pml.velocity[2] < -200)
				{
					pm->pm_flags |= PMF_TIME_LAND;
					// don't allow another jump for a little while
					if (pml.velocity[2] < -400)
						pm->pm_time = 25;
					else
						pm->pm_time = 18;
				}
			}
		}


		if (pm->numtouch < PM_MAXTOUCH && trace.ent >= 0)
		{
			pm->touchents[pm->numtouch] = trace.ent;
			pm->numtouch++;
		}
	}

//
// get waterlevel, accounting for ducking
//
	pm->waterlevel = 0;
	pm->watertype = 0;

	sample2 = pm->viewheight - pm->mins[2];
	sample1 = sample2 / 2;

	point[2] = pml.origin[2] + pm->mins[2] + 1;
	cont = pm->pointcontents (pm->context, point);

	if (cont & Q2_MASK_WATER)
	{
		pm->watertype = cont;
		pm->waterlevel = 1;
		point[2] = pml.origin[2] + pm->mins[2] + sample1;
		cont = pm->pointcontents (pm->context, point);
		if (cont & Q2_MASK_WATER)
		{
			pm->waterlevel = 2;
			point[2] = pml.origin[2] + pm->mins[2] + sample2;
			cont = pm->pointcontents (pm->context, point);
			if (cont & Q2_MASK_WATER)
				pm->waterlevel = 3;
		}
	}

}


/*
=============
PM_CheckJump
=============
*/
static void PM_CheckJump (void)
{
	if (pm->pm_flags & PMF_TIME_LAND)
	{	// hasn't been long enough since landing to jump again
		return;
	}

	if (pm->upmove < 10)
	{	// not holding jump
		pm->pm_flags &= ~PMF_JUMP_HELD;
		return;
	}

	// must wait for jump to be released
	if (pm->pm_flags & PMF_JUMP_HELD)
		return;

	if (pm->waterlevel >= 2)
	{	// swimming, not jumping
		pm->groundentity = -1;

		if (pml.velocity[2] <= -300)
			return;

		if (pm->watertype == Q2_CONTENTS_WATER)
			pml.velocity[2] = 100;
		else if (pm->watertype == Q2_CONTENTS_SLIME)
			pml.velocity[2] = 80;
		else
			pml.velocity[2] = 50;
		return;
	}

	if (pm->groundentity < 0)
		return;		// in air, so no effect

	pm->pm_flags |= PMF_JUMP_HELD;

	pm->groundentity = -1;
	pml.velocity[2] += 270;
	if (pml.velocity[2] < 270)
		pml.velocity[2] = 270;
	pm->jumped = true;
}


/*
=============
PM_CheckSpecialMovement
=============
*/
static void PM_CheckSpecialMovement (void)
{
	vec3_t	spot;
	int		cont;
	vec3_t	flatforward;
	pmtrace_t	trace;

	if (pm->pm_time)
		return;

	pml.ladder = false;

	// check for ladder
	flatforward[0] = pml.forward[0];
	flatforward[1] = pml.forward[1];
	flatforward[2] = 0;
	VectorNormalize (flatforward);

	VectorMA (pml.origin, 1, flatforward, spot);
	pm->trace (pm->context, pml.origin, pm->mins, pm->maxs, spot, &trace);
	if ((trace.fraction < 1) && (trace.contents & Q2_CONTENTS_LADDER))
		pml.ladder = true;

	// check for water jump
	if (pm->waterlevel != 2)
		return;

	VectorMA (pml.origin, 30, flatforward, spot);
	spot[2] += 4;
	cont = pm->pointcontents (pm->context, spot);
	if (!(cont & Q2_CONTENTS_SOLID))
		return;

	spot[2] += 16;
	cont = pm->pointcontents (pm->context, spot);
	if (cont)
		return;
	// jump out of water
	VectorScale (flatforward, 50, pml.velocity);
	pml.velocity[2] = 350;

	pm->pm_flags |= PMF_TIME_WATERJUMP;
	pm->pm_time = 255;
}


/*
==============
PM_CheckDuck

Sets mins, maxs, and pm->viewheight
==============
*/
static void PM_CheckDuck (void)
{
	pmtrace_t	trace;

	pm->mins[0] = -16;
	pm->mins[1] = -16;

	pm->maxs[0] = 16;
	pm->maxs[1] = 16;

	pm->mins[2] = -24;

	if (pm->upmove < 0 && (pm->pm_flags & PMF_ON_GROUND) )
	{	// duck
		pm->pm_flags |= PMF_DUCKED;
	}
	else
	{	// stand up if possible
		if (pm->pm_flags & PMF_DUCKED)
		{
			// try to stand up
			pm->maxs[2] = 32;
			pm->trace (pm->context, pml.origin, pm->mins, pm->maxs, pml.origin, &trace);
			if (!trace.allsolid)
				pm->pm_flags &= ~PMF_DUCKED;
		}
	}

	if (pm->pm_flags & PMF_DUCKED)
	{
		pm->maxs[2] = 4;
		pm->viewheight = -2;
	}
	else
	{
		pm->maxs[2] = 32;
		pm->viewheight = 22;
	}
}


static qboolean	PM_GoodPosition (void)
{
	pmtrace_t	trace;
	vec3_t	origin, end;
	int		i;

	for (i=0 ; i<3 ; i++)
		origin[i] = end[i] = pm->origin[i]*0.125;
	pm->trace (pm->context, origin, pm->mins, pm->maxs, end, &trace);

	return !trace.allsolid;
}

/*
================
PM_SnapPosition

On exit, the origin will have a value that is pre-quantized to the 0.125
precision of the network channel and in a valid position.
================
*/
static void PM_SnapPosition (void)
{
	int		sign[3];
	int		i, j, bits;
	int		base[3];
	// try all single bits first
	static int jitterbits[8] = {0,4,1,2,3,5,6,7};

	// snap velocity to eigths
	for (i=0 ; i<3 ; i++)
		pm->velocity[i] = (int)(pml.velocity[i]*8);

	for (i=0 ; i<3 ; i++)
	{
		if (pml.origin[i] >= 0)
			sign[i] = 1;
		else
			sign[i] = -1;
		pm->origin[i] = (int)(pml.origin[i]*8);
		if (pm->origin[i]*0.125 == pml.origin[i])
			sign[i] = 0;
	}
	VectorCopy (pm->origin, base);

	// try all combinations
	for (j=0 ; j<8 ; j++)
	{
		bits = jitterbits[j];
		VectorCopy (base, pm->origin);
		for (i=0 ; i<3 ; i++)
			if (bits & (1<<i) )
				pm->origin[i] += sign[i];

		if (PM_GoodPosition ())
			return;
	}

	// go back to the last position
	VectorCopy (pml.previous_origin, pm->origin);
}

/*
================
PM_InitialSnapPosition

================
*/
static void PM_InitialSnapPosition(void)
{
	int        x, y, z;
	int        base[3];
	static int offset[3] = { 0, -1, 1 };

	VectorCopy (pm->origin, base);

	for ( z = 0; z < 3; z++ ) {
		pm->origin[2] = base[2] + offset[ z ];
		for ( y = 0; y < 3; y++ ) {
			pm->origin[1] = base[1] + offset[ y ];
			for ( x = 0; x < 3; x++ ) {
				pm->origin[0] = base[0] + offset[ x ];
				if (PM_GoodPosition ()) {
					pml.origin[0] = pm->origin[0]*0.125;
					pml.origin[1] = pm->origin[1]*0.125;
					pml.origin[2] = pm->origin[2]*0.125;
					VectorCopy (pm->origin, pml.previous_origin);
					return;
				}
			}
		}
	}

}


/*
================
Quake2_Pmove

One of a living player's moves, on the server's own frame
================
*/
void Quake2_Pmove (pmove_t *pmove)
{
	vec3_t	angles;

	pm = pmove;

	// clear results
	pm->numtouch = 0;
	pm->viewheight = 0;
	pm->groundentity = -1;
	pm->watertype = 0;
	pm->waterlevel = 0;
	pm->jumped = false;

	// clear all pmove local vars
	memset (&pml, 0, sizeof(pml));

	// convert origin and velocity to float values
	VectorScale (pm->origin, 0.125f, pml.origin);
	VectorScale (pm->velocity, 0.125f, pml.velocity);

	// save old org in case we get stuck
	VectorCopy (pm->origin, pml.previous_origin);

	pml.frametime = pm->frametime;

	AngleVectors (pm->viewangles, pml.forward, pml.right);

	// set mins, maxs, and viewheight
	PM_CheckDuck ();

	if (pm->snapinitial)
		PM_InitialSnapPosition ();

	// set groundentity, watertype, and waterlevel
	PM_CatagorizePosition ();

	PM_CheckSpecialMovement ();

	// drop timing counter
	if (pm->pm_time)
	{
		int		units;

		pm->pm_left += pml.frametime * 1000;
		units = (int)(pm->pm_left / 8 + 0.001f);
		pm->pm_left -= units * 8;
		if (units >= pm->pm_time)
		{
			pm->pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND);
			pm->pm_time = 0;
		}
		else
			pm->pm_time -= units;
	}
	else
		pm->pm_left = 0;

	if (pm->pm_flags & PMF_TIME_WATERJUMP)
	{	// waterjump has no control, but falls
		pml.velocity[2] -= pm->gravity * pml.frametime;
		if (pml.velocity[2] < 0)
		{	// cancel as soon as we are falling down again
			pm->pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND);
			pm->pm_time = 0;
		}

		PM_StepSlideMove ();
	}
	else
	{
		PM_CheckJump ();

		PM_Friction ();

		if (pm->waterlevel >= 2)
			PM_WaterMove ();
		else
		{
			VectorCopy (pm->viewangles, angles);
			if (angles[PITCH] > 180)
				angles[PITCH] = angles[PITCH] - 360;
			angles[PITCH] /= 3;

			AngleVectors (angles, pml.forward, pml.right);

			PM_AirMove ();
		}
	}

	// set groundentity, watertype, and waterlevel for final spot
	PM_CatagorizePosition ();

	PM_SnapPosition ();
}

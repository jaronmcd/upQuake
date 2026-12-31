/*
===========================================================================
Copyright (C) 2026 the upQuake developers

This file is part of upQuake's Quake III Arena, and is free software; you can
redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version.

It is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE.  See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/
//
// cg_upfx.c -- upQuake's weapon effects (upfx.h) in place of id's, with r_weaponfx 1
//
// Only what's seen of a shot is.  Its sound, its light, its mark and its brass
// stay id's, as does all it does.
#include "cg_local.h"

vmCvar_t	cg_weaponfx;

static const upfxcalls_t	*up;
static qhandle_t			laid, added;

static float Reach( const float *a, const float *b, float *normal ) {
	trace_t	tr;

	CG_Trace( &tr, a, NULL, NULL, b, ENTITYNUM_NONE, CONTENTS_SOLID );
	VectorCopy( tr.plane.normal, normal );
	return tr.startsolid ? 0 : tr.fraction;
}

static int Wet( const float *at ) {
	return ( CG_PointContents( at, -1 ) & MASK_WATER ) != 0;
}

static void Lit( const float *at, float *rgb ) {
	vec3_t	p, ambient, directed, dir;
	int		i;

	VectorCopy( at, p );
	if ( !trap_R_LightForPoint( p, ambient, directed, dir ) ) {
		VectorSet( rgb, 1, 1, 1 );
		return;
	}
	for ( i = 0 ; i < 3 ; i++ ) {
		rgb[i] = Com_Clamp( 0, 1, ( ambient[i] + 0.5f * directed[i] ) / 255 );
	}
}

static const upworld_t *World( void ) {
	static upworld_t	world = { Reach, Wet, Lit, DEFAULT_GRAVITY };

	world.gravity = cg.snap ? cg.snap->ps.gravity : DEFAULT_GRAVITY;
	up->Run( &world, cg.time * 0.001 );
	return &world;
}

qboolean CG_UpWanted( void ) {
	return up && cg_enhanced.integer && cg_weaponfx.integer;
}

void CG_UpInit( void ) {
	up = trap_R_UpFx();
	laid = trap_R_RegisterShader( "upquake/laid" );
	added = trap_R_RegisterShader( "upquake/added" );
	if ( up ) {
		up->Clear();
	}
}

qboolean CG_UpHit( int weapon, const vec3_t origin, const vec3_t dir ) {
	if ( !CG_UpWanted() ) {
		return qfalse;
	}
	switch ( weapon ) {
	case WP_GRENADE_LAUNCHER:
	case WP_ROCKET_LAUNCHER:
		up->Blast( World(), UP_FIRE, origin, dir, 1 );
		return qtrue;
	case WP_BFG:
		up->Blast( World(), UP_GREEN, origin, dir, 1 );
		return qtrue;
	case WP_MACHINEGUN:
	case WP_SHOTGUN:
		up->Impact( World(), UP_METAL, origin, dir, weapon == WP_SHOTGUN ? 2.5f : 2 );
		return qtrue;
	case WP_RAILGUN:
	case WP_PLASMAGUN:
		up->Impact( World(), UP_PLASMA, origin, dir, 4 );
		return qtrue;
	case WP_LIGHTNING:
		up->Impact( World(), UP_BOLT, origin, dir, 2 );
		return qtrue;
	}
	return qfalse;
}

qboolean CG_UpTrail( centity_t *cent ) {
	const entityState_t	*es = &cent->currentState;
	vec3_t		from, to;
	uplook_t	look;

	if ( !CG_UpWanted() ) {
		return qfalse;
	}
	switch ( es->weapon ) {
	case WP_ROCKET_LAUNCHER:
	case WP_GRENADE_LAUNCHER:	look = UP_FIRE; break;
	case WP_PLASMAGUN:			look = UP_PLASMA; break;
	case WP_BFG:				look = UP_GREEN; break;
	default:					return qfalse;
	}
	if ( es->pos.trType != TR_STATIONARY && !cg_noProjectileTrail.integer && cg.time > cent->trailTime ) {
		BG_EvaluateTrajectory( &es->pos, cent->trailTime, from );
		BG_EvaluateTrajectory( &es->pos, cg.time, to );
		up->Trail( World(), look, from, to, es->weapon == WP_GRENADE_LAUNCHER ? 0.6f : 1 );
	}
	cent->trailTime = cg.time;
	return qtrue;
}

qboolean CG_UpRail( const vec3_t start, const vec3_t end ) {
	if ( !CG_UpWanted() ) {
		return qfalse;
	}
	World();
	up->Rail( UP_PLASMA, start, end );
	return qtrue;
}

qboolean CG_UpBolt( int entity, const vec3_t start, const vec3_t end ) {
	if ( !CG_UpWanted() ) {
		return qfalse;
	}
	World();
	up->Beam( UP_BOLT, entity, start, end );
	return qtrue;
}

qboolean CG_UpFlash( int weapon, int entity, const refEntity_t *flash ) {
	if ( !CG_UpWanted() || weapon == WP_GAUNTLET || weapon == WP_GRAPPLING_HOOK ) {
		return qfalse;
	}
	World();
	up->Flash( weapon == WP_RAILGUN || weapon == WP_PLASMAGUN ? UP_PLASMA : weapon == WP_LIGHTNING ? UP_BOLT : weapon == WP_BFG ? UP_GREEN : UP_FIRE,
		entity, flash->origin, flash->axis[0], weapon == WP_LIGHTNING ? 0.5f : weapon == WP_SHOTGUN ? 1.2f : 0.9f );
	return qtrue;
}

/*
=================
CG_AddUpEffects

Once a frame, when everything that makes them has been seen to
=================
*/
void CG_AddUpEffects( void ) {
	const upvert_t	*verts;
	refEntity_t		ent;
	int				num, over;

	if ( !CG_UpWanted() ) {
		if ( up ) {
			up->Clear();
		}
		return;
	}
	World();
	num = up->Build( World(), cg.refdef.vieworg, UP_BOTH, &verts, &over );
	memset( &ent, 0, sizeof( ent ) );
	ent.reType = RT_TRIANGLES;
	if ( over ) {
		VectorCopy( verts[0].at, ent.origin );
		ent.customShader = laid;
		ent.tris = verts;
		ent.numTriVerts = over;
		trap_R_AddRefEntityToScene( &ent );
	}
	if ( num > over ) {
		VectorCopy( verts[over].at, ent.origin );
		ent.customShader = added;
		ent.tris = verts + over;
		ent.numTriVerts = num - over;
		trap_R_AddRefEntityToScene( &ent );
	}
}

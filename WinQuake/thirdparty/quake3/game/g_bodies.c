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
// g_bodies.c -- who's hurt and who dies, told to the program as it happens,
// for the bodies it shows (q3bodies.h).  Nothing comes back
#include "g_local.h"

static struct {
	int			time;
	q3bodyevent_t	hit;
} lastHit[MAX_GENTITIES];

/*
=================
G_BodyHit

Before the harm's done: what a body falls by, or how the living take it
=================
*/
void G_BodyHit( const gentity_t *targ, const vec3_t dir, const vec3_t point, int damage, int dflags ) {
	q3bodyevent_t	*e = &lastHit[targ->s.number].hit;

	memset( e, 0, sizeof( *e ) );
	lastHit[targ->s.number].time = level.time;
	e->type = Q3B_HURT;
	e->entity = targ->s.number;
	e->damage = damage;
	e->health = targ->health;
	if ( dir && point ) {
		e->known = 1;
		e->direct = !( dflags & DAMAGE_RADIUS );
		VectorCopy( dir, e->way );
		VectorCopy( point, e->point );
	}
	if ( targ->client && targ->health > damage ) {
		trap_BodyEvent( e );
	}
}

void G_BodyEvent( q3bodyeventtype_t type, const gentity_t *ent, const gentity_t *other ) {
	q3bodyevent_t	e;

	memset( &e, 0, sizeof( e ) );
	if ( ent && ( type == Q3B_DIED || type == Q3B_GIBBED ) && lastHit[ent->s.number].time == level.time ) {
		e = lastHit[ent->s.number].hit;
	}
	if ( type == Q3B_CLEAR ) {
		memset( lastHit, 0, sizeof( lastHit ) );
	}
	e.type = type;
	e.entity = ent ? ent - g_entities : 0;
	e.other = other ? other - g_entities : 0;
	if ( ent && ent->client ) {
		VectorCopy( ent->client->ps.velocity, e.velocity );
	}
	trap_BodyEvent( &e );
}

// A body may lie past the box the game has for it
void G_BodyShot( const vec3_t start, const trace_t *trace, const vec3_t dir, int damage ) {
	q3bodyevent_t	e;
	const gentity_t	*hit = &g_entities[ trace->entityNum ];

	if ( hit->client && hit->health > 0 ) {
		return;		// somebody's stopped it
	}
	memset( &e, 0, sizeof( e ) );
	e.type = Q3B_SHOT;
	e.damage = damage;
	VectorCopy( start, e.start );
	VectorCopy( trace->endpos, e.end );
	if ( hit->takedamage ) {
		VectorMA( e.end, 64, dir, e.end );
	}
	trap_BodyEvent( &e );
}

void G_BodyBlast( const vec3_t origin, float damage ) {
	q3bodyevent_t	e;

	memset( &e, 0, sizeof( e ) );
	e.type = Q3B_BLAST;
	e.damage = damage;
	VectorCopy( origin, e.start );
	trap_BodyEvent( &e );
}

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
// cg_bodies.c -- the players' bodies as the program has them (q3bodies.h)
//
// Once a frame, before any player's drawn, it's told how each stands, and says
// which of them are drawn from it instead: the dead, whose game's own corpses
// are hidden, and the living nearest, whose three models are bent as it has
// them.  With cl_ragdolls 0 or r_enhanced 0 all's as id had it.
#include "cg_local.h"

vmCvar_t	cg_enhanced;
vmCvar_t	cg_ragdolls;
vmCvar_t	cg_liverigs;
vmCvar_t	cg_hitreactions;
vmCvar_t	cg_corpsedamage;
vmCvar_t	cg_corpsetime;
vmCvar_t	cg_developer;

typedef struct {
	qhandle_t	models[3], skins[3];		// legs, torso, head
	int			shape;
} bodyLook_t;

#define	MAX_BODY_LOOKS	256
static bodyLook_t	looks[MAX_BODY_LOOKS];
static int			numLooks;

static q3bodiesin_t		in;
static q3bodiesout_t	out;
static int				stances[MAX_GENTITIES];		// each entity's, and one more; 0 for none
static int				standing[MAX_GENTITIES];	// cg.time when it last had one that can fall

/*
=================
CG_BodyLook

What a client's drawn with, kept for the body it may leave
=================
*/
int CG_BodyLook( clientInfo_t *ci ) {
	bodyLook_t	*l, want;
	int			first[MAX_TOTALANIMATIONS], num[MAX_TOTALANIMATIONS];
	int			i;

	memset( &want, 0, sizeof( want ) );
	want.models[0] = ci->legsModel;
	want.models[1] = ci->torsoModel;
	want.models[2] = ci->headModel;
	want.skins[0] = ci->legsSkin;
	want.skins[1] = ci->torsoSkin;
	want.skins[2] = ci->headSkin;
	for ( i = 0, l = looks ; i < numLooks ; i++, l++ ) {
		if ( !memcmp( l->models, want.models, sizeof( want.models ) ) && !memcmp( l->skins, want.skins, sizeof( want.skins ) ) ) {
			return i;
		}
	}
	if ( numLooks == MAX_BODY_LOOKS || !want.models[0] || !want.models[1] || !want.models[2] ) {
		return -1;
	}
	for ( i = 0 ; i < MAX_TOTALANIMATIONS ; i++ ) {
		first[i] = ci->animations[i].firstFrame;
		num[i] = ci->animations[i].numFrames;
	}
	*l = want;
	l->shape = trap_R_BodyShape( want.models, first, num, LEGS_TURN + 1 );
	return numLooks++;
}

static void CopyPlace( const refEntity_t *from, q3bodyplace_t *to ) {
	VectorCopy( from->origin, to->origin );
	AxisCopy( from->axis, to->axis );
}

static void Stand( centity_t *cent ) {
	const entityState_t	*es = &cent->currentState;
	clientInfo_t	*ci;
	q3stance_t		*s;
	refEntity_t		part[3], hand;
	orientation_t	tag;
	int				i, look, anim;

	if ( es->eType != ET_PLAYER || in.numstances == Q3B_MOST_STANCES || es->clientNum < 0 || es->clientNum >= MAX_CLIENTS
		|| es->number < 0 || es->number >= MAX_GENTITIES || stances[es->number] ) {
		return;
	}
	ci = &cgs.clientinfo[ es->clientNum ];
	if ( !ci->infoValid || ( look = CG_BodyLook( ci ) ) < 0 ) {
		return;
	}
	CG_CalcEntityLerpPositions( cent );
	CG_PosePlayer( cent, &part[0], &part[1], &part[2] );
	VectorCopy( cent->lerpOrigin, part[0].origin );
	CG_PositionRotatedEntityOnTag( &part[1], &part[0], ci->legsModel, "tag_torso" );
	CG_PositionRotatedEntityOnTag( &part[2], &part[1], ci->torsoModel, "tag_head" );

	s = &in.stances[in.numstances++];
	memset( s, 0, sizeof( *s ) );
	stances[es->number] = in.numstances;
	s->entity = es->number;
	s->look = look;
	s->shape = looks[look].shape;
	s->dead = ( es->eFlags & EF_DEAD ) != 0;
	s->ground = es->groundEntityNum != ENTITYNUM_NONE && !( CG_PointContents( cent->lerpOrigin, -1 ) & MASK_WATER );
	anim = es->torsoAnim & ~ANIM_TOGGLEBIT;
	s->shoots = anim == TORSO_ATTACK || anim == TORSO_ATTACK2;
	s->unseen = es->number == cg.snap->ps.clientNum && !cg.renderingThirdPerson;
	VectorCopy( cent->lerpOrigin, s->origin );
	s->yaw[0] = cent->pe.legs.yawAngle;
	s->yaw[1] = cent->pe.torso.yawAngle;
	for ( i = 0 ; i < 3 ; i++ ) {
		s->frame[i][0] = part[i].frame;
		s->frame[i][1] = part[i].oldframe;
		s->back[i] = part[i].backlerp;
		CopyPlace( &part[i], &s->place[i] );
	}
	if ( !s->dead && es->weapon != WP_NONE
		&& trap_R_LerpTag( &tag, ci->torsoModel, part[1].oldframe, part[1].frame, 1.0 - part[1].backlerp, "tag_weapon" ) ) {
		memset( &hand, 0, sizeof( hand ) );
		CG_PositionEntityOnTag( &hand, &part[1], ci->torsoModel, "tag_weapon" );
		CopyPlace( &hand, &s->hand );
		s->holds = 1;
	}
	if ( s->shape ) {
		standing[es->number] = cg.time;
	}
}

static void Moves( centity_t *cent ) {
	const entityState_t	*es = &cent->currentState;
	q3bodymover_t	*m;

	if ( es->solid != SOLID_BMODEL || es->eType >= ET_EVENTS || in.nummovers == Q3B_MOST_MOVERS || es->eType == ET_PUSH_TRIGGER
		|| es->eType == ET_TELEPORT_TRIGGER ) {
		return;
	}
	CG_CalcEntityLerpPositions( cent );
	m = &in.movers[in.nummovers++];
	m->entity = es->number;
	m->model = es->modelindex;
	VectorCopy( cent->lerpOrigin, m->origin );
	VectorCopy( cent->lerpAngles, m->angles );
}

static void Trace( const float *at, const float *way, float far, trace_t *tr ) {
	vec3_t	end, dir;

	VectorCopy( way, dir );
	if ( !VectorNormalize( dir ) ) {
		VectorSet( dir, 0, 0, -1 );
	}
	VectorMA( at, far, dir, end );
	CG_Trace( tr, at, NULL, NULL, end, -1, CONTENTS_SOLID );
}

// blood and noise, as id's own gibs leave them
static void Signs( void ) {
	const q3bodysign_t	*s;
	localEntity_t	*blood;
	trace_t			tr;
	vec3_t			down = { 0, 0, -1 };
	int				i;

	for ( i = 0, s = out.signs ; i < out.numsigns ; i++, s++ ) {
		switch ( s->type ) {
		case Q3S_KNOCK:
			if ( s->size && rand() & 1 ) {
				trap_S_StartSound( (float *)s->at, ENTITYNUM_WORLD, CHAN_AUTO, rand() & 1 ? cgs.media.gibBounce1Sound
					: rand() & 1 ? cgs.media.gibBounce2Sound : cgs.media.gibBounce3Sound );
			}
			Trace( s->at, s->way, 40, &tr );
			if ( cg_blood.integer && tr.fraction < 1 && !tr.startsolid && !( tr.surfaceFlags & SURF_NOIMPACT ) ) {
				CG_ImpactMark( cgs.media.bloodMarkShader, tr.endpos, tr.plane.normal, random() * 360,
					1, 1, 1, 1, qtrue, s->size ? 16 + ( rand() & 15 ) : 8 + ( rand() & 7 ), qfalse );
			}
			break;
		case Q3S_POOL:
			Trace( s->at, down, 48, &tr );
			if ( cg_blood.integer && tr.fraction < 1 && !tr.startsolid ) {
				CG_ImpactMark( cgs.media.bloodMarkShader, tr.endpos, tr.plane.normal, random() * 360,
					1, 1, 1, 1, qtrue, s->size * 1.5, qfalse );
			}
			break;
		case Q3S_TRAIL:
			if ( cg_blood.integer ) {
				blood = CG_SmokePuff( s->at, vec3_origin, 20, 1, 1, 1, 1, 2000, cg.time, 0, 0, cgs.media.bloodTrailShader );
				blood->leType = LE_FALL_SCALE_FADE;
				blood->pos.trDelta[2] = 40;
			}
			break;
		case Q3S_SPLASH:
			trap_S_StartSound( (float *)s->at, ENTITYNUM_WORLD, CHAN_AUTO, cgs.media.watrInSound );
			break;
		case Q3S_BURST:
			trap_S_StartSound( (float *)s->at, ENTITYNUM_WORLD, CHAN_AUTO, cgs.media.gibSound );
			CG_Bleed( (float *)s->at, ENTITYNUM_NONE );
			break;
		case Q3S_BLOOD:
			CG_Bleed( (float *)s->at, ENTITYNUM_NONE );
			break;
		}
	}
}

/*
=================
CG_StandBodies

Before the players are drawn: how they all stand
=================
*/
void CG_StandBodies( void ) {
	int		i;

	in.time = cg.time * 0.001;
	in.step = Com_Clamp( 0, 0.1f, cg.frametime * 0.001f );
	in.gravity = cg.predictedPlayerState.gravity;
	VectorCopy( cg.refdef.vieworg, in.view );
	in.ragdolls = cg_enhanced.integer && cg_ragdolls.integer;
	in.gibs = cg_gibs.integer && cg_blood.integer;
	in.liverigs = cg_liverigs.integer;
	in.reactions = cg_hitreactions.integer;
	in.corpsedamage = cg_corpsedamage.integer;
	in.corpsetime = cg_corpsetime.value;
	in.developer = cg_developer.integer;
	in.numstances = in.nummovers = 0;
	memset( stances, 0, sizeof( stances ) );
	if ( in.ragdolls ) {
		Stand( &cg.predictedPlayerEntity );
		for ( i = 0 ; i < cg.snap->numEntities ; i++ ) {
			centity_t	*cent = &cg_entities[ cg.snap->entities[ i ].number ];

			Stand( cent );
			Moves( cent );
		}
	}
	trap_R_Bodies( &in, &out );
	Signs();
}

// Whether it's a body's to be drawn for, and -1 or which of them it's bent as
qboolean CG_BodyOf( const centity_t *cent, int *body ) {
	int		stance = stances[cent->currentState.number];

	*body = stance ? out.shown[stance - 1] : -1;
	return stance && out.hidden[stance - 1];
}

// Blown apart, it's in its own pieces
qboolean CG_BodyBursts( const centity_t *cent ) {
	return cg_enhanced.integer && cg_ragdolls.integer && cg_gibs.integer && standing[cent->currentState.number]
		&& cg.time - standing[cent->currentState.number] < 500;
}

// one of a living player's three models, bent
void CG_AddBentPart( const refEntity_t *part, centity_t *cent, int team, int body, int which ) {
	refEntity_t		ent = *part;

	VectorCopy( cent->lerpOrigin, ent.origin );
	VectorCopy( cent->lerpOrigin, ent.oldorigin );
	AxisClear( ent.axis );
	ent.body = out.bodies[body].body + 1;
	ent.bodyPart = which;
	ent.bodyPiece = -1;
	CG_AddRefEntityWithPowerups( &ent, &cent->currentState, team );
}

// The torso moved so that what it holds is in the hand, where that's been bent to
void CG_BodyHand( refEntity_t *torso, qhandle_t model, int body ) {
	const q3bodyshown_t	*b = &out.bodies[body];
	orientation_t	tag;
	vec3_t			back[3];
	int				i, j;

	if ( !b->holds || !trap_R_LerpTag( &tag, model, torso->oldframe, torso->frame, 1.0 - torso->backlerp, "tag_weapon" ) ) {
		return;
	}
	for ( i = 0 ; i < 3 ; i++ ) {
		for ( j = 0 ; j < 3 ; j++ ) {
			back[i][j] = tag.axis[j][i];
		}
	}
	MatrixMultiply( back, (vec3_t *)b->hand.axis, torso->axis );
	VectorCopy( b->hand.origin, torso->origin );
	for ( i = 0 ; i < 3 ; i++ ) {
		VectorMA( torso->origin, -tag.origin[i], torso->axis[i], torso->origin );
	}
}

/*
=================
CG_AddBodies

The dead, wherever they've got to
=================
*/
void CG_AddBodies( void ) {
	const q3bodyshown_t	*b;
	const bodyLook_t	*l;
	refEntity_t			ent;
	int					i, part;

	for ( i = 0, b = out.bodies ; i < out.numbodies ; i++, b++ ) {
		if ( b->live || b->look < 0 || b->look >= numLooks ) {
			continue;
		}
		l = &looks[b->look];
		for ( part = 0 ; part < 3 ; part++ ) {
			memset( &ent, 0, sizeof( ent ) );
			ent.hModel = l->models[part];
			ent.customSkin = l->skins[part];
			ent.renderfx = RF_LIGHTING_ORIGIN;
			VectorCopy( b->middle, ent.origin );
			VectorCopy( b->middle, ent.oldorigin );
			VectorCopy( b->middle, ent.lightingOrigin );
			AxisClear( ent.axis );
			ent.body = b->body + 1;
			ent.bodyPart = part;
			ent.bodyPiece = b->piece;
			trap_R_AddRefEntityToScene( &ent );
		}
	}
}

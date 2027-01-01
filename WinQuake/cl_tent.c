/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09, 2026-12-13, 2026-12-17,
2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2026-12-31.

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
// cl_tent.c -- client side temporary entities

#include "quakedef.h"
#include "gameplay.h"
#ifdef GLQUAKE
#include "upfx.h"
#endif

int			num_temp_entities;
entity_t	cl_temp_entities[MAX_TEMP_ENTITIES];
beam_t		cl_beams[MAX_BEAMS];

sfx_t			*cl_sfx_wizhit;
sfx_t			*cl_sfx_knighthit;
sfx_t			*cl_sfx_tink1;
sfx_t			*cl_sfx_ric1;
sfx_t			*cl_sfx_ric2;
sfx_t			*cl_sfx_ric3;
sfx_t			*cl_sfx_r_exp3;
#ifdef QUAKE2
sfx_t			*cl_sfx_imp;
sfx_t			*cl_sfx_rail;
#endif

/*
=================
CL_ParseTEnt
=================
*/
void CL_InitTEnts (void)
{
	cl_sfx_wizhit = S_PrecacheSound ("wizard/hit.wav");
	cl_sfx_knighthit = S_PrecacheSound ("hknight/hit.wav");
	cl_sfx_tink1 = S_PrecacheSound ("weapons/tink1.wav");
	cl_sfx_ric1 = S_PrecacheSound ("weapons/ric1.wav");
	cl_sfx_ric2 = S_PrecacheSound ("weapons/ric2.wav");
	cl_sfx_ric3 = S_PrecacheSound ("weapons/ric3.wav");
	cl_sfx_r_exp3 = S_PrecacheSound ("weapons/r_exp3.wav");
#ifdef QUAKE2
	cl_sfx_imp = S_PrecacheSound ("shambler/sattck1.wav");
	cl_sfx_rail = S_PrecacheSound ("weapons/lstart.wav");
#endif
}

/*
=================
CL_BeamSet

A beam as its message gives it.  The entity's update comes ahead of the
beam in the same message, so where it starts is kept as a place on their
body too, for the beam to stay on them as they move.
=================
*/
static void CL_BeamSet (beam_t *b, int ent, model_t *m, vec3_t start, vec3_t end)
{
	b->entity = ent;
	b->model = m;
	b->endtime = cl.time + 0.2;
	VectorCopy (start, b->start);
	VectorCopy (end, b->end);
	b->onbody = ent > 0 && ent < MAX_EDICTS && cl_entities[ent].msgtime == cl.mtime[0];
	if (b->onbody)
		VectorSubtract (start, cl_entities[ent].msg_origins[0], b->offset);
}

/*
=================
CL_ParseBeam
=================
*/
void CL_ParseBeam (model_t *m)
{
	int		ent;
	vec3_t	start, end;
	beam_t	*b;
	int		i;
	
	ent = MSG_ReadShort ();
	
	start[0] = MSG_ReadCoord (cl.protocolflags);
	start[1] = MSG_ReadCoord (cl.protocolflags);
	start[2] = MSG_ReadCoord (cl.protocolflags);
	
	end[0] = MSG_ReadCoord (cl.protocolflags);
	end[1] = MSG_ReadCoord (cl.protocolflags);
	end[2] = MSG_ReadCoord (cl.protocolflags);

#ifdef GLQUAKE
	R_LiquidBeam (ent, start, end, !strcmp (m->name, "progs/bolt2.mdl"), DAMAGE_BOLT, R_HasQuad (ent) ? 4 : 1);		// into a liquid, it boils up
	if (R_UpWeapons ())
		R_MarkBeam (ent, start, end, m);	// on a wall, it welds
#endif

// override any beam with the same entity
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
		if (b->entity == ent)
		{
			CL_BeamSet (b, ent, m, start, end);
			return;
		}

// find a free beam
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
		{
			CL_BeamSet (b, ent, m, start, end);
			return;
		}
	}
	Con_Printf ("beam list overflow!\n");	
}

#ifdef GLQUAKE
// A short outward fan using the existing bouncing spark style and pool.
// Local variation keeps extra particles out of the gameplay random stream.
static void QuadSparks (vec3_t org)
{
	int i;
	unsigned seed = 137;
	particle_t *p;
	float angle, speed;

	for (i=0 ; i<96 ; i++)
	{
		p = R_PartNew ();
		if (!p)
			break;
		seed = seed * 1664525u + 1013904223u;
		angle = i * 2.399963f;
		speed = 160 + (seed & 255);
		VectorCopy (org, p->org);
		p->vel[0] = cosf (angle) * speed;
		p->vel[1] = sinf (angle) * speed;
		p->vel[2] = (int)((seed >> 8) & 255) - 70;
		p->color = 224 + ((seed >> 16) & 7);
		p->type = pt_slowgrav;
		p->style = ps_spark;
		p->die = cl.time + 0.18f + (seed >> 24) * 0.0006f;
	}
}
#endif

/*
=================
CL_ParseTEnt
=================
*/
void CL_ParseTEnt (void)
{
	int		type;
	vec3_t	pos;
#ifdef QUAKE2
	vec3_t	endpos;
#endif
	dlight_t	*dl;
	int		rnd;
	int		colorStart, colorLength;
#ifdef GLQUAKE
	qboolean	quad, submerged, up, own;
	float		energy;
	vec3_t		blast;
#endif

	type = MSG_ReadByte ();
#ifdef GLQUAKE
	if (CL_Q2TempEntity (type) || CL_Q3TempEntity (type))
		return;
#endif
	switch (type)
	{
	case TE_WIZSPIKE:			// spike hitting wall
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_RunParticleEffect (pos, vec3_origin, 20, 30);
#ifdef GLQUAKE
		if (R_UpWeapons ())
			R_MarkShot (pos, MARK_ACID, 1);
#endif
		S_StartSound (-1, 0, cl_sfx_wizhit, pos, 1, 1);
		break;
		
	case TE_KNIGHTSPIKE:			// spike hitting wall
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_RunParticleEffect (pos, vec3_origin, 226, 20);
#ifdef GLQUAKE
		if (R_UpWeapons ())
			R_MarkShot (pos, MARK_BURN, 1);
#endif
		S_StartSound (-1, 0, cl_sfx_knighthit, pos, 1, 1);
		break;
		
	case TE_SPIKE:			// spike hitting wall
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
#ifdef GLTEST
		Test_Spawn (pos);
#else
		R_RunParticleEffect (pos, vec3_origin, 0, 10);
#endif
#ifdef GLQUAKE
		if (R_UpWeapons ())
			R_MarkShot (pos, MARK_PIT, 1);
		R_LitterNail (pos, false);
		if (R_UpWeapons ())
			R_UpImpact (UP_METAL, pos, NULL, 1.5f);
#endif
		if ( rand() % 5 )
			S_StartSound (-1, 0, cl_sfx_tink1, pos, 1, 1);
		else
		{
			rnd = rand() & 3;
			if (rnd == 1)
				S_StartSound (-1, 0, cl_sfx_ric1, pos, 1, 1);
			else if (rnd == 2)
				S_StartSound (-1, 0, cl_sfx_ric2, pos, 1, 1);
			else
				S_StartSound (-1, 0, cl_sfx_ric3, pos, 1, 1);
		}
		break;
	case TE_SUPERSPIKE:			// super spike hitting wall
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_RunParticleEffect (pos, vec3_origin, 0, 20);
#ifdef GLQUAKE
		if (R_UpWeapons ())
			R_MarkShot (pos, MARK_BIGPIT, 1);
		R_LitterNail (pos, true);
		if (R_UpWeapons ())
			R_UpImpact (UP_METAL, pos, NULL, 2.5f);
#endif

		if ( rand() % 5 )
			S_StartSound (-1, 0, cl_sfx_tink1, pos, 1, 1);
		else
		{
			rnd = rand() & 3;
			if (rnd == 1)
				S_StartSound (-1, 0, cl_sfx_ric1, pos, 1, 1);
			else if (rnd == 2)
				S_StartSound (-1, 0, cl_sfx_ric2, pos, 1, 1);
			else
				S_StartSound (-1, 0, cl_sfx_ric3, pos, 1, 1);
		}
		break;
		
	case TE_GUNSHOT:			// bullet hitting wall
	case TE_Q2SHOT:
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		rnd = type == TE_Q2SHOT ? MSG_ReadByte () : 4;		// what it does; Quake's own do 4
#ifdef GLQUAKE
		if (type == TE_Q2SHOT && !R_UpWeapons ())
		{
			R_UpAway (pos, blast);
			CL_Q2Bullet (pos, blast, rnd <= DAMAGE_PELLET);
		}
		else
#endif
			R_RunParticleEffect (pos, vec3_origin, 0, 20);
#ifdef GLQUAKE
		R_LiquidShotHit (pos, rnd);		// a pellet's way into a liquid splashes
		if (R_UpWeapons ())
			R_UpImpact (UP_METAL, pos, NULL, rnd / DAMAGE_PELLET);
		if (R_UpWeapons ())
			R_MarkShot (pos, MARK_HOLE, rnd / DAMAGE_PELLET);
#endif
		break;
		
	case TE_EXPLOSION:			// rocket explosion
	case TE_Q2ROCKET:
	case TE_Q2GRENADE:
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
#ifdef GLQUAKE
		submerged = R_WaterBlastAt (pos, blast);
		up = R_UpWeapons ();
		own = !up && type != TE_EXPLOSION && CL_Q2Blast (pos, type == TE_Q2GRENADE);
		if (!up && !own)
#endif
			R_ParticleExplosion (pos);
#ifdef GLQUAKE
		energy = R_BlastEnergy (pos);
		quad = energy > 2;
		R_LiquidExplosion (pos, energy, submerged);
		R_LitterBlast (submerged ? blast : pos, quad);
		if (up)
			R_UpBlast (UP_FIRE, submerged ? blast : pos, cbrtf (energy));
		if (submerged && up)
			R_WaterBlastParticles (blast, energy);
		else if (quad && up && R_PartEnhanced ())
			QuadSparks (pos);
		R_BloodBlastAt (pos, quad);		// bodies near it bleed, in a game only watched
		if (R_UpWeapons ())
			R_MarkBlast (pos, MARK_SCORCH, energy);
#endif
#ifdef GLQUAKE
		if (!own)			// that has a light with it
#endif
		{
			dl = CL_AllocDlight (0);
			VectorCopy (pos, dl->origin);
			dl->radius = 350;
			dl->die = cl.time + 0.5;
			dl->decay = 300;
		}
#ifdef GLQUAKE
		if (submerged && up)
		{
			VectorCopy (blast, dl->origin);
			dl->color[0] = 0.72f;
			dl->color[1] = 1.18f;
			dl->color[2] = 1.5f;
			dl->die = cl.time + 0.35;
			dl->decay = 1000;
			VectorCopy (blast, pos);	// sound starts on the water side of a floor hit
		}
#endif
		S_StartSound (-1, 0, type == TE_Q2ROCKET ? S_PrecacheSound ("q2:weapons/rocklx1a.wav")
			: type == TE_Q2GRENADE ? S_PrecacheSound ("q2:weapons/grenlx1a.wav") : cl_sfx_r_exp3, pos, 1, 1);
		break;

	case TE_TAREXPLOSION:			// tarbaby explosion
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_BlobExplosion (pos);
#ifdef GLQUAKE
		R_LiquidExplosion (pos, 1, false);
		if (R_UpWeapons ())
			R_MarkBlast (pos, MARK_TAR, 1);
#endif

		S_StartSound (-1, 0, cl_sfx_r_exp3, pos, 1, 1);
		break;

	case TE_LIGHTNING1:				// lightning bolts
		CL_ParseBeam (Mod_ForName("progs/bolt.mdl", true));
		break;
	
	case TE_LIGHTNING2:				// lightning bolts
		CL_ParseBeam (Mod_ForName("progs/bolt2.mdl", true));
		break;
	
	case TE_LIGHTNING3:				// lightning bolts
		CL_ParseBeam (Mod_ForName("progs/bolt3.mdl", true));
		break;
	
// PGM 01/21/97 
	case TE_BEAM:				// grappling hook beam
		CL_ParseBeam (Mod_ForName("progs/beam.mdl", true));
		break;
// PGM 01/21/97

	case TE_LAVASPLASH:	
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_LavaSplash (pos);
		break;
	
	case TE_TELEPORT:
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		R_TeleportSplash (pos);
		break;
		
	case TE_EXPLOSION2:				// color mapped explosion
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		colorStart = MSG_ReadByte ();
		colorLength = MSG_ReadByte ();
		R_ParticleExplosion2 (pos, colorStart, colorLength);
#ifdef GLQUAKE
		if (R_UpWeapons ())
			R_MarkBlast (pos, MARK_SCORCH, 1);
#endif
		dl = CL_AllocDlight (0);
		VectorCopy (pos, dl->origin);
		dl->radius = 350;
		dl->die = cl.time + 0.5;
		dl->decay = 300;
		S_StartSound (-1, 0, cl_sfx_r_exp3, pos, 1, 1);
		break;
		
#ifdef QUAKE2
	case TE_IMPLOSION:
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		S_StartSound (-1, 0, cl_sfx_imp, pos, 1, 1);
		break;

	case TE_RAILTRAIL:
		pos[0] = MSG_ReadCoord (cl.protocolflags);
		pos[1] = MSG_ReadCoord (cl.protocolflags);
		pos[2] = MSG_ReadCoord (cl.protocolflags);
		endpos[0] = MSG_ReadCoord (cl.protocolflags);
		endpos[1] = MSG_ReadCoord (cl.protocolflags);
		endpos[2] = MSG_ReadCoord (cl.protocolflags);
		S_StartSound (-1, 0, cl_sfx_rail, pos, 1, 1);
		S_StartSound (-1, 1, cl_sfx_r_exp3, endpos, 1, 1);
		R_RocketTrail (pos, endpos, 0+128);
		R_ParticleExplosion (endpos);
		dl = CL_AllocDlight (-1);
		VectorCopy (endpos, dl->origin);
		dl->radius = 350;
		dl->die = cl.time + 0.5;
		dl->decay = 300;
		break;
#endif

	default:
		Sys_Error ("CL_ParseTEnt: bad type");
	}
}


/*
=================
CL_NewTempEntity
=================
*/
entity_t *CL_NewTempEntity (void)
{
	entity_t	*ent;

	if (cl_numvisedicts == MAX_VISEDICTS)
		return NULL;
	if (num_temp_entities == MAX_TEMP_ENTITIES)
		return NULL;
	ent = &cl_temp_entities[num_temp_entities];
	memset (ent, 0, sizeof(*ent));
	num_temp_entities++;
	cl_visedicts[cl_numvisedicts] = ent;
	cl_numvisedicts++;

	ent->colormap = vid.colormap;
	return ent;
}


/*
=================
CL_UpdateTEnts
=================
*/
void CL_UpdateTEnts (void)
{
	int			i, j;
	beam_t		*b;
	vec3_t		dist, org;
	float		d;
	entity_t	*ent;
	float		yaw, pitch;
	float		forward;

	num_temp_entities = 0;
	if (!cl.worldmodel)
		return;		// the server has gone on to another level and its serverinfo is yet to come: these are the last one's
#ifdef GLQUAKE
	CL_Q2UpdateTEnts (CL_NewTempEntity);
	CL_Q3BeamLights ();
#endif

// update lightning
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
			continue;

	// if coming from the player, update the start position
		if (b->entity == CL_ViewBody ())
		{
			VectorCopy (cl_entities[CL_ViewBody ()].origin, b->start);
#ifdef GLQUAKE
			R_BeamFollow (b);		// on your aim as it is now
#endif
		}
#ifdef GLQUAKE
		R_BeamFrom (b);				// out of the gun of whoever's seen firing it
		R_BeamLights (b, i);		// lighting the room along it
		if (R_UpWeapons () && strstr (b->model->name, "bolt"))
		{
			R_UpBeam (UP_BOLT, b->entity, b->start, b->end);
			continue;
		}
#endif

	// calculate pitch and yaw
		VectorSubtract (b->end, b->start, dist);

		if (dist[1] == 0 && dist[0] == 0)
		{
			yaw = 0;
			if (dist[2] > 0)
				pitch = 90;
			else
				pitch = 270;
		}
		else
		{
			yaw = (int) (atan2(dist[1], dist[0]) * 180 / M_PI);
			if (yaw < 0)
				yaw += 360;
	
			forward = sqrt (dist[0]*dist[0] + dist[1]*dist[1]);
			pitch = (int) (atan2(dist[2], forward) * 180 / M_PI);
			if (pitch < 0)
				pitch += 360;
		}

	// add new entities for the lightning
		VectorCopy (b->start, org);
		d = VectorNormalize(dist);
		while (d > 0)
		{
			ent = CL_NewTempEntity ();
			if (!ent)
				return;
			VectorCopy (org, ent->origin);
			ent->model = b->model;
			ent->angles[0] = pitch;
			ent->angles[1] = yaw;
			ent->angles[2] = rand()%360;

			for (j=0 ; j<3 ; j++)		// not i, the beam's own
				org[j] += dist[j]*30;
			d -= 30;
		}
	}
	
}



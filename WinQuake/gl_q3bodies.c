/*
Copyright (C) 2026 the upQuake developers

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
// gl_q3bodies.c -- the bodies of Quake III Arena's players, played by itself
//
// They're gl_ragdoll.c's, as in any of upQuake's games: the dead fall from
// the pose they died in, the living nearest you stand and lean on rigs, and
// both take blows where they land.  What's different is all round it.  id's
// own client game poses the players, of any model there is, and its renderer
// draws them (q3game.h's BODIES): here's what passes between them.  The map
// they fall on is the one that's read for its light (gl_q3relight.c).
//
// Nothing here changes who's hit or hurt: id's game has its own boxes for
// that, and hears nothing back.

#include "quakedef.h"
#include "gameplay.h"
#include "gl_q3model.h"
#include "q3bodies.h"
#include "q3native.h"
#include "gl_ragdoll.h"

extern cvar_t	r_lerpmodels, r_blood, sv_gravity, developer;
extern cvar_t	cl_ragdolls, cl_corpsedamage, cl_corpsetime, cl_hitreactions, cl_liverigs;

qboolean	q3n_active;

#define	MOST_BODIES		64
#define	TRAIL_TIME		0.12		// seconds between a flying piece's drops of blood
#define	SINK_TIME		1.5			// as long as id's takes to
#define	PIECE_DEPTH		24

typedef struct
{
	char		key[256];
	model_t		model;				// for gl_ragdoll.c, as an .mdl's
	q3md3_t		*parts[3];
	int			first[NUM_Q3ANIMS], num[NUM_Q3ANIMS], count;
	int			firstvert[3], firsttri[3];
	qboolean	good;
} shape_t;

static shape_t	*shapes[Q3B_MOST_SHAPES];
static int		numshapes;

static q3bodiesin_t	now;						// how they all stood when last heard of
static int			stanceof[Q3N_MOST], stancewhen[Q3N_MOST], lookof[Q3N_MOST];
static int			moved[Q3N_MOST];			// whose number its body goes by now, while it's shown dead yet
static double		sinks[Q3N_MOST];			// since when its body does, or 0
static entity_t		entities[Q3N_MOST];
static int			when = 1;

static struct {model_t *model; vec3_t origin, angles;} brushes[Q3N_MOST];
static model_t		inlines[1024];

static struct {double start, trail; int look;} known[MOST_BODIES];
static q3bodymesh_t	meshes[MOST_BODIES];
static qboolean		drawn[MOST_BODIES];
static q3bodiesout_t	*telling;

void Q3N_BodiesInit (void)
{
	int		i;

	q3n_active = true;
	COM_InitSwap ();
	for (i=0 ; i<(int)(sizeof(inlines) / sizeof(inlines[0])) ; i++)
	{
		snprintf (inlines[i].name, sizeof(inlines[i].name), "*%i", i);
		inlines[i].type = mod_brush;
	}
	Rag_Init ();
	r_enhanced.value = r_lerpmodels.value = r_blood.value = 1;
	cls.state = ca_connected;
}

/*
==============================================================================

THEIR SHAPES

==============================================================================
*/

// What Mod_LoadAliasModel makes of an .mdl, as far as gl_ragdoll.c and gl_autorig.c go
static qboolean Prepare (model_t *mod, const byte *file)
{
	const mdl_t		*mdl = (const mdl_t *)file;
	const byte		*in;
	aliashdr_t		*hdr;
	mtriangle_t		*tris;
	trivertx_t		*verts;
	int				head, size, i;

	head = (sizeof(aliashdr_t) + mdl->numframes * sizeof(hdr->frames[0]) + 15) & ~15;
	size = head + mdl->numtris * sizeof(*tris) + mdl->numverts * sizeof(stvert_t) + mdl->numframes * mdl->numverts * sizeof(*verts);
	hdr = Cache_Alloc (&mod->cache, size, "body");
	if (!hdr)
		return false;
	memset (hdr, 0, size);
	hdr->numverts = mdl->numverts;
	hdr->numtris = mdl->numtris;
	hdr->numframes = hdr->numposes = mdl->numframes;
	hdr->boundingradius = mdl->boundingradius;
	VectorCopy (mdl->scale, hdr->scale);
	VectorCopy (mdl->scale_origin, hdr->scale_origin);
	hdr->srctris = head;
	hdr->srcstverts = hdr->srctris + mdl->numtris * sizeof(*tris);
	hdr->srcverts = hdr->srcstverts + mdl->numverts * sizeof(stvert_t);
	tris = (mtriangle_t *)((byte *)hdr + hdr->srctris);
	verts = (trivertx_t *)((byte *)hdr + hdr->srcverts);
	in = file + sizeof(mdl_t) + sizeof(daliasskintype_t) + mdl->skinwidth * mdl->skinheight + mdl->numverts * sizeof(stvert_t);
	memcpy (tris, in, mdl->numtris * sizeof(*tris));		// (a dtriangle_t's the same)
	in += mdl->numtris * sizeof(dtriangle_t);
	for (i=0 ; i<mdl->numframes ; i++)
	{
		const daliasframe_t	*frame = (const daliasframe_t *)(in + sizeof(daliasframetype_t));

		snprintf (hdr->frames[i].name, sizeof(hdr->frames[i].name), "%s", frame->name);
		hdr->frames[i].firstpose = i;
		hdr->frames[i].numposes = 1;
		hdr->frames[i].bboxmin = frame->bboxmin;
		hdr->frames[i].bboxmax = frame->bboxmax;
		memcpy (verts + i * mdl->numverts, frame + 1, mdl->numverts * sizeof(*verts));
		in = (const byte *)(frame + 1) + mdl->numverts * sizeof(*verts);
	}
	mod->type = mod_alias;
	mod->numframes = mdl->numframes;
	mod->radius = mdl->boundingradius;
	return true;
}

/*
================
Q3N_BodyShape

Models are read again with every map, but what's made of them is kept
================
*/
int Q3N_BodyShape (const char *const names[3], const void *const files[3], const int lengths[3],
	const int *first, const int *num, int count)
{
	shape_t	*s;
	char	key[256];
	void	*mdl;
	int		i;

	snprintf (key, sizeof(key), "%s %i %s %i %s %i", names[0], lengths[0], names[1], lengths[1], names[2], lengths[2]);
	for (i=0 ; i<numshapes ; i++)
		if (!strcmp (shapes[i]->key, key))
			return shapes[i]->good ? i + 1 : 0;
	if (numshapes == Q3B_MOST_SHAPES || !(s = calloc (1, sizeof(*s))))
		return 0;
	shapes[numshapes++] = s;
	strcpy (s->key, key);
	for (i=0 ; i<3 ; i++)
		if (!(s->parts[i] = R_Q3BareMd3 (names[i], files[i], lengths[i])))
			return 0;
	s->count = bound (0, count, NUM_Q3ANIMS);
	memcpy (s->first, first, s->count * sizeof(*first));
	memcpy (s->num, num, s->count * sizeof(*num));
	R_Q3UseBody (s->parts, s->first, s->num, s->count);
	mdl = R_Q3RagMdl ();
	if (!mdl)
		return 0;
	R_Q3BodyFirsts (s->firstvert, s->firsttri);
	snprintf (s->model.name, sizeof(s->model.name), Q3_RAGDOLL "/%i", numshapes);
	s->good = Prepare (&s->model, mdl) && AR_Profile (&s->model, (aliashdr_t *)Mod_Extradata (&s->model));	// worked out now, not at the first death
	free (mdl);
	return s->good ? numshapes : 0;
}

/*
==============================================================================

WHAT GL_RAGDOLL.C ASKS OF THEM

==============================================================================
*/

static const q3stance_t *StanceOf (int entnum)
{
	return entnum > 0 && entnum < Q3N_MOST && stancewhen[entnum] == when ? &now.stances[stanceof[entnum]] : NULL;
}

entity_t *Q3N_Shown (int entnum)
{
	const q3stance_t	*s = StanceOf (entnum);

	return s && s->shape ? &entities[entnum] : NULL;
}

qboolean Q3N_Lives (int entnum)
{
	const q3stance_t	*s = StanceOf (entnum);

	return s && !s->dead;
}

qboolean Q3N_Stands (int entnum)
{
	const q3stance_t	*s = StanceOf (entnum);

	return s && !s->dead && s->ground;
}

qboolean Q3N_Unseen (int entnum)
{
	const q3stance_t	*s = StanceOf (entnum);

	return !s || s->unseen;
}

qboolean Q3N_Pose (int entnum, vec3_t *verts, vec3_t *normals, q3place_t *hand, float yaw[2], qboolean *shoots)
{
	const q3stance_t	*s = StanceOf (entnum);
	const shape_t		*shape;
	q3place_t	place[3];
	int			i;

	if (!s || !s->shape)
		return false;
	shape = shapes[s->shape - 1];
	for (i=0 ; i<3 ; i++)
	{
		VectorCopy (s->place[i].origin, place[i].origin);
		memcpy (place[i].axis, s->place[i].axis, sizeof(place[i].axis));
	}
	R_Q3UseBody (shape->parts, shape->first, shape->num, shape->count);
	R_Q3BodyVerts (s->frame, s->back, place, verts, normals);
	VectorCopy (s->hand.origin, hand->origin);
	memcpy (hand->axis, s->hand.axis, sizeof(hand->axis));
	if (yaw)
	{
		yaw[0] = s->yaw[0];
		yaw[1] = s->yaw[1];
	}
	if (shoots)
		*shoots = s->shoots;
	return s->holds;
}

// One that's out of sight is where it was last seen
model_t *Q3N_Brush (int entnum, float *origin, float *angles)
{
	VectorCopy (brushes[entnum].origin, origin);
	VectorCopy (brushes[entnum].angles, angles);
	return brushes[entnum].model;
}

void Q3N_Sign (int type, const float *at, const float *way, float size)
{
	q3bodysign_t	*s;

	if (!telling || telling->numsigns == Q3B_MOST_SIGNS)
		return;
	s = &telling->signs[telling->numsigns++];
	s->type = type;
	s->size = size;
	VectorCopy (at, s->at);
	VectorCopy (way, s->way);
}

/*
==============================================================================

A FRAME

==============================================================================
*/

static void Clear (void)
{
	Rag_Q3Clear ();
	memset (moved, 0, sizeof(moved));
	memset (sinks, 0, sizeof(sinks));
	memset (brushes, 0, sizeof(brushes));
	memset (known, 0, sizeof(known));
	memset (drawn, 0, sizeof(drawn));
	when++;
}

void Q3N_BodyEvent (const q3bodyevent_t *e)
{
	q3bodyevent_t	other;

	if (!Q3N_MapReady ())
		return;
	if (e->type == Q3B_CLEAR)
	{
		Clear ();
		return;
	}
	if (e->type == Q3B_GIBBED && !now.gibs)
	{	// it only goes
		other = *e;
		other.type = Q3B_GONE;
		e = &other;
	}
	if (e->type == Q3B_SINKS)
	{
		if (cl_corpsetime.value <= 0 && e->entity >= 0 && e->entity + 1 < Q3N_MOST)
			sinks[e->entity + 1] = cl.time;
		return;
	}
	if (e->type == Q3B_LEFT && e->entity >= 0 && e->entity + 1 < Q3N_MOST)
	{
		moved[e->entity + 1] = e->other + 1;
		if (e->other >= 0 && e->other + 1 < Q3N_MOST)
			sinks[e->other + 1] = 0;
	}
	Rag_Q3Event (e);
}

static void Take (const q3bodiesin_t *in)
{
	const q3bodymover_t	*m;
	const q3stance_t	*s;
	entity_t	*e;
	int			i, n;

	now = *in;
	now.numstances = bound (0, now.numstances, Q3B_MOST_STANCES);
	when++;
	for (i=0, s=now.stances ; i<now.numstances ; i++, s++)
	{
		n = s->entity + 1;
		if (n < 1 || n >= Q3N_MOST)
			continue;
		stanceof[n] = i;
		stancewhen[n] = when;
		lookof[n] = s->look;
		if (!s->dead)
			moved[n] = 0;
		e = &entities[n];
		memset (e, 0, sizeof(*e));
		if (s->shape < 1 || s->shape > numshapes)
			now.stances[i].shape = 0;
		else
			e->model = &shapes[s->shape - 1]->model;
		VectorCopy (s->origin, e->origin);
		e->angles[YAW] = s->yaw[1];
		e->viewseen = s->unseen ? -1000 : cl.time;
	}
	for (i=0, m=now.movers ; i<now.nummovers && i<Q3B_MOST_MOVERS ; i++, m++)
	{
		n = m->entity + 1;
		if (n < 1 || n >= Q3N_MOST || m->model < 1 || m->model >= (int)(sizeof(inlines) / sizeof(inlines[0])))
			continue;
		brushes[n].model = &inlines[m->model];
		VectorCopy (m->origin, brushes[n].origin);
		VectorCopy (m->angles, brushes[n].angles);
	}
}

static void Middle (const vec3_t mins, const vec3_t maxs, float *out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = (mins[i] + maxs[i]) / 2;
}

static q3bodyshown_t *Show (q3bodiesout_t *out, int body, int piece)
{
	q3bodyshown_t	*s;

	if (out->numbodies == Q3B_MOST_SHOWN)
		return NULL;
	s = &out->bodies[out->numbodies++];
	memset (s, 0, sizeof(*s));
	s->body = body;
	s->piece = piece;
	s->look = known[body].look;
	return s;
}

static void ShowPieces (q3bodiesout_t *out, int body, const rag3body_t *b)
{
	const q3bodymesh_t	*m = &b->mesh;
	q3bodyshown_t	*s;
	vec3_t		mins[RAG_MAXPARTS], maxs[RAG_MAXPARTS], up = {0, 0, 1};
	qboolean	there[RAG_MAXPARTS] = {false}, trail;
	int			i, j, k, p;

	for (i=0 ; i<m->numtris ; i++)
	{
		p = m->pieces[i];
		if (p >= b->pieces || p >= RAG_MAXPARTS)
			continue;
		for (j=0 ; j<3 ; j++)
			for (k=0 ; k<3 ; k++)
			{
				float	x = m->corners[(i*3 + j)*3 + k];

				if (!there[p] && !j)
					mins[p][k] = maxs[p][k] = x;
				mins[p][k] = min (mins[p][k], x);
				maxs[p][k] = max (maxs[p][k], x);
			}
		there[p] = true;
	}
	trail = cl.time - known[body].trail > TRAIL_TIME;
	if (trail)
		known[body].trail = cl.time;
	for (p=0 ; p<RAG_MAXPARTS ; p++)
	{
		if (!there[p] || !(s = Show (out, body, p)))
			continue;
		Middle (mins[p], maxs[p], s->middle);
		if (trail && Length ((float *)b->moving[p]) > 120)
			Q3N_Sign (Q3S_TRAIL, s->middle, up, 1);
	}
}

/*
================
Q3N_Bodies

What's happened since the last frame, how they all stand now, and then
what's to be drawn of them
================
*/
void Q3N_Bodies (const q3bodiesin_t *in, q3bodiesout_t *out)
{
	static rag3body_t	b;
	static unsigned		themap;		// the bodies are this map's
	unsigned	map;
	q3bodyshown_t	*s;
	int			i, k, n, ent, most = min (Rag_Q3Most (), MOST_BODIES);

	out->numbodies = out->numsigns = 0;
	for (i=0 ; i<Q3B_MOST_STANCES ; i++)
	{
		out->hidden[i] = false;
		out->shown[i] = -1;
	}
	cl_ragdolls.value = in->ragdolls;
	cl_corpsedamage.value = in->corpsedamage;
	cl_corpsetime.value = in->corpsetime;
	cl_hitreactions.value = in->reactions;
	cl_liverigs.value = in->liverigs;
	sv_gravity.value = in->gravity;
	developer.value = in->developer;
	memset (drawn, 0, sizeof(drawn));
	if (!Q3N_MapReady ())
		return;
	map = Collide_Serial (cl.worldmodel->brushes);
	if (in->time < cl.oldtime - 0.5 || map != themap)
		Clear ();
	themap = map;
	cl.oldtime = cl.time = in->time;
	host_frametime = in->step;
	VectorCopy (in->view, r_refdef.vieworg);
	r_framecount++;
	telling = out;
	Rag_ProcessEvents ();		// from how they last stood
	Take (in);
	Rag_Update (in->step);
	r_framecount++;

	for (i=0 ; i<most ; i++)
	{
		ent = Rag_Q3Body (i, &b);
		if (ent < 0 || !b.model)
			continue;
		if (b.live || known[i].start != b.start)
			known[i].look = ent ? lookof[ent] : 0;
		known[i].start = b.live ? -1 : b.start;
		meshes[i] = b.mesh;
		for (n=0 ; n<numshapes && &shapes[n]->model != b.model ; n++)
			;
		if (n == numshapes)
			continue;
		memcpy (meshes[i].firstvert, shapes[n]->firstvert, sizeof(meshes[i].firstvert));
		memcpy (meshes[i].firsttri, shapes[n]->firsttri, sizeof(meshes[i].firsttri));
		if (!b.live && sinks[ent])		// gone into the ground by when it's taken away
			meshes[i].sunk = bound (0, (cl.time - sinks[ent]) / SINK_TIME, 1) * (b.pieces ? PIECE_DEPTH : b.mesh.maxs[2] - b.mesh.mins[2] + 1);
		drawn[i] = true;
		if (b.pieces)
		{
			ShowPieces (out, i, &b);
			continue;
		}
		if (b.live && !StanceOf (ent))
			continue;
		if (!(s = Show (out, i, -1)))
			continue;
		Middle (b.mesh.mins, b.mesh.maxs, s->middle);
		s->live = b.live;
		s->holds = b.holds;
		if (b.live)
			out->shown[stanceof[ent]] = out->numbodies - 1;
		for (k=0 ; k<3 && b.holds ; k++)
		{
			s->hand.origin[k] = b.hand[k][3];
			for (n=0 ; n<3 ; n++)
				s->hand.axis[n][k] = b.hand[k][n];
		}
	}
	for (i=0 ; i<now.numstances ; i++)
	{
		n = now.stances[i].entity + 1;
		if (n < 1 || n >= Q3N_MOST)
			continue;
		out->hidden[i] = Rag_DeadStandsIn (n) || (now.stances[i].dead && moved[n] && Rag_DeadStandsIn (moved[n]));
	}
	telling = NULL;
}

const q3bodymesh_t *Q3N_BodyMesh (int body)
{
	return body >= 0 && body < MOST_BODIES && drawn[body] ? &meshes[body] : NULL;
}

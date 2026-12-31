/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-30.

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
// gl_ragdoll.h -- ragdoll rig profiles, worked out from each model's own
// frames (gl_autorig.c)
//
// A profile divides one .mdl into rigid body parts by its source vertex
// indices (the MDL's own order, before GLQuake reorders them into strips)
// and joins the parts with limited joints.

#define	RAG_MAXPARTS	16
#define	RAG_MAXJOINTS	15

// joint kinds
#define	RJ_HINGE		0	// a hinge on the axis and range the animation uses
#define	RJ_BALL			1	// a ball joint centred on the animation's mean pose

// Measured on the model's first pose, in model space.  A part's rotation
// from the first pose to any other is the best rigid fit of its vertices
// (Rag_FitRigid).
typedef struct
{
	float	anchor[3];			// the point that stays put on both parts
	float	axis[3];			// hinge axis, or the twist axis (joint to distal part)
	float	normal[3];			// square to it
	float	mean[4];			// the distal part's mean rotation on the proximal (x y z w)
	float	lo, hi;				// hinge: the angle's range from the mean (radians)
	float	planecone;			// ball: swing about "normal", from the mean
	float	normalcone;			// ball: swing about axis x normal
	float	twistlo, twisthi;	// ball: twist about the axis
} rautojoint_t;

typedef struct
{
	int				distal, proximal;
	int				kind;
	const rautojoint_t	*autoj;
} rjoint_t;

typedef struct
{
	int		part, first, count;		// vertices that follow a part but don't shape it
	int		drops;					// thrown clear as a weapon
	int		flash;					// a muzzle flash, out only as it fires: a body has none
} rattach_t;

typedef struct
{
	char			*model;
	int				numverts, numtris;
	int				numparts;
	int				trunk;			// part for unlisted vertices: the root
	const short		*groups[RAG_MAXPARTS];	// -1 terminated
	const rjoint_t	*joints;
	int				numjoints;
	const rattach_t	*attachments;
	int				numattachments;
	int				head, gibcore;	// head -1: none is a part of its own
	int				headtop;		// head -1: the vertex at its head all the same, or -1
	const short		*weld;			// each vertex's first at its place, for a mesh cut along its skin's seams; or NULL
} rprofile_t;

// gl_autorig.c
const rprofile_t *AR_Profile (struct model_s *model, aliashdr_t *hdr);
void AR_Init (void);
void Rag_FitRigid (vec3_t *from, vec3_t *to, const int *list, int n, float rot[3][3], vec3_t cfrom, vec3_t cto);

// a body as the ragdoll review watches it (gl_ragreview.c)
typedef struct
{
	int			numparts;
	vec3_t		part[RAG_MAXPARTS];	// each part's middle
	vec3_t		mins, maxs, center;	// theirs
	qboolean	live;				// a living rig's hit reaction
	qboolean	gibbed, consumed;
} ragbody_t;

qboolean Rag_BodyFor (int entnum, ragbody_t *b);
void Rag_ClearFor (int entnum);
void Rag_DeathVelocity (int entnum, vec3_t velocity);

// Quake III's own game's (gl_q3bodies.c)
#ifdef Q3BODIES_H
typedef struct
{
	q3bodymesh_t	mesh;			// but for firstvert and firsttri
	struct model_s	*model;			// NULL for one that can't be seen
	qboolean	live, holds;
	float		hand[3][4];
	double		start;
	int			pieces;				// 0 for a whole one
	vec3_t		moving[RAG_MAXPARTS];
} rag3body_t;

void Rag_Q3Event (const q3bodyevent_t *e);
int Rag_Q3Body (int i, rag3body_t *out);
int Rag_Q3Most (void);
void Rag_Q3Clear (void);
#endif

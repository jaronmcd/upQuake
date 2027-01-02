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
/*
gl_q3model.h -- Quake III's models and pictures, for what a player of its game sees in any map

A skin is a shader ready to draw (gl_quake3.c).  A model is an .md3, read
once and kept; an entity's model of the type mod_quake3 is one or more of
them put together (gl_q3model.c).
*/

#ifndef GL_Q3MODEL_H
#define GL_Q3MODEL_H

#include "map_quake3.h"

#undef bound
#undef min
#undef max
#define	bound(a,b,c)	((b) < (a) ? (a) : (b) > (c) ? (c) : (b))
#define	min(a,b)		((a) < (b) ? (a) : (b))
#define	max(a,b)		((a) > (b) ? (a) : (b))

typedef struct q3skin_s q3skin_t;
typedef struct q3md3_s q3md3_t;

typedef struct
{
	vec3_t	origin, forward, right, up;
} q3look_t;

typedef struct q3place_s
{
	vec3_t	origin, axis[3];		// forward, left, up
} q3place_t;

typedef struct
{
	byte	entity[4];
	float	ambient[3], directed[3];
	vec3_t	towards;				// the light, in the map
	float	lamp;					// gridlight_t's
	double	began;
	q3skin_t	*skin;				// all of it with this one, or NULL
	const struct q3bodyskin_s	*skins;	// or each surface with its own
} q3paint_t;

// gl_quake3.c
q3skin_t	*R_Quake3Skin (const char *name, qboolean flat);
qboolean	R_Quake3HasShader (const char *name);		// whether a script has it
qboolean	R_Quake3SkinCovers (const q3skin_t *skin);
qboolean	R_Quake3SkinCasts (const q3skin_t *skin);
void		R_Quake3DrawMesh (const q3skin_t *skin, const q3vert_t *verts, int num, const unsigned *indexes, int numindexes,
				const q3look_t *look, const byte *entity, double began, const q3paint_t *lit);	// lit: what its corners are, NULL if they aren't

// gl_q3model.c
q3md3_t		*R_Q3Md3 (const char *name);		// NULL if it can't be had
qboolean	R_Q3Tag (const q3md3_t *m, int frame, int old, float back, const char *name, q3place_t *place);	// in: the model's place.  out: the tag's
void		R_Q3DrawMd3 (const q3md3_t *m, int frame, int old, float back, const q3place_t *place, const q3paint_t *paint);
void		R_Q3Light (uintptr_t key, vec3_t at, q3paint_t *paint);	// key tells one model's from another's
void		R_Q3Place (const vec3_t origin, const vec3_t angles, q3place_t *out);	// Quake's angles
void		R_Q3Turn (q3place_t *place, float degrees);	// about its forward
void		R_Q3Sprite (const q3skin_t *skin, const vec3_t at, float radius, float turn, const byte *color, double began);
void		R_Q3Ribbon (const q3skin_t *skin, const vec3_t from, const vec3_t to, const vec3_t side, float width, float s, const byte *color);

// a player's or a gun's animation: which frames now
typedef struct
{
	int		anim;
	double	start;
	int		frame, old, from;		// from: the last of the one before
	float	back;
} q3lerp_t;
void		R_Q3Animate (q3lerp_t *l, int anim);

struct model_s;
qboolean	R_Q3LoadModel (struct model_s *mod);
struct entity_s;
void		R_Q3DrawEntity (struct entity_s *e, qboolean later);
qboolean	R_Q3CasterBounds (const struct entity_s *e, vec3_t mins, vec3_t maxs);	// false if it casts no shadow
void		R_Q3DrawCaster (const struct entity_s *e);	// bare triangles, as those bounds had them
void		R_Q3DrawLater (void);			// what's seen through, of all of them
void		R_Q3DrawGun (struct entity_s *gun);
void		R_Q3Flash (int entnum, int weapon);		// it fires
qboolean	R_Q3Muzzle (int entnum, vec3_t out);	// where its gun ends, if that's been drawn lately
void		R_Q3NewMap (void);
void		R_Q3FlashLight (int weapon, const vec3_t at, int key);
#define		Q3_FLASHTIME	0.02

// a body for gl_ragdoll.c: its three models as one
void		*R_Q3RagMdl (void);				// as an .mdl; free() it.  NULL if it can't be had
struct model_s	*R_Q3RagModel (void);		// the same, loaded
// Quake III Arena by itself has bodies of any of its models (gl_q3bodies.c): the one R_Q3RagMdl and R_Q3BodyVerts are for next
q3md3_t		*R_Q3BareMd3 (const char *name, const byte *data, int length);	// without skins, which are its own renderer's; never freed
void		R_Q3UseBody (q3md3_t *const parts[3], const int *first, const int *num, int count);
void		R_Q3BodyVerts (const int frame[3][2], const float back[3], const q3place_t place[3], vec3_t *verts, vec3_t *normals);
void		R_Q3BodyFirsts (int verts[3], int tris[3]);		// of each part's
qboolean	R_Q3RagPose (int entnum, const vec3_t origin, const vec3_t angles, int frame, vec3_t *verts, q3place_t *hand);
void		R_Q3RagDraw (vec3_t (*corners)[3], vec3_t (*normals)[3], const byte *shown, const byte *groups, int group, vec3_t at);
// the living on their rigs.  yaw is the legs' and the torso's; hand is a 3x4, as gl_held.c's
qboolean	R_Q3LivePose (int entnum, const struct entity_s *e, vec3_t *verts, vec3_t *normals, q3place_t *hand, float yaw[2], qboolean *shoots);
void		R_Q3LiveDraw (int entnum, struct entity_s *e, vec3_t *verts, vec3_t *normals, float hand[3][4], qboolean later);
qboolean	R_Q3GunBox (int weapon, float place[3][4], vec3_t center, float rot[3][3], vec3_t half);
void		R_Q3GunPlaced (int weapon, float place[3][4], qboolean caster);		// caster: bare triangles, for its shadow

// Quake III Arena by itself, whose players and brushes are told of by its own
// game (gl_q3bodies.c).  Entities are by gl_ragdoll.c's numbers, one more than its own
extern qboolean	q3n_active;
#define	Q3N_MOST	1025
qboolean	Q3N_MapReady (void);			// gl_q3relight.c: its map's been read, though its light may take a while longer
void		*Q3N_LiquidBSP (void);			// the converted map after the worker releases it
void		Q3N_ClearWater (void);
struct entity_s	*Q3N_Shown (int entnum);	// as it's posed; NULL for one that isn't
qboolean	Q3N_Lives (int entnum);
qboolean	Q3N_Stands (int entnum);
qboolean	Q3N_Unseen (int entnum);
qboolean	Q3N_Pose (int entnum, vec3_t *verts, vec3_t *normals, q3place_t *hand, float yaw[2], qboolean *shoots);
struct model_s	*Q3N_Brush (int entnum, float *origin, float *angles);
void		Q3N_Sign (int type, const float *at, const float *way, float size);

#endif

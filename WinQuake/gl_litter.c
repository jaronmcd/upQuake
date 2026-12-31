/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-20 for underwater blast pressure, 2026-12-27 for Quake II's guns,
2026-12-30 for the shells and casings of every game's, and for r_weaponfx.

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
// gl_litter.c -- what the guns leave lying about: nails that go into what
// they hit or fall from it, by what it's made of and how squarely they hit
// it, and the spent shells the shotguns throw out as they work.  What falls
// bounces and comes to rest on the floor, heaping up as sand does: a piece
// slides off a place that stands too far above the next.  What falls into
// water or slime ripples it where it goes in (gl_liquidfx.c).
//
// It's all worked out here from what the client is sent (a nail's strike,
// a muzzle flash), so it's the same in a game run here, one watched and a
// demo, and it draws on numbers of its own, so the game goes as it would.
// What's at rest keeps the light it came to rest in and lies in one buffer
// on the GPU, thousands of pieces drawn in one call with the models'
// shader; what's in the air is drawn from the CPU each frame.

#include <SDL.h>
#include "quakedef.h"
#include "gameplay.h"

cvar_t	r_nails = {"r_nails", "1", true};			// nails stay where they strike
cvar_t	r_shells = {"r_shells", "1", true};			// the shotguns throw out their shells
cvar_t	r_litterrockets = {"r_litterrockets", "1", true};
cvar_t	r_littersteps = {"r_littersteps", "1", true};
cvar_t	r_litterbrush = {"r_litterbrush", "1", true};
cvar_t	r_litterland = {"r_litterland", "1", true};
cvar_t	r_litterblast = {"r_litterblast", "1", true};
cvar_t	r_nailmetal = {"r_nailmetal", "0.25", true};	// how often a nail striking square on goes into metal
cvar_t	r_nailstone = {"r_nailstone", "0.4", true};		// into stone
cvar_t	r_nailground = {"r_nailground", "0.7", true};	// into earth, grass and vines
cvar_t	r_nailwood = {"r_nailwood", "0.9", true};		// into wood

extern sfx_t	*cl_sfx_tink1;

static PFNGLGENBUFFERSPROC		qglGenBuffers;
static PFNGLBINDBUFFERPROC		qglBindBuffer;
static PFNGLBUFFERDATAPROC		qglBufferData;
static PFNGLBUFFERSUBDATAPROC	qglBufferSubData;
static void (APIENTRY *qglClientActiveTexture) (GLenum unit);

#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))
#define	VectorClear(v)		((v)[0]=(v)[1]=(v)[2]=0)
#ifndef NUMVERTEXNORMALS
#define	NUMVERTEXNORMALS	162
#endif

/*
=============================================================================

THE PIECES

A nail is the game's own model of one (progs/spike.mdl, progs/s_spike.mdl),
its first frame, tail at the origin and tip along x.  Quake has no model of
a spent shell, so this is one in its palette: a short tube, brass at the
base and red above, closed by a darker crimp.  A bullet's casing is the
same, smaller and brass all along.  Their skins share one texture.

=============================================================================
*/

enum {LIT_NAIL, LIT_SUPERNAIL, LIT_SHELL, LIT_CASING, LIT_KINDS};
#define	IS_SHELL(kind)	((kind) >= LIT_SHELL)	// a shotgun's, or a bullet's casing

#define	MAX_NAILS		4096		// either kind; past that the oldest makes way
#define	MAX_SHELLS		512
#define	MAX_FLYERS		64
#define	MAX_PIECEVERTS	108			// a shell's 36 triangles; a nail model is cut there

#define	SHELL_LENGTH	5.0f		// not to scale, or it would hardly be seen
#define	SHELL_RADIUS	0.8f
#define	SHELL_SIDES		6
#define	CASING_LENGTH	2.8f
#define	CASING_RADIUS	0.45f

#define	ATLAS_W			128
#define	ATLAS_H			64

typedef struct
{
	float	xyz[3], st[2], normal[3];
} piecevert_t;

typedef struct
{
	int			numverts;
	piecevert_t	verts[MAX_PIECEVERTS];
	float		length;			// from its tail to its tip along x
} piece_t;

// a vertex as the buffer has it
typedef struct
{
	float	xyz[3];
	float	st[2];
	float	normal[3];
	byte	color[4];			// Quake's light at half scale, and the shading factor, as models'
	float	light[3];			// the enhanced light
} litvert_t;

static piece_t	pieces[LIT_KINDS];
static int		nailslot;			// vertices a nail takes in the buffer
static GLuint	litterbuffer;
static int		littertexture;
static qboolean	ready, failed;

// Quake's palette, a shell's skin: brass, red and a dark crimp along it,
// lit to dark around it
static byte	shellskin[4][8] =
{
	{198, 198, 79, 79, 79, 79, 79, 71},
	{31, 31, 78, 78, 78, 78, 78, 70},
	{30, 30, 76, 76, 76, 76, 76, 69},
	{29, 29, 74, 74, 74, 74, 74, 68}
};

// a casing's: brass, dark in its mouth
static byte	casingskin[4][8] =
{
	{198, 198, 198, 198, 198, 198, 198, 16},
	{31, 31, 31, 31, 31, 31, 31, 16},
	{30, 30, 30, 30, 30, 30, 30, 16},
	{29, 29, 29, 29, 29, 29, 29, 16}
};

// an 8-bit skin into the atlas at row y, as wide and high as it can be
// there (nearest texel), its edges repeated two texels out so filtering
// keeps to it; how much of the atlas it takes
static void PutSkin (byte *atlas, int y, int height, byte *skin, int w, int h, float *sw, float *sh)
{
	int		dw = w < ATLAS_W - 2 ? w : ATLAS_W - 2, dh = h < height - 2 ? h : height - 2;
	int		i, j, si, sj;

	for (j=0 ; j<dh + 2 ; j++)
		for (i=0 ; i<dw + 2 ; i++)
		{
			si = (i < dw ? i : dw - 1) * w / dw;
			sj = (j < dh ? j : dh - 1) * h / dh;
			atlas[(y + j) * ATLAS_W + i] = skin[sj * w + si];
		}
	*sw = (float)dw / ATLAS_W;
	*sh = (float)dh / ATLAS_H;
}

/*
================
LoadNail

A nail model's first frame and skin, read from its file.  False if it
isn't there or isn't one.
================
*/
static qboolean LoadNail (char *name, piece_t *p, byte *atlas, int y)
{
	extern float	r_avertexnormals[NUMVERTEXNORMALS][3];
	mdl_t		*mdl;
	byte		*buf, *at, *skin;
	stvert_t	*stverts;
	dtriangle_t	*tris;
	trivertx_t	*verts;
	vec3_t		scale, origin;
	float		sw, sh, s, t;
	int			i, k, v, w, h, numverts, numtris;

	buf = COM_LoadTempFile (name);
	if (!buf)
		return false;
	mdl = (mdl_t *)buf;
	if (LittleLong (mdl->ident) != IDPOLYHEADER || LittleLong (mdl->version) != ALIAS_VERSION)
		return false;
	w = LittleLong (mdl->skinwidth);
	h = LittleLong (mdl->skinheight);
	numverts = LittleLong (mdl->numverts);
	numtris = LittleLong (mdl->numtris);
	if (w <= 0 || h <= 0 || numverts <= 0 || numtris <= 0 || LittleLong (mdl->numskins) < 1)
		return false;
	for (k=0 ; k<3 ; k++)
	{
		scale[k] = LittleFloat (mdl->scale[k]);
		origin[k] = LittleFloat (mdl->scale_origin[k]);
	}

	// the first skin, or the first of a group
	at = (byte *)(mdl + 1);
	if (LittleLong (((daliasskintype_t *)at)->type) == ALIAS_SKIN_SINGLE)
		skin = at + sizeof(daliasskintype_t);
	else
	{
		k = LittleLong (((daliasskingroup_t *)(at + sizeof(daliasskintype_t)))->numskins);
		skin = at + sizeof(daliasskintype_t) + sizeof(daliasskingroup_t) + k * sizeof(daliasskininterval_t);
	}
	PutSkin (atlas, y, 24, skin, w, h, &sw, &sh);

	// past every skin to the coordinates, triangles and frames
	for (i=0 ; i<LittleLong (mdl->numskins) ; i++)
	{
		if (LittleLong (((daliasskintype_t *)at)->type) == ALIAS_SKIN_SINGLE)
			at += sizeof(daliasskintype_t) + w * h;
		else
		{
			k = LittleLong (((daliasskingroup_t *)(at + sizeof(daliasskintype_t)))->numskins);
			at += sizeof(daliasskintype_t) + sizeof(daliasskingroup_t) + k * (sizeof(daliasskininterval_t) + w * h);
		}
	}
	stverts = (stvert_t *)at;
	tris = (dtriangle_t *)(stverts + numverts);
	at = (byte *)(tris + numtris);
	if (LittleLong (((daliasframetype_t *)at)->type) == ALIAS_SINGLE)
		at += sizeof(daliasframetype_t);
	else
	{
		k = LittleLong (((daliasgroup_t *)(at + sizeof(daliasframetype_t)))->numframes);
		at += sizeof(daliasframetype_t) + sizeof(daliasgroup_t) + k * sizeof(daliasinterval_t);
	}
	verts = (trivertx_t *)(at + sizeof(daliasframe_t));

	p->numverts = 0;
	p->length = 0;
	for (i=0 ; i<numtris && p->numverts + 3 <= MAX_PIECEVERTS ; i++)
		for (k=0 ; k<3 ; k++)
		{
			v = LittleLong (tris[i].vertindex[k]);
			if (v < 0 || v >= numverts)
				return false;
			s = LittleLong (stverts[v].s);
			t = LittleLong (stverts[v].t);
			if (!LittleLong (tris[i].facesfront) && LittleLong (stverts[v].onseam))
				s += w / 2;		// on the back of the seam
			p->verts[p->numverts].st[1] = (y + (t + 0.5f) / h * sh * ATLAS_H) / ATLAS_H;
			p->verts[p->numverts].st[0] = (s + 0.5f) / w * sw;
			VectorCopy (r_avertexnormals[verts[v].lightnormalindex % NUMVERTEXNORMALS], p->verts[p->numverts].normal);
			p->verts[p->numverts].xyz[0] = verts[v].v[0] * scale[0] + origin[0];
			p->verts[p->numverts].xyz[1] = verts[v].v[1] * scale[1] + origin[1];
			p->verts[p->numverts].xyz[2] = verts[v].v[2] * scale[2] + origin[2];
			if (p->verts[p->numverts].xyz[0] > p->length)
				p->length = p->verts[p->numverts].xyz[0];
			p->numverts++;
		}
	return p->length > 0;
}

// a ring of the shell's tube at x, its texture's column u (the skin is
// mirrored round the tube, so it needs no seam)
static void ShellRing (vec3_t ring[SHELL_SIDES], vec3_t normals[SHELL_SIDES], float v[SHELL_SIDES], float x, float radius)
{
	float	a;
	int		k;

	for (k=0 ; k<SHELL_SIDES ; k++)
	{
		a = 2 * M_PI * k / SHELL_SIDES;
		VectorSet (normals[k], 0, cos (a), sin (a));
		VectorSet (ring[k], x, normals[k][1] * radius, normals[k][2] * radius);
		v[k] = abs (k - SHELL_SIDES / 2) * 2.0f / SHELL_SIDES * 0.99f;
	}
}

static void ShellVert (piece_t *p, vec3_t xyz, vec3_t normal, float u, float v, int y)
{
	piecevert_t	*pv = &p->verts[p->numverts++];

	VectorCopy (xyz, pv->xyz);
	VectorCopy (normal, pv->normal);
	pv->st[0] = u * 8 / ATLAS_W;
	pv->st[1] = (y + v * 4) / ATLAS_H;
}

static void MakeShell (piece_t *p, byte *atlas, int y, byte *skin, float length, float radius)
{
	vec3_t	ring[4][SHELL_SIDES], normals[SHELL_SIDES], end, axis;
	float	v[SHELL_SIDES], sw, sh, us[4] = {0.06f, 0.19f, 0.31f, 0.81f};
	float	xs[4] = {0, length * 0.25f, length * 0.25f, length};
	int		r, k, n;

	PutSkin (atlas, y, 8, skin, 8, 4, &sw, &sh);
	p->numverts = 0;
	p->length = length;
	for (r=0 ; r<4 ; r++)
		ShellRing (ring[r], normals, v, xs[r], radius);
	for (r=0 ; r<4 ; r+=2)		// the brass, then the red
		for (k=0 ; k<SHELL_SIDES ; k++)
		{
			n = (k + 1) % SHELL_SIDES;
			ShellVert (p, ring[r][k], normals[k], us[r], v[k], y);
			ShellVert (p, ring[r+1][k], normals[k], us[r+1], v[k], y);
			ShellVert (p, ring[r][n], normals[n], us[r], v[n], y);
			ShellVert (p, ring[r][n], normals[n], us[r], v[n], y);
			ShellVert (p, ring[r+1][k], normals[k], us[r+1], v[k], y);
			ShellVert (p, ring[r+1][n], normals[n], us[r+1], v[n], y);
		}
	for (r=0 ; r<2 ; r++)		// the base and the crimp
	{
		VectorSet (end, r ? length : 0, 0, 0);
		VectorSet (axis, r ? 1 : -1, 0, 0);
		for (k=0 ; k<SHELL_SIDES ; k++)
		{
			n = (k + 1) % SHELL_SIDES;
			ShellVert (p, end, axis, r ? 0.94f : 0.06f, 0.5f, y);
			ShellVert (p, ring[r ? 3 : 0][k], axis, r ? 0.94f : 0.06f, v[k], y);
			ShellVert (p, ring[r ? 3 : 0][n], axis, r ? 0.94f : 0.06f, v[n], y);
		}
	}
}

/*
================
Ready

The pieces, their texture and the buffer, made when first wanted
================
*/
static qboolean Ready (void)
{
	extern qboolean	gl_fullbright_mask;
	static byte	atlas[ATLAS_W * ATLAS_H];
	litvert_t	*zero;
	int			size;

	if (ready || failed)
		return ready;
	failed = true;		// unless it all works
	if (!qglGenBuffers || !qglBindBuffer || !qglBufferData || !qglBufferSubData || !qglClientActiveTexture)
	{
		Con_Printf ("No litter: no vertex buffers\n");
		return false;
	}
	memset (atlas, 0, sizeof(atlas));
	if (!LoadNail ("progs/spike.mdl", &pieces[LIT_NAIL], atlas, 0)
		|| !LoadNail ("progs/s_spike.mdl", &pieces[LIT_SUPERNAIL], atlas, 24))
	{
		if (!com_quake2alone)
			Con_Printf ("No litter: the nails' models won't load\n");
		return false;
	}
	MakeShell (&pieces[LIT_SHELL], atlas, 48, shellskin[0], SHELL_LENGTH, SHELL_RADIUS);
	MakeShell (&pieces[LIT_CASING], atlas, 56, casingskin[0], CASING_LENGTH, CASING_RADIUS);
	nailslot = pieces[LIT_NAIL].numverts > pieces[LIT_SUPERNAIL].numverts
		? pieces[LIT_NAIL].numverts : pieces[LIT_SUPERNAIL].numverts;

	gl_fullbright_mask = true;		// as the models' skins have it
	littertexture = GL_LoadTexture ("litter", ATLAS_W, ATLAS_H, atlas, false, false);
	gl_fullbright_mask = false;

	size = (MAX_NAILS * nailslot + MAX_SHELLS * MAX_PIECEVERTS) * sizeof(litvert_t);
	zero = calloc (1, size);
	if (!zero)
		Sys_Error ("Litter: out of memory");
	qglGenBuffers (1, &litterbuffer);
	qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
	qglBufferData (GL_ARRAY_BUFFER, size, zero, GL_DYNAMIC_DRAW);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	free (zero);
	failed = false;
	ready = true;
	return true;
}

/*
=============================================================================

LIGHT AND PLACE

=============================================================================
*/

typedef struct
{
	float	shade;			// Quake's, as a model's shadelight
	vec3_t	tint;			// its colour, from the map's .lit
	vec3_t	enhanced;
	gridlight_t	grid;		// a Quake III map's own, in place of shade
	qboolean	gridded;
	qboolean	hot;		// glowing: brighter than its own color
} litlight_t;

static void LightAt (vec3_t p, litlight_t *l)
{
	extern msurface_t	*lightsurf;
	extern int			lightds, lightdt;
	float	ambient, shade;

	ambient = shade = R_LightPoint (p);
	R_LightPointTint (l->tint);
	E_LightPoint (lightsurf, lightds, lightdt, l->enhanced);
	// as R_AliasLighting clamps a model's
	if (ambient > 128)
		ambient = 128;
	if (ambient + shade > 192)
		shade = 192 - ambient;
	l->shade = shade / 200.0f;
	l->hot = false;
	l->gridded = R_GridEnhanced () && R_GridLight (0, p, &l->grid);
}

// the shading factor of a normal in the world, as a model's vertex with
// that normal takes it (anorm_dots.h)
static float ShadeDot (vec3_t n)
{
	extern float	r_avertexnormals[NUMVERTEXNORMALS][3];
	extern float	r_avertexnormal_dots[16][256];
	float	d, best = -2;
	int		i, k = 0;

	for (i=0 ; i<NUMVERTEXNORMALS ; i++)
	{
		d = DotProduct (n, r_avertexnormals[i]);
		if (d > best)
		{
			best = d;
			k = i;
		}
	}
	return r_avertexnormal_dots[0][k];
}

// a piece's vertices in the world: origin, then its axes (x along it, y
// to its left, z up from it)
static void PlacePiece (int kind, vec3_t origin, vec3_t *axes, litlight_t *l, litvert_t *out, int slot)
{
	piece_t		*p = &pieces[kind];
	piecevert_t	*pv;
	litvert_t	*o;
	vec3_t		shade;
	float		d, c;
	int			i, k;

	for (i=0, pv=p->verts, o=out ; i<p->numverts ; i++, pv++, o++)
	{
		for (k=0 ; k<3 ; k++)
		{
			o->xyz[k] = origin[k] + axes[0][k] * pv->xyz[0] + axes[1][k] * pv->xyz[1] + axes[2][k] * pv->xyz[2];
			o->normal[k] = axes[0][k] * pv->normal[0] + axes[1][k] * pv->normal[1] + axes[2][k] * pv->normal[2];
		}
		o->st[0] = pv->st[0];
		o->st[1] = pv->st[1];
		d = ShadeDot (o->normal);
		if (l->gridded)
			R_GridShade (&l->grid, o->normal, shade, !l->hot);
		for (k=0 ; k<3 ; k++)
		{
			c = (l->gridded ? shade[k] : d * l->shade * l->tint[k]) * 0.5f * 255;
			o->color[k] = c > 255 ? 255 : c;
			o->light[k] = l->enhanced[k];
		}
		c = d * 0.5f * 255;
		o->color[3] = c > 255 ? 255 : c;
	}
	for ( ; i<slot ; i++, o++)
		memset (o, 0, sizeof(*o));	// nothing drawn
}

/*
=============================================================================

WHAT'S AT REST

Nails, of either kind, and shells each have places in the buffer kept in
the order they came; a new one takes the place of the oldest.

=============================================================================
*/

typedef struct
{
	qboolean	used;
	int			kind;
	int			cell;			// the place in a pile it lies in, -1 none (stuck in a wall)
	vec3_t		center;		// resting center for loose pieces
	int			support;	// translating inline brush, or zero
	vec3_t		local, axes[3];
} item_t;

static item_t	nails[MAX_NAILS], shells[MAX_SHELLS];
static int		nextnail, nextshell;
static int		nailsdrawn, shellsdrawn;	// how far into each the buffer's drawn

static void ForgetInPile (int cell, int id);

static int BufferVert (int id)
{
	return id < MAX_NAILS ? id * nailslot : MAX_NAILS * nailslot + (id - MAX_NAILS) * MAX_PIECEVERTS;
}

static item_t *Item (int id)
{
	return id < MAX_NAILS ? &nails[id] : &shells[id - MAX_NAILS];
}

// takes a piece out of the buffer
static void RemoveItem (int id)
{
	static litvert_t	zero[MAX_PIECEVERTS];
	item_t		*it = Item (id);

	if (!it->used)
		return;
	it->used = false;
	qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
	qglBufferSubData (GL_ARRAY_BUFFER, BufferVert (id) * sizeof(litvert_t),
		(id < MAX_NAILS ? nailslot : MAX_PIECEVERTS) * sizeof(litvert_t), zero);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
}

// a piece at rest; its id
static int AddItem (int kind, vec3_t origin, vec3_t axes[3], litlight_t *l, int cell)
{
	static litvert_t	verts[MAX_PIECEVERTS];
	item_t		*it;
	int			id, slot;

	if (IS_SHELL (kind))
	{
		id = MAX_NAILS + nextshell;
		nextshell = (nextshell + 1) % MAX_SHELLS;
		if (shellsdrawn < id - MAX_NAILS + 1)
			shellsdrawn = id - MAX_NAILS + 1;
		slot = MAX_PIECEVERTS;
	}
	else
	{
		id = nextnail;
		nextnail = (nextnail + 1) % MAX_NAILS;
		if (nailsdrawn < id + 1)
			nailsdrawn = id + 1;
		slot = nailslot;
	}
	it = Item (id);
	if (it->used)
	{	// the oldest makes way
		if (it->cell >= 0)
			ForgetInPile (it->cell, id);
		it->used = false;
	}
	it->used = true;
	it->kind = kind;
	it->cell = cell;
	it->support = 0;
	memcpy (it->axes, axes, sizeof(it->axes));
	PlacePiece (kind, origin, axes, l, verts, slot);
	qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
	qglBufferSubData (GL_ARRAY_BUFFER, BufferVert (id) * sizeof(litvert_t), slot * sizeof(litvert_t), verts);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	return id;
}

/*
=============================================================================

PILES

The floor in places four units square.  A piece that lands slides on to
the lowest place about it while that's two or more layers lower, and
comes to rest a layer up from where it ends; only a place's top three
layers are drawn, as nothing under them could be seen.

=============================================================================
*/

#define	PILE_CELL		4.0f
#define	PILE_LAYER		0.7f
#define	PILE_SLIDE		2		// layers higher than the next before a piece slides off
#define	PILE_SHOWN		3		// layers drawn at the top of a place
#define	PILE_STEP		8		// how far above and below a place its neighbours' floor is looked for
#define	PILE_SLIDES		12
#define	MAX_CELLS		16384	// places, cleared each map
#define	CELL_ITEMS		8

typedef struct
{
	qboolean	inuse;
	int			x, y, z;
	qboolean	floor;
	float		fz;				// the floor's height at its middle
	vec3_t		normal;
	int			layers;
	int			numitems;
	int			items[CELL_ITEMS], itemlayer[CELL_ITEMS];
} cell_t;

static cell_t	cells[MAX_CELLS];
static int		numcells;

static unsigned	randseed = 0x2545f491;

static float Rand (void)
{
	randseed ^= randseed << 13;
	randseed ^= randseed >> 17;
	randseed ^= randseed << 5;
	return (randseed >> 8) * (1.0f / 16777216.0f);
}

static float Crand (void)
{
	return Rand () * 2 - 1;
}

// a trace through the world alone: where it stops and the face's normal
static qboolean HitWorld (vec3_t a, vec3_t b, vec3_t at, vec3_t n)
{
	trace_t	trace;

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (b, trace.endpos);
	CL_TraceWorld (a, b, &trace);
	if (trace.fraction >= 1 || trace.startsolid || trace.allsolid)
		return false;
	VectorCopy (trace.endpos, at);
	VectorCopy (trace.plane.normal, n);
	return true;
}

// the place a point is in, made if wanted; -1 if there's no room for one
static int FindCell (int x, int y, int z, qboolean make)
{
	unsigned	h = ((unsigned)x * 73856093u) ^ ((unsigned)y * 19349663u) ^ ((unsigned)z * 83492791u);
	cell_t		*c;
	int			i, k;

	for (i=0 ; i<MAX_CELLS ; i++)
	{
		k = (h + i) & (MAX_CELLS - 1);
		c = &cells[k];
		if (!c->inuse)
		{
			if (!make || numcells >= MAX_CELLS * 3 / 4)
				return -1;
			memset (c, 0, sizeof(*c));
			c->inuse = true;
			c->x = x;
			c->y = y;
			c->z = z;
			numcells++;
			return k;
		}
		if (c->x == x && c->y == y && c->z == z)
			return k;
	}
	return -1;
}

// the floor at a place's middle, near a height
static qboolean FloorAt (float x, float y, float near, float *z, vec3_t normal)
{
	vec3_t	a, b, at;

	VectorSet (a, x, y, near + PILE_STEP);
	VectorSet (b, x, y, near - PILE_STEP);
	if (!HitWorld (a, b, at, normal) || normal[2] <= 0.7f)
		return false;
	*z = at[2];
	return true;
}

static void ForgetInPile (int cell, int id)
{
	cell_t	*c = &cells[cell];
	int		i;

	for (i=0 ; i<c->numitems ; i++)
		if (c->items[i] == id)
		{
			c->items[i] = c->items[c->numitems - 1];
			c->itemlayer[i] = c->itemlayer[c->numitems - 1];
			c->numitems--;
			break;
		}
	if (!c->numitems)
		c->layers = 0;		// bare floor again
}

/*
================
Settle

Where a piece that landed at a point on a floor comes to rest: its place,
the layer it lies in and where it lies, on the floor's own slope
================
*/
static int Settle (vec3_t landed, vec3_t normal, int *layer, vec3_t out)
{
	static const int	around[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
	cell_t	*c, *nc;
	float	mx, my, x, y;
	int		here, next, lowest, start, i, k, n, slide;

	here = FindCell ((int)floor (landed[0] / PILE_CELL), (int)floor (landed[1] / PILE_CELL),
		(int)floor (landed[2] / (2 * PILE_STEP) + 0.5f), true);
	if (here < 0)
		return -1;
	c = &cells[here];
	if (!c->floor)
	{	// it's just been landed on
		c->floor = true;
		c->fz = landed[2];
		VectorCopy (normal, c->normal);
	}
	for (slide=0 ; slide<PILE_SLIDES ; slide++)
	{
		c = &cells[here];
		// whichever way's first of the lowest, or they'd all roll one way
		start = (int)(Rand () * 8) & 7;
		lowest = c->layers - PILE_SLIDE + 1;
		next = here;
		for (i=0 ; i<8 ; i++)
		{
			k = (start + i) & 7;
			n = FindCell (c->x + around[k][0], c->y + around[k][1], c->z, false);
			if (n < 0)
			{
				n = FindCell (c->x + around[k][0], c->y + around[k][1], c->z, true);
				if (n < 0)
					continue;
				nc = &cells[n];
				nc->floor = FloorAt ((nc->x + 0.5f) * PILE_CELL, (nc->y + 0.5f) * PILE_CELL, cells[here].fz, &nc->fz, nc->normal);
				c = &cells[here];
			}
			nc = &cells[n];
			if (nc->floor && nc->layers < lowest)
			{
				lowest = nc->layers;
				next = n;
			}
		}
		if (next == here)
			break;
		here = next;
	}
	c = &cells[here];
	mx = (c->x + 0.5f) * PILE_CELL;
	my = (c->y + 0.5f) * PILE_CELL;
	x = mx + Crand () * 1.5f;
	y = my + Crand () * 1.5f;
	out[0] = x;
	out[1] = y;
	out[2] = c->fz - (c->normal[0] * (x - mx) + c->normal[1] * (y - my)) / (c->normal[2] > 0.1f ? c->normal[2] : 0.1f)
		+ (c->layers + 1) * PILE_LAYER;
	VectorCopy (c->normal, normal);
	*layer = c->layers;
	return here;
}

// a piece now lies in a place: what's too far under the top to be seen goes
static void AddToPile (int cell, int layer, int id)
{
	cell_t	*c = &cells[cell];
	int		i, low;

	if (c->numitems == CELL_ITEMS)
	{	// the lowest makes way
		for (i=1, low=0 ; i<c->numitems ; i++)
			if (c->itemlayer[i] < c->itemlayer[low])
				low = i;
		RemoveItem (c->items[low]);
		c->items[low] = c->items[--c->numitems];
		c->itemlayer[low] = c->itemlayer[c->numitems];
	}
	if (c->layers < layer + 1)
		c->layers = layer + 1;
	c->items[c->numitems] = id;
	c->itemlayer[c->numitems++] = layer;
	for (i=c->numitems-1 ; i>=0 ; i--)
		if (c->itemlayer[i] + PILE_SHOWN < c->layers)
		{
			RemoveItem (c->items[i]);
			c->items[i] = c->items[--c->numitems];
			c->itemlayer[i] = c->itemlayer[c->numitems];
		}
}

/*
=============================================================================

ON THE MOVE

=============================================================================
*/

#define	LITTER_GRAVITY	800
#define	REST_SPEED		90		// slower than this, what strikes a floor stays
#define	MOST_BOUNCES	4
#define	LONGEST_FALL	4		// seconds
#define	DROP_REACH		2048

typedef struct
{
	qboolean	active;
	int			kind;
	vec3_t		org, vel, axis;
	float		angle, rate, age;
	int			bounces;
	qboolean	scattered;
	litlight_t	light;			// the light it set out in
	float		heat;			// lying in lava: how hot it's grown, to 1, when it's gone
	int			contents;		// what it's in
} flyer_t;

static flyer_t	flyers[MAX_FLYERS];

// axes from the way a piece points and which way is up from it, turned
// about itself by roll
static void Axes (vec3_t forward, vec3_t up, float roll, vec3_t axes[3])
{
	vec3_t	u, l;
	float	c = cos (roll), s = sin (roll);
	int		k;

	VectorCopy (forward, axes[0]);
	VectorNormalize (axes[0]);
	VectorMA (up, -DotProduct (up, axes[0]), axes[0], u);
	if (VectorNormalize (u) < 0.01f)
	{	// any up at all
		VectorSet (u, 0, 0, 1);
		if (fabs (axes[0][2]) > 0.9f)
			VectorSet (u, 1, 0, 0);
		VectorMA (u, -DotProduct (u, axes[0]), axes[0], u);
		VectorNormalize (u);
	}
	CrossProduct (u, axes[0], l);
	for (k=0 ; k<3 ; k++)
	{
		axes[2][k] = u[k] * c - l[k] * s;
		axes[1][k] = l[k] * c + u[k] * s;
	}
}

static void Land (int kind, vec3_t at, vec3_t normal, int support);

// what's let go here falls straight down, when there's no flyer for it
static void Drop (int kind, vec3_t at)
{
	vec3_t	below, hit, n;

	VectorCopy (at, below);
	below[2] -= DROP_REACH;
	if (HitWorld (at, below, hit, n) && n[2] > 0.7f)
		Land (kind, hit, n, 0);
}

static void Launch (int kind, vec3_t org, vec3_t vel, qboolean scattered)
{
	flyer_t	*f;
	int		i;

	for (i=0, f=flyers ; i<MAX_FLYERS && f->active ; i++, f++)
		;
	if (i == MAX_FLYERS)
	{
		Drop (kind, org);
		return;
	}
	memset (f, 0, sizeof(*f));
	f->active = true;
	f->scattered = scattered;
	f->kind = kind;
	VectorCopy (org, f->org);
	VectorCopy (vel, f->vel);
	VectorSet (f->axis, Crand (), Crand (), Crand ());
	if (VectorNormalize (f->axis) < 0.01f)
		VectorSet (f->axis, 0, 0, 1);
	f->angle = Rand () * 2 * M_PI;
	f->rate = 10 + 20 * Rand ();
	f->contents = SV_HullPointContents (cl.worldmodel->hulls, 0, org);
	LightAt (org, &f->light);
}

static qboolean Eats (vec3_t p)
{
	int		c = SV_HullPointContents (cl.worldmodel->hulls, 0, p);

	return c == CONTENTS_LAVA || c == CONTENTS_SLIME;
}

/*
================
Land

A piece has come to rest on a floor of the world: it settles in the pile
there, lying any way round and tipped a little by what it lies on.  Lava
and slime take it.
================
*/
static void Land (int kind, vec3_t at, vec3_t normal, int support)
{
	vec3_t	p, n, heading, axes[3], origin, tipped, up, lit;
	litlight_t	l;
	float	tip, c, s;
	int		cell, layer, id, k;

	VectorMA (at, 1, normal, p);
	if (Eats (p))
		return;
	VectorCopy (normal, n);
	cell = support ? -1 : Settle (at, n, &layer, p);
	if (cell < 0)
	{
		VectorMA (at, PILE_LAYER, normal, p);
		layer = 0;
	}

	// any way round, tipped a little, more on a pile
	VectorSet (heading, Crand (), Crand (), 0);
	VectorMA (heading, -DotProduct (heading, n), n, heading);
	if (VectorNormalize (heading) < 0.01f)
		VectorSet (heading, 1, 0, 0);
	tip = (layer > 0 ? 8 : 2) * Crand () * M_PI / 180;
	c = cos (tip);
	s = sin (tip);
	for (k=0 ; k<3 ; k++)
	{
		tipped[k] = heading[k] * c + n[k] * s;
		up[k] = n[k] * c - heading[k] * s;
	}
	Axes (tipped, up, Rand () * 2 * M_PI, axes);
	VectorMA (p, -pieces[kind].length * 0.5f, axes[0], origin);
	VectorMA (p, 8, n, lit);
	LightAt (lit, &l);
	id = AddItem (kind, origin, axes, &l, cell);
	VectorCopy (p, Item (id)->center);
	if (support)
	{
		Item (id)->support = support;
		VectorSubtract (p, cl_entities[support].origin, Item (id)->local);
	}
	if (cell >= 0)
		AddToPile (cell, layer, id);
}

/*
================
TraceLitter

What a piece in the air strikes between a and b: the world, or a brush
entity (a door, a lift: brush says so), those turned left out
================
*/
static qboolean TraceLitter (vec3_t a, vec3_t b, trace_t *out, int *brush)
{
	entity_t	*e;
	model_t		*mod;
	trace_t		t;
	vec3_t		la, lb;
	int			i;

	memset (out, 0, sizeof(*out));
	out->fraction = 1;
	out->allsolid = true;
	VectorCopy (b, out->endpos);
	CL_TraceWorld (a, b, out);
	if (out->startsolid || out->allsolid)
		return false;
	*brush = 0;
	for (i=1, e=cl_entities+1 ; i<cl.num_entities ; i++, e++)
	{
		mod = e->model;
		if (!mod || mod->type != mod_brush || mod->name[0] != '*' || e->msgtime != cl.mtime[0]
			|| e->angles[0] || e->angles[1] || e->angles[2])
			continue;
		VectorSubtract (a, e->origin, la);
		VectorSubtract (b, e->origin, lb);
		if ((la[0] < mod->mins[0] - 1 && lb[0] < mod->mins[0] - 1) || (la[0] > mod->maxs[0] + 1 && lb[0] > mod->maxs[0] + 1)
			|| (la[1] < mod->mins[1] - 1 && lb[1] < mod->mins[1] - 1) || (la[1] > mod->maxs[1] + 1 && lb[1] > mod->maxs[1] + 1)
			|| (la[2] < mod->mins[2] - 1 && lb[2] < mod->mins[2] - 1) || (la[2] > mod->maxs[2] + 1 && lb[2] > mod->maxs[2] + 1))
			continue;
		memset (&t, 0, sizeof(t));
		t.fraction = 1;
		t.allsolid = true;
		VectorCopy (lb, t.endpos);
		SV_RecursiveHullCheck (&mod->hulls[0], mod->hulls[0].firstclipnode, 0, 1, la, lb, &t);
		if (t.startsolid || t.allsolid || t.fraction >= out->fraction)
			continue;
		*out = t;
		VectorAdd (t.endpos, e->origin, out->endpos);
		*brush = i;
	}
	return true;
}

// the same, for anything else that wants what's solid along a line
qboolean R_TraceSolid (vec3_t a, vec3_t b, trace_t *out)
{
	int	brush;

	return TraceLitter (a, b, out, &brush);
}

static void MoveFlyers (float dt)
{
	flyer_t		*f;
	trace_t		trace;
	vec3_t		next, from, flow, relative;
	float		into, drag, size, speed;
	int			i, c, shown;
	int		brush;
	qboolean	done;
	liquidhold_t	hold;

	for (i=0, f=flyers ; i<MAX_FLYERS ; i++, f++)
	{
		if (!f->active)
			continue;
		shown = IS_SHELL (f->kind) ? ENHANCED (r_shells) > 0 : ENHANCED (r_nails) > 0;
		f->age += dt;

		// a liquid holds it as the liquid's own law has it (liquid.c's
		// LiquidHold), a nail as steel and a shell as hollow brass: in
		// water both go down, a nail quickly and a shell less so; slime
		// slows a shell more than a nail, which it gives way to; and lava,
		// far thicker, keeps either at its surface, a shell lighter than
		// it floating, until it's glowing hot and gone
		c = f->contents;
		if (R_LiquidMedium (c) == CONTENTS_WATER && ENHANCED (r_litterblast)
			&& !f->scattered)
			R_WaterPressure (f->org, f->vel, dt, IS_SHELL (f->kind) ? 0.85f : 0.35f);
		size = pieces[f->kind].length * (IS_SHELL (f->kind) ? 0.62f : 0.31f);
		R_LocalCurrent (f->org, c, false, flow);
		VectorSubtract (f->vel, flow, relative);
		if (LiquidHold (c, size, IS_SHELL (f->kind) ? 1500 : 7800, Length (relative), fabs (f->rate), &hold))
		{
			// the motion the liquid takes, and the weight it leaves, together
			// over the step, as near the speed they come to as can be
			drag = exp (-hold.drag * dt);
			VectorMA (flow, drag, relative, f->vel);
			f->vel[2] -= LITTER_GRAVITY * hold.gravity * (1 - drag) / hold.drag;
			f->rate *= exp (-hold.spin * dt);
			if (c == CONTENTS_LAVA)
			{
				f->heat += dt / 2.5f;
				f->age = 0;		// as long as it takes to go
				R_LiquidEating (f->org, c, f->heat, 3, dt);
			}
		}
		else
			f->vel[2] -= LITTER_GRAVITY * dt;
		f->angle += f->rate * dt;

		VectorCopy (f->org, from);
		speed = Length (f->vel);
		VectorMA (f->org, dt, f->vel, next);
		done = !shown || f->age > LONGEST_FALL || f->heat >= 1 || !TraceLitter (f->org, next, &trace, &brush);
		if (!done && trace.fraction < 1)
		{
			VectorMA (trace.endpos, 0.25f, trace.plane.normal, f->org);
			if (IS_SHELL (f->kind) && !f->bounces && !f->scattered)	// Quake has no sound of a shell landing
				S_StartSound (-1, 0, cl_sfx_tink1, f->org, f->kind == LIT_SHELL ? 0.25f : 0.12f, 1);
			if (trace.plane.normal[2] > 0.7f && (DotProduct (f->vel, f->vel) < REST_SPEED * REST_SPEED || f->bounces >= MOST_BOUNCES))
			{
				if (!brush || ENHANCED (r_litterbrush))
					Land (f->kind, trace.endpos, trace.plane.normal, brush);
				done = true;
			}
			else
			{
				into = DotProduct (f->vel, trace.plane.normal);
				VectorMA (f->vel, -into * 1.35f, trace.plane.normal, f->vel);
				VectorScale (f->vel, 0.55f, f->vel);
				f->bounces++;
			}
		}
		else if (!done)
			VectorCopy (next, f->org);

		// where it's gone into a liquid (or out of one), a ripple
		if (!VectorCompare (from, f->org))
		{
			c = SV_HullPointContents (cl.worldmodel->hulls, 0, f->org);
			if (c != f->contents)
				R_LiquidRipple (from, f->org, speed, size);
			f->contents = c;
		}
		if (done)
			f->active = false;
	}
}

/*
=============================================================================

NAILS

=============================================================================
*/

typedef enum {SURF_NONE, SURF_METAL, SURF_STONE, SURF_GROUND, SURF_WOOD} material_t;

/*
================
MaterialOf

What a texture's name says it is, by id's own words for them; stone if
it says nothing.  Liquids, sky and the tools' textures hold nothing.
================
*/
static material_t MaterialOf (char *name)
{
	static char	*none[] = {"sky", "trigger", "clip", NULL};
	static char	*metal[] = {"metal", "metalt", "mmetal", "nmetal", "lgmetal", "emetal", "metflor", "wmet", "met",
		"m", "wizmet", "cop", "ecop", "tech", "plat", "door", "adoor", "edoor", "dr", "comp",
		"slip", "slipside", "sliplite", "slipbot", "sliptop", "slipbotsd", "sliptopsd", "tlight", "light",
		"button", "butn", "butnn", "basebtn", "basebutn", "floorsw", "mtlsw", "switch", "swtch", "mswtch",
		"wswitch", "azswitch", "shoot", "key", "wkey", "batt", "exit", "wexit", "enter", "wenter",
		"window", "wizwin", NULL};
	static char	*ground[] = {"ground", "wgrnd", "wgrass", "vine", NULL};
	static char	*wood[] = {"wood", "wizwood", "woodflr", "wwood", "crate", NULL};
	char	word[16];
	int		i;

	if (name[0] == '*')
		return SURF_NONE;
	if (name[0] == '+' && name[1])
		name += 2;		// an animated texture's frame
	for (i=0 ; i<15 && isalpha ((unsigned char)name[i]) ; i++)
		word[i] = tolower ((unsigned char)name[i]);
	word[i] = 0;
	for (i=0 ; none[i] ; i++)
		if (!strcmp (word, none[i]))
			return SURF_NONE;
	for (i=0 ; metal[i] ; i++)
		if (!strcmp (word, metal[i]))
			return SURF_METAL;
	for (i=0 ; ground[i] ; i++)
		if (!strcmp (word, ground[i]))
			return SURF_GROUND;
	for (i=0 ; wood[i] ; i++)
		if (!strcmp (word, wood[i]))
			return SURF_WOOD;
	return SURF_STONE;
}

// the world's face a line from start to end first crosses, as
// RecursiveLightPoint finds it; NULL for none
static msurface_t *FaceOnLine (mnode_t *node, vec3_t start, vec3_t end)
{
	msurface_t	*surf, *s;
	mtexinfo_t	*tex;
	float		front, back, frac, st, tt;
	vec3_t		mid;
	int			side, i;

	if (node->contents < 0)
		return NULL;
	front = DotProduct (start, node->plane->normal) - node->plane->dist;
	back = DotProduct (end, node->plane->normal) - node->plane->dist;
	side = front < 0;
	if ((back < 0) == side)
		return FaceOnLine (node->children[side], start, end);
	frac = front / (front - back);
	for (i=0 ; i<3 ; i++)
		mid[i] = start[i] + (end[i] - start[i]) * frac;
	s = FaceOnLine (node->children[side], start, mid);
	if (s)
		return s;
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		tex = surf->texinfo;
		st = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		tt = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];
		if (st >= surf->texturemins[0] && tt >= surf->texturemins[1]
			&& st - surf->texturemins[0] <= surf->extents[0] && tt - surf->texturemins[1] <= surf->extents[1])
			return surf;
	}
	return FaceOnLine (node->children[!side], mid, end);
}

// the same, for anything else that wants the world's face a line crosses
msurface_t *R_FaceOnLine (vec3_t start, vec3_t end)
{
	return cl.worldmodel ? FaceOnLine (cl.worldmodel->nodes, start, end) : NULL;
}

// how likely a nail is to go in: square on it goes in as often as its
// setting says, skimming a surface it never does; a super nail hits harder
static float StickChance (material_t m, float facing, qboolean super)
{
	float	chance, f;

	switch (m)
	{
	case SURF_METAL:	chance = r_nailmetal.value; break;
	case SURF_STONE:	chance = r_nailstone.value; break;
	case SURF_GROUND:	chance = r_nailground.value; break;
	case SURF_WOOD:		chance = r_nailwood.value; break;
	default:			return 0;
	}
	f = (facing - 0.2f) / 0.5f;
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	chance *= f * f * (3 - 2 * f);
	if (super)
		chance *= 1.3f;
	return chance < 0 ? 0 : chance > 1 ? 1 : chance;
}

static void Stick (int kind, vec3_t at, vec3_t along, vec3_t normal)
{
	vec3_t	where, off, a, b, hit, n, skew, axes[3], origin, lit;
	litlight_t	l;
	float	buried;

	// however steady the aim, no two go in at quite the same place or angle
	VectorSet (off, Crand (), Crand (), Crand ());
	VectorMA (off, -DotProduct (off, normal), normal, off);
	VectorMA (at, 3 * Rand (), off, where);
	VectorAdd (where, normal, a);
	VectorSubtract (where, normal, b);
	if (!HitWorld (a, b, hit, n) || DotProduct (n, normal) < 0.99f)
		VectorCopy (at, where);		// off the edge of what it struck, it goes in where it struck after all
	VectorSet (skew, along[0] + Crand () * 0.08f, along[1] + Crand () * 0.08f, along[2] + Crand () * 0.08f);
	VectorNormalize (skew);
	Axes (skew, normal, Rand () * 2 * M_PI, axes);
	buried = 3 + 3 * Rand ();		// the tip, at the far end, goes in
	VectorMA (where, -(pieces[kind].length - buried), axes[0], origin);
	VectorMA (where, -4, axes[0], lit);
	LightAt (lit, &l);
	AddItem (kind, origin, axes, &l, -1);
}

// off at the angle it came, but it's spent most of its speed on what it
// struck: the more squarely, the more it just falls away
static void Fall (int kind, vec3_t at, vec3_t along, vec3_t normal)
{
	vec3_t	reflected, off, from;
	float	facing = -DotProduct (along, normal);
	int		k;

	facing = facing < 0 ? 0 : facing > 1 ? 1 : facing;
	VectorMA (along, -2 * DotProduct (along, normal), normal, reflected);
	for (k=0 ; k<3 ; k++)
		off[k] = reflected[k] * (1 - 0.6f * facing) + normal[k] * (0.3f + 0.4f * facing) + Crand () * 0.3f;
	VectorNormalize (off);
	VectorScale (off, (320 - 210 * facing) * (0.7f + 0.5f * Rand ()), off);
	VectorAdd (at, normal, from);
	Launch (kind, from, off, false);
}

/*
================
R_LitterNail

A nail struck something that can't be hurt at pos (TE_SPIKE, or
TE_SUPERSPIKE if super).  The nail that did it was last seen in the
message before, nearby; the way it went from there to here is the way it
was going.
================
*/
void R_LitterNail (vec3_t pos, qboolean super)
{
	static vec3_t	sides[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	entity_t	*ent, *best = NULL;
	msurface_t	*face;
	vec3_t		dir, start, end, at, n, look, fwd, right, up;
	float		d, bestd = 160 * 160, nearest;
	int			i, wall, kind = super ? LIT_SUPERNAIL : LIT_NAIL;
	char		*name;

	if (ENHANCED (r_nails) <= 0 || !R_UpWeapons () || !cl.worldmodel || !Ready ())
		return;
	for (i=1, ent=cl_entities+1 ; i<cl.num_entities ; i++, ent++)
	{
		if (!ent->model || ent->msgtime == cl.mtime[0] || cl.mtime[0] - ent->msgtime > 0.25)
			continue;
		name = ent->model->name;
		if (strcmp (name, "progs/spike.mdl") && strcmp (name, "progs/s_spike.mdl"))
			continue;
		VectorSubtract (pos, ent->msg_origins[0], dir);
		d = DotProduct (dir, dir);
		if (d < bestd)
		{
			bestd = d;
			best = ent;
		}
	}
	VectorClear (dir);
	if (best)
	{
		VectorSubtract (pos, best->msg_origins[0], dir);
		if (VectorNormalize (dir) < 1)
		{	// struck where it was last seen: the way it points (vectoangles' pitch is up)
			VectorSet (look, -best->msg_angles[0][PITCH], best->msg_angles[0][YAW], 0);
			AngleVectors (look, fwd, right, up);
			VectorCopy (fwd, dir);
		}
	}
	if (!dir[0] && !dir[1] && !dir[2])
	{	// never seen: square on into the nearest surface
		nearest = 9;
		for (i=0 ; i<6 ; i++)
		{
			VectorMA (pos, 8, sides[i], end);
			if (!HitWorld (pos, end, at, n))
				continue;
			VectorSubtract (at, pos, look);
			d = Length (look);
			if (d < nearest)
			{
				nearest = d;
				VectorCopy (sides[i], dir);
			}
		}
		if (nearest > 8)
			return;
	}

	VectorMA (pos, -8, dir, start);
	VectorMA (pos, 16, dir, end);
	if (!HitWorld (start, end, at, n))
	{	// a door or a lift, which move, and keep none
		VectorScale (dir, -1, n);
		Fall (kind, pos, dir, n);
		return;
	}
	VectorMA (at, 2, n, start);
	VectorMA (at, -2, n, end);
	face = FaceOnLine (cl.worldmodel->nodes, start, end);
	wall = CL_WallKind (start, end);
	if ((face && (face->flags & SURF_DRAWSKY)) || wall == WALL_SKY)
		return;		// into the sky, it's gone
	if (Rand () < StickChance (face ? MaterialOf (face->texinfo->texture->name) : wall == WALL_METAL ? SURF_METAL : SURF_STONE, -DotProduct (dir, n), super))
		Stick (kind, at, dir, n);
	else
		Fall (kind, at, dir, n);
}

/*
=============================================================================

SHELLS

A muzzle flash from a shotgun throws its shells out as the gun works: one,
or two from the double-barrelled.  The player's own come from the gun in
view, well ahead of the eyes; another player's from the shotgun frames of
their model, and a grunt's from his.

Quake II's guns and Quake III's do the same, and their machineguns throw a
casing out with every shot.  Which gun it was is told by its model, or by
whoever shows the flash (R_LitterShells).

=============================================================================
*/

#define	MAX_EJECTS		32
#define	SHOTGUN_DELAY	0.2f		// after the shot, as the gun works
#define	SUPER_DELAY		0.3f

typedef struct
{
	qboolean	active;
	int			ent;
	double		due;
	int			kind, shells;
	qboolean	placed;			// not one of cl_entities: from here
	vec3_t		origin, angles;
} eject_t;

static eject_t	ejects[MAX_EJECTS];
static double	lastflash[MAX_EDICTS];

// what one of Quake II's guns throws out, by a name its model has in it
static int Quake2Shells (const char *name, int *kind)
{
	static const struct {const char *view, *held; int kind, shells;} guns[] =
	{
		{"v_shotg2", "w_sshotgun", LIT_SHELL, 2}, {"v_shotg", "w_shotgun", LIT_SHELL, 1},
		{"v_machn", "w_machinegun", LIT_CASING, 1}, {"v_chain", "w_chaingun", LIT_CASING, 2},
	};
	int		i;

	for (i=0 ; i<(int)(sizeof(guns)/sizeof(guns[0])) ; i++)
		if (strstr (name, guns[i].view) || strstr (name, guns[i].held))
		{
			*kind = guns[i].kind;
			return guns[i].shells;
		}
	return 0;
}

static int ShellsFor (int i, entity_t *ent, int *kind)
{
	aliashdr_t	*hdr;
	entity_t	*gun;
	vec3_t		d;
	int			k;

	*kind = LIT_SHELL;
	if (i == CL_ViewBody () && CL_Q3Active ())
		return 0;		// told as it fires
	if (i == CL_ViewBody () && CL_Q2Active ())
		return cl.viewent.model ? Quake2Shells (cl.viewent.model->name, kind) : 0;
	if (!strncmp (ent->model->name, "q2:players/", 11))
	{	// its gun goes along with it
		for (k=1, gun=cl_entities+1 ; k<cl.num_entities ; k++, gun++)
			if (gun->model && gun->msgtime == cl.mtime[0] && !strncmp (gun->model->name, "q2:players/", 11) && strstr (gun->model->name, "/w_"))
			{
				VectorSubtract (gun->msg_origins[0], ent->msg_origins[0], d);
				if (DotProduct (d, d) < 4)
					return Quake2Shells (gun->model->name, kind);
			}
		return 0;
	}
	if (i == CL_ViewBody ())
		return cl.stats[STAT_ACTIVEWEAPON] == IT_SHOTGUN ? 1 : cl.stats[STAT_ACTIVEWEAPON] == IT_SUPER_SHOTGUN ? 2 : 0;
	if (!strcmp (ent->model->name, "progs/soldier.mdl"))
		return 1;
	if (!strcmp (ent->model->name, "progs/player.mdl") && ent->model->type == mod_alias)
	{
		hdr = (aliashdr_t *)Mod_Extradata (ent->model);
		if (ent->frame >= 0 && ent->frame < hdr->numframes && !Q_strncasecmp (hdr->frames[ent->frame].name, "shotatt", 7))
			return 1;
	}
	return 0;
}

static eject_t *NewEject (int ent, int kind, int shells, float delay)
{
	eject_t	*e;
	int		k;

	for (k=0, e=ejects ; k<MAX_EJECTS && e->active ; k++, e++)
		;
	if (k == MAX_EJECTS)
		return NULL;
	memset (e, 0, sizeof(*e));
	e->active = true;
	e->ent = ent;
	e->kind = kind;
	e->shells = shells;
	e->due = cl.time + delay;
	return e;
}

/*
===============
R_LitterShells

Another game's gun has thrown out this many shotgun shells, or a bullet's
casings.  Whose it is is a number in cl_entities, or for one that isn't
there, where it is
===============
*/
void R_LitterShells (int ent, const float *origin, const float *angles, qboolean casing, int shells)
{
	eject_t	*e;

	if (ENHANCED (r_shells) <= 0 || !cl.worldmodel || (!origin && (ent <= 0 || ent >= MAX_EDICTS)))
		return;
	e = NewEject (ent, casing ? LIT_CASING : LIT_SHELL, shells, casing ? 0 : shells == 2 ? SUPER_DELAY : SHOTGUN_DELAY);
	if (e && origin)
	{
		e->placed = true;
		VectorCopy (origin, e->origin);
		VectorCopy (angles, e->angles);
	}
}

static void Flashes (void)
{
	entity_t	*ent;
	int			i, n, kind;

	if (!R_UpWeapons ())
		return;			// Quake's own guns throw nothing out
	for (i=1, ent=cl_entities+1 ; i<cl.num_entities && i<MAX_EDICTS ; i++, ent++)
	{
		if (!ent->model || !(ent->effects & EF_MUZZLEFLASH) || ent->msgtime != cl.mtime[0] || lastflash[i] == cl.mtime[0])
			continue;
		lastflash[i] = cl.mtime[0];
		n = ShellsFor (i, ent, &kind);
		if (n)
			NewEject (i, kind, n, kind == LIT_CASING ? 0 : n == 2 ? SUPER_DELAY : SHOTGUN_DELAY);
	}
}

static void Eject (eject_t *e)
{
	entity_t	*ent = e->placed ? NULL : &cl_entities[e->ent];
	vec3_t		eyes, start, angles, fwd, right, up, vel, thrown, hit, n;
	float		dt;
	int			k;

	if (ent && e->ent != CL_ViewBody () && (!ent->model || cl.time - ent->msgtime > 0.5))
		return;		// gone.  The player's own may have no model, as in Quake II's campaign
	if (ent && e->ent == CL_ViewBody ())
	{	// the gun in view is drawn well ahead of the eyes
		VectorCopy (r_refdef.vieworg, eyes);
		VectorCopy (cl.viewangles, angles);
		AngleVectors (angles, fwd, right, up);
		VectorMA (eyes, 30, fwd, start);
		VectorMA (start, 5, right, start);
		VectorMA (start, -11, up, start);
		VectorCopy (cl.velocity, vel);
	}
	else
	{
		VectorCopy ((ent ? ent->origin : e->origin), eyes);
		eyes[2] += !ent || strcmp (ent->model->name, "progs/player.mdl") ? 16 : 22;
		VectorSet (angles, 0, ent ? ent->angles[YAW] : e->angles[YAW], 0);
		AngleVectors (angles, fwd, right, up);
		VectorMA (eyes, 12, fwd, start);
		VectorMA (start, 6, right, start);
		VectorMA (start, -4, up, start);
		dt = cl.mtime[0] - cl.mtime[1];
		VectorClear (vel);
		if (ent && dt > 0.001f && dt < 0.5f)
			for (k=0 ; k<3 ; k++)
				vel[k] = (ent->msg_origins[0][k] - ent->msg_origins[1][k]) / dt;
	}
	// hard up against a wall, it comes out short of it
	if (HitWorld (eyes, start, hit, n))
		for (k=0 ; k<3 ; k++)
			start[k] = eyes[k] + (hit[k] - eyes[k]) * 0.8f;
	for (k=0 ; k<e->shells ; k++)
	{	// mostly up, to be seen on its way out of the view
		VectorScale (right, 40 + 30 * Rand (), thrown);
		VectorMA (thrown, 110 + 50 * Rand (), up, thrown);
		VectorMA (thrown, 15 * Crand (), fwd, thrown);
		VectorAdd (thrown, vel, thrown);
		Launch (e->kind, start, thrown, false);
	}
}

/*
=============================================================================

EACH FRAME

=============================================================================
*/

// Resting pieces on a translating brush keep a fixed local center.
// Only rewrite their buffer slots when the brush actually moves.
typedef struct { model_t *model; vec3_t origin; } mover_t;
static mover_t movers[MAX_EDICTS];
static int lastentities;

static void Carry (int id, vec3_t center)
{
	static litvert_t verts[MAX_PIECEVERTS];
	item_t *it = Item (id);
	int slot = id < MAX_NAILS ? nailslot : MAX_PIECEVERTS;
	vec3_t origin;
	litlight_t light;

	VectorCopy (center, it->center);
	VectorMA (center, -pieces[it->kind].length * 0.5f, it->axes[0], origin);
	LightAt (center, &light);
	PlacePiece (it->kind, origin, it->axes, &light, verts, slot);
	qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
	qglBufferSubData (GL_ARRAY_BUFFER, BufferVert (id) * sizeof(litvert_t), slot * sizeof(litvert_t), verts);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
}

static void Detach (int id)
{
	item_t *it = Item (id);
	if (it->cell >= 0)
	{
		cell_t *c = &cells[it->cell];
		int j;
		ForgetInPile (it->cell, id);
		c->layers = 0;
		for (j=0 ; j<c->numitems ; j++)
			if (c->layers <= c->itemlayer[j])
				c->layers = c->itemlayer[j] + 1;
		it->cell = -1;
	}
	it->support = 0;
}

static void MoveBrush (int index, model_t *model, vec3_t origin)
{
	mover_t *old = &movers[index];
	vec3_t a, b, end, delta, push;
	trace_t tr;
	int id, k;
	qboolean sweep = model && old->model == model;

	VectorSubtract (origin, old->origin, delta);
	if (DotProduct (delta, delta) > 128 * 128)
		sweep = false;	// don't sweep a teleport across the room
	for (id=0 ; id<MAX_NAILS+shellsdrawn ; id++)
	{
		item_t *it;
		if (id == nailsdrawn)
		{
			id = MAX_NAILS;
			if (!shellsdrawn)
				break;
		}
		it = Item (id);
		if (!it->used || (it->cell < 0 && !it->support))
			continue;
		VectorClear (push);
		if (it->support == index)
		{
			if (!sweep)
			{
				VectorCopy (it->center, end);
			}
			else
			{
				VectorAdd (it->local, origin, end);
				if (SV_HullPointContents (cl.worldmodel->hulls, 0, end) != CONTENTS_SOLID)
					Carry (id, end);
				else
					RemoveItem (id);
				continue;
			}
		}
		else
		{
			if (!sweep)
				continue;
			// Sweep the piece backwards in the moving door's coordinates.
			VectorSubtract (it->center, old->origin, a);
			VectorSubtract (it->center, origin, b);
			for (k=0 ; k<3 ; k++)
				if ((a[k] < model->mins[k] && b[k] < model->mins[k])
					|| (a[k] > model->maxs[k] && b[k] > model->maxs[k]))
					break;
			if (k < 3)
				continue;
			memset (&tr, 0, sizeof(tr));
			tr.fraction = 1;
			tr.allsolid = true;
			VectorCopy (b, tr.endpos);
			SV_RecursiveHullCheck (model->hulls, model->hulls[0].firstclipnode, 0, 1, a, b, &tr);
			if (tr.startsolid || tr.fraction >= 1)
				continue;
			VectorMA (tr.endpos, PILE_LAYER, tr.plane.normal, a);
			VectorAdd (a, origin, end);
			Detach (id);
			if (SV_HullPointContents (cl.worldmodel->hulls, 0, end) == CONTENTS_SOLID)
			{
				RemoveItem (id);	// pinched against stone
				continue;
			}
			if (tr.plane.normal[2] > 0.7f)
			{
				it->support = index;
				VectorCopy (a, it->local);
				Carry (id, end);
				continue;
			}
			VectorScale (tr.plane.normal, 80, push);
			if (fabsf (tr.plane.normal[2]) < 0.1f)
				push[2] = 32;	// clear the advancing face before settling
		}
		RemoveItem (id);
		Launch (it->kind, end, push, true);
	}
}

static void MoveBrushes (void)
{
	int i;
	if (!nailsdrawn && !shellsdrawn && !lastentities)
	{
		// A first-ever piece may still be in flight toward a lift.
		for (i=0 ; i<MAX_FLYERS && !flyers[i].active ; i++)
			;
		if (i == MAX_FLYERS)
			return;
	}
	for (i=1 ; i<cl.num_entities || i<lastentities ; i++)
	{
		entity_t *e = &cl_entities[i];
		mover_t *old = &movers[i];
		model_t *model = i < cl.num_entities ? e->model : NULL;
		if (!ENHANCED (r_litterbrush) || !model || model->type != mod_brush || model->name[0] != '*'
			|| e->angles[0] || e->angles[1] || e->angles[2] || e->msgtime != cl.mtime[0])
			model = NULL;
		if (old->model && (model != old->model || !VectorCompare (old->origin, e->origin)))
			MoveBrush (i, model, e->origin);
		old->model = model;
		if (model)
			VectorCopy (e->origin, old->origin);
	}
	lastentities = cl.num_entities;
}

// Blasts and hard landings share the same trace and flight budgets.
#define MAX_BLASTS 4
#define MAX_CHECKS 16
typedef struct
{
	vec3_t org;
	float reach;
	qboolean water, landing, step, quad, rocket;
	vec3_t travel;
	float length;
} litterevent_t;
static litterevent_t blasts[MAX_BLASTS];
static int numblasts, lastchecks, lastmoved, lastredirected;

void R_LitterBlast (vec3_t pos, qboolean quad)
{
	int contents;
	litterevent_t *ev;

	if (!ready || !ENHANCED (r_litterblast) || numblasts == MAX_BLASTS || !cl.worldmodel)
		return;
	contents = R_LiquidMedium (SV_HullPointContents (cl.worldmodel->hulls, 0, pos));
	if (contents != CONTENTS_EMPTY && contents != CONTENTS_WATER)
		return;
	ev = &blasts[numblasts++];
	ev->rocket = false;
	VectorCopy (pos, ev->org);
	ev->water = contents == CONTENTS_WATER;
	ev->landing = ev->step = false;
	ev->quad = quad;
	ev->reach = quad ? 160 : 96;
}

void R_LitterLanding (vec3_t pos, float bottom)
{
	vec3_t end;
	trace_t tr;
	litterevent_t *ev;

	if (!ready || !ENHANCED (r_litterland) || numblasts == MAX_BLASTS || !cl.worldmodel)
		return;
	VectorCopy (pos, end);
	end[2] = bottom - 3;
	if (!R_TraceSolid (pos, end, &tr) || tr.fraction >= 1 || tr.plane.normal[2] < 0.7f || tr.inwater)
		return;
	ev = &blasts[numblasts++];
	ev->rocket = false;
	VectorMA (tr.endpos, 1, tr.plane.normal, ev->org);
	ev->reach = 24;
	ev->water = ev->quad = false;
	ev->landing = true;
	ev->step = false;
}

void R_LitterStep (vec3_t foot, float base, qboolean heavy)
{
	vec3_t a, b;
	trace_t tr;
	litterevent_t *ev;

	if (!ready || !ENHANCED (r_littersteps) || numblasts >= MAX_BLASTS - 2
		|| (!nailsdrawn && !shellsdrawn) || !cl.worldmodel)
		return;
	VectorCopy (foot, a);
	VectorCopy (foot, b);
	a[2] = base + 6;
	b[2] = base - 6;
	if (!R_TraceSolid (a, b, &tr) || tr.fraction >= 1 || tr.plane.normal[2] < 0.7f || tr.inwater)
		return;
	ev = &blasts[numblasts++];
	ev->rocket = false;
	VectorMA (tr.endpos, 1, tr.plane.normal, ev->org);
	ev->reach = heavy ? 14 : 10;
	ev->water = ev->quad = false;
	ev->landing = ev->step = true;
}

// Keep flybys separate until shots and landings have claimed their slots.
// Use the whole segment so a fast rocket cannot skip a small pile.
static litterevent_t wakes[2];
static int numwakes;

void R_LitterRocket (vec3_t from, vec3_t to)
{
	litterevent_t *ev;
	if (!ready || !ENHANCED (r_litterrockets) || numwakes >= 2 || (!nailsdrawn && !shellsdrawn))
		return;
	ev = &wakes[numwakes];
	VectorSubtract (to, from, ev->travel);
	ev->length = VectorNormalize (ev->travel);
	if (ev->length < 0.01f || ev->length > 128)
		return;
	VectorCopy (from, ev->org);
	ev->rocket = ev->landing = ev->step = true;
	ev->reach = 20;
	numwakes++;
}

// Bend a flight sideways without adding lift or restarting its lifetime.
// Blend toward a bounded speed so repeated explosions cannot build up speed.
static void RedirectFlyers (int *moved)
{
	flyer_t *f;
	vec3_t delta, away;
	trace_t tr;
	int i, b, best;
	float reach, strength, weight, speed;

	for (i=0 ; i<MAX_FLYERS && lastredirected<2 && lastchecks<4 ; i++)
	{
		f = &flyers[i];
		if (!f->active || !f->age || f->contents != CONTENTS_EMPTY)
			continue;
		if (IS_SHELL (f->kind) ? !ENHANCED (r_shells) : !ENHANCED (r_nails))
			continue;
		best = -1;
		weight = 0;
		for (b=0 ; b<numblasts ; b++)
		{
			if (blasts[b].water || blasts[b].landing)
				continue;
			reach = blasts[b].reach;
			VectorSubtract (f->org, blasts[b].org, delta);
			strength = 1 - DotProduct (delta, delta) / (reach * reach);
			if (strength <= weight)
				continue;
			delta[2] = 0;
			if (VectorNormalize (delta) < 1)
				continue;
			VectorCopy (delta, away);
			weight = strength;
			best = b;
		}
		if (best < 0)
			continue;
		lastchecks++;
		if (!R_TraceSolid (f->org, blasts[best].org, &tr) || tr.fraction < 1 || tr.inwater)
			continue;
		speed = IS_SHELL (f->kind) ? 145 : 95;
		if (blasts[best].quad)
			speed *= 1.5f;
		f->vel[0] += weight * (speed * away[0] - f->vel[0]);
		f->vel[1] += weight * (speed * away[1] - f->vel[1]);
		moved[best]++;
		lastredirected++;
		lastmoved++;
	}
}

static void Scatter (void)
{
	struct { int id, blast; float strength; vec3_t source; } best[MAX_CHECKS];
	int i, j, k, b, count = 0, budget = -8, moved[MAX_BLASTS] = {0};
	int top, framecap = 8;
	float strength, reach;
	vec3_t delta, vel, source;
	item_t *it;
	cell_t *c;
	trace_t tr;

	lastchecks = lastmoved = lastredirected = 0;
	RedirectFlyers (moved);
	for (i=0 ; i<MAX_FLYERS ; i++)
		if (!flyers[i].active)
			budget++;
	if (budget <= 0)
		return;

	for (b=0 ; b<numblasts ; b++)
	{
		reach = blasts[b].reach;
		if (blasts[b].quad)
			framecap = 12;
		for (int slot=0 ; slot<nailsdrawn+shellsdrawn ; slot++)
		{
			i = slot < nailsdrawn ? slot : slot - nailsdrawn + MAX_NAILS;
			it = Item (i);
			if (!it->used || (it->cell < 0 && !it->support))
				continue;	// embedded or untracked
			if (IS_SHELL (it->kind) ? !ENHANCED (r_shells) : !ENHANCED (r_nails))
				continue;
			VectorCopy (blasts[b].org, source);
			VectorSubtract (it->center, source, delta);
			if (blasts[b].rocket)
			{
				float along = DotProduct (delta, blasts[b].travel);
				along = fminf (blasts[b].length, fmaxf (0, along));
				VectorMA (source, along, blasts[b].travel, source);
				VectorSubtract (it->center, source, delta);
			}
			strength = 1 - DotProduct (delta, delta) / (reach * reach);
			if (strength <= 0 || (count == MAX_CHECKS && strength <= best[count-1].strength))
				continue;
			if (!it->support)
			{
				c = &cells[it->cell];
				top = 0;
				for (j=1 ; j<c->numitems ; j++)
					if (c->itemlayer[j] > c->itemlayer[top])
						top = j;
				if (!c->numitems || c->items[top] != i)
					continue;
			}
			if (count < MAX_CHECKS)
				count++;
			for (k=count-1 ; k>0 && strength > best[k-1].strength ; k--)
				best[k] = best[k-1];
			best[k].id = i;
			best[k].blast = b;
			best[k].strength = strength;
			VectorCopy (source, best[k].source);
		}
	}

	for (k=0 ; k<count && budget>0 && lastmoved<framecap && lastchecks<MAX_CHECKS ; k++)
	{
		i = best[k].id;
		it = Item (i);
		b = best[k].blast;
		if (!it->used || moved[b] >= (blasts[b].step ? 1 : blasts[b].landing ? 2 : blasts[b].quad ? 12 : 6))
			continue;
		lastchecks++;
		if (R_LiquidMedium (SV_HullPointContents (cl.worldmodel->hulls, 0, it->center)) != (blasts[b].water ? CONTENTS_WATER : CONTENTS_EMPTY)
			|| !R_TraceSolid (it->center, best[k].source, &tr) || tr.fraction < 1
			|| (blasts[b].water ? tr.inopen : tr.inwater))
			continue;

		VectorSubtract (it->center, best[k].source, delta);
		delta[2] = 0;
		if (VectorNormalize (delta) < 0.1f)
		{
			delta[0] = cos (i * 2.4f);
			delta[1] = sin (i * 2.4f);
		}
		strength = best[k].strength;
		VectorScale (delta, (IS_SHELL (it->kind) ? 145 : 95) * strength, vel);
		vel[2] = (IS_SHELL (it->kind) ? 108 : 76) * strength;
		if (blasts[b].quad)
		{
			vel[0] *= 1.5f;
			vel[1] *= 1.5f;
		}
		if (blasts[b].water)
		{
			// Short kick along the bed. LiquidHold supplies the drag.
			VectorScale (vel, 0.75f, vel);
			vel[2] *= 0.4f;
		}
		else if (blasts[b].rocket)
			VectorScale (vel, 0.48f, vel);
		else if (blasts[b].step)
			VectorScale (vel, blasts[b].reach > 10 ? 0.4f : 0.32f, vel);
		else if (blasts[b].landing)
			VectorScale (vel, 0.45f, vel);
		Detach (i);
		RemoveItem (i);
		Launch (it->kind, it->center, vel, true);
		budget--;
		moved[b]++;
		lastmoved++;
	}
}

/*
===============
R_LitterFrame

Once a frame: shells come out, and what's in the air moves
===============
*/
void R_LitterFrame (void)
{
	static double	lasttime;
	static int		lastframe = -1;
	eject_t	*e;
	float	dt;
	int		i;

	if (host_framecount == lastframe || !cl.worldmodel)
		return;
	lastframe = host_framecount;
	dt = cl.time - lasttime;
	lasttime = cl.time;
	dt = dt < 0 ? 0 : dt > 0.1f ? 0.1f : dt;

	if (ENHANCED (r_shells) > 0 && Ready ())
	{
		Flashes ();
		for (i=0, e=ejects ; i<MAX_EJECTS ; i++, e++)
			if (e->active && cl.time >= e->due)
			{
				e->active = false;
				Eject (e);
			}
	}
	else
		memset (ejects, 0, sizeof(ejects));
	if (ready && dt > 0)
		MoveBrushes ();
	for (i=0 ; i<numwakes && numblasts<MAX_BLASTS ; i++)
		blasts[numblasts++] = wakes[i];
	numwakes = 0;
	if (numblasts && ready && r_enhanced.value)
		Scatter ();
	numblasts = 0;
	if (ready && dt > 0)
		MoveFlyers (dt);
}

static void Arrays (litvert_t *base)
{
	int		stride = sizeof(litvert_t);

	glEnableClientState (GL_VERTEX_ARRAY);
	glVertexPointer (3, GL_FLOAT, stride, (byte *)base + offsetof (litvert_t, xyz));
	glEnableClientState (GL_NORMAL_ARRAY);
	glNormalPointer (GL_FLOAT, stride, (byte *)base + offsetof (litvert_t, normal));
	glEnableClientState (GL_COLOR_ARRAY);
	glColorPointer (4, GL_UNSIGNED_BYTE, stride, (byte *)base + offsetof (litvert_t, color));
	qglClientActiveTexture (GL_TEXTURE0);
	glEnableClientState (GL_TEXTURE_COORD_ARRAY);
	glTexCoordPointer (2, GL_FLOAT, stride, (byte *)base + offsetof (litvert_t, st));
	qglClientActiveTexture (GL_TEXTURE1);
	glEnableClientState (GL_TEXTURE_COORD_ARRAY);
	glTexCoordPointer (3, GL_FLOAT, stride, (byte *)base + offsetof (litvert_t, light));
	qglClientActiveTexture (GL_TEXTURE0);
}

static void NoArrays (void)
{
	qglClientActiveTexture (GL_TEXTURE1);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	qglClientActiveTexture (GL_TEXTURE0);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_NORMAL_ARRAY);
	glDisableClientState (GL_VERTEX_ARRAY);
}

/*
===============
R_DrawLitter

With the entities: what's at rest from the buffer, then what's in the air
===============
*/
void R_DrawLitter (void)
{
	static litvert_t	verts[MAX_FLYERS * MAX_PIECEVERTS];
	flyer_t		*f;
	vec3_t		axes[3], mid, origin, a;
	float		c, s, t;
	int			i, k, j, n, nails, shells;

	if (!ready)
		return;
	nails = ENHANCED (r_nails) > 0 ? nailsdrawn : 0;
	shells = ENHANCED (r_shells) > 0 ? shellsdrawn : 0;
	for (i=0, n=0, f=flyers ; i<MAX_FLYERS ; i++, f++)
		n += f->active;
	if (!nails && !shells && !n)
		return;

	GL_DisableMultitexture ();
	GL_Bind (littertexture);
	glDisable (GL_CULL_FACE);
	glShadeModel (GL_SMOOTH);
	GLSL_UseLitter ();

	if (nails || shells)
	{
		qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
		Arrays (NULL);
		if (nails)
			glDrawArrays (GL_TRIANGLES, 0, nails * nailslot);
		if (shells)
			glDrawArrays (GL_TRIANGLES, MAX_NAILS * nailslot, shells * MAX_PIECEVERTS);
		NoArrays ();
		qglBindBuffer (GL_ARRAY_BUFFER, 0);
	}

	// in the air: turning about its middle
	for (i=0, n=0, f=flyers ; i<MAX_FLYERS ; i++, f++)
	{
		if (!f->active)
			continue;
		c = cos (f->angle);
		s = sin (f->angle);
		t = 1 - c;
		for (k=0 ; k<3 ; k++)
		{	// the axes turned about f->axis (Rodrigues)
			VectorSet (a, k == 0, k == 1, k == 2);
			for (j=0 ; j<3 ; j++)
				axes[k][j] = a[j] * c + (f->axis[(j+1)%3] * a[(j+2)%3] - f->axis[(j+2)%3] * a[(j+1)%3]) * s
					+ f->axis[j] * DotProduct (f->axis, a) * t;
		}
		VectorScale (axes[0], pieces[f->kind].length * 0.5f, mid);
		VectorSubtract (f->org, mid, origin);
		if (f->heat > 0)
		{	// glowing, red to orange to yellow, as hot as it's got
			litlight_t	hot = f->light;

			t = f->heat * f->heat;
			hot.hot = true;
			hot.shade += t * 2;
			hot.tint[0] += t * 1.5f;
			hot.tint[1] += t * t * 0.9f;
			hot.tint[2] += t * t * t * 0.3f;
			hot.grid.ambient[0] += t * 3;
			hot.grid.ambient[1] += t * t * 1.9f;
			hot.grid.ambient[2] += t * t * t * 0.6f;
			hot.enhanced[0] += t * 12;
			hot.enhanced[1] += t * t * 6;
			hot.enhanced[2] += t * t * t * 1.5f;
			PlacePiece (f->kind, origin, axes, &hot, verts + n, pieces[f->kind].numverts);
		}
		else
			PlacePiece (f->kind, origin, axes, &f->light, verts + n, pieces[f->kind].numverts);
		n += pieces[f->kind].numverts;
	}
	if (n)
	{
		Arrays (verts);
		glDrawArrays (GL_TRIANGLES, 0, n);
		NoArrays ();
	}

	GLSL_Disable ();
	glShadeModel (GL_FLAT);
	glEnable (GL_CULL_FACE);
	glColor4f (1, 1, 1, 1);
}

/*
===============
R_LitterNewMap
===============
*/
void R_LitterNewMap (void)
{
	static litvert_t	zero[MAX_PIECEVERTS];
	int		i;

	memset (movers, 0, sizeof(movers));
	lastentities = 0;
	memset (cells, 0, sizeof(cells));
	numwakes = numblasts = lastchecks = lastmoved = lastredirected = 0;
	numcells = 0;
	memset (flyers, 0, sizeof(flyers));
	memset (ejects, 0, sizeof(ejects));
	memset (lastflash, 0, sizeof(lastflash));
	if (ready)
	{
		qglBindBuffer (GL_ARRAY_BUFFER, litterbuffer);
		for (i=0 ; i<MAX_NAILS + MAX_SHELLS ; i++)
			if (Item (i)->used)
				qglBufferSubData (GL_ARRAY_BUFFER, BufferVert (i) * sizeof(litvert_t),
					(i < MAX_NAILS ? nailslot : MAX_PIECEVERTS) * sizeof(litvert_t), zero);
		qglBindBuffer (GL_ARRAY_BUFFER, 0);
	}
	memset (nails, 0, sizeof(nails));
	memset (shells, 0, sizeof(shells));
	nextnail = nextshell = 0;
	nailsdrawn = shellsdrawn = 0;
}

/*
===============
R_LitterInfo_f
===============
*/
static void R_LitterInfo_f (void)
{
	int		i, n = 0, s = 0, stuck = 0, flying = 0;

	for (i=0 ; i<MAX_NAILS ; i++)
	{
		n += nails[i].used;
		stuck += nails[i].used && nails[i].cell < 0 && !nails[i].support;
	}
	for (i=0 ; i<MAX_SHELLS ; i++)
		s += shells[i].used;
	for (i=0 ; i<MAX_FLYERS ; i++)
		flying += flyers[i].active;
	Con_Printf ("last litter reaction: %i checked, %i moved (%i redirected)\n", lastchecks, lastmoved, lastredirected);
	Con_Printf ("litter: %i nails (%i stuck in walls), %i shells, %i in the air; %i places of %i\n",
		n, stuck, s, flying, numcells, MAX_CELLS);
}

/*
===============
R_LitterInit
===============
*/
void R_LitterInit (void)
{
	Cvar_RegisterVariable (&r_nails);
	Cvar_RegisterVariable (&r_shells);
	Cvar_RegisterVariable (&r_litterblast);
	Cvar_RegisterVariable (&r_litterland);
	Cvar_RegisterVariable (&r_litterrockets);
	Cvar_RegisterVariable (&r_littersteps);
	Cvar_RegisterVariable (&r_litterbrush);
	Cvar_RegisterVariable (&r_nailmetal);
	Cvar_RegisterVariable (&r_nailstone);
	Cvar_RegisterVariable (&r_nailground);
	Cvar_RegisterVariable (&r_nailwood);
	Cmd_AddCommand ("r_litterinfo", R_LitterInfo_f);

	qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
	qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
	qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
	qglBufferSubData = SDL_GL_GetProcAddress ("glBufferSubData");
	qglClientActiveTexture = SDL_GL_GetProcAddress ("glClientActiveTexture");
}

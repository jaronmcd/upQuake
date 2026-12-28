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
// gl_texel.c -- the world's light worked out once a texel each frame
//
// The world shader takes its light at the centre of the texel being drawn
// (r_pixellight), so each of Quake's texels shows one light value, as in
// the software renderer; but it works that value out again at every pixel
// the texel covers, a dozen to a hundred and more at 1080p.  Here each
// texel seen is lit once a frame, and every pixel of it reads the result:
//
// - Each world surface about to be drawn is given a place in an atlas, its
//   texels' whole rectangle (those its triangles reach), nearest first
//   while there's room, packed in shelves by height.
// - A pass draws them all, depth tested first, a draw each (gl_shader.c's
//   texel_mark): each fragment marks its texel, and the first to mark one
//   adds it to a list.  The BSP's order, nearest first, leaves few marked
//   behind others.  The pass's depth is the world's (but for worn corners'
//   roundings), so the world pass that follows draws little hidden either.
// - A compute shader, as many groups as the list needs (the marking pass
//   counts them), lights each texel listed as the world shader would at its
//   centre: every map light live, or the slots' lights, and the sun in its
//   maps.  Into the atlas, with how far into the sun's maps it is.
// - The world shader then takes that from the atlas at its texel, and the
//   light the bake had from those lights out of the lightmap as before;
//   all that varies within a texel (the relief's shape, the texture, marks,
//   wet stone, the dynamic lights) stays its own.
//
// Surfaces left out (under water, which waves; past the atlas's room) are
// drawn lighting each pixel, after the rest, and so are brush entities.
// Worn corners' roundings, which lie off their faces' planes, are lit by
// the pixel in their surfaces' own draws (the world shader tells them by
// their triangles' numbers).  So the frame is the one lighting each pixel
// draws, but for the atlas's half floats: a level of 255 now and then.

#include <SDL.h>

#include "quakedef.h"

cvar_t	r_texellight = {"r_texellight", "0", true};	// the world's light worked out once a texel each frame (off: on the 3080 it costs more than it saves)

#define	ATLAS_WIDTH		4096
#define	ATLAS_STEP		512			// rows it grows by
#define	ATLAS_MOST		2048		// rows at most
#define	ATLAS_FILL		0.9f		// of its texels a frame's surfaces are given, at most: the shelves waste some
#define	MAX_TEXEL_SURFS	4096		// in it at once: the marks keep 12 bits for which
#define	STAMPS			0xfffff		// frames the marks tell apart, in their top 20 bits

// a world surface in the atlas this frame, as gl_shader.c's TEXEL_SURFACES
// reads it
typedef struct
{
	float	corner[4];		// its plane at its first texel's corner; its texture's width
	float	s[4];			// a texel along its texture's s; its texture's height
	float	t[4];			// a texel along t
	float	n[4];			// its normal toward the eye; the slots' lights reaching it, a bit each
	int		rect[4];		// its first texel's place in the atlas, how many texels across and down
	int		lights[4];		// from its texels to their places; its live lights' first in their list, how many
} texelsurf_t;

// each world surface's, found once a map: its plane at texture place 0, 0,
// and a texel along each of its texture's axes; and the texels the
// triangles it draws reach, found again when its worn corners are made
typedef struct
{
	double		origin[3];
	float		s[3], t[3];
	qboolean	ok;
	int			first[2], size[2];	// the first of those texels, how many across and down (0: none)
	float		corner[3];			// its plane at the first's corner
	int			sizedgen;			// r_worngen they were found in, 0 not yet
} texelplane_t;

static PFNGLGENBUFFERSPROC				qglGenBuffers;
static PFNGLBINDBUFFERPROC				qglBindBuffer;
static PFNGLBUFFERDATAPROC				qglBufferData;
static PFNGLBUFFERSUBDATAPROC			qglBufferSubData;
static PFNGLGETBUFFERSUBDATAPROC		qglGetBufferSubData;
static PFNGLBINDBUFFERBASEPROC			qglBindBufferBase;
static PFNGLBINDIMAGETEXTUREPROC		qglBindImageTexture;
static PFNGLDISPATCHCOMPUTEINDIRECTPROC	qglDispatchComputeIndirect;
static PFNGLMEMORYBARRIERPROC			qglMemoryBarrier;
static PFNGLTEXSTORAGE2DPROC			qglTexStorage2D;
static PFNGLCLEARTEXIMAGEPROC			qglClearTexImage;		// OpenGL 4.4's, else zeros sent
static PFNGLGENQUERIESPROC				qglGenQueries;
static PFNGLBEGINQUERYPROC				qglBeginQuery;
static PFNGLENDQUERYPROC				qglEndQuery;
static PFNGLGETQUERYOBJECTUIVPROC		qglGetQueryObjectuiv;
static void (APIENTRY *qglGetQueryObjectui64v) (GLuint, GLenum, GLuint64 *);
static qboolean		procs_got, procs_ok;

static texelplane_t	*planes;		// per world surface
static int			*placedin;		// per world surface: the frame it was last given a place in (placeframe)
static int			*slotof;		// ...and its place in this frame's surfaces
static int			numplanes;

static texelsurf_t	surfs[MAX_TEXEL_SURFS];		// this frame's
static int			numsurfs;
static int			*lightlist;		// their live lights, as rows of the table
static int			numlights, maxlights;
static msurface_t	*picked[MAX_TEXEL_SURFS];	// the surfaces given a place, nearest first, and where they're drawn from
static GLsizei		drawcount[MAX_TEXEL_SURFS];
static const void	*drawoffset[MAX_TEXEL_SURFS];
static int			pickx[MAX_TEXEL_SURFS], picky[MAX_TEXEL_SURFS];	// their places in the atlas, x -1 none
static int			pickw[MAX_TEXEL_SURFS], pickh[MAX_TEXEL_SURFS];	// how many texels across and down
static int			bucket[MAX_TEXEL_SURFS];	// picked, tallest first

static GLuint		atlas, marks;	// each texel's light (RGBA16F), and which frame and surface marked it (R32UI)
static int			atlasrows;		// ATLAS_WIDTH across
static GLuint		buffers[3];		// the surfaces, their live lights, the list of texels seen
static int			listcap;		// texels it holds
static int			stamp;			// this frame's in the marks, 1 to STAMPS
static int			placeframe;		// counts the frames lit so, never going back
static qboolean		active;			// lit so this frame
static int			wanted;			// texels the surfaces drawn would want, for the atlas to grow to

#define	INFO_FRAMES		60			// r_texelinfo's: the counts the last's, the times their average
static int			infoframes;		// r_texelinfo's still to come
static GLuint		infoquery[3];	// the marking's fragments, its GPU time, the lighting's
static double		infotime[3];	// summed: R_TexelFrame's own CPU time, the marking's GPU time, the lighting's
static qboolean		checking;		// r_texelcheck: the atlas filled loud before each frame's lighting

static void R_TexelInfo_f (void);
static void R_TexelCheck_f (void);

void R_TexelInit (void)
{
	Cvar_RegisterVariable (&r_texellight);
	Cmd_AddCommand ("r_texelinfo", R_TexelInfo_f);
	Cmd_AddCommand ("r_texelcheck", R_TexelCheck_f);
}

static qboolean GetProcs (void)
{
	if (procs_got)
		return procs_ok;
	procs_got = true;
	qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
	qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
	qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
	qglBufferSubData = SDL_GL_GetProcAddress ("glBufferSubData");
	qglGetBufferSubData = SDL_GL_GetProcAddress ("glGetBufferSubData");
	qglBindBufferBase = SDL_GL_GetProcAddress ("glBindBufferBase");
	qglBindImageTexture = SDL_GL_GetProcAddress ("glBindImageTexture");
	qglDispatchComputeIndirect = SDL_GL_GetProcAddress ("glDispatchComputeIndirect");
	qglMemoryBarrier = SDL_GL_GetProcAddress ("glMemoryBarrier");
	qglTexStorage2D = SDL_GL_GetProcAddress ("glTexStorage2D");
	qglClearTexImage = SDL_GL_GetProcAddress ("glClearTexImage");
	qglGenQueries = SDL_GL_GetProcAddress ("glGenQueries");
	qglBeginQuery = SDL_GL_GetProcAddress ("glBeginQuery");
	qglEndQuery = SDL_GL_GetProcAddress ("glEndQuery");
	qglGetQueryObjectuiv = SDL_GL_GetProcAddress ("glGetQueryObjectuiv");
	qglGetQueryObjectui64v = SDL_GL_GetProcAddress ("glGetQueryObjectui64v");
	procs_ok = qglGenBuffers && qglBindBuffer && qglBufferData && qglBufferSubData && qglGetBufferSubData
		&& qglBindBufferBase && qglBindImageTexture && qglDispatchComputeIndirect && qglMemoryBarrier
		&& qglTexStorage2D && qglGenQueries && qglBeginQuery && qglEndQuery
		&& qglGetQueryObjectuiv && qglGetQueryObjectui64v;
	return procs_ok;
}

/*
================
R_TexelNewMap

Each world surface's plane at texture place 0, 0, and a texel along each
of its texture's axes: the point on its plane at texture place (s, t)
solved from s, t and the plane's own distance, in doubles
================
*/
void R_TexelNewMap (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s;
	texelplane_t	*p;
	double		sv[3], tv[3], n[3], ts[3], tt[3], tn[3], det, a, b;
	int			i, j;

	free (planes);
	free (placedin);
	free (slotof);
	planes = NULL;
	placedin = slotof = NULL;
	numplanes = 0;
	active = false;
	if (!m || !m->numsurfaces)
		return;
	planes = calloc (m->numsurfaces, sizeof(*planes));
	placedin = calloc (m->numsurfaces, sizeof(*placedin));
	slotof = calloc (m->numsurfaces, sizeof(*slotof));
	if (!planes || !placedin || !slotof)
		Sys_Error ("R_TexelNewMap: out of memory");
	numplanes = m->numsurfaces;
	for (i=0, s=m->surfaces, p=planes ; i<m->numsurfaces ; i++, s++, p++)
	{
		if (!s->plane || !s->texinfo)
			continue;
		for (j=0 ; j<3 ; j++)
		{
			sv[j] = s->texinfo->vecs[0][j];
			tv[j] = s->texinfo->vecs[1][j];
			n[j] = s->plane->normal[j];
		}
		// the inverse of the rows sv, tv and n: its columns tv x n, n x sv
		// and sv x tv, over their determinant
		ts[0] = tv[1]*n[2] - tv[2]*n[1];
		ts[1] = tv[2]*n[0] - tv[0]*n[2];
		ts[2] = tv[0]*n[1] - tv[1]*n[0];
		tt[0] = n[1]*sv[2] - n[2]*sv[1];
		tt[1] = n[2]*sv[0] - n[0]*sv[2];
		tt[2] = n[0]*sv[1] - n[1]*sv[0];
		tn[0] = sv[1]*tv[2] - sv[2]*tv[1];
		tn[1] = sv[2]*tv[0] - sv[0]*tv[2];
		tn[2] = sv[0]*tv[1] - sv[1]*tv[0];
		det = sv[0]*ts[0] + sv[1]*ts[1] + sv[2]*ts[2];
		if (fabs (det) < 1e-9)
			continue;
		a = -s->texinfo->vecs[0][3];
		b = -s->texinfo->vecs[1][3];
		for (j=0 ; j<3 ; j++)
		{
			p->origin[j] = (a * ts[j] + b * tt[j] + s->plane->dist * tn[j]) / det;
			p->s[j] = ts[j] / det;
			p->t[j] = tt[j] / det;
		}
		p->ok = true;
	}
}

/*
================
Sized

The texels a surface's triangles drawn reach: its polygon's, or its worn
mesh's own face's part (whose outline can reach a little past its
polygon), each point's place in its texture taken as BuildSurfaceDisplayList
and AddVertex take it, and a little more each way for the world shader's
rounding.  Found again when its worn corners are made again; false for
none, or too many
================
*/
#define	SIZE_MOST	1024		// texels across or down

static void Reach (msurface_t *s, float *v, float *mins, float *maxs)
{
	float	st;
	int		j;

	for (j=0 ; j<2 ; j++)
	{
		st = DotProduct (v, s->texinfo->vecs[j]) + s->texinfo->vecs[j][3];
		if (st < mins[j])
			mins[j] = st;
		if (st > maxs[j])
			maxs[j] = st;
	}
}

static qboolean Sized (msurface_t *s, texelplane_t *p)
{
	wornmesh_t	*w = s->worn;
	glpoly_t	*poly;
	float		mins[2] = {999999, 999999}, maxs[2] = {-999999, -999999}, *v;
	int			i, j;

	if (p->sizedgen == r_worngen + 1)
		return p->size[0] > 0;
	p->sizedgen = r_worngen + 1;
	p->size[0] = p->size[1] = 0;
	if (w && w->recessed)
		return false;	// the groove's depth is not on the texel plane
	if (w)
		for (i=0 ; i<w->firstrounding*3 ; i++)
			Reach (s, w->verts + w->tris[i] * WORN_VERTEX, mins, maxs);
	else
		for (poly=s->polys ; poly ; poly=poly->next)
			for (i=0, v=poly->verts[0] ; i<poly->numverts ; i++, v+=VERTEXSIZE)
				Reach (s, v, mins, maxs);
	if (mins[0] > maxs[0])
		return false;
	for (j=0 ; j<2 ; j++)
	{
		p->first[j] = (int)floor (mins[j] - 0.01f);
		p->size[j] = (int)floor (maxs[j] + 0.01f) - p->first[j] + 1;
		if (p->size[j] > SIZE_MOST)
			p->size[0] = p->size[1] = 0;
	}
	for (j=0 ; j<3 ; j++)
		p->corner[j] = p->origin[j] + p->first[0] * (double)p->s[j] + p->first[1] * (double)p->t[j];
	return p->size[0] > 0;
}

// the mark texture's every texel 0: no frame's
static void ClearMarks (void)
{
	unsigned	*zero;

	glBindTexture (GL_TEXTURE_2D, marks);
	if (qglClearTexImage)
		qglClearTexImage (marks, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, NULL);
	else
	{
		zero = calloc (ATLAS_WIDTH * atlasrows, sizeof(unsigned));
		if (!zero)
			Sys_Error ("ClearMarks: out of memory");
		glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, ATLAS_WIDTH, atlasrows, GL_RED_INTEGER, GL_UNSIGNED_INT, zero);
		free (zero);
	}
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;
	stamp = 0;
}

/*
================
MakeAtlas

The atlas, its marks and the list of texels seen, rows rows down; made
again larger as the surfaces drawn want more (their names kept)
================
*/
static void MakeAtlas (int rows)
{
	if (!atlas)
	{
		atlas = texture_extension_number++;
		marks = texture_extension_number++;
		qglGenBuffers (3, buffers);
	}
	else
	{	// storage made once can't change size: made again under the same names
		glDeleteTextures (1, &atlas);
		glDeleteTextures (1, &marks);
	}
	atlasrows = rows;
	glBindTexture (GL_TEXTURE_2D, atlas);
	qglTexStorage2D (GL_TEXTURE_2D, 1, GL_RGBA16F, ATLAS_WIDTH, rows);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindTexture (GL_TEXTURE_2D, marks);
	qglTexStorage2D (GL_TEXTURE_2D, 1, GL_R32UI, ATLAS_WIDTH, rows);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;
	ClearMarks ();
	// each texel's place at most once, after the count and the groups
	listcap = ATLAS_WIDTH * rows;
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, buffers[2]);
	qglBufferData (GL_SHADER_STORAGE_BUFFER, 16 + listcap * 4, NULL, GL_DYNAMIC_DRAW);
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
	Con_DPrintf ("texels' atlas %i by %i\n", ATLAS_WIDTH, rows);
}

/*
================
Pickable

Whether a world surface can be lit once a texel: one with a lightmap, not
under water (its polygon waves), with its plane worked out; and where its
triangles are in the buffer bound, polys if its polygon's are there
================
*/
static qboolean Pickable (model_t *m, msurface_t *s, qboolean polys, int *first, int *count)
{
	int		i = s - m->surfaces;

	if (i < 0 || i >= numplanes || !planes[i].ok || (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWGLASS | SURF_UNDERWATER)))
		return false;
	if (s->texinfo->texture->fence)
		return false;		// its marking's depth would hide what's seen through its holes
	if (s->worn)
	{	// its own face's part: its roundings, off its plane, are lit by the pixel
		if (!R_WornRange (s, false, first, count))
			return false;
		*count = s->worn->firstrounding * 3;
		return *count > 0 && Sized (s, &planes[i]);
	}
	if (!polys || !s->meshcount || !Sized (s, &planes[i]))
		return false;
	*first = s->meshfirst;
	*count = s->meshcount;
	return true;
}

/*
================
Pack

The surfaces picked given their places in the atlas: in shelves, tallest
first, each shelf as tall as its first; x -1 for one that doesn't fit
================
*/
static void Pack (int count)
{
	static int	n[SIZE_MOST+1];
	int			i, j, k, h, x, y, shelf;

	// a count of each height, then where each height's first goes
	memset (n, 0, sizeof(n));
	for (i=0 ; i<count ; i++)
		n[pickh[i]]++;
	for (h=SIZE_MOST, k=0 ; h>=0 ; h--)
	{
		j = n[h];
		n[h] = k;
		k += j;
	}
	for (i=0 ; i<count ; i++)
		bucket[n[pickh[i]]++] = i;
	x = y = shelf = 0;
	for (j=0 ; j<count ; j++)
	{
		i = bucket[j];
		if (x + pickw[i] > ATLAS_WIDTH)
		{
			y += shelf;
			x = shelf = 0;
		}
		if (!shelf)
			shelf = pickh[i];
		if (y + pickh[i] > atlasrows)
		{
			pickx[i] = -1;
			continue;
		}
		pickx[i] = x;
		picky[i] = y;
		x += pickw[i];
	}
}

/*
================
R_TexelFrame

The world surfaces about to be drawn (nearest first), with their buffer
bound for the world shader (R_WornBegin), polys if their polygons are in
it: as many as fit given a place in the atlas, their texels seen marked
and lit, and the world shader set to take its light from there.  False
where it isn't, this frame: the world drawn lighting each pixel
================
*/
qboolean R_TexelFrame (msurface_t **list, int count, qboolean polys)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*s;
	texelsurf_t	*t;
	texelplane_t	*p;
	texture_t	*tx;
	int			i, j, k, n, first, area, budget, *rows, numrows, stampbits;
	byte		*styles;
	float		*fn, side;
	double		start = Sys_FloatTime ();
	static unsigned	head[4] = {0, 0, 1, 1};		// none counted, no groups of them, one by one

	active = false;
	if (!ENHANCED (r_texellight) || !GLSL_TexelReady () || !E_Active () || r_pixellight.value < 1
		|| !GLSL_WorldLit () || !m || numplanes != m->numsurfaces || !count || !GetProcs ())
		return false;

	// as many as there's room for, nearest first; the atlas grown (not past
	// its most) to what the last frame's would have wanted
	if (!atlas)
		MakeAtlas (ATLAS_STEP * 2);
	else if (wanted > ATLAS_WIDTH * atlasrows * ATLAS_FILL && atlasrows < ATLAS_MOST)
	{
		k = (int)(wanted / ATLAS_FILL / ATLAS_WIDTH) + 1;
		k = (k + ATLAS_STEP - 1) / ATLAS_STEP * ATLAS_STEP;
		MakeAtlas (k < ATLAS_MOST ? k : ATLAS_MOST);
	}
	budget = (int)(ATLAS_WIDTH * atlasrows * ATLAS_FILL);
	n = area = wanted = 0;
	for (i=0 ; i<count && n<MAX_TEXEL_SURFS ; i++)
	{
		s = list[i];
		if (!Pickable (m, s, polys, &first, &k))
			continue;
		p = &planes[s - m->surfaces];
		j = p->size[0] * p->size[1];
		wanted += j;
		if (area + j > budget)
			continue;
		area += j;
		picked[n] = s;
		pickw[n] = p->size[0];
		pickh[n] = p->size[1];
		drawcount[n] = k;
		drawoffset[n] = (const byte *)NULL + first * sizeof(GLuint);
		n++;
	}
	if (!n)
		return false;
	Pack (n);

	// this frame's stamp, the marks cleared when they'd come round
	if (++stamp > STAMPS)
	{
		ClearMarks ();
		stamp = 1;
	}
	stampbits = stamp << 12;
	placeframe++;

	// the surfaces with places, nearest first: what the marking pass and the
	// compute shader read of each, and where it's drawn from
	numsurfs = numlights = 0;
	for (i=0 ; i<n ; i++)
	{
		s = picked[i];
		if (pickx[i] < 0)
			continue;
		j = s - m->surfaces;
		p = &planes[j];
		placedin[j] = placeframe;
		slotof[j] = numsurfs;
		k = numsurfs++;
		t = &surfs[k];
		picked[k] = s;
		drawcount[k] = drawcount[i];
		drawoffset[k] = drawoffset[i];
		tx = R_TextureAnimation (s->texinfo->texture);
		VectorCopy (p->corner, t->corner);
		VectorCopy (p->s, t->s);
		VectorCopy (p->t, t->t);
		t->corner[3] = tx->width;
		t->s[3] = tx->height;
		t->t[3] = !(s->worn && s->worn->recessed);	// flat receiver in the static sun map
		// its normal toward the eye, as the world shader turns it: its
		// face's, turned where the eye's behind the face
		fn = s->plane->normal;
		side = (s->flags & SURF_PLANEBACK) ? -1 : 1;
		if ((DotProduct (fn, r_origin) - s->plane->dist) * side < 0)
			side = -side;
		VectorScale (fn, side, t->n);
		t->rect[0] = pickx[i];
		t->rect[1] = picky[i];
		t->rect[2] = p->size[0];
		t->rect[3] = p->size[1];
		t->lights[0] = pickx[i] - p->first[0];
		t->lights[1] = picky[i] - p->first[1];
		t->lights[2] = numlights;
		t->lights[3] = 0;
		t->n[3] = 0;
		if (GLSL_LiveOn ())
		{
			numrows = R_ShadowLiveList (s, &rows, &styles);
			if (numlights + numrows > maxlights)
			{
				maxlights = (numlights + numrows) * 2 + 1024;
				lightlist = realloc (lightlist, maxlights * sizeof(int));
				if (!lightlist)
					Sys_Error ("R_TexelFrame: out of memory");
			}
			memcpy (lightlist + numlights, rows, numrows * sizeof(int));
			numlights += numrows;
			t->lights[3] = numrows;
		}
		else
			t->n[3] = GLSL_SurfaceSlots (s);
	}
	if (!numsurfs)
		return false;

	// sent; the list emptied, once whatever read it last is done
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, buffers[0]);
	qglBufferData (GL_SHADER_STORAGE_BUFFER, numsurfs * sizeof(texelsurf_t), surfs, GL_STREAM_DRAW);
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, buffers[1]);
	qglBufferData (GL_SHADER_STORAGE_BUFFER, (numlights + 1) * sizeof(int), NULL, GL_STREAM_DRAW);
	if (numlights)
		qglBufferSubData (GL_SHADER_STORAGE_BUFFER, 0, numlights * sizeof(int), lightlist);
	qglMemoryBarrier (GL_BUFFER_UPDATE_BARRIER_BIT);
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, buffers[2]);
	qglBufferSubData (GL_SHADER_STORAGE_BUFFER, 0, sizeof(head), head);
	qglBindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
	qglBindBufferBase (GL_SHADER_STORAGE_BUFFER, 1, buffers[0]);
	qglBindBufferBase (GL_SHADER_STORAGE_BUFFER, 2, buffers[1]);
	qglBindBufferBase (GL_SHADER_STORAGE_BUFFER, 3, buffers[2]);

	if (checking && qglClearTexImage)
	{
		static const float	loud[4] = {50, 0, 50, 0};

		qglClearTexImage (atlas, 0, GL_RGBA, GL_FLOAT, loud);
	}

	// the texels seen marked, depth tested first, drawing depth alone
	if (infoframes)
	{
		if (!infoquery[0])
			qglGenQueries (3, infoquery);
		qglBeginQuery (GL_SAMPLES_PASSED, infoquery[0]);
		qglBeginQuery (GL_TIME_ELAPSED, infoquery[1]);
	}
	glColorMask (GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	GLSL_TexelMark (stampbits, listcap);
	qglBindImageTexture (0, marks, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
	for (i=0 ; i<numsurfs ; i++)
	{
		GLSL_TexelSlot (i);
		glDrawElements (GL_TRIANGLES, drawcount[i], GL_UNSIGNED_INT, drawoffset[i]);
	}
	glColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	if (infoframes)
	{
		qglEndQuery (GL_TIME_ELAPSED);
		qglEndQuery (GL_SAMPLES_PASSED);
	}

	// and lit
	qglMemoryBarrier (GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_COMMAND_BARRIER_BIT
		| GL_TEXTURE_FETCH_BARRIER_BIT);
	if (!GLSL_TexelLight (listcap))
	{
		GLSL_Disable ();
		return false;
	}
	qglBindImageTexture (0, marks, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
	qglBindImageTexture (1, atlas, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
	if (infoframes)
		qglBeginQuery (GL_TIME_ELAPSED, infoquery[2]);
	qglBindBuffer (GL_DISPATCH_INDIRECT_BUFFER, buffers[2]);
	qglDispatchComputeIndirect (4);
	qglBindBuffer (GL_DISPATCH_INDIRECT_BUFFER, 0);
	if (infoframes)
		qglEndQuery (GL_TIME_ELAPSED);
	qglMemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT);
	GLSL_Disable ();

	if (infoframes)
	{
		GLuint64	ns[2] = {0, 0};

		infotime[0] += Sys_FloatTime () - start;
		qglGetQueryObjectui64v (infoquery[1], GL_QUERY_RESULT, &ns[0]);
		qglGetQueryObjectui64v (infoquery[2], GL_QUERY_RESULT, &ns[1]);
		infotime[1] += ns[0] * 1e-9;
		infotime[2] += ns[1] * 1e-9;
	}
	if (infoframes && !--infoframes)
	{
		unsigned	got[2] = {0, 0}, fragments = 0;
		int			worn = 0;

		for (i=0 ; i<numsurfs ; i++)
			if (picked[i]->worn)
				worn++;
		qglBindBuffer (GL_SHADER_STORAGE_BUFFER, buffers[2]);
		qglGetBufferSubData (GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), got);
		qglBindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
		qglGetQueryObjectuiv (infoquery[0], GL_QUERY_RESULT, &fragments);
		if (got[0] > (unsigned)listcap)
			got[0] = listcap;
		Con_Printf ("%i surfaces drawn: %i in the atlas, %i of them with worn corners (their roundings lit by the "
			"pixel); %i lit by the pixel.  %i texels lit for %u fragments, %.1f fragments a texel\n", count, numsurfs,
			worn, count - numsurfs, got[0], fragments, got[0] ? (double)fragments / got[0] : 0.0);
		Con_Printf ("atlas %i by %i: %.0f%% given, they'd want %.0f%%; %i live lights listed\n",
			ATLAS_WIDTH, atlasrows, 100.0 * area / (ATLAS_WIDTH * atlasrows),
			100.0 * wanted / (ATLAS_WIDTH * atlasrows), numlights);
		Con_Printf ("ms a frame over %i: %.3f here on the CPU; on the GPU %.3f marking, %.3f lighting\n",
			INFO_FRAMES, infotime[0] * 1000 / INFO_FRAMES, infotime[1] * 1000 / INFO_FRAMES,
			infotime[2] * 1000 / INFO_FRAMES);
	}

	active = GLSL_TexelWorld (true, atlas);
	return active;
}

// whether the surface takes its light from the atlas this frame
qboolean R_TexelPlaced (msurface_t *s)
{
	model_t	*m = cl.worldmodel;
	int		i;

	if (!active || !m)
		return false;
	i = s - m->surfaces;
	return i >= 0 && i < numplanes && placedin[i] == placeframe;
}

// where it is in the atlas, for the world shader: from its texels to their
// places, its first texel's place, and its last's from that
qboolean R_TexelPlace (msurface_t *s, float *at)
{
	texelsurf_t	*t;

	if (!R_TexelPlaced (s))
		return false;
	t = &surfs[slotof[s - cl.worldmodel->surfaces]];
	at[0] = t->lights[0];
	at[1] = t->lights[1];
	at[2] = t->rect[0];
	at[3] = t->rect[1];
	at[4] = t->rect[2] - 1;
	at[5] = t->rect[3] - 1;
	return true;
}

/*
================
R_TexelInfo_f

The counts INFO_FRAMES frames on: the surfaces in the atlas, the texels
lit and the fragments that marked them, the atlas's room; and the time
these passes took, their average over those frames
================
*/
static void R_TexelInfo_f (void)
{
	if (!GLSL_TexelReady ())
	{
		Con_Printf ("The world's light can't be worked out once a texel here: it needs OpenGL 4.3 "
			"and cube-map arrays\n");
		return;
	}
	if (!ENHANCED (r_texellight))
	{
		Con_Printf ("r_texellight is off\n");
		return;
	}
	infoframes = INFO_FRAMES;
	infotime[0] = infotime[1] = infotime[2] = 0;
}

/*
================
R_TexelCheck_f

On or off: the atlas filled with a loud colour before each frame's texels
are lit, so a texel drawn that the marking missed shows bright magenta
(the frame is otherwise the same to the pixel as with r_texellight 0)
================
*/
static void R_TexelCheck_f (void)
{
	GetProcs ();
	if (!qglClearTexImage)
	{
		Con_Printf ("r_texelcheck needs OpenGL 4.4's glClearTexImage\n");
		return;
	}
	checking = !checking;
	Con_Printf ("r_texelcheck %s\n", checking ? "on: a texel missed shows magenta" : "off");
}

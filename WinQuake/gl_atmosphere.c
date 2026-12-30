/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-18 for enhanced lighting.
Modified 2026-12-29 and 2026-12-30 for Quake III sun shafts.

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
// gl_atmosphere.c -- sunlight in the air
//
// After the scene and its liquids, before the gun, the air between the
// eye and what's drawn adds the sunlight it scatters toward the eye, where
// the sun's maps (gl_shadow.c) say sunlight reaches it: shafts through
// windows and gaps, cut by what moves, and none where the sky can't be
// seen.  The water does too, more thickly: the sun's shafts go on into it,
// bent at its surface, whether the eye is in it or looking into it from
// the air (the liquids draw the water last, and the depth just before it is
// kept, so where it's drawn over that the shafts go on under it).  None in
// slime or lava.  It's worked out at half the view's width and height, a
// quarter of the pixels, and spread over the view: shafts are soft.  The
// shaders are in gl_shader.c.
//
// A shaft takes a little of the colour of the lit walls round it, and of
// the sky where the sky's in view.  At map load the air is cut into cells
// (AIR_CELL), and each in the sun's way looks out fourteen ways, along the
// axes and the diagonals: a wall within AIR_WALLREACH counts the more the
// nearer and the more brightly Quake lit it (lava three times over), and
// the share of the looks reaching the sky is kept.  The shafts take the
// walls' hue, as bright as its brightest colour, to the power r_shaftcolor
// (0: the sun's own colour), and add the sky's light by how much of it is
// in view (r_shaftsky).
//
// A shaft is sunlight under cover.  Each cell is as thick to sunlight as
// it is under cover (air with much of the sky in view is just outdoors,
// and hardly hazes) and, as the sun's maps say only lit or not, the less
// of the air round it the sun reaches: a shaft through a gap keeps most of
// it, a room the sun floods very little.  Sunlit water is as thick under
// cover, and a quarter of that out in the open.
//
// Quake III's maps have a sun of their own, and aren't baked: there the
// looks go through the map's brushes, on as many threads as there are
// processors to spare, and the hue is that of the map's own light by place.
// No shaft is in the fog a map was made with (gl_fogvol.c), which has its
// own color.  Quake II's say nothing of a sun, and have none.

#include <SDL.h>

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

cvar_t	r_sunshafts = {"r_sunshafts", "1", true};	// how thick the air is to sunlight (0 off)
cvar_t	r_shaftcolor = {"r_shaftcolor", "0.4", true};	// how strongly the sun's shafts take the colour of the walls round them (0: none)
cvar_t	r_shaftsky = {"r_shaftsky", "1", true};		// how much of the sky's light shows in them (0: none)

#define	SHAFTS_DENSITY	0.0005f		// per unit, at r_sunshafts 1
#define	SHAFTS_WATER	0.006f		// and in water
#define	SHAFTS_THROUGH	0.6f		// how much of the water's shows through its surface from the air: past the texture over it and the room in it

#define	SHAFTS_CLEAR	0.3f		// and of that in Quake III's, which is clearer

#define	AIR_CELL		32			// the air's cells, as small as a shaft is wide (larger in a large map)
#define	AIR_MOSTCELLS	(1 << 21)
#define	AIR_MOSTTRACED	(1 << 19)	// where each look's a trace through brushes
#define	AIR_THREADS		16
#define	AIR_REACH		2048		// how far a look goes for the sky
#define	AIR_WALLREACH	384			// and how near a wall must be to colour the air
#define	AIR_SUNREACH	8192
#define	AIR_RAYS		14
#define	AIR_SKY			1.5f		// the sky's light in the air: as the bake's skylight (six times the sky's colour on a face open to all of it), scattered evenly (a quarter)
#define	AIR_AROUND		2			// how many cells each way the sunlit air round a cell is counted
#define	AIR_SPREAD		8.0f		// and how fast that thins it: a room the sun floods hazes very little
#define	AIR_SKYFLAG		4			// Quake III's mark on a side that's sky
#define	AIR_FOGGED		5			// of a cell's kind: in the map's own fog
#define	AIR_OPENWATER	0.25f		// what's left of sunlit water's thickness out in the open

static GLuint	depthtex, shafttex, historytex, waterdepthtex, fbo;
static GLuint	airtex;				// per cell: the walls' hue, and the share of the sky in view
static GLuint	airthicktex;		// and how thick the air and the water are to sunlight, as roots
static vec3_t	airfrom, airper;	// its least corner, and one over its size
static vec3_t	airsky;				// the sky's colour, linear
static qboolean	airmade;			// for this map
static PFNGLTEXIMAGE3DPROC	qglTexImage3D;
static int		historyframe = -1;
static int		depthwidth, depthheight;
static int		waterdepthframe = -1;		// the frame the depth before the water was kept
static qboolean	fbo_ok;

static PFNGLGENFRAMEBUFFERSPROC			qglGenFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC			qglBindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC	qglFramebufferTexture2D;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC	qglCheckFramebufferStatus;

void R_AtmosphereInit (void)
{
	Cvar_RegisterVariable (&r_sunshafts);
	Cvar_RegisterVariable (&r_shaftcolor);
	Cvar_RegisterVariable (&r_shaftsky);
	qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
	qglGenFramebuffers = SDL_GL_GetProcAddress ("glGenFramebuffers");
	qglBindFramebuffer = SDL_GL_GetProcAddress ("glBindFramebuffer");
	qglFramebufferTexture2D = SDL_GL_GetProcAddress ("glFramebufferTexture2D");
	qglCheckFramebufferStatus = SDL_GL_GetProcAddress ("glCheckFramebufferStatus");
	fbo_ok = qglGenFramebuffers && qglBindFramebuffer && qglFramebufferTexture2D && qglCheckFramebufferStatus;
	if (fbo_ok)
		qglGenFramebuffers (1, &fbo);
}

/*
=============================================================================

THE AIR

=============================================================================
*/

static const float	airrays[AIR_RAYS][3] =
{
	{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
	{1, 1, 1}, {-1, 1, 1}, {1, -1, 1}, {-1, -1, 1},
	{1, 1, -1}, {-1, 1, -1}, {1, -1, -1}, {-1, -1, -1}
};

static void AirTexture (GLuint tex, GLint format, GLenum layout, int *size, byte *data)
{
	glBindTexture (GL_TEXTURE_3D, tex);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	qglTexImage3D (GL_TEXTURE_3D, 0, format, size[0], size[1], size[2], 0, layout, GL_UNSIGNED_BYTE, data);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glBindTexture (GL_TEXTURE_3D, 0);
}

// the air's fields to the GL: one white cell with no sky in view, as
// thick as the air and the water ever are, when there's none, so the
// shafts read the same way either way
static void AirUpload (byte *field, byte *thick, int *size)
{
	static byte	none[4] = {255, 255, 255, 0}, nothick[2] = {255, 255};
	static int	one[3] = {1, 1, 1};

	if (!qglTexImage3D)
		return;
	if (!airtex)
	{
		airtex = texture_extension_number++;
		airthicktex = texture_extension_number++;
	}
	AirTexture (airtex, GL_RGBA8, GL_RGBA, field ? size : one, field ? field : none);
	AirTexture (airthicktex, GL_RG8, GL_RG, field ? size : one, field ? thick : nothick);
}

// how much of the air's thickness sunlight under cover keeps: air or water
// with much of the sky in view is just outdoors
static float AirCover (int sky)
{
	float	open = ((float)sky / AIR_RAYS - 1.5f / AIR_RAYS) * 8;

	return 1 - (open < 0 ? 0 : open > 1 ? 1 : open);
}

static byte AirRoot (float thick)
{
	return (byte)(255 * sqrtf (thick < 0 ? 0 : thick > 1 ? 1 : thick) + 0.5f);
}

// out of the sun's way beside a cell in it (kind[o] == want): what those
// beside it in it have, for its channel; anywhere else as thick as it
// ever is, so a shaft between cells' centres still shows
static void AirFill (byte *data, int stride, int channel, byte *kind, int want, int *size)
{
	static const int	step[6][3] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
	int		x, y, z, i, k, o, sum, near;

	for (z=0, i=0 ; z<size[2] ; z++)
		for (y=0 ; y<size[1] ; y++)
			for (x=0 ; x<size[0] ; x++, i++)
			{
				if (kind[i] == want)
					continue;
				for (k=0, sum=0, near=0 ; k<6 ; k++)
				{
					if (x + step[k][0] < 0 || x + step[k][0] >= size[0] || y + step[k][1] < 0 || y + step[k][1] >= size[1]
						|| z + step[k][2] < 0 || z + step[k][2] >= size[2])
						continue;
					o = i + step[k][0] + size[0] * (step[k][1] + size[1] * step[k][2]);
					if (kind[o] != want)
						continue;
					sum += data[o*stride+channel];
					near++;
				}
				data[i*stride+channel] = near ? (sum + near / 2) / near : 255;
			}
}

// Quake III's cells, as the loop in R_AtmosphereNewMap does Quake's
typedef struct
{
	const model_t	*m;
	vec3_t		sun;
	float		cell;
	int			*size;
	byte		*field, *sunlit, *kind, *skies;
	SDL_atomic_t	layer, numsunlit;
} airjob_t;

static qboolean SkyThatWay (const cworld_t *world, int mask, const vec3_t from, const vec3_t way, float reach)
{
	cquery_t	query;
	ctrace_t	tr;

	memset (&query, 0, sizeof(query));
	query.mask = mask;
	VectorCopy (from, query.start);
	VectorMA ((float *)from, reach, (float *)way, query.end);
	return Collide_TraceWorld (world, &query, &tr) && !tr.startsolid && tr.fraction < 1 && (tr.surfaceflags & AIR_SKYFLAG);
}

static int AirThread (void *arg)
{
	airjob_t	*job = arg;
	const cworld_t	*world = job->m->brushes;
	int			mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
	float		all[3], one[3], dir[3], top;
	vec3_t		c, d;
	mleaf_t		*leaf;
	int			i, j, k, x, y, z;

	while ((z = SDL_AtomicAdd (&job->layer, 1)) < job->size[2])
		for (y=0, i=z*job->size[0]*job->size[1] ; y<job->size[1] ; y++)
			for (x=0 ; x<job->size[0] ; x++, i++)
			{
				c[0] = airfrom[0] + (x + 0.5f) * job->cell;
				c[1] = airfrom[1] + (y + 0.5f) * job->cell;
				c[2] = airfrom[2] + (z + 0.5f) * job->cell;
				leaf = Mod_PointInLeaf (c, (model_t *)job->m);
				if (!leaf || (leaf->contents != CONTENTS_EMPTY && leaf->contents != CONTENTS_WATER))
					continue;
				if (R_FogVolumeRound (c))
				{
					job->kind[i] = AIR_FOGGED;
					continue;
				}
				job->kind[i] = leaf->contents == CONTENTS_EMPTY ? 1 : 2;
				if (!SkyThatWay (world, mask, c, job->sun, AIR_SUNREACH))
					continue;
				job->kind[i] += 2;
				for (k=0 ; k<AIR_RAYS ; k++)
				{
					VectorCopy (airrays[k], d);
					VectorNormalize (d);
					job->skies[i] += SkyThatWay (world, mask, c, d, AIR_REACH);
				}
				if (job->kind[i] == 4)
					continue;
				job->sunlit[i] = 1;
				SDL_AtomicAdd (&job->numsunlit, 1);
				Quake3_Light (job->m->quake3, c, all, one, dir);
				for (j=0 ; j<3 ; j++)
					all[j] += one[j] * 0.5f;
				top = max (all[0], max (all[1], all[2]));
				for (j=0 ; j<3 ; j++)
					job->field[i*4+j] = top > 0 ? (byte)(255 * min (all[j] / top, 1) + 0.5f) : 255;
				job->field[i*4+3] = (byte)(255.0f * job->skies[i] / AIR_RAYS + 0.5f);
			}
	return 0;
}

static int TraceCells (airjob_t *job)
{
	SDL_Thread	*threads[AIR_THREADS];
	int			i, n = SDL_GetCPUCount () - 1;

	n = n < 0 ? 0 : n > AIR_THREADS ? AIR_THREADS : n;
	SDL_AtomicSet (&job->layer, 0);
	SDL_AtomicSet (&job->numsunlit, 0);
	for (i=0 ; i<n ; i++)
		threads[i] = SDL_CreateThread (AirThread, "air", job);
	AirThread (job);
	for (i=0 ; i<n ; i++)
		if (threads[i])
			SDL_WaitThread (threads[i], NULL);
	return SDL_AtomicGet (&job->numsunlit);
}

/*
===============
R_AtmosphereNewMap

Once the bake has found the map's sky and sun (E_Signon), the air's cells
in the sun's way: the hue of the lit walls round each, how much of the
sky is in view from it, and how thick it is to sunlight.  Those out of the
sun's way next to one in it take what those beside them have, so a shaft's
edge, between cells, keeps its colour.  The water's cells in the sun's way
too, for how thick it is.
===============
*/
void R_AtmosphereNewMap (void)
{
	model_t	*m = cl.worldmodel;
	vec3_t	sun, extent, c, end, at, color, tint, d;
	byte	*field, *sunlit, *kind, *skies, *thick;
	float	cell, light, dist, w, top;
	int		size[3], count, i, j, k, x, y, z, n, sky, numsunlit = 0, start, around, lit, nx, ny, nz;
	qboolean	liquid, traced;
	mleaf_t	*leaf;

	historyframe = -1;
	airmade = false;
	start = Sys_FloatTime () * 1000;
	traced = m && m->quake3 && m->brushes;
	if (!m || !(traced ? R_Quake3SkyAndSun (sun, airsky) : E_SkyAndSun (sun, airsky)))
	{
		AirUpload (NULL, NULL, NULL);
		return;
	}
	VectorSubtract (m->maxs, m->mins, extent);
	if (extent[0] <= 0 || extent[1] <= 0 || extent[2] <= 0)
	{
		AirUpload (NULL, NULL, NULL);
		return;
	}
	cell = max (AIR_CELL, cbrtf (extent[0] * extent[1] * extent[2] / (traced ? AIR_MOSTTRACED : AIR_MOSTCELLS)));
	for (j=0 ; j<3 ; j++)
	{
		size[j] = (int)ceilf (extent[j] / cell);
		if (size[j] < 1)
			size[j] = 1;
		airfrom[j] = m->mins[j];
		airper[j] = 1.0f / (size[j] * cell);
	}
	count = size[0] * size[1] * size[2];
	field = malloc (count * 4);
	thick = malloc (count * 2);
	sunlit = calloc (count, 1);
	kind = calloc (count, 1);		// 1 air, 2 water; 3 and 4 the same in the sun's way
	skies = calloc (count, 1);
	if (!field || !thick || !sunlit || !kind || !skies)
		Sys_Error ("R_AtmosphereNewMap: out of memory");
	for (i=0 ; i<count ; i++)
	{
		field[i*4] = field[i*4+1] = field[i*4+2] = 255;
		field[i*4+3] = 0;
	}

	if (traced)
	{
		airjob_t	job = {m, {sun[0], sun[1], sun[2]}, cell, size, field, sunlit, kind, skies};

		numsunlit = TraceCells (&job);
	}
	for (z=0, i=0 ; z<size[2] && !traced ; z++)
		for (y=0 ; y<size[1] ; y++)
			for (x=0 ; x<size[0] ; x++, i++)
			{
				c[0] = airfrom[0] + (x + 0.5f) * cell;
				c[1] = airfrom[1] + (y + 0.5f) * cell;
				c[2] = airfrom[2] + (z + 0.5f) * cell;
				leaf = Mod_PointInLeaf (c, m);
				if (!leaf || (leaf->contents != CONTENTS_EMPTY && leaf->contents != CONTENTS_WATER))
					continue;
				kind[i] = leaf->contents == CONTENTS_EMPTY ? 1 : 2;
				VectorMA (c, AIR_SUNREACH, sun, end);
				if (E_AirRay (c, end, at, color, &light, &liquid) != 2)
					continue;
				kind[i] += 2;
				if (kind[i] == 3)
				{
					sunlit[i] = 1;
					numsunlit++;
				}
				tint[0] = tint[1] = tint[2] = 0;
				sky = 0;
				for (k=0 ; k<AIR_RAYS ; k++)
				{
					VectorCopy (airrays[k], d);
					VectorNormalize (d);
					VectorMA (c, AIR_REACH, d, end);
					n = E_AirRay (c, end, at, color, &light, &liquid);
					if (n == 2)
						sky++;
					if (n != 1 || kind[i] == 4)
						continue;
					VectorSubtract (at, c, d);
					dist = Length (d);
					if (dist >= AIR_WALLREACH)
						continue;
					w = 1 - dist / AIR_WALLREACH;
					w *= w * (liquid ? 3 : 0.1f + light);
					VectorMA (tint, w, color, tint);
				}
				skies[i] = sky;
				if (kind[i] == 4)
					continue;		// only how thick it is
				top = max (tint[0], max (tint[1], tint[2]));
				for (j=0 ; j<3 ; j++)
					field[i*4+j] = top > 0 ? (byte)(255 * tint[j] / top + 0.5f) : 255;
				field[i*4+3] = (byte)(255.0f * sky / AIR_RAYS + 0.5f);
			}

	// how thick each is to sunlight: under cover, the air the thinner the
	// more of the air round it the sun fills, so a shaft through a gap
	// shows and a room the sun floods hardly hazes; the water as thick in
	// shafts under cover, and a quarter of that out in the open
	for (z=0, i=0 ; z<size[2] ; z++)
		for (y=0 ; y<size[1] ; y++)
			for (x=0 ; x<size[0] ; x++, i++)
			{
				if (kind[i] == 4)
				{
					w = AirCover (skies[i]);
					thick[i*2+1] = AirRoot (AIR_OPENWATER + (1 - AIR_OPENWATER) * w);
				}
				if (kind[i] != 3)
					continue;
				around = lit = 0;
				for (nz = max (z - AIR_AROUND, 0) ; nz <= z + AIR_AROUND && nz < size[2] ; nz++)
					for (ny = max (y - AIR_AROUND, 0) ; ny <= y + AIR_AROUND && ny < size[1] ; ny++)
						for (nx = max (x - AIR_AROUND, 0) ; nx <= x + AIR_AROUND && nx < size[0] ; nx++)
						{
							n = kind[nx + size[0] * (ny + size[1] * nz)];
							around += n == 1 || n == 3;
							lit += n == 3;
						}
				w = (float)lit / around;
				thick[i*2] = AirRoot (AirCover (skies[i]) / (1 + AIR_SPREAD * w * w));
			}
	AirFill (thick, 2, 0, kind, 3, size);
	AirFill (thick, 2, 1, kind, 4, size);
	for (i=0 ; i<count && traced ; i++)
		if (kind[i] == AIR_FOGGED)
			thick[i*2] = thick[i*2+1] = 0;

	// out of the sun's way beside a cell in it: what those beside it in it have
	for (z=0, i=0 ; z<size[2] ; z++)
		for (y=0 ; y<size[1] ; y++)
			for (x=0 ; x<size[0] ; x++, i++)
			{
				static const int	step[6][3] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
				int		sum[4] = {0, 0, 0, 0}, near = 0, o;

				if (sunlit[i])
					continue;
				for (k=0 ; k<6 ; k++)
				{
					if (x + step[k][0] < 0 || x + step[k][0] >= size[0] || y + step[k][1] < 0 || y + step[k][1] >= size[1]
						|| z + step[k][2] < 0 || z + step[k][2] >= size[2])
						continue;
					o = i + step[k][0] + size[0] * (step[k][1] + size[1] * step[k][2]);
					if (sunlit[o] != 1)
						continue;
					for (j=0 ; j<4 ; j++)
						sum[j] += field[o*4+j];
					near++;
				}
				if (!near)
					continue;
				for (j=0 ; j<4 ; j++)
					field[i*4+j] = (sum[j] + near / 2) / near;
				sunlit[i] = 2;		// filled, not looked from
			}

	AirUpload (field, thick, size);
	free (field);
	free (thick);
	free (sunlit);
	free (kind);
	free (skies);
	airmade = true;
	Con_DPrintf ("The air: %i cells of %.0f units in the sun's way, of %i x %i x %i, %i ms\n",
		numsunlit, cell, size[0], size[1], size[2], (int)(Sys_FloatTime () * 1000) - start);
}

static void FullView (void)
{
	glBegin (GL_QUADS);
	glVertex2f (-1, -1);
	glVertex2f (1, -1);
	glVertex2f (1, 1);
	glVertex2f (-1, 1);
	glEnd ();
}

static void DepthTexture (GLuint tex, int width, int height)
{
	glBindTexture (GL_TEXTURE_2D, tex);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// the textures, at the view's size
static void ViewTextures (GLint *vp)
{
	if (!depthtex)
	{
		depthtex = texture_extension_number++;		// as GLQuake names all its textures
		shafttex = texture_extension_number++;
		historytex = texture_extension_number++;
		waterdepthtex = texture_extension_number++;
	}
	if (vp[2] == depthwidth && vp[3] == depthheight)
		return;
	historyframe = -1;
	for (int i=0 ; i<2 ; i++)
	{
		glBindTexture (GL_TEXTURE_2D, i ? historytex : shafttex);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, max (vp[2] / 2, 1), max (vp[3] / 2, 1), 0, GL_RGBA, GL_FLOAT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	DepthTexture (depthtex, vp[2], vp[3]);
	DepthTexture (waterdepthtex, vp[2], vp[3]);
	depthwidth = vp[2];
	depthheight = vp[3];
	currenttexture = -1;		// unit 0's texture changed under GL_Bind
}

/*
===============
R_AtmosphereBeforeWater

Just before the water's surfaces are drawn (R_DrawLiquids), from out of
the water: the depth drawn so far kept, for the shafts to go on into the
water where it's drawn over that.  Unit 0's texture changes, true when
it did.
===============
*/
qboolean R_AtmosphereBeforeWater (void)
{
	glsunshadow_t	sun;
	float		inv[16];
	GLint		vp[4];

	if (ENHANCED (r_sunshafts) <= 0 || !fbo_ok || !R_ShadowSunNow (&sun, inv, false))
		return false;
	if (r_viewleaf && r_viewleaf->contents == CONTENTS_SOLID)
		return false;		// no shafts are drawn from in a wall (R_DrawAtmosphere)
	glGetIntegerv (GL_VIEWPORT, vp);
	ViewTextures (vp);
	glBindTexture (GL_TEXTURE_2D, waterdepthtex);
	glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
	currenttexture = -1;
	waterdepthframe = r_framecount;
	return true;
}

void R_DrawAtmosphere (void)
{
	glsunshadow_t	sun;
	float		inv[16], viewport[4], depthrange[4], tanhalf[2], murk[4], water[4], watermurk[4], top, above;
	GLint		vp[4];
	qboolean	cull, warmup;
	static qboolean warmed;
	static int	frame, lastmedium;
	static float lastview[16], lastfov[2];
	qboolean	reuse;
	GLuint		swap;
	vec3_t		shift;
	int			i, in;

	if (ENHANCED (r_sunshafts) <= 0 || !fbo_ok || !R_ShadowSunNow (&sun, inv, !warmed && airmade))
		return;
	// On maps starting indoors, let the driver compile the shafts pass
	// on the first frame. Draw only a tiny offscreen region and never
	// blend it into the view or advance the visible jitter sequence.
	warmup = !sun.pos[3];
	if (r_viewleaf && r_viewleaf->contents == CONTENTS_SOLID)
		return;		// in a wall (noclip, a ghost): its far sides would show the sunlit air beyond
	memset (water, 0, sizeof(water));
	memset (watermurk, 0, sizeof(watermurk));
	in = R_LiquidEye (murk, &water[3]);
	if (in == 2)
		return;
	above = !in && murk[3] > 0 && waterdepthframe == r_framecount ? SHAFTS_WATER * ENHANCED (r_sunshafts) : 0;
	if (cl.worldmodel->quake3)
		above *= SHAFTS_CLEAR;
	if (in || above)
	{
		// the way toward the sun in the water, bent at its surface (water
		// bends light by 1.33), and how fast the water swallows each colour
		// on the way: those its murk lacks first, as the liquid shader fades
		// what's under it
		water[0] = sun.dir[0] / 1.33f;
		water[1] = sun.dir[1] / 1.33f;
		water[2] = sqrt (max (1 - water[0] * water[0] - water[1] * water[1], 0.01f));
		top = max (max (murk[0], murk[1]), max (murk[2], 0.001f));
		for (i=0 ; i<3 ; i++)
			watermurk[i] = murk[3] * (1.5f - murk[i] / top);
	}

	// the depth drawn so far
	GL_DisableMultitexture ();
	glGetIntegerv (GL_VIEWPORT, vp);
	ViewTextures (vp);
	glBindTexture (GL_TEXTURE_2D, depthtex);
	glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
	currenttexture = -1;		// unit 0's texture changed under GL_Bind
	GLSL_BindLiquidScene (above ? waterdepthtex : depthtex, depthtex);		// the depth before the water, and now

	viewport[0] = viewport[1] = 0;		// in the smaller texture
	viewport[2] = max (vp[2] / 2, 1);
	viewport[3] = max (vp[3] / 2, 1);
	depthrange[0] = gldepthmin;
	depthrange[1] = gldepthmax;
	depthrange[2] = R_NEAR_CLIP;
	depthrange[3] = r_farclip;
	tanhalf[0] = tan (r_refdef.fov_x * M_PI / 360.0);
	tanhalf[1] = tan (r_refdef.fov_y * M_PI / 360.0);
	// Reproject small movements only. Reset on camera cuts, projection
	// changes, missed frames, or transitions between air and water.
	VectorSubtract ((inv + 12), (lastview + 12), shift);
	reuse = !warmup && historyframe >= 0 && historyframe == r_framecount - 1
		&& in == lastmedium && DotProduct (shift, shift) < 32 * 32
		&& DotProduct ((inv + 8), (lastview + 8)) > 0.94f
		&& !memcmp (lastfov, tanhalf, sizeof(tanhalf));
	frame = reuse ? (frame + 1) & 63 : 0;
	historyframe = warmup ? -1 : r_framecount;
	lastmedium = in;
	memcpy (lastfov, tanhalf, sizeof(tanhalf));
	glBindTexture (GL_TEXTURE_2D, historytex);
	currenttexture = -1;
	GLSL_UseShafts (viewport, depthrange, tanhalf, inv, lastview, &sun, SHAFTS_DENSITY * ENHANCED (r_sunshafts), reuse ? frame * 0.618034f : -1.0f,
		above * SHAFTS_THROUGH, in ? SHAFTS_WATER * ENHANCED (r_sunshafts) : 0, water, watermurk);
	memcpy (lastview, inv, sizeof(inv));
	{
		float	color = ENHANCED (r_shaftcolor), sky = ENHANCED (r_shaftsky), skyglow[3];

		VectorScale (airsky, airmade && sky > 0 ? AIR_SKY * sky : 0, skyglow);
		GLSL_SetAir (airtex, airthicktex, airfrom, airper, airmade && color > 0 ? color : 0, skyglow);
	}

	cull = glIsEnabled (GL_CULL_FACE);
	glDisable (GL_CULL_FACE);
	glDisable (GL_DEPTH_TEST);
	glDepthMask (GL_FALSE);

	// worked out smaller
	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shafttex, 0);
	glViewport (0, 0, warmup ? 1 : viewport[2], warmup ? 1 : viewport[3]);
	FullView ();
	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	// Exercise the same blend state on warmup, wholly outside the
	// framebuffer so the scratch pixel can never reach the view.
	if (warmup)
		glViewport (-1, -1, 1, 1);
	else
		glViewport (vp[0], vp[1], vp[2], vp[3]);
	for (i=0 ; i<4 ; i++)
		viewport[i] = vp[i];
	glBindTexture (GL_TEXTURE_2D, shafttex);
	currenttexture = -1;
	GLSL_UseSpread (viewport, depthrange);
	swap = historytex;
	historytex = shafttex;
	shafttex = swap;
	glEnable (GL_BLEND);
	glBlendFunc (GL_ONE, GL_ONE);
	FullView ();
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable (GL_BLEND);
	if (warmup)
		glViewport (vp[0], vp[1], vp[2], vp[3]);
	warmed = true;
	glDepthMask (GL_TRUE);
	glEnable (GL_DEPTH_TEST);
	if (cull)
		glEnable (GL_CULL_FACE);
	GLSL_Disable ();
}

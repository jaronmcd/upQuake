/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-17 for underwater shadow bounds and 2026-12-18 for moving lights.
Modified 2026-12-29 for shadows cast by Quake III items and players.
Modified 2026-12-30 for shadows from pulsing lamps.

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
// gl_shadow.c -- the map's own lights drawn with shadows as they're
// played: finer than the bake's, and of moving things; and the sun's
//
// The enhanced bake (gl_enhance.c) shadows the world from its lights a
// sample every 16 units, and nothing that moves: monsters, bodies, the
// player, doors and lifts.  Each frame the few lights that matter most to
// the view and to what moves near it are drawn by the world shader
// instead.  Each has a cube of distances to the static world, drawn once
// and kept, which gives shadows a texel or two wide near the light, and a
// cube of the moving things, drawn each frame.  The light's own share of
// the bake, kept by the bake for every sample it lights, is laid out as the
// lightmaps are (a channel per light), and the shader takes exactly that
// out before drawing the light itself.  Lights fade in and out as the
// choice changes; with every light live (below), where the slots light only
// models, the glints and the cubes of what moves, they come and go at once.
//
// Quake's dynamic lights (muzzle flashes, rockets, explosions) were added
// into the lightmaps, seeing through walls.  The nearest few are drawn by
// the world shader instead, each with a cube of everything around it
// redrawn every frame (it moves), but for its own entity: a rocket's light
// isn't swallowed by the rocket, nor a muzzle flash by whoever fired.
//
// Quake II's and III's maps aren't baked, so what of a surface's light is a
// lamp's isn't known, only worked out.  Their compilers' lamps (maplight.h)
// that light what moves take the slots, with the same cubes, and only what's
// in the way of them is drawn: off the light that's there (gl_shader.c).
// Quake III's sun likewise.
//
// Their dynamic lights are as Quake's: the same few lights with the same cubes, whichever game's
// gameplay lit them, drawn on Quake II's surfaces by the world shader and on
// Quake III's by its own (gl_quake3.c).  Models take each light by how much
// of it gets to them past the world (R_FlashSeen), on any map.
//
// Where it can, the map's lights' cubes are kept as layers of two cube-map
// arrays, one of the static world's cubes (a layer for each the cache
// keeps) and one of the moving things' (a layer for each slot, and with
// every light live, one for each of MOVING_EXTRA more), so the
// shader can draw its lights in a loop (gl_shader.c).
//
// The bake's sun works the same way with one map looking down its
// direction over the area around the view: the moving things each frame,
// the static world without its sky (sunlight comes through that) drawn
// again only when the view moves to another cell.  It's drawn while a
// leaf with sky is in the view's PVS, and comes and goes at once as one
// enters it or leaves it.
//
// With cube-map arrays the world shader can draw every map light live
// instead (r_livelights): each light that reaches a surface drawn, from a
// table of them all and a list of each surface's lights, with a cube of
// the static world drawn for every light once the bake is in, as fine as
// the slots' (all of them in one texture).  So none waits for one, and a
// light's static shadows stay the same wherever they're seen from.
// Lights beyond the slots can get cubes of what moves too, in the moving
// array's layers after the slots', drawn only in the faces that hold a
// moving thing and face the view.  A light that's off, or out of the view,
// is left out of the lists sent and does no work.  The bake then keeps the
// light that bounces, the sky's and the sun's: the lights' own share of it
// is built beside each lightmap (gl_rsurf.c) and taken out in one.

#include <SDL.h>
#include "quakedef.h"
#include "q2native.h"
#include "gl_q3model.h"

extern cvar_t	r_enhancedlighting;
cvar_t	r_dynshadows = {"r_dynshadows", "1", true};		// 0 off, 1 on, 2 finer
cvar_t	r_shadowlights = {"r_shadowlights", SHADOW_SLOTS == 2 ? "2" : "8", true};
cvar_t	r_flashshadows = {"r_flashshadows", "1", true};	// Quake's dynamic lights with shadows
cvar_t	r_livelights = {"r_livelights", "1", true};		// every map light drawn live, the bake keeping the light that bounces

#undef	min
#undef	max
#undef	bound
#define	min(a,b)			((a) < (b) ? (a) : (b))
#define	max(a,b)			((a) > (b) ? (a) : (b))
#define	bound(lo,x,hi)		((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#define	VectorSet(v,x,y,z)	((v)[0]=(x),(v)[1]=(y),(v)[2]=(z))
#define	VectorNegate(a,b)	((b)[0]=-(a)[0],(b)[1]=-(a)[1],(b)[2]=-(a)[2])

#define	SHADOW_CACHE	24			// static cubes kept
#define	SHADOW_CLEAR	60000.0f	// nothing seen (half floats reach 65504)
#define	MAX_CHOICE		4096		// lights weighed, as many as the bake makes
#define	MAX_CASTERS		256
#define	FADE_RATE		1.5f		// of strength a second: a slot's sharper shadows on the world come and go gently
#define	SHADOW_HOLD		1.5			// seconds a light chosen stays, so the choice doesn't flicker
#define	LIVE_CUBE		256			// a live light's cube's faces, texels a side, if the atlas holds them all
#define	LIVE_ATLAS		16384		// the atlas's width and height, at most
#define	MOVING_ACTIVE	8			// live lights beyond the slots
#define	MOVING_EXTRA	(MOVING_ACTIVE + 2)	// room to overlap fading shadows
#define	MOVING_LAYERS	(SHADOW_SLOTS + MOVING_EXTRA)	// in the array of them

static PFNGLGENFRAMEBUFFERSPROC			qglGenFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC			qglBindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC	qglFramebufferTexture2D;
static PFNGLGENRENDERBUFFERSPROC		qglGenRenderbuffers;
static PFNGLBINDRENDERBUFFERPROC		qglBindRenderbuffer;
static PFNGLRENDERBUFFERSTORAGEPROC		qglRenderbufferStorage;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC	qglFramebufferRenderbuffer;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC	qglCheckFramebufferStatus;
static PFNGLCOPYIMAGESUBDATAPROC qglCopyImageSubData;
static PFNGLFRAMEBUFFERTEXTURELAYERPROC	qglFramebufferTextureLayer;
static PFNGLTEXIMAGE3DPROC				qglTexImage3D;

static qboolean	shadow_ok;
static GLuint	fbo;

// a depth buffer for each size of cube face drawn: the lights' cubes and
// the flashes' smaller ones sharing one, the driver would give it new
// storage twice a frame whenever something flashed, and wait on the GPU to
// do it, which cost more than all their drawing
#define	DEPTH_SIZES		4		// a light's cube, a flash's and the atlas's, at either r_dynshadows, are four at most
static struct
{
	GLuint	rb;
	int		size;
} depthbuffers[DEPTH_SIZES];

typedef struct
{
	int		light;			// -1: free
	GLuint	tex;			// in the cube-map array, its layer is its place in the cache
	int		size;
	int		used;			// r_framecount
	int		animframe;		// -1 unless the cube contains animated fences
} shcache_t;

static shcache_t	cache[SHADOW_CACHE];
static GLuint		staticarray, movingarray;	// in cube-map arrays: the cache's cubes, the slots'
static int			arraysize;
static int			fenceframe;

typedef struct
{
	int				light;		// -1: none
	float			strength;	// fades in and out
	qboolean		wanted;
	double			chosen;		// realtime it was last chosen
	GLuint			dyntex;
	int				dynsize;
	qboolean		facefilled[6];	// something drawn in that face last time
	shcache_t		*stat;
	elightinfo_t	info;
} shslot_t;

static shslot_t		slots[SHADOW_SLOTS];

// every light live: a cube of what moves for a light beyond the slots,
// while something moves in its reach
typedef struct
{
	int				light;			// -1: none
	qboolean		wanted;			// keep drawing until the shadow has faded
	qboolean		facefilled[6];	// something drawn in that face last time
} shextra_t;

static shextra_t	extras[MOVING_EXTRA];

typedef enum {CAST_ENTITY, CAST_BODY} castkind_t;

typedef struct
{
	castkind_t	kind;
	entity_t	*e;			// an entity's
	int			body;		// a body's (Rag_DrawCaster)
	vec3_t		center;
	float		radius;
	qboolean	unseen;		// the player in the first person
	qboolean	movingbrush, inview;
	vec3_t		halfsize;
	qboolean	moving;		// it moved between the server's last two updates
} caster_t;

// A light with something moving in its reach counts this much more: the
// shadows of platforms, doors and monsters as they go are worth showing.
// A liquid's glow counts more again, for what moves over it.
#define	MOVING_WEIGHT	8.0f
#define	LIQUID_WEIGHT	4.0f

// The player's body, unseen in the first person, casts no shadow from a
// light nearer than this: beside a lamp it would black out half the room
// behind a silhouette nobody can see
#define	UNSEEN_NEAREST	192

// Key by map light so a change of shadow layer keeps the same transition.
static struct
{
	double time;
	int frame;
	float amount;
} brushcover[MAX_CHOICE];

static caster_t		casters[MAX_CASTERS];
static int			numcasters;
static int			reached[MAX_CASTERS];	// of those, the ones one light reaches, in their order (ReachCasters)
static byte			reachfaces[MAX_CASTERS];	// and the faces of its cube each reaches into
static int			numreached;

static int			*lightleaf;		// each light's leaf, for the view's PVS
static int			numlightleafs;

// the sun
#define	SUN_EXTENT		3072		// units across its map
#define	SUN_CELL		513			// its static map moves in steps this big
static GLuint		sunstatic, sundynamic, sundepth;
static int			sunsize, sundepthsize;
static float		sunstrength;			// fades in and out
#define	SUN_FOREIGN	(2.0f / 400)		// Quake III's, as it's for its lightmaps, for the air: one of strength 100 as Quake's by a bright sky
static qboolean		sunon;
static vec3_t		sundir, suncolor, sunu, sunv, suneye;
static float		sunfar;
static float		suncell[2];
static qboolean		sunstaticok;
static int			sunanimframe;
static byte			*leafsky;		// leaves with sky: sunlight can reach what's in view

// each slot light's share of the bake: two textures beside each lightmap
// block, a channel per slot, four to a texture, and their copies here
static GLuint		layertex[2][LIGHTMAP_BLOCKS];
static float		*layerdata[2][LIGHTMAP_BLOCKS];	// RGBA per texel
static int			layerlo[LIGHTMAP_BLOCKS], layerhi[LIGHTMAP_BLOCKS];	// rows to send
static GLuint		layerzero, sunlayerzero;					// blocks no slot light reaches
static int			layerlight[SHADOW_SLOTS];	// whose share each channel holds, -1 none
static int			layerbake;					// the bake they're from

// the sun's share of the bake, likewise, made once for each bake
static GLuint		sunlayertex[LIGHTMAP_BLOCKS];
static int			sunlayerbake = -1;

static float		viewinv[16];	// this frame's view, back into the world

// every map light drawn live: a row each in the table the world shader reads
static int			*liverow;		// per light: its row in the table, -1 left to the bake
static int			numliverow;
static int			*rowlight;		// per row: the light
static elightinfo_t	*rowinfo;
static float		*rowdata;		// the table as sent: four vec4 a row
static int			numrows;
static int			*listrun;		// per world surface: its lights' start in the list, and how many
static int			*listdata;		// the surfaces' lights, as rows
static int			*listreach;		// and each one's place in its surface's reach (gl_enhance.c)
static byte			*listlayer;		// and which of its surface's styles it's in
static byte			*surfstyles;	// per world surface: its live lights' styles, LIVE_STYLES, 255 none
static int			numlisted;
static GLuint		cubeatlas, cubescratch;
static int			cubeacross;		// cubes to a row of the atlas
static int			cubesize;		// their faces' texels a side
static int			cubeanimframe;
static byte			*rowanimated;
static int			livebake = -1;	// the bake they're from
static float		livems;			// how long the cubes took to draw
static int			maxtexsize;		// across a texture
static qboolean		livewas;		// drawn live last frame
qboolean			r_livedirect;	// drawn live this frame
static byte			*rowon;			// per row: lit now, and its reach in the view's frustum
static int			*rowseen;		// per row: r_framecount it last lit a surface drawn
static int			*rowmoving;		// per row: its cube of what moves, layer + 1, 0 none (this frame's)
static int			*framelist;		// the surfaces' lists this frame, the lights that are off or out of view left out
static int			*framerun;		// per world surface: its list's start in that (-1 the whole list), how many, the frame
static int			framelisted;	// of framelist used
static int			liveframe;		// a frame's lists (R_ShadowView)
static int			livesent, livecut;	// lights in the lists drawn this frame, and left out
static int			movingdrawn;	// faces of what moves drawn this frame

static void LiveFree (void);

// dynamic lights
typedef struct
{
	int		index;			// cl_dlights, -1: none
	GLuint	tex;
	int		size;
} flashslot_t;

// Track the light independently of the cube used to draw it. Rockets
// renew their entity key each frame. Unkeyed explosions keep a fixed die time.
typedef struct
{
	int key;
	float die, strength;
	qboolean active, wanted;
} flashhistory_t;

static flashhistory_t flashhistory[MAX_DLIGHTS];
static double flashtime;
static flashslot_t	flashes[FLASH_SLOTS];
static int			numflashslots;		// as many as the texture units allow
int					r_flashshadowmask;

/*
=============================================================================

SETUP

=============================================================================
*/

// the lights drawn with shadows now
static void R_ShadowInfo_f (void)
{
	shslot_t	*sl;
	ereach_t	*re;
	vec3_t		d;
	int			i, r, inview, moving;

	for (i=0, sl=slots ; i<SHADOW_SLOTS ; i++, sl++)
	{
		if (sl->light < 0)
		{
			Con_Printf ("%i: none\n", i);
			continue;
		}
		VectorSubtract (sl->info.origin, r_refdef.vieworg, d);
		Con_Printf ("%i: light %i, %.0f away, r%.0f, style %i, strength %.2f, %i surfaces%s\n", i, sl->light,
			Length (d), sl->info.radius, sl->info.style, sl->strength, E_Active () ? E_LightReach (sl->light, &re) : 0,
			sl->stat ? "" : ", no cube");
	}
	Con_Printf ("sun: strength %.2f\n", sunstrength);
	if (!r_livedirect)
	{
		Con_Printf ("live: off\n");
		return;
	}
	Con_Printf ("live: %i of %i lights, %i listed, cubes %i a side, %i to a row, %.0f MB, drawn in %.0f ms\n",
		numrows, numliverow, numlisted, cubesize, cubeacross,
		cubeacross * 3.0 * cubesize * ((numrows + cubeacross - 1) / cubeacross) * 2 * cubesize * 2 / 1048576, livems);

	// those in view: lighting a surface drawn last frame
	for (r=0, inview=moving=0 ; r<numrows ; r++)
	{
		if (r_framecount - rowseen[r] > 1)
			continue;
		inview++;
		VectorSubtract (rowinfo[r].origin, r_refdef.vieworg, d);
		if (rowmoving[r])
			moving++;
		Con_Printf ("  light %i, %.0f away, r%.0f, style %i, shadow %.3f%s%s\n", rowlight[r], Length (d),
			rowinfo[r].radius, rowinfo[r].style, rowdata[16*r+14], rowon[r] ? "" : ", off",
			!rowmoving[r] ? "" : rowmoving[r] <= SHADOW_SLOTS ? ", what moves (the slot's)" : ", what moves (its own)");
	}
	Con_Printf ("live in view: %i, %i with cubes of what moves\n", inview, moving);
	Con_Printf ("live this frame: %i lights in the lists drawn, %i left out (off or out of view); "
		"%i faces of what moves drawn\n", livesent, livecut, movingdrawn);
}

void R_ShadowInit (void)
{
	int		i;

	Cvar_RegisterVariable (&r_dynshadows);
	Cvar_RegisterVariable (&r_shadowlights);
	Cvar_RegisterVariable (&r_flashshadows);
	Cvar_RegisterVariable (&r_livelights);
	Cmd_AddCommand ("r_shadowinfo", R_ShadowInfo_f);

	qglGenFramebuffers = SDL_GL_GetProcAddress ("glGenFramebuffers");
	qglBindFramebuffer = SDL_GL_GetProcAddress ("glBindFramebuffer");
	qglFramebufferTexture2D = SDL_GL_GetProcAddress ("glFramebufferTexture2D");
	qglGenRenderbuffers = SDL_GL_GetProcAddress ("glGenRenderbuffers");
	qglBindRenderbuffer = SDL_GL_GetProcAddress ("glBindRenderbuffer");
	qglRenderbufferStorage = SDL_GL_GetProcAddress ("glRenderbufferStorage");
	qglFramebufferRenderbuffer = SDL_GL_GetProcAddress ("glFramebufferRenderbuffer");
	qglCheckFramebufferStatus = SDL_GL_GetProcAddress ("glCheckFramebufferStatus");
	qglFramebufferTextureLayer = SDL_GL_GetProcAddress ("glFramebufferTextureLayer");
	qglTexImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
	qglCopyImageSubData = NULL;
	if (atof (gl_version) >= 4.3 || SDL_GL_ExtensionSupported ("GL_ARB_copy_image"))
		qglCopyImageSubData = SDL_GL_GetProcAddress ("glCopyImageSubData");
	// the float and red-green textures are core from OpenGL 3.0, and the
	// extension list can't be trusted to name them (see GL_Init)
	shadow_ok = qglGenFramebuffers && qglBindFramebuffer && qglFramebufferTexture2D && qglGenRenderbuffers
		&& qglBindRenderbuffer && qglRenderbufferStorage && qglFramebufferRenderbuffer && qglCheckFramebufferStatus
		&& (atoi (gl_version) >= 3
		|| (strstr (gl_extensions, "GL_ARB_texture_rg") && strstr (gl_extensions, "GL_ARB_texture_float")));
	if (!shadow_ok)
	{
		Con_Printf ("No shadows of moving things: framebuffers or float textures missing\n");
		return;
	}
	qglGenFramebuffers (1, &fbo);
	memset (depthbuffers, 0, sizeof(depthbuffers));		// made as they're needed
	qglGenRenderbuffers (1, &sundepth);
	{
		GLint	units = 0;

		glGetIntegerv (GL_MAX_TEXTURE_IMAGE_UNITS, &units);
		numflashslots = bound (0, units - FLASH_UNIT, FLASH_SLOTS);
		if (units <= RELIEF_UNIT)
		{
			Con_Printf ("No shadows of moving things: %i texture units, %i wanted\n", units, RELIEF_UNIT + 1);
			shadow_ok = false;
			return;
		}
	}
	{
		float	zero[4] = {0, 0, 0, 0};

		layerzero = texture_extension_number++;		// as GLQuake names all its textures
		glBindTexture (GL_TEXTURE_2D, layerzero);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, zero);
		// Match SunLayers even for indoor blocks. Changing sampler format
		// on first seeing sky can trigger a new world shader variant.
		sunlayerzero = texture_extension_number++;
		glBindTexture (GL_TEXTURE_2D, sunlayerzero);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, zero);
		glBindTexture (GL_TEXTURE_2D, 0);
		currenttexture = -1;		// GL_Bind's notion of what's bound
	}
	for (i=0 ; i<SHADOW_SLOTS ; i++)
		layerlight[i] = -1;
	for (i=0 ; i<FLASH_SLOTS ; i++)
		flashes[i].index = -1;

	for (i=0 ; i<SHADOW_CACHE ; i++)
		cache[i].light = -1;
	for (i=0 ; i<SHADOW_SLOTS ; i++)
		slots[i].light = -1;
	for (i=0 ; i<MOVING_EXTRA ; i++)
		extras[i].light = -1;
}

void R_ShadowNewMap (void)
{
	model_t		*m = cl.worldmodel;
	elightinfo_t	li;
	mleaf_t		*leaf;
	int			i, k;

	memset (brushcover, 0, sizeof(brushcover));
	// A rebake can occur after flash selection. Leave this frame's
	// strengths intact and start fresh at the next selection.
	for (i=0 ; i<MAX_DLIGHTS ; i++)
		flashhistory[i].active = false;
	for (i=0 ; i<SHADOW_CACHE ; i++)
		cache[i].light = -1;
	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		slots[i].light = -1;
		slots[i].strength = 0;
		slots[i].stat = NULL;
		layerlight[i] = -1;
	}
	for (i=0 ; i<MOVING_EXTRA ; i++)
		extras[i].light = -1;
	sunstaticok = false;
	sunstrength = 0;
	LiveFree ();

	// the lightmap blocks hold another map's now
	for (i=0 ; i<LIGHTMAP_BLOCKS ; i++)
	{
		for (k=0 ; k<2 ; k++)
		{
			free (layerdata[k][i]);
			layerdata[k][i] = NULL;
			if (layertex[k][i])
				glDeleteTextures (1, &layertex[k][i]);
			layertex[k][i] = 0;
		}
		layerlo[i] = LIGHTMAP_SIZE;		// no rows waiting
		layerhi[i] = 0;
		if (sunlayertex[i])
			glDeleteTextures (1, &sunlayertex[i]);
		sunlayertex[i] = 0;
	}
	layerbake = E_BakeCount ();
	sunlayerbake = -1;

	// leaves with sky, once
	free (leafsky);
	leafsky = NULL;
	if (m)
	{
		msurface_t	**mark;
		int			j;

		leafsky = calloc (m->numleafs + 1, 1);
		for (i=1 ; i<=m->numleafs ; i++)
			for (j=0, mark=m->leafs[i].firstmarksurface ; j<m->leafs[i].nummarksurfaces ; j++, mark++)
				if ((*mark)->flags & SURF_DRAWSKY)
				{
					leafsky[i] = 1;
					break;
				}
		R_Quake3SkyLeafs (leafsky);
	}

	// each light's leaf, once
	free (lightleaf);
	lightleaf = NULL;
	numlightleafs = E_NumLights ();
	if (!numlightleafs || !m)
		return;
	lightleaf = malloc (numlightleafs * sizeof(int));
	for (i=0 ; i<numlightleafs ; i++)
	{
		E_LightInfo (i, &li);
		leaf = Mod_PointInLeaf (li.origin, m);
		lightleaf[i] = leaf->contents == CONTENTS_SOLID ? -1 : leaf - m->leafs - 1;
	}
}

// the cube-map arrays at this size, made again (and so emptied) if they
// were another
static void CubeArrays (int size)
{
	GLuint	*tex;
	int		i, layers;

	if (arraysize == size)
		return;
	for (i=0 ; i<2 ; i++)
	{
		tex = i ? &movingarray : &staticarray;
		layers = i ? MOVING_LAYERS : SHADOW_CACHE;
		if (*tex)
			glDeleteTextures (1, tex);
		*tex = texture_extension_number++;		// as GLQuake names all its textures
		glBindTexture (GL_TEXTURE_CUBE_MAP_ARRAY, *tex);
		glTexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
		qglTexImage3D (GL_TEXTURE_CUBE_MAP_ARRAY, 0, GL_R16F, size, size, layers * 6, 0, GL_RED, GL_FLOAT, NULL);
		glBindTexture (GL_TEXTURE_CUBE_MAP_ARRAY, 0);
	}
	arraysize = size;
	for (i=0 ; i<SHADOW_CACHE ; i++)
	{
		cache[i].light = -1;
		cache[i].tex = staticarray;
		cache[i].size = size;
	}
	for (i=0 ; i<SHADOW_SLOTS*6 ; i++)
		slots[i/6].facefilled[i%6] = true;		// not cleared yet
	for (i=0 ; i<MOVING_EXTRA*6 ; i++)
		extras[i/6].facefilled[i%6] = true;
}

static GLuint NewCube (int size)
{
	GLuint	tex;
	int		face;

	tex = texture_extension_number++;		// as GLQuake names all its textures
	glBindTexture (GL_TEXTURE_CUBE_MAP, tex);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	for (face=0 ; face<6 ; face++)
		glTexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_R16F, size, size, 0, GL_RED, GL_FLOAT, NULL);
	glBindTexture (GL_TEXTURE_CUBE_MAP, 0);
	return tex;
}

/*
=============================================================================

DRAWING A CUBE

=============================================================================
*/

// each face looks down an axis, with the up GL's cube maps expect
static const float	facedir[6][3] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
static const float	faceup[6][3] = {{0,-1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}, {0,-1,0}, {0,-1,0}};

static void ViewMatrix (const float *forward, const float *up, vec3_t origin)
{
	float	m[16];
	vec3_t	f, s, u;

	VectorCopy (forward, f);
	CrossProduct (f, (float *)up, s);
	CrossProduct (s, f, u);
	m[0] = s[0];	m[4] = s[1];	m[8] = s[2];	m[12] = -DotProduct (s, origin);
	m[1] = u[0];	m[5] = u[1];	m[9] = u[2];	m[13] = -DotProduct (u, origin);
	m[2] = -f[0];	m[6] = -f[1];	m[10] = -f[2];	m[14] = DotProduct (f, origin);
	m[3] = 0;		m[7] = 0;		m[11] = 0;		m[15] = 1;
	glMatrixMode (GL_MODELVIEW);
	glLoadMatrixf (m);
}

static void FaceMatrix (int face, vec3_t origin)
{
	ViewMatrix (facedir[face], faceup[face], origin);
}

void R_CubeFace (int face, vec3_t origin)
{
	FaceMatrix (face, origin);
}

// whether a caster (centre relative to the light) reaches into a cube face
static qboolean InFace (int face, vec3_t c, caster_t *caster)
{
	int		k = face >> 1, j, n;
	float	s = (face & 1) ? -1 : 1, reach = caster->radius * 1.4143f;

	// A platform's sphere can reach almost every face. Its box has
	// support halfsize[k] + halfsize[j] on each diagonal side plane.
	// Keep the sphere for animated models whose poses can change.
	if (caster->kind == CAST_ENTITY && caster->e->model->type == mod_brush)
	{
		float farthest = s * c[k] + caster->halfsize[k] + 1;
		if (farthest < 0)
			return false;
		for (n=1 ; n<3 ; n++)
		{
			j = (k + n) % 3;
			if (fabsf (c[j]) > farthest + caster->halfsize[j] + 1)
				return false;
		}
		return true;
	}

	for (n=1 ; n<3 ; n++)
	{
		j = (k + n) % 3;
		if (s * c[k] - c[j] < -reach || s * c[k] + c[j] < -reach)
			return false;
	}
	return true;
}

// the casters a light's cube can hold, but whose light it is by its key, and the faces
// each is in: found once for the light, not again for each face
static void ReachCasters (vec3_t origin, float radius, int key)
{
	caster_t	*c;
	vec3_t		d;
	int			i, face, faces;
	float		dist;

	numreached = 0;
	for (i=0, c=casters ; i<numcasters ; i++, c++)
	{
		if (key && c->e && ((key > 0 && key < MAX_EDICTS && c->e == &cl_entities[key]) || CL_Q2NLit (key, c->e)))
			continue;
		VectorSubtract (c->center, origin, d);
		dist = Length (d);
		if ((c->unseen && dist < UNSEEN_NEAREST) || dist > radius + c->radius)
			continue;
		for (face=0, faces=0 ; face<6 ; face++)
			if (InFace (face, d, c))
				faces |= 1 << face;
		if (!faces)
			continue;
		reached[numreached] = i;
		reachfaces[numreached++] = faces;
	}
}

// whether any caster reached is in a face
static qboolean FaceHasCasters (int face)
{
	int		i;

	for (i=0 ; i<numreached ; i++)
		if (reachfaces[i] & (1 << face))
			return true;
	return false;
}

static void DrawEntityCaster (entity_t *e)
{
	float alpha = ENTALPHA_DECODE (e->alpha);

	if (e->model->type == mod_brush)
		R_DrawBrushCaster (e);
	else
	{
		if (alpha < 1)
			GLSL_SetShadowCutout (false, alpha);
		if (e->model->type == mod_quake3)
			R_Q3DrawCaster (e);
		else
			R_DrawAliasCaster (e);
		if (alpha < 1)
			GLSL_SetShadowCutout (false, 1);
	}
}

// the casters reached that are in a face, in their order
static void DrawCasters (int face, vec3_t origin, float radius)
{
	caster_t	*c;
	int			i;

	for (i=0 ; i<numreached ; i++)
	{
		if (!(reachfaces[i] & (1 << face)))
			continue;
		c = &casters[reached[i]];
		if (c->kind == CAST_BODY)
			Rag_DrawCaster (c->body);
		else
			DrawEntityCaster (c->e);
	}
}

// the framebuffer's depth: a buffer of this size, kept for it
static void AttachDepth (int size)
{
	int		i;

	for (i=0 ; i<DEPTH_SIZES-1 ; i++)
		if (depthbuffers[i].size == size || !depthbuffers[i].size)
			break;		// else the last, given this size
	if (!depthbuffers[i].rb)
		qglGenRenderbuffers (1, &depthbuffers[i].rb);
	if (depthbuffers[i].size != size)
	{
		qglBindRenderbuffer (GL_RENDERBUFFER, depthbuffers[i].rb);
		qglRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);
		qglBindRenderbuffer (GL_RENDERBUFFER, 0);
		depthbuffers[i].size = size;
	}
	qglFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthbuffers[i].rb);
}

// a face of a cube to draw into: of a cube-map array's layer, or of a
// cube of its own (layer -1)
static void AttachFace (GLuint tex, int layer, int face)
{
	if (layer >= 0)
		qglFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0, layer * 6 + face);
	else
		qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, tex, 0);
}

// whether any of a cube face, as far as the light reaches, is in the view's
// frustum: the pyramid out to radius along its axis, its point and its
// four far corners, not all behind one of the frustum's planes
static qboolean FaceInView (int face, vec3_t origin, float radius)
{
	vec3_t	pts[5], s, u;
	int		i, k, j;

	CrossProduct ((float *)facedir[face], (float *)faceup[face], s);
	VectorCopy (faceup[face], u);
	VectorCopy (origin, pts[0]);
	for (i=0 ; i<4 ; i++)
		for (k=0 ; k<3 ; k++)
			pts[i+1][k] = origin[k] + radius * (facedir[face][k] + (i & 1 ? s[k] : -s[k]) + (i & 2 ? u[k] : -u[k]));
	for (k=0 ; k<4 ; k++)
	{
		for (j=0 ; j<5 ; j++)
			if (DotProduct (pts[j], frustum[k].normal) - frustum[k].dist >= 0)
				break;
		if (j == 5)
			return false;
	}
	return true;
}

// a cube drawn: the static world's (world), or what moves in its faces
// (filled says what was drawn in each last time, and is kept), in only the
// faces in the mask, the rest cleared if they held something
static qboolean DrawCube (GLuint tex, int layer, int size, vec3_t origin, float radius, qboolean world, qboolean *filled,
	int faces)
{
	int		face;
	qboolean	any, animated = false;

	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	AttachDepth (size);
	glViewport (0, 0, size, size);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glFrustum (-1, 1, -1, 1, 1, radius + 64);

	numreached = 0;
	if (!world && faces)
		ReachCasters (origin, radius, 0);
	for (face=0 ; face<6 ; face++)
	{
		// a face with nothing moving in it, empty already, is left alone
		any = world || ((faces & (1 << face)) && FaceHasCasters (face));
		if (!any && filled && !filled[face])
			continue;
		AttachFace (tex, layer, face);
		if (qglCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			Con_Printf ("No shadows of moving things: the framebuffer isn't complete\n");
			shadow_ok = false;
			break;
		}
		glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		if (filled)
			filled[face] = any;
		if (!any)
			continue;
		if (!world)
			movingdrawn++;
		FaceMatrix (face, origin);
		if (world)
			animated |= R_DrawWorldCaster (origin, radius, false);
		else
			DrawCasters (face, origin, radius);
	}
	return animated;
}

/*
=============================================================================

THE FRAME

=============================================================================
*/

static qboolean CasterMoving (entity_t *e)
{
	return e && (!VectorCompare (e->msg_origins[0], e->msg_origins[1])
		|| !VectorCompare (e->msg_angles[0], e->msg_angles[1]));
}

static void InitCaster (caster_t *c, entity_t *e, int body, qboolean unseen, vec3_t mins, vec3_t maxs)
{
	vec3_t d;

	c->kind = body < 0 ? CAST_ENTITY : CAST_BODY;
	c->e = e;
	c->body = body;
	c->unseen = unseen;
	c->moving = CasterMoving (e);
	VectorAdd (mins, maxs, c->center);
	VectorScale (c->center, 0.5f, c->center);
	VectorSubtract (maxs, c->center, d);
	c->radius = Length (d);
	VectorCopy (d, c->halfsize);
	c->movingbrush = c->kind == CAST_ENTITY && c->moving && e->model->name[0] == '*';
	c->inview = c->movingbrush && !R_CullBox (mins, maxs);
}

// Reuse the moving shadow list for the caustic pass. Only the closest
// few submerged silhouettes matter, and no extra shadow maps are drawn.
int R_WaterCasters (float spheres[WATER_CASTERS][4])
{
	float score[WATER_CASTERS], distance, radius;
	int count = 0, i, j, slot;
	vec3_t delta, p;

	if (!shadow_ok || !ENHANCED (r_dynshadows) || !E_Active () || envmap)
		return 0;
	for (i=0 ; i<numcasters ; i++)
	{
		caster_t *c = &casters[i];

		if (c->radius < 6 || c->radius > 140)
			continue;
		VectorSubtract (c->center, r_origin, delta);
		distance = DotProduct (delta, delta);
		if (distance > 768 * 768)
			continue;
		slot = count;
		if (count == WATER_CASTERS)
		{
			for (slot=0, j=1 ; j<count ; j++)
				if (score[j] > score[slot])
					slot = j;
			if (score[slot] <= distance)
				continue;
		}
		radius = c->radius * 0.57f;
		VectorCopy (c->center, p);
		if (R_LiquidMedium (Mod_PointInLeaf (p, cl.worldmodel)->contents) != CONTENTS_WATER)
		{
			p[2] -= radius;
			if (R_LiquidMedium (Mod_PointInLeaf (p, cl.worldmodel)->contents) != CONTENTS_WATER)
				continue;
			radius *= 0.75f;
		}
		score[slot] = distance;
		VectorCopy (p, spheres[slot]);
		spheres[slot][3] = radius;
		if (count < WATER_CASTERS)
			count++;
	}
	return count;
}

/*
================
GatherCasters

What moves and is drawn this frame: models, brush entities, the bodies,
and the player, who casts a shadow even when not seen
================
*/
static void GatherCasters (void)
{
	entity_t	*e;
	model_t		*m;
	vec3_t		mins, maxs;
	int			i, n, slot;
	int			model = MAX_CASTERS, brush = MAX_CASTERS;

	numcasters = 0;
	for (i=0 ; i<=cl_numvisedicts ; i++)
	{
		if (i < cl_numvisedicts)
			e = cl_visedicts[i];
		else if (!chase_active.value && !v_frozenbody && CL_ViewBody () > 0 && CL_ViewBody () < MAX_EDICTS)
			e = &cl_entities[CL_ViewBody ()];
		else
			break;
		m = e->model;
		if (!m)
			continue;
		if (e->alpha == ENTALPHA_ZERO)
			continue;
		if (e->q2draw & (Q2DRAW_SHELL | Q2DRAW_FULLBRIGHT))
			continue;		// light itself, as a blast's fire is
		if (m->type == mod_alias)
		{
			if (Rag_HidesEntity (Rag_NumberOf (e)))
				continue;
			if (!strncmp (m->name, "progs/flame", 11) || !strncmp (m->name, "progs/bolt", 10)
				|| !strcmp (m->name, "progs/beam.mdl"))
				continue;		// fire and lightning cast no shadow
			VectorAdd (e->origin, m->mins, mins);
			VectorAdd (e->origin, m->maxs, maxs);
		}
		else if (m->type == mod_quake3)
		{	// one of Quake III's
			if (Rag_HidesEntity (Rag_NumberOf (e)) || !R_Q3CasterBounds (e, mins, maxs))
				continue;
		}
		else if (m->type == mod_brush && m != cl.worldmodel)
		{
			if (e->angles[0] || e->angles[1] || e->angles[2])
			{
				VectorSet (mins, e->origin[0] - m->radius, e->origin[1] - m->radius, e->origin[2] - m->radius);
				VectorSet (maxs, e->origin[0] + m->radius, e->origin[1] + m->radius, e->origin[2] + m->radius);
			}
			else
			{
				VectorAdd (e->origin, m->mins, mins);
				VectorAdd (e->origin, m->maxs, maxs);
			}
		}
		else
			continue;
		if (numcasters < MAX_CASTERS)
			slot = numcasters++;
		else
		{
			// Keep doors and lifts even between moves. Replace ordinary
			// models first, then stationary brushes only for moving ones.
			// Each search walks the list backwards at most once per frame.
			if (m->type != mod_brush || m->name[0] != '*')
				continue;
			while (model && casters[model-1].e->model->type == mod_brush)
				model--;
			if (model)
				slot = --model;
			else
			{
				if (!CasterMoving (e))
					continue;
				while (brush && casters[brush-1].movingbrush)
					brush--;
				if (!brush)
					break;
				slot = --brush;
			}
		}
		InitCaster (&casters[slot], e, -1, i == cl_numvisedicts, mins, maxs);
	}

	// the bodies, the living on their rigs among them, each on its own; the
	// living still move as their entities do
	for (i=0 ; numcasters < MAX_CASTERS && Rag_CasterBounds (i, mins, maxs, &n) ; i++)
	{
		if (mins[0] > maxs[0])
			continue;
		e = q2n_active ? CL_Q2NShown (n) : n > 0 && n < MAX_EDICTS ? &cl_entities[n] : NULL;
		InitCaster (&casters[numcasters++], e, i, false, mins, maxs);
	}
}

/*
================
ChooseLights

The lights that matter most to the view and to what moves near it.  Most
are chosen for nearness alone: what a light lights around the view, more
the nearer and the farther it reaches, so the lights about the view stay
drawn per pixel as things move, and a light changes from the bake's
softer shadows to its own only at a distance.  The last few
(MOVER_SLOTS) also count what's near them: each caster standing in a
light's reach adds the light it gets, more the nearer the view it
stands, and each thing that moves counts far more, toward one light only:
the one nearest it for its reach, whose shadow of it changes most and
lands on what that light lights (a platform's over a lava pool, not a
lamp's across the room).  A liquid's glow counts more again for what
moves over it.  A light's own brightness
counts, by its strongest colour so a red one isn't slighted, not its
flicker this frame; and a light already chosen counts half again more, so
the choice holds still.
================
*/
#define	MOVER_SLOTS		2			// of the lights chosen, those what moves can claim

static float rowfade[MAX_CHOICE], brushweight[MAX_CHOICE];

// the best by score not chosen already, until there are upto
static int PickBest (float *score, int nl, int upto, int *chosen, int n)
{
	int		i, k, best;

	while (n < upto)
	{
		for (i=0, best=-1 ; i<nl ; i++)
		{
			if (score[i] <= 0 || (best >= 0 && score[i] <= score[best]))
				continue;
			for (k=0 ; k<n && chosen[k] != i ; k++)
				;
			if (k == n)
				best = i;
		}
		if (best < 0)
			break;
		chosen[n++] = best;
	}
	return n;
}

static int ChooseLights (int *chosen, int want)
{
	static float		weight[MAX_CHOICE];		// brightness, < 0: not a candidate
	static float		bonus[MAX_CHOICE];		// for what moves near it
	static float		nearness[MAX_CHOICE], full[MAX_CHOICE];
	static elightinfo_t	info[MAX_CHOICE];
	elightinfo_t	*li;
	byte	*vis;
	float	s, d, x, w, best;
	vec3_t	delta;
	int		i, j, k, n, nl, near;
	caster_t	*c;

	nl = min (min (E_NumLights (), numlightleafs), MAX_CHOICE);
	vis = Mod_LeafPVS (r_viewleaf, cl.worldmodel);
	for (i=0, li=info ; i<nl ; i++, li++)
	{
		weight[i] = -1;
		if (lightleaf[i] < 0 || !(vis[lightleaf[i] >> 3] & (1 << (lightleaf[i] & 7))))
			continue;
		E_LightInfo (i, li);
		if (li->style >= 32 && li->style < 64 && enh_stylescale[li->style] <= 0)
			continue;		// a switchable light, switched off (flickers dip to nothing too)
		weight[i] = max (max (li->color[0], li->color[1]), li->color[2]);
		for (k=0 ; k<SHADOW_SLOTS ; k++)
			if (slots[k].light == i && slots[k].wanted)
				weight[i] *= 1.5f;
	}

	// what moves, each toward the light nearest it for its reach
	for (i=0 ; i<nl ; i++)
		bonus[i] = 0;
	for (j=0, c=casters ; j<numcasters ; j++, c++)
	{
		if (!c->moving || c->unseen)
			continue;
		near = -1;
		best = 1;
		for (i=0, li=info ; i<nl ; i++, li++)
		{
			if (weight[i] < 0)
				continue;
			VectorSubtract (c->center, li->origin, delta);
			d = Length (delta);
			if (d - c->radius >= li->radius || d / li->radius >= best)
				continue;
			best = d / li->radius;
			near = i;
		}
		if (near < 0)
			continue;
		li = &info[near];
		VectorSubtract (c->center, r_origin, delta);
		w = 1.0f + Length (delta) / 300.0f;
		w = MOVING_WEIGHT / (w * w);
		if (li->liquid)
			w *= LIQUID_WEIGHT;
		x = min (best, 1);
		bonus[near] += weight[near] * powf (1 - x * x, li->exponent) * w;
	}

	for (i=0, li=info ; i<nl ; i++, li++)
	{
		nearness[i] = full[i] = -1;
		if (weight[i] < 0)
			continue;
		VectorSubtract (li->origin, r_origin, delta);
		d = Length (delta);
		x = 1 + max (0, d - li->radius) / 128.0f;
		s = weight[i] * (li->radius / 300.0f) * (1 - 0.5f * min (d / li->radius, 1)) / (x * x);
		nearness[i] = s;
		s += bonus[i];
		for (j=0, c=casters ; j<numcasters ; j++, c++)
		{
			if (c->moving)
				continue;		// counted above
			VectorSubtract (c->center, li->origin, delta);
			if (c->unseen && Length (delta) < UNSEEN_NEAREST)
				continue;
			d = Length (delta) - c->radius;
			if (d >= li->radius)
				continue;
			x = max (d, 0) / li->radius;
			VectorSubtract (c->center, r_origin, delta);
			w = 1.0f + Length (delta) / 300.0f;
			s += weight[i] * powf (1 - x * x, li->exponent) / (w * w);
		}
		full[i] = s;
	}

	// the nearest, which stay put as things move about; then the rest, for
	// what moves near them as well
	n = PickBest (nearness, nl, max (want - MOVER_SLOTS, (want + 1) / 2), chosen, 0);
	return PickBest (full, nl, want, chosen, n);
}

// a light's cube of the static world, at this size: the cache's, or drawn
// now in a free one, else the one used longest ago
static shcache_t *StaticCube (int light, int size, elightinfo_t *li)
{
	shcache_t	*c, *oldest = NULL;
	int			i;

	for (i=0, c=cache ; i<SHADOW_CACHE ; i++, c++)
		if (c->light == light && c->size == size)
		{
			if (c->animframe < 0 || c->animframe == fenceframe)
			{
				c->used = r_framecount;
				return c;
			}
			oldest = c;
			break;
		}
	if (!oldest)
		for (i=0, c=cache ; i<SHADOW_CACHE ; i++, c++)
		{
			if (c->light < 0)
			{
				oldest = c;
				break;
			}
			if (!oldest || c->used < oldest->used)
				oldest = c;
		}
	if (!gl_cubearrays)
	{
		if (oldest->tex && oldest->size != size)
		{
			glDeleteTextures (1, &oldest->tex);
			oldest->tex = 0;
		}
		if (!oldest->tex)
			oldest->tex = NewCube (size);
	}
	oldest->size = size;
	oldest->light = light;
	oldest->used = r_framecount;
	// At matching resolution the live atlas already has the same six
	// R16F faces, including this frame's animated fences. Copy them when
	// a light enters a slot instead of drawing the whole world again.
	if (r_livedirect && qglCopyImageSubData && size == cubesize && R_ShadowLive (light))
	{
		int row = liverow[light];
		int x = (row % cubeacross) * 3 * size;
		int y = (row / cubeacross) * 2 * size;

		for (i=0 ; i<6 ; i++)
			qglCopyImageSubData (cubeatlas, GL_TEXTURE_2D, 0, x + (i % 3) * size, y + (i / 3) * size, 0,
				staticarray, GL_TEXTURE_CUBE_MAP_ARRAY, 0, 0, 0, (oldest - cache) * 6 + i, size, size, 1);
		oldest->animframe = rowanimated[row] ? fenceframe : -1;
		return oldest;
	}
	oldest->animframe = DrawCube (oldest->tex, gl_cubearrays ? oldest - cache : -1,
		size, li->origin, li->radius, true, NULL, 63) ? fenceframe : -1;
	return oldest;
}

/*
=============================================================================

THE BAKE'S SHARE

=============================================================================
*/

// one light's share into a channel, or out of it
static void LayerChannel (int k, int light, qboolean set)
{
	ereach_t	*r;
	msurface_t	*surf;
	float		*row, **data = layerdata[k >> 2];
	int			n, i, s, t, smax, tmax, b;

	k &= 3;
	n = E_LightReach (light, &r);
	for (i=0 ; i<n ; i++, r++)
	{
		surf = r->surf;
		b = surf->lightmaptexturenum;
		if (b < 0 || b >= LIGHTMAP_BLOCKS)
			continue;
		if (!data[b])
		{
			if (!set)
				continue;
			data[b] = calloc (LIGHTMAP_SIZE * LIGHTMAP_SIZE * 4, sizeof(float));
			if (!data[b])
				continue;
		}
		smax = (surf->extents[0] >> 4) + 1;
		tmax = (surf->extents[1] >> 4) + 1;
		for (t=0 ; t<tmax ; t++)
		{
			row = data[b] + ((surf->light_t + t) * LIGHTMAP_SIZE + surf->light_s) * 4 + k;
			for (s=0 ; s<smax ; s++)
				row[s*4] = set ? r->share[t*smax + s] : 0;
		}
		layerlo[b] = min (layerlo[b], surf->light_t);
		layerhi[b] = max (layerhi[b], surf->light_t + tmax);
	}
}

static void SetLayer (int k, int light)
{
	if (layerlight[k] == light)
		return;
	if (layerlight[k] >= 0)
		LayerChannel (k, layerlight[k], false);
	LayerChannel (k, light, true);
	layerlight[k] = light;
}

// the rows changed since last time, to the textures
static void SendLayers (void)
{
	int		b, k;

	for (b=0 ; b<LIGHTMAP_BLOCKS ; b++)
	{
		if (layerhi[b] <= layerlo[b])
			continue;
		for (k=0 ; k<2 ; k++)
		{
			if (!layerdata[k][b])
				continue;
			if (!layertex[k][b])
			{
				layertex[k][b] = texture_extension_number++;
				glBindTexture (GL_TEXTURE_2D, layertex[k][b]);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, LIGHTMAP_SIZE, LIGHTMAP_SIZE, 0, GL_RGBA, GL_FLOAT, layerdata[k][b]);
			}
			else
			{
				glBindTexture (GL_TEXTURE_2D, layertex[k][b]);
				glTexSubImage2D (GL_TEXTURE_2D, 0, 0, layerlo[b], LIGHTMAP_SIZE, layerhi[b] - layerlo[b],
					GL_RGBA, GL_FLOAT, layerdata[k][b] + layerlo[b] * LIGHTMAP_SIZE * 4);
			}
		}
		glBindTexture (GL_TEXTURE_2D, 0);
		currenttexture = -1;		// GL_Bind's notion of what's bound
		layerlo[b] = LIGHTMAP_SIZE;
		layerhi[b] = 0;
	}
}

// for the world shader: the texture beside a lightmap block
GLuint R_ShadowLayer (int which, int block)
{
	if (block < 0 || block >= LIGHTMAP_BLOCKS || !layertex[which][block])
		return layerzero;
	return layertex[which][block];
}

// the sun's share of the bake beside each lightmap block, for the bake now
static void SunLayers (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	static float	share[MAX_LIGHTMAP_SAMPLES];
	float		*data[LIGHTMAP_BLOCKS], *row;
	int			i, b, s, t, smax, tmax;

	sunlayerbake = E_BakeCount ();
	memset (data, 0, sizeof(data));
	for (i=0, surf=m->surfaces ; i<m->numsurfaces ; i++, surf++)
	{
		b = surf->lightmaptexturenum;
		if (b < 0 || b >= LIGHTMAP_BLOCKS || !E_SunShare (surf, share))
			continue;
		if (!data[b])
			data[b] = calloc (LIGHTMAP_SIZE * LIGHTMAP_SIZE, sizeof(float));
		if (!data[b])
			continue;
		smax = (surf->extents[0] >> 4) + 1;
		tmax = (surf->extents[1] >> 4) + 1;
		for (t=0 ; t<tmax ; t++)
		{
			row = data[b] + (surf->light_t + t) * LIGHTMAP_SIZE + surf->light_s;
			for (s=0 ; s<smax ; s++)
				row[s] = share[t*smax + s];
		}
	}
	for (b=0 ; b<LIGHTMAP_BLOCKS ; b++)
	{
		if (!data[b])
			continue;
		if (!sunlayertex[b])
			sunlayertex[b] = texture_extension_number++;
		glBindTexture (GL_TEXTURE_2D, sunlayertex[b]);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_R16F, LIGHTMAP_SIZE, LIGHTMAP_SIZE, 0, GL_RED, GL_FLOAT, data[b]);
		free (data[b]);
	}
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;		// GL_Bind's notion of what's bound
}

GLuint R_ShadowSunLayer (int block)
{
	if (block < 0 || block >= LIGHTMAP_BLOCKS || !sunlayertex[block])
		return sunlayerzero;
	return sunlayertex[block];
}

/*
=============================================================================

EVERY LIGHT LIVE

=============================================================================
*/

// whether a light is drawn live: one the bake keeps isn't
qboolean R_ShadowLive (int light)
{
	return liverow && light >= 0 && light < numliverow && liverow[light] >= 0;
}

static void LiveFree (void)
{
	int		i;

	free (liverow);
	free (rowlight);
	free (rowinfo);
	free (rowdata);
	free (listrun);
	free (listdata);
	free (listreach);
	free (listlayer);
	free (surfstyles);
	free (rowon);
	free (rowseen);
	free (rowmoving);
	free (rowanimated);
	free (framelist);
	free (framerun);
	liverow = rowlight = listrun = listdata = listreach = NULL;
	listlayer = surfstyles = rowon = rowanimated = NULL;
	rowseen = rowmoving = framelist = framerun = NULL;
	rowinfo = NULL;
	rowdata = NULL;
	numliverow = numrows = numlisted = 0;
	if (cubeatlas)
		glDeleteTextures (1, &cubeatlas);
	if (cubescratch)
		glDeleteTextures (1, &cubescratch);
	cubeatlas = cubescratch = 0;
	livebake = -1;
	cubesize = 0;
	livewas = false;
}

static float	*livescore;		// for LiveOrder

// the brightest and widest first
static int LiveOrder (const void *a, const void *b)
{
	float	d = livescore[*(const int *)b] - livescore[*(const int *)a];

	return d > 0 ? 1 : d < 0 ? -1 : *(const int *)a - *(const int *)b;
}

// a light's cube in the atlas: each face drawn, then copied to its place,
// three across and two down from the light's corner
static void DrawAtlasCube (int r, int size)
{
	int		face, x, y;
	qboolean animated = false;

	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	AttachDepth (size);
	qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, cubescratch, 0);
	if (qglCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("No shadows of moving things: the framebuffer isn't complete\n");
		shadow_ok = false;
		return;
	}
	glViewport (0, 0, size, size);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glFrustum (-1, 1, -1, 1, 1, rowinfo[r].radius + 64);
	x = (r % cubeacross) * 3 * size;
	y = (r / cubeacross) * 2 * size;
	for (face=0 ; face<6 ; face++)
	{
		glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		FaceMatrix (face, rowinfo[r].origin);
		animated |= R_DrawWorldCaster (rowinfo[r].origin, rowinfo[r].radius, false);
		glBindTexture (GL_TEXTURE_2D, cubeatlas);
		currenttexture = -1;
		glCopyTexSubImage2D (GL_TEXTURE_2D, 0, x + (face % 3) * size, y + (face / 3) * size, 0, 0, size, size);
	}
	rowanimated[r] = animated;
}

/*
================
LiveSetup

For the bake now: which lights are drawn live (every one, unless there are
more than the world shader's table or the atlas of cubes holds, when the
dimmest and smallest are left to the bake), each world surface's list of
them (as many as the shader takes, LIVE_PER_SURFACE, in as many as
LIVE_STYLES styles: any more stay in that surface's bake), and each one's
cube, drawn now.  What's left to the bake is chosen by the map alone,
never by where it's seen from.

The cubes are kept as one 2D texture, each light's six faces three across
and two down, the shader finding the face from the direction, as the
hardware does in a cube: a cube-map array of hundreds of cubes, bound for
the world, cost some drivers milliseconds a frame (Mesa's for Intel looks
over every layer of a bound texture at each change of textures).  They're
LIVE_CUBE a side, as fine as the slots' cubes, or half that and half
again where the atlas wouldn't hold every light: 256 a side, 21 to a row
of an atlas 16,384 across, so 672 lights, at 0.75 MB each
================
*/
static void LiveSetup (void)
{
	model_t		*m = cl.worldmodel;
	int			nl = E_NumLights (), i, j, l, n, r, *lights, *styles, *order, rows, side, size;
	byte		*have;
	elightinfo_t	li;
	double		start = Sys_FloatTime ();

	LiveFree ();
	livebake = E_BakeCount ();
	if (!nl || !m)
		return;
	side = min (maxtexsize, LIVE_ATLAS);
	for (size=LIVE_CUBE ; size > 64 && (side / (3 * size)) * (side / (2 * size)) < min (nl, GLSL_LiveRows ()) ; size /= 2)
		;
	cubesize = size;
	cubeacross = side / (3 * size);
	liverow = malloc (nl * sizeof(int));
	order = malloc (nl * sizeof(int));
	livescore = malloc (nl * sizeof(float));
	if (!liverow || !order || !livescore)
	{
		free (order);
		free (livescore);
		LiveFree ();
		return;
	}
	numliverow = nl;
	for (i=0 ; i<nl ; i++)
	{
		E_LightInfo (i, &li);
		order[i] = i;
		livescore[i] = li.radius * max (max (li.color[0], li.color[1]), li.color[2]);
		liverow[i] = -1;
	}
	rows = min (min (nl, cubeacross * (side / (2 * size))), GLSL_LiveRows ());
	cubeacross = max (1, min (cubeacross, rows));		// no wider than it needs
	if (rows < nl)
	{
		qsort (order, nl, sizeof(int), LiveOrder);
		Con_DPrintf ("%i lights, %i drawn live: the rest are left to the bake\n", nl, rows);
	}
	for (i=0 ; i<rows ; i++)
		liverow[order[i]] = 0;
	free (order);
	free (livescore);
	livescore = NULL;

	rowlight = malloc (rows * sizeof(int));
	rowinfo = malloc (rows * sizeof(elightinfo_t));
	rowdata = calloc (rows * 16, sizeof(float));
	listrun = calloc (m->numsurfaces * 2, sizeof(int));
	rowon = calloc (rows, 1);
	rowseen = malloc (rows * sizeof(int));
	rowmoving = calloc (rows, sizeof(int));
	rowanimated = malloc (rows);
	framerun = calloc (m->numsurfaces * 3, sizeof(int));
	if (!rowlight || !rowinfo || !rowdata || !listrun || !rowon || !rowseen || !rowmoving || !rowanimated || !framerun)
	{
		LiveFree ();
		return;
	}
	for (i=0 ; i<rows ; i++)
		rowseen[i] = -1000;
	liveframe = 1;		// past every surface's in framerun
	for (i=0, r=0 ; i<nl ; i++)
		if (liverow[i] >= 0)
		{
			liverow[i] = r;
			rowlight[r] = i;
			E_LightInfo (i, &rowinfo[r]);
			r++;
		}
	numrows = rows;
	memset (rowfade, 0, sizeof(rowfade));
	memset (brushweight, 0, sizeof(brushweight));

	// each world surface's lights, a run of rows, as many as the shader
	// takes, in as many styles as their light in the bake is kept apart in
	// (gl_rsurf.c); counted first, at most
	for (i=0, numlisted=0 ; i<m->numsurfaces ; i++)
		for (j=0, n=E_SurfaceReach (m->surfaces + i, &lights, &styles), r=0 ; j<n && r<LIVE_PER_SURFACE ; j++)
			if (liverow[lights[j]] >= 0)
			{
				numlisted++;
				r++;
			}
	listdata = malloc ((numlisted + 3) * sizeof(int));		// sent four at a time (gl_shader.c)
	listreach = malloc (max (numlisted, 1) * sizeof(int));
	listlayer = malloc (max (numlisted, 1));
	surfstyles = malloc (m->numsurfaces * LIVE_STYLES);
	framelist = calloc (numlisted + 3, sizeof(int));
	if (!listdata || !listreach || !listlayer || !surfstyles || !framelist)
	{
		LiveFree ();
		return;
	}
	memset (surfstyles, 255, m->numsurfaces * LIVE_STYLES);
	for (i=0, numlisted=0 ; i<m->numsurfaces ; i++)
	{
		listrun[i*2] = numlisted;
		have = surfstyles + i*LIVE_STYLES;
		for (j=0, n=E_SurfaceReach (m->surfaces + i, &lights, &styles) ; j<n && numlisted-listrun[i*2]<LIVE_PER_SURFACE ; j++)
		{
			if (liverow[lights[j]] < 0)
				continue;
			for (l=0 ; l<LIVE_STYLES && have[l] != 255 && have[l] != styles[j] ; l++)
				;
			if (l == LIVE_STYLES)
				continue;		// a style too many: left in the bake
			have[l] = styles[j];
			listdata[numlisted] = liverow[lights[j]];
			listreach[numlisted] = j;
			listlayer[numlisted] = l;
			numlisted++;
		}
		listrun[i*2+1] = numlisted - listrun[i*2];
	}

	// every one's cube, each face drawn into a texture of its own and
	// copied into its place in the atlas
	n = (numrows + cubeacross - 1) / cubeacross;
	cubeatlas = texture_extension_number++;		// as GLQuake names all its textures
	glBindTexture (GL_TEXTURE_2D, cubeatlas);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_R16F, cubeacross * 3 * size, n * 2 * size, 0, GL_RED, GL_FLOAT, NULL);
	cubescratch = texture_extension_number++;
	glBindTexture (GL_TEXTURE_2D, cubescratch);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_R16F, size, size, 0, GL_RED, GL_FLOAT, NULL);
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;	// fence casters bind their textures through GL_Bind
	for (r=0 ; r<numrows && shadow_ok ; r++)
		DrawAtlasCube (r, size);
	cubeanimframe = fenceframe;
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;		// GL_Bind's notion of what's bound
	glFinish ();
	livems = (Sys_FloatTime () - start) * 1000;
	Con_DPrintf ("%i lights drawn live, %i listed, cubes %i a side: %.0f ms\n", numrows, numlisted, size, livems);
}

/*
================
R_ShadowLiveList

A world surface's live lights this frame, as rows of the table, and how
many; and the styles they're in, LIVE_STYLES of them, 255 none.  The
lights that are off now, or whose reach is out of the view's frustum, are
left out (LiveOn), so the shader passes none of them by at each pixel;
what's left is worked out once a frame for each surface drawn, and the
lights in it are marked as lighting something in view
================
*/
int R_ShadowLiveList (msurface_t *surf, int **list, byte **styles)
{
	model_t	*m = cl.worldmodel;
	int		i, j, k, n, *src, *dst, *run;

	if (!r_livedirect || !listrun || !m || surf < m->surfaces || surf >= m->surfaces + m->numsurfaces)
		return 0;
	i = surf - m->surfaces;
	*styles = surfstyles + i*LIVE_STYLES;
	src = listdata + listrun[i*2];
	n = listrun[i*2+1];
	run = framerun + i*3;
	if (run[2] != liveframe)
	{
		run[2] = liveframe;
		for (j=0 ; j<n && rowon[src[j]] ; j++)
			rowseen[src[j]] = r_framecount;
		if (j == n)
		{
			run[0] = -1;		// the whole list
			run[1] = n;
		}
		else
		{
			dst = framelist + framelisted;
			for (k=0 ; k<j ; k++)
				dst[k] = src[k];
			for ( ; j<n ; j++)
				if (rowon[src[j]])
				{
					rowseen[src[j]] = r_framecount;
					dst[k++] = src[j];
				}
			run[0] = framelisted;
			run[1] = k;
			framelisted += k;
		}
		livesent += run[1];
		livecut += n - run[1];
	}
	*list = run[0] < 0 ? src : framelist + run[0];
	return run[1];
}

// The direct atlas still holds the styles baked at the original position.
// Replace their contribution even if the brush has moved into darkness.
// Select replacements at the current face, keeping the strongest falloffs
// when more lights reach it than the shader can take.
int R_ShadowBrushLights (msurface_t *surf, vec3_t center, vec3_t normal, int *list, byte **styles)
{
	float scores[LIVE_PER_SURFACE], reach, dist2, score;
	int r, n = 0, j;
	vec3_t delta;
	elightinfo_t *li;

	*styles = surfstyles + (surf - cl.worldmodel->surfaces) * LIVE_STYLES;
	for (r=0, li=rowinfo ; r<numrows ; r++, li++)
	{
		if (!rowon[r])
			continue;
		VectorSubtract (li->origin, center, delta);
		reach = li->radius + surf->lightreach;
		dist2 = DotProduct (delta, delta);
		if (dist2 >= reach * reach || DotProduct (delta, normal) < -12)
			continue;
		score = dist2 / (reach * reach);
		if (n == LIVE_PER_SURFACE && score >= scores[n-1])
			continue;
		if (n < LIVE_PER_SURFACE)
			n++;
		for (j=n-1 ; j>0 && scores[j-1] > score ; j--)
		{
			scores[j] = scores[j-1];
			list[j] = list[j-1];
		}
		scores[j] = score;
		list[j] = r;
	}
	for (j=0 ; j<n ; j++)
		rowseen[list[j]] = r_framecount;
	livesent += n;
	return n;
}

// the same, for their light in the bake (gl_rsurf.c): each one's place in
// its surface's reach, and which of the surface's styles it's in
int R_ShadowLiveDirect (msurface_t *surf, int **reach, byte **layer)
{
	model_t	*m = cl.worldmodel;
	int		i;

	if (!listrun || !m || surf < m->surfaces || surf >= m->surfaces + m->numsurfaces)
		return 0;
	i = surf - m->surfaces;
	*reach = listreach + listrun[i*2];
	*layer = listlayer + listrun[i*2];
	return listrun[i*2+1];
}

// A cube drawn from a point inside a closing door changes on every
// face at once. Estimate the gap to solid using the brush BSP, pruning
// branches outside the source. A hollow frame must leave its opening lit.
static float BrushGap (mnode_t *node, vec3_t p, float limit)
{
	float d, nearGap, farGap;
	int side;

	if (node->contents < 0)
		return node->contents == CONTENTS_SOLID ? 0 : limit;
	d = DotProduct (node->plane->normal, p) - node->plane->dist;
	side = d < 0;
	d = fabsf (d);
	nearGap = BrushGap (node->children[side], p, limit);
	if (d >= nearGap)
		return nearGap;
	farGap = BrushGap (node->children[!side], p, nearGap);
	return max (d, farGap);
}

// The cube shadows individual rays until a brush reaches the emitter.
// Fade the entire source only over its radius, reaching full cover at
// the cube near plane where the closest surfaces start getting clipped.
static float BrushCover (int light, vec3_t origin)
{
	float reach = bound (0, r_shadowsourceradius.value, 32);
	float gap = reach + 1, x;
	int i, j;
	vec3_t p, temp, forward, right, up;
	entity_t *e;
	model_t *m;

	if (reach <= 0)
		return 0;
	for (i=0 ; i<numcasters && gap > 0 ; i++)
	{
		e = casters[i].e;
		if (!e || e->model->type != mod_brush || e->model->name[0] != '*'
			|| ENTALPHA_DECODE (e->alpha) < 1)
			continue;
		m = e->model;
		VectorSubtract (origin, e->origin, p);
		if (!VectorCompare (e->angles, vec3_origin))
		{
			AngleVectors (e->angles, forward, right, up);
			VectorCopy (p, temp);
			p[0] = DotProduct (temp, forward);
			p[1] = -DotProduct (temp, right);
			p[2] = DotProduct (temp, up);
		}
		for (j=0 ; j<3 ; j++)
			if (p[j] < m->mins[j] - gap || p[j] > m->maxs[j] + gap)
				break;
		if (j < 3 || m->hulls[0].firstclipnode < 0)
			continue;
		for (j=0 ; j<m->nummodelsurfaces ; j++)
			if (m->surfaces[m->firstmodelsurface+j].texinfo->texture->fence)
				break;
		if (j == m->nummodelsurfaces)
			gap = BrushGap (m->nodes + m->hulls[0].firstclipnode, p, gap);
	}
	x = 1 - max (0, gap - 1) / reach;
	x = x * x * (3 - 2*x);
	// A lift can clear the source in two frames. Limit only the return
	// of light. Growing from a 1% floor keeps the first step small and
	// reaches full brightness in log(101)/24 seconds, independent of FPS.
	if (light >= 0 && light < MAX_CHOICE)
	{
		double dt = cl.time - brushcover[light].time;
		if (brushcover[light].frame >= r_framecount - 1 && dt >= 0 && dt < 0.2
			&& x < brushcover[light].amount)
		{
			float visible = 1 - brushcover[light].amount;
			visible = (visible + 0.01f) * expf (dt * 24) - 0.01f;
			x = fmaxf (x, 1 - visible);
		}
		brushcover[light].amount = x;
		brushcover[light].time = cl.time;
		brushcover[light].frame = r_framecount;
	}
	return x;
}

// this frame's table: each light's colour now and its cube of what moves
// (its cube of the static world is its row of the atlas)
static void LiveTable (void)
{
	elightinfo_t	*li;
	float		*d, scale;
	int			r, k;

	for (r=0, li=rowinfo, d=rowdata ; r<numrows ; r++, li++, d+=16)
	{
		vec3_t color;
		E_CurrentLightColor (rowlight[r], color);
		scale = enh_stylescale[li->style];
		for (k=0 ; k<3 ; k++)
		{
			d[k] = li->origin[k];
			d[4+k] = color[k] * scale;
			d[8+k] = li->spot ? li->spotdir[k] : 0;
		}
		d[3] = li->radius;
		d[7] = li->exponent;
		d[11] = li->spot ? li->cosouter : -2;
		d[12] = li->cosinner;
		d[13] = rowmoving[r];
		// Fade the occlusion alone, keeping it across layer changes.
		d[14] = rowfade[r] * rowfade[r] * (3 - 2 * rowfade[r]);
		d[15] = rowmoving[r] ? BrushCover (rowlight[r], li->origin) : 0;
	}
}

// which lights are drawn this frame: lit now, and reaching into the view's
// frustum (a little past their radius, for the lightmap's samples just
// beyond it, filtered into what's in view).  A light whose style is off
// lights nothing, and one out of view lights nothing seen; neither does any
// work.
static void LiveOn (void)
{
	elightinfo_t	*li;
	int		r, k;
	float	reach;

	for (r=0, li=rowinfo ; r<numrows ; r++, li++)
	{
		rowon[r] = enh_stylescale[li->style] > 0
			&& li->color[0] + li->color[1] + li->color[2] > 0;
		reach = li->radius + 32;
		for (k=0 ; k<4 && rowon[r] ; k++)
			if (DotProduct (li->origin, frustum[k].normal) - frustum[k].dist < -reach)
				rowon[r] = false;
	}
}

// in view: lighting a surface drawn last frame
static qboolean RowInView (int r)
{
	return rowon[r] && r_framecount - rowseen[r] <= 2;
}

/*
================
LiveMoving

Keep a shadow through a change of layer. A departing slot can reserve
an extra layer while it still draws the cube. If there is no room, draw
the old cube until its occlusion reaches zero before reusing the layer.
================
*/
#define LIVE_FADE_RATE 4.0f

static void LiveMoving (int size, float dt)
{
	shextra_t	*ex;
	caster_t	*c;
	vec3_t		d;
	int			i, j, r, faces, k, n, picks[MOVING_ACTIVE];
	static float score[MAX_CHOICE];
	static int slot[MAX_CHOICE], extra[MAX_CHOICE];

	for (r=0 ; r<numrows ; r++)
	{
		rowmoving[r] = 0;
		slot[r] = extra[r] = -1;
		score[r] = 0;
	}
	for (i=0 ; i<SHADOW_SLOTS ; i++)
		if (slots[i].stat && R_ShadowLive (slots[i].light))
		{
			r = liverow[slots[i].light];
			slot[r] = i;
			for (k=0 ; k<6 ; k++)
				if (slots[i].facefilled[k])
					rowmoving[r] = i + 1;
		}

	for (i=0, ex=extras ; i<MOVING_EXTRA ; i++, ex++)
	{
		ex->wanted = false;
		if (!R_ShadowLive (ex->light))
		{
			ex->light = -1;
			continue;
		}
		r = liverow[ex->light];
		if (slot[r] >= 0 && slots[slot[r]].wanted)
			ex->light = -1;		// promoted, same light and strength
		else
			extra[r] = i;
	}

	// A light under a moving floor can be far from the camera and very
	// close to the floor. Rank it by that gap before the first surface
	// requests it. Keep the preference through short waypoint waits.
	for (r=0 ; r<numrows ; r++)
	{
		float reach = rowinfo[r].radius;
		qboolean touched = false, seen = RowInView (r);

		brushweight[r] = max (0, brushweight[r] - dt * 2);
		if (!rowon[r] || reach <= 0)
			continue;
		for (j=0, c=casters ; j<numcasters ; j++, c++)
		{
			if (c->unseen || (!seen && !c->inview) || (c->kind == CAST_ENTITY && !c->moving
				&& c->e->model->name[0] != '*'))
				continue;
			VectorSubtract (c->center, rowinfo[r].origin, d);
			if (DotProduct (d, d) >= (reach + c->radius) * (reach + c->radius))
				continue;
			touched = true;
			if (c->movingbrush)
			{
				float weight;
				for (k=0 ; k<3 ; k++)
					d[k] = max (0, fabsf (d[k]) - c->halfsize[k]);
				weight = 1 - Length (d) / reach;
				if (weight > brushweight[r])
					brushweight[r] = weight;
			}
		}
		if (!touched || (!seen && brushweight[r] <= 0) || (slot[r] >= 0 && slots[slot[r]].wanted))
			continue;
		VectorSubtract (rowinfo[r].origin, r_origin, d);
		score[r] = reach / max (Length (d), 1);
		score[r] += MOVING_WEIGHT * brushweight[r] * brushweight[r]
			* (rowinfo[r].liquid ? LIQUID_WEIGHT : 1);
		if (extra[r] >= 0 || slot[r] >= 0)
			score[r] *= 1.35f;
	}
	n = PickBest (score, numrows, MOVING_ACTIVE, picks, 0);

	// A layer that no longer lights anything in view needn't finish
	// fading before a newly visible platform can use it.
	for (i=0 ; i<MOVING_EXTRA ; i++)
	{
		if (extras[i].light < 0)
			continue;
		r = liverow[extras[i].light];
		if (RowInView (r))
			continue;
		for (j=0 ; j<n && picks[j] != r ; j++)
			;
		if (j == n)
		{
			extras[i].light = extra[r] = -1;
			rowfade[r] = 0;
		}
	}
	for (j=0 ; j<n ; j++)
	{
		r = picks[j];
		if (extra[r] < 0)
		{
			for (i=0 ; i<MOVING_EXTRA && extras[i].light >= 0 ; i++)
				;
			if (i == MOVING_EXTRA)
				continue;
			extra[r] = i;
			extras[i].light = rowlight[r];
		}
		extras[extra[r]].wanted = true;
	}
	for (r=0 ; r<numrows ; r++)
	{
		float *fade = rowfade + r;
		qboolean wanted = (slot[r] >= 0 && slots[slot[r]].wanted)
			|| (extra[r] >= 0 && extras[extra[r]].wanted);
		// No visible transition to hide on first sight. If already visible,
		// bring in a mover quickly but keep the gentle release on handoff.
		if (wanted && rowon[r] && r_framecount - rowseen[r] > 2)
			*fade = 1;
		else if (wanted && brushweight[r] > 0)
			*fade = min (1, *fade + dt * 16);
		else
			*fade = bound (0, *fade + (wanted ? dt : -dt) * LIVE_FADE_RATE, 1);
		if (extra[r] >= 0 && !wanted && *fade <= 0)
			extras[extra[r]].light = -1;
	}

	// drawn, in the faces in view
	for (i=0, ex=extras ; i<MOVING_EXTRA && shadow_ok ; i++, ex++)
	{
		if (ex->light < 0)
		{
			for (k=0 ; k<6 && !ex->facefilled[k] ; k++)
				;
			if (k < 6)		// emptied, ready for the next
				DrawCube (movingarray, SHADOW_SLOTS + i, size, r_origin, 1, false, ex->facefilled, 0);
			continue;
		}
		r = liverow[ex->light];
		if (slot[r] >= 0)
			continue;		// reserved, still drawn by the slot
		for (k=0, faces=0 ; k<6 ; k++)
			if (FaceInView (k, rowinfo[r].origin, rowinfo[r].radius))
				faces |= 1 << k;
		DrawCube (movingarray, SHADOW_SLOTS + i, size, rowinfo[r].origin, rowinfo[r].radius, false, ex->facefilled,
			faces);
		for (k=0 ; k<6 ; k++)
			if (ex->facefilled[k])
				rowmoving[r] = SHADOW_SLOTS + i + 1;
	}
}

/*
=============================================================================

THE SUN

=============================================================================
*/

static GLuint NewMap (int size)
{
	GLuint	tex;

	tex = texture_extension_number++;		// as GLQuake names all its textures
	glBindTexture (GL_TEXTURE_2D, tex);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_R32F, size, size, 0, GL_RED, GL_FLOAT, NULL);
	glBindTexture (GL_TEXTURE_2D, 0);
	currenttexture = -1;		// GL_Bind's notion of what's bound
	return tex;
}

static qboolean DrawSunMap (GLuint tex, qboolean world)
{
	caster_t	*c;
	vec3_t		d;
	float		half = SUN_EXTENT / 2;
	int			i;

	if (sundepthsize != sunsize)
	{
		qglBindRenderbuffer (GL_RENDERBUFFER, sundepth);
		qglRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sunsize, sunsize);
		qglBindRenderbuffer (GL_RENDERBUFFER, 0);
		sundepthsize = sunsize;
	}
	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	qglFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sundepth);
	qglFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (qglCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("No sun shadows: the framebuffer isn't complete\n");
		sunon = false;
		return false;
	}
	glViewport (0, 0, sunsize, sunsize);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glOrtho (-half, half, -half, half, 1, sunfar);
	VectorNegate (sundir, d);
	ViewMatrix (d, sunv, suneye);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	GLSL_UseShadowDistance (true);

	if (world)
		return R_DrawWorldRegion (sunu, sunv, suncell[0], suncell[1], half);
	for (i=0, c=casters ; i<numcasters ; i++, c++)
	{
		VectorSubtract (c->center, suneye, d);
		if (fabs (DotProduct (d, sunu)) > half + c->radius || fabs (DotProduct (d, sunv)) > half + c->radius)
			continue;
		if (c->kind == CAST_BODY)
			Rag_DrawCaster (c->body);
		else
			DrawEntityCaster (c->e);
	}
	return false;
}

/*
================
SunFrame

The sun's maps over the cell around the view
================
*/
static void SunFrame (void)
{
	vec3_t		up = {0, 0, 1}, side = {1, 0, 0}, corner, dir, color;
	float		cu, cv, h, hmin = 1e9, hmax = -1e9;
	int			size, i;
	model_t		*m = cl.worldmodel;

	if (E_Active ())
		sunon = E_SunInfo (dir, color);
	else
	{
		VectorCopy (m->light.sun, color);
		VectorCopy (m->light.sundir, dir);
		sunon = (r_shadowlights.value > 0 || ENHANCED (r_sunshafts) > 0) && (color[0] > 0 || color[1] > 0 || color[2] > 0);
	}

	// only when sky can be seen from here, across the liquids too when
	// they're seen through (as R_MarkLeaves has it), so the sun stays from
	// under the water
	if (sunon && leafsky)
	{
		static byte		vis[MAX_MAP_LEAFS/8];
		static mleaf_t	*visleaf;
		static model_t	*vismodel;
		static qboolean	visliquids;

		if (r_viewleaf != visleaf || m != vismodel || visliquids != (ENHANCED (r_liquids) != 0))
		{
			visleaf = r_viewleaf;
			vismodel = m;
			visliquids = ENHANCED (r_liquids) != 0;
			memcpy (vis, Mod_LeafPVS (r_viewleaf, m), (m->numleafs+7)>>3);
			if (visliquids)
				Mod_AddLiquidPVS (m, vis);
		}
		for (i=0 ; i<m->numleafs ; i++)
			if (leafsky[i+1] && (vis[i >> 3] & (1 << (i & 7))))
				break;
		if (i == m->numleafs)
			sunon = false;
	}
	// Keep both sun samplers complete even indoors. Switching from an
	// incomplete texture to R32F can make drivers compile another shader
	// variant on the first outdoor draw. Tiny maps suffice until then.
	if (!sunon && !sunstatic)
	{
		sunstatic = NewMap (1);
		sundynamic = NewMap (1);
	}
	sunstrength = sunon;
	if (!sunon)
		return;
	if (E_Active () && sunlayerbake != E_BakeCount ())
		SunLayers ();
	VectorCopy (color, suncolor);
	if (!VectorCompare (dir, sundir))
		sunstaticok = false;
	VectorCopy (dir, sundir);

	size = ENHANCED (r_dynshadows) >= 2 ? 2048 : 1024;
	if (size != sunsize)
	{
		if (sunstatic)
			glDeleteTextures (1, &sunstatic);
		if (sundynamic)
			glDeleteTextures (1, &sundynamic);
		sunsize = size;
		sunstatic = NewMap (size);
		sundynamic = NewMap (size);
		sunstaticok = false;
	}

	// axes across the sun, as the view matrix will make them
	CrossProduct (fabs (sundir[2]) < 0.99f ? up : side, sundir, sunu);
	VectorNormalize (sunu);
	CrossProduct (sundir, sunu, sunv);

	// above everything along the sun, over the cell around the view
	for (i=0 ; i<8 ; i++)
	{
		corner[0] = (i & 1) ? m->maxs[0] : m->mins[0];
		corner[1] = (i & 2) ? m->maxs[1] : m->mins[1];
		corner[2] = (i & 4) ? m->maxs[2] : m->mins[2];
		h = DotProduct (corner, sundir);
		hmin = min (hmin, h);
		hmax = max (hmax, h);
	}
	// A 513-unit step is exactly 171 or 342 texels. Keep the same
	// sampling grid across cells and avoid switching back on small
	// movements around a boundary.
	cu = DotProduct (r_origin, sunu);
	cv = DotProduct (r_origin, sunv);
	cu = sunstaticok && fabsf (cu - suncell[0]) < SUN_CELL * 0.55f
		? suncell[0] : floorf (cu / SUN_CELL + 0.5f) * SUN_CELL;
	cv = sunstaticok && fabsf (cv - suncell[1]) < SUN_CELL * 0.55f
		? suncell[1] : floorf (cv / SUN_CELL + 0.5f) * SUN_CELL;
	for (i=0 ; i<3 ; i++)
		suneye[i] = sunu[i] * cu + sunv[i] * cv + sundir[i] * (hmax + 64);
	sunfar = hmax - hmin + 128;

	if (!sunstaticok || cu != suncell[0] || cv != suncell[1] || (sunanimframe >= 0 && sunanimframe != fenceframe))
	{
		suncell[0] = cu;
		suncell[1] = cv;
		sunanimframe = DrawSunMap (sunstatic, true) ? fenceframe : -1;
		sunstaticok = true;
	}
	if (sunon)
		DrawSunMap (sundynamic, false);
}

/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

// enhanced lighting on a map that gl_enhance.c doesn't bake: Quake III's (gl_quake3bake.c does), or one of Quake II's that doesn't say what lit it
qboolean R_ForeignLit (void)
{
	return cl.worldmodel && cl.worldmodel->brushes && !E_Bakes () && ENHANCED (r_enhancedlighting);
}

// how bright they are there, for r_maplights: that's of light as it adds up,
// and there it's of light as it's shown.  1 is what the lightmaps give it
float R_ForeignScale (void)
{
	return cl.worldmodel && cl.worldmodel->brushes && ENHANCED (r_enhancedlighting) ? powf (fmaxf (r_maplights.value, 0) / 0.5f, 1 / 2.2f) : 1;
}

// the cube dynamic light i has this frame, and how strong its shadows are; 0 for none
GLuint R_FlashCube (int i, float *strength, float *size)
{
	int		k;

	for (k=0 ; k<numflashslots && shadow_ok ; k++)
		if (flashes[k].index == i && flashes[k].tex)
		{
			*strength = flashhistory[i].strength;
			*size = flashes[k].size;
			return flashes[k].tex;
		}
	*strength = 0;
	*size = 1;
	return 0;
}

/*
================
R_FlashSeen

How much of a dynamic light gets to a model at p past the world, by three
points up it.  All of it from a light inside a wall, as a gun's is when it's
held against one, and wherever flashes have no shadows
================
*/
#define	FLASH_POINTS	3
#define	FLASH_RISE		14

float R_FlashSeen (const dlight_t *dl, const vec3_t p)
{
	const cworld_t	*world = cl.worldmodel->brushes;
	hull_t		*hull = &cl.worldmodel->hulls[0];
	cquery_t	query;
	ctrace_t	found;
	trace_t		tr;
	vec3_t		from, to;
	int			i, seen = 0, tried = 0;

	if (!shadow_ok || !ENHANCED (r_dynshadows) || !ENHANCED (r_flashshadows) || !ENHANCED (r_enhancedlighting) || gl_flashblend.value)
		return 1;
	VectorCopy (dl->origin, from);
	for (i=0 ; i<FLASH_POINTS ; i++)
	{
		VectorCopy (p, to);
		to[2] += (i == 1 ? FLASH_RISE : i == 2 ? -FLASH_RISE : 0);
		if (Mod_PointInLeaf (to, cl.worldmodel)->contents == CONTENTS_SOLID)
			continue;
		tried++;
		if (world)
		{
			memset (&query, 0, sizeof(query));
			query.mask = Collide_Mask (Collide_Format (world), CLIP_SIGHT);
			VectorCopy (from, query.start);
			VectorCopy (to, query.end);
			if (!Collide_TraceWorld (world, &query, &found) || found.startsolid)
				return 1;
			seen += found.fraction == 1;
			continue;
		}
		memset (&tr, 0, sizeof(tr));
		tr.fraction = 1;
		tr.allsolid = true;
		VectorCopy (to, tr.endpos);
		SV_RecursiveHullCheck (hull, hull->firstclipnode, 0, 1, from, to, &tr);
		if (tr.startsolid || tr.allsolid)
			return 1;
		seen += tr.fraction == 1;
	}
	return tried ? (float)seen / tried : 1;
}

/*
================
R_ShadowChooseFlashes

Before Quake marks what its dynamic lights reach (R_PushDlights): the
nearest few, by how far they reach toward the view, go to the world
shader with shadows, and the lightmaps leave them out
================
*/
void R_ShadowChooseFlashes (void)
{
	dlight_t	*dl;
	flashhistory_t *h;
	vec3_t		d;
	float		score[FLASH_SLOTS], s, step;
	int			chosen[FLASH_SLOTS], i, k, n = 0;
	unsigned	continuing = 0;
	double		dt = cl.time - flashtime;

	flashtime = cl.time;
	r_flashshadowmask = 0;
	if (!shadow_ok || !ENHANCED (r_dynshadows) || !ENHANCED (r_flashshadows) || (!E_Active () && !R_ForeignLit ()) || gl_flashblend.value
		|| !numflashslots || !cl.worldmodel)
	{
		for (i=0 ; i<FLASH_SLOTS ; i++)
			flashes[i].index = -1;
		memset (flashhistory, 0, sizeof(flashhistory));
		return;
	}

	for (i=0, dl=cl_dlights, h=flashhistory ; i<MAX_DLIGHTS ; i++, dl++, h++)
	{
		qboolean keep = h->wanted;
		h->wanted = false;
		if (dl->die < cl.time || dl->radius <= 0)
		{
			h->active = false;
			continue;
		}
		if (h->active && dt >= 0 && dt <= 0.1 && h->key == dl->key && (dl->key || h->die == dl->die))
			continuing |= 1u << i;
		else
		{
			keep = false;
			h->strength = 0;
		}
		h->active = true;
		h->key = dl->key;
		h->die = dl->die;

		VectorSubtract (dl->origin, r_refdef.vieworg, d);
		s = dl->radius / (1 + max (0, Length (d) - dl->radius) / 256);
		if (keep)
			s *= 1.15f;	// avoid swapping shadows as similarly bright lights pass
		if (n < numflashslots || s > score[n-1])
		{
			k = n < numflashslots ? n++ : n - 1;
			while (k > 0 && score[k-1] < s)
			{
				score[k] = score[k-1];
				chosen[k] = chosen[k-1];
				k--;
			}
			score[k] = s;
			chosen[k] = i;
		}
	}
	for (i=0 ; i<n ; i++)
		flashhistory[chosen[i]].wanted = true;

	// Fade just the occlusion, keeping each light entirely in the shader
	// or entirely in the lightmap. Reuse the cube once its shadow is gone.
	step = bound (0, dt * 25, 1);
	for (k=0 ; k<numflashslots ; k++)
	{
		i = flashes[k].index;
		if (i < 0)
			continue;
		h = &flashhistory[i];
		if (!(continuing & (1u << i)))
			flashes[k].index = -1;
		else
		{
			if (!h->wanted)
				h->strength = max (0, h->strength - step);
			if (!h->wanted && !h->strength)
				flashes[k].index = -1;
			else
				r_flashshadowmask |= 1u << i;
		}
	}
	for (k=0 ; k<n ; k++)
	{
		int slot;
		i = chosen[k];
		h = &flashhistory[i];
		if (!(r_flashshadowmask & (1u << i)))
		{
			for (slot=0 ; slot<numflashslots && flashes[slot].index >= 0 ; slot++)
				;
			if (slot == numflashslots)
				continue;
			flashes[slot].index = i;
			r_flashshadowmask |= 1u << i;
		}
		// A new flash with a free cube starts fully shadowed.
		h->strength = (continuing & (1u << i)) ? min (1, h->strength + step) : 1;
	}
}

static void DrawFlashCube (flashslot_t *fs)
{
	dlight_t	*dl = &cl_dlights[fs->index];
	int			face, size = ENHANCED (r_dynshadows) >= 2 ? 256 : 128;

	if (fs->tex && fs->size != size)
	{
		glDeleteTextures (1, &fs->tex);
		fs->tex = 0;
	}
	if (!fs->tex)
	{
		fs->tex = NewCube (size);
		fs->size = size;
	}

	qglBindFramebuffer (GL_FRAMEBUFFER, fbo);
	AttachDepth (size);
	glViewport (0, 0, size, size);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glFrustum (-1, 1, -1, 1, 1, dl->radius + 64);
	GLSL_UseShadowDistance (false);
	ReachCasters (dl->origin, dl->radius, dl->key);		// what fires it casts none
	for (face=0 ; face<6 ; face++)
	{
		AttachFace (fs->tex, -1, face);
		glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		FaceMatrix (face, dl->origin);
		R_DrawWorldSphere (dl->origin, dl->radius);
		DrawCasters (face, dl->origin, dl->radius);
	}
}

// drawing distances into cubes, from here to EndCubes
static void BeginCubes (float *clear)
{
	glGetFloatv (GL_COLOR_CLEAR_VALUE, clear);
	glClearColor (SHADOW_CLEAR, 0, 0, 0);
	glDisable (GL_CULL_FACE);
	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glEnable (GL_DEPTH_TEST);
	glDepthMask (GL_TRUE);
	glDepthFunc (GL_LEQUAL);
	GL_DisableMultitexture ();
	GLSL_UseShadowDistance (false);
}

static void EndCubes (float *clear)
{
	qglBindFramebuffer (GL_FRAMEBUFFER, 0);
	GLSL_Disable ();
	glClearColor (clear[0], clear[1], clear[2], clear[3]);
}

static void DrawFlashCubes (void)
{
	int		i;

	for (i=0 ; i<numflashslots && shadow_ok ; i++)
		if (flashes[i].index >= 0)
			DrawFlashCube (&flashes[i]);
}

// lights already casting keep their slots, for a while after they're
// last chosen too; new ones take a free slot, or one that has faded out
static void TakeSlots (const int *chosen, int n)
{
	int		i, j;

	for (i=0 ; i<SHADOW_SLOTS ; i++)
		slots[i].wanted = slots[i].light >= 0 && realtime - slots[i].chosen < SHADOW_HOLD;
	for (j=0 ; j<n ; j++)
	{
		for (i=0 ; i<SHADOW_SLOTS ; i++)
			if (slots[i].light == chosen[j])
				break;
		if (i < SHADOW_SLOTS)
		{
			slots[i].wanted = true;
			slots[i].chosen = realtime;
			continue;
		}
		for (i=0 ; i<SHADOW_SLOTS ; i++)
			if (slots[i].light < 0)
				break;
		if (i == SHADOW_SLOTS)
			continue;		// waits for one to fade
		slots[i].light = chosen[j];
		slots[i].strength = 0;
		slots[i].wanted = true;
		slots[i].chosen = realtime;
		if (!E_Active ())
			continue;
		E_LightInfo (chosen[j], &slots[i].info);
		SetLayer (i, chosen[j]);
	}
}

// what the sun's shadows are drawn by
static void SunView (glsunshadow_t *sun)
{
	memset (sun, 0, sizeof(*sun));
	if (shadow_ok && sunon && sunstrength > 0 && sunstatic)
	{
		VectorCopy (suneye, sun->pos);
		sun->pos[3] = 1;
		VectorCopy (sundir, sun->dir);
		VectorCopy (sunu, sun->u);
		sun->u[3] = 1.0f / SUN_EXTENT;
		VectorCopy (sunv, sun->v);
		sun->v[3] = sunsize;
		VectorScale (suncolor, sunstrength, sun->color);
	}
	// sun->pos[3] gates lighting independently of the texture bindings.
	sun->statictex = sunstatic;
	sun->dynamictex = sundynamic;
}

/*
=============================================================================

THE LAMPS OF MAPS THAT AREN'T BAKED

=============================================================================
*/

#define	LAMP_FAINT		2.0f	// of 255: past where it gives a surface this much, it's left out
#define	LAMP_FARTHEST	2048.0f
#define	LAMP_EACH		3		// the most that any one thing's shadows are of
#define	LAMP_TRIED		10		// ...and that are looked for past walls, to find them
#define	LAMP_THINGS		1024	// whose lamps are kept: a power of two
#define	LAMP_PROBES		8
#define	LAMP_MOVED		16
#define	LAMP_LATE		2.0		// seconds till they're looked for again, for what's still
#define	LAMP_LOOKS		4		// things looked at a frame
#define	LAMP_FADE		4.0f	// of strength a second
#define	LAMP_SPREAD		32.0f	// a wide one's light is as if from this far to each side of its middle, at most
#define	LAMP_CASTERS	32

typedef struct
{
	uintptr_t	key;
	double		time;
	int			used;		// r_framecount
	vec3_t		at;
	int			num, lamps[LAMP_EACH];
	float		much[LAMP_EACH];
} thinglamps_t;

static thinglamps_t	things[LAMP_THINGS];
static float	*lampreach;			// how far each lights: 0 for one in a wall
static int		*lampleaf;
static float	*lampweight;
static int		numlampplaces, lampturn;
static unsigned	lampmap;

// what each slot's lamp has in its reach, for which surfaces its shadows can fall on
static struct
{
	int			num;			// -1: too many to say
	float		spheres[LAMP_CASTERS][4];
} slotcasters[SHADOW_SLOTS];

static qboolean LampPlaces (void)
{
	const maplight_t	*light = &cl.worldmodel->light;
	const maplamp_t		*lamp;
	unsigned	map = Collide_Serial (cl.worldmodel->brushes);
	mleaf_t		*leaf;
	vec3_t		p;
	float		most;
	int			i;

	if (lampreach && lampmap == map && numlampplaces == light->numlamps)
		return numlampplaces > 0;
	free (lampreach);
	free (lampleaf);
	free (lampweight);
	lampreach = calloc (light->numlamps + 1, sizeof(*lampreach));
	lampleaf = calloc (light->numlamps + 1, sizeof(*lampleaf));
	lampweight = calloc (light->numlamps + 1, sizeof(*lampweight));
	if (!lampreach || !lampleaf || !lampweight)
		Sys_Error ("LampPlaces: out of memory");
	memset (things, 0, sizeof(things));
	lampmap = map;
	numlampplaces = light->numlamps;
	for (i=0, lamp=light->lamps ; i<numlampplaces ; i++, lamp++)
	{
		VectorCopy (lamp->origin, p);
		leaf = Mod_PointInLeaf (p, cl.worldmodel);
		most = max (max (lamp->color[0], lamp->color[1]), lamp->color[2]);
		if (leaf->contents == CONTENTS_SOLID || !(most > 0))
			continue;
		lampleaf[i] = leaf - cl.worldmodel->leafs - 1;
		lampreach[i] = min (lamp->area > 0 ? sqrtf (most * lamp->area / LAMP_FAINT) : most, LAMP_FARTHEST);
	}
	return numlampplaces > 0;
}

static qboolean LampSees (const maplamp_t *lamp, const vec3_t p)
{
	const cworld_t	*brushes = cl.worldmodel->brushes;
	cquery_t	query;
	ctrace_t	tr;

	memset (&query, 0, sizeof(query));
	query.mask = Collide_Mask (Collide_Format (brushes), CLIP_SIGHT);
	VectorCopy (p, query.start);
	VectorCopy (lamp->origin, query.end);
	return Collide_TraceWorld (brushes, &query, &tr) && !tr.startsolid && tr.fraction == 1;
}

// the lamps that light a thing the most, past the walls
static void LampsOf (caster_t *c, thinglamps_t *t)
{
	const maplamp_t	*lamps = cl.worldmodel->light.lamps;
	struct {int lamp; float much;} best[LAMP_TRIED];
	byte	*pvs;
	vec3_t	p, way, color, d;
	float	much;
	int		i, k, num = 0;

	t->num = 0;
	VectorCopy (c->center, p);
	pvs = Mod_LeafPVS (Mod_PointInLeaf (p, cl.worldmodel), cl.worldmodel);
	for (i=0 ; i<numlampplaces ; i++)
	{
		if (!lampreach[i] || !(pvs[lampleaf[i] >> 3] & (1 << (lampleaf[i] & 7))))
			continue;
		VectorSubtract (lamps[i].origin, p, d);
		if (DotProduct (d, d) > lampreach[i] * lampreach[i])
			continue;
		MapLight_Lamp (&lamps[i], p, NULL, way, color);
		much = (color[0] + color[1] + color[2]) / 3;
		if (lamps[i].style < STYLE_PULSE)		// one that blinks is kept while it's out
			much *= d_lightstylevalue[lamps[i].style] / 256.0f;
		if (much < LAMP_FAINT || (num == LAMP_TRIED && much <= best[num-1].much))
			continue;
		k = num < LAMP_TRIED ? num++ : num - 1;
		for ( ; k && best[k-1].much < much ; k--)
			best[k] = best[k-1];
		best[k].lamp = i;
		best[k].much = much;
	}
	for (i=0 ; i<num && t->num<LAMP_EACH ; i++)
		if (LampSees (&lamps[best[i].lamp], p))
		{
			t->lamps[t->num] = best[i].lamp;
			t->much[t->num++] = best[i].much;
		}
}

// where a thing's are kept: its own place, or the one longest unused near where that would be
static thinglamps_t *ThingLamps (uintptr_t key)
{
	thinglamps_t	*t, *oldest = NULL;
	unsigned		at = (unsigned)(key ^ key >> 20) * 2654435761u >> 16;
	int				i;

	for (i=0 ; i<LAMP_PROBES ; i++)
	{
		t = &things[(at + i) & (LAMP_THINGS - 1)];
		if (t->key == key)
			return t;
		if (!oldest || t->used < oldest->used)
			oldest = t;
	}
	return oldest;
}

/*
================
ChooseLamps

The lamps that light what moves, by how much, and how near and large it is
================
*/
static int ChooseLamps (int *chosen, int want)
{
	thinglamps_t	*t;
	caster_t	*c;
	uintptr_t	key;
	vec3_t		d;
	float		w;
	int			i, j, k, looks = 0;

	memset (lampweight, 0, numlampplaces * sizeof(*lampweight));
	for (j=0 ; j<numcasters ; j++)
	{
		i = (j + lampturn) % numcasters;		// each has its turn to be looked at
		c = &casters[i];
		key = (c->e ? (uintptr_t)c->e >> 3 : 0) * 2 + 1 + (uintptr_t)(c->kind == CAST_BODY ? c->body + 1 : 0) * 65537;
		t = ThingLamps (key);
		VectorSubtract (c->center, t->at, d);
		if (looks < LAMP_LOOKS && (t->key != key || fabs (cl.time - t->time) > LAMP_LATE || DotProduct (d, d) > LAMP_MOVED * LAMP_MOVED))
		{
			LampsOf (c, t);
			t->key = key;
			t->time = cl.time;
			VectorCopy (c->center, t->at);
			looks++;
		}
		if (t->key != key)
			continue;
		t->used = r_framecount;
		VectorSubtract (c->center, r_origin, d);
		w = 1 + Length (d) / 300;
		w = min (c->radius / 24, 2) / (w * w);
		for (k=0 ; k<t->num ; k++)
			lampweight[t->lamps[k]] += t->much[k] * w;
	}
	lampturn += LAMP_LOOKS;
	for (k=0 ; k<SHADOW_SLOTS ; k++)
		if (slots[k].light >= 0 && slots[k].light < numlampplaces && slots[k].wanted)
			lampweight[slots[k].light] *= 1.5f;
	return PickBest (lampweight, numlampplaces, want, chosen, 0);
}

/*
================
R_ShadowLampMask

A bit for each slot whose lamp's shadows can fall within reach of mid: those
with something that way from the lamp, and nearer.  One more for the sun
================
*/
int R_ShadowLampMask (const vec3_t mid, float reach)
{
	vec3_t	to, way, off;
	float	*s, dist, near, side, along;
	int		i, k, mask = 0;

	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		if (slots[i].light < 0 || slots[i].strength <= 0 || !slotcasters[i].num)
			continue;
		VectorSubtract (mid, slots[i].info.origin, to);
		dist = Length (to);
		if (dist - reach > slots[i].info.radius)
			continue;
		if (slotcasters[i].num < 0 || dist <= reach)
		{
			mask |= 1 << i;
			continue;
		}
		VectorScale (to, 1 / dist, way);
		for (k=0, s=slotcasters[i].spheres[0] ; k<slotcasters[i].num ; k++, s+=4)
		{
			near = Length (s);
			if (near - s[3] > dist + reach)
				continue;
			if (near <= s[3] * 2)
				break;
			// its shadow's as wide as it is where it is, and widens from there
			along = DotProduct (s, way);
			if (along <= 0 && dist > reach * 2)
				continue;
			VectorMA (s, -along, way, off);
			side = Length (off) * dist / near;
			if (side < reach + (s[3] + LAMP_SPREAD) * (dist + reach) / near + 16)
				break;
		}
		if (k < slotcasters[i].num)
			mask |= 1 << i;
	}
	if (sunon && sunstrength > 0 && r_shadowlights.value > 0)
		for (i=0 ; i<numcasters ; i++)
		{
			VectorSubtract (mid, casters[i].center, to);
			along = DotProduct (to, sundir);
			if (along > reach + casters[i].radius)
				continue;		// nearer the sun
			VectorMA (to, -along, sundir, off);
			if (Length (off) < reach + casters[i].radius + 8)
			{
				mask |= 1 << SHADOW_SLOTS;
				break;
			}
		}
	return mask;
}

// a frame of theirs: the slots', and Quake III's sun's
static void LampFrame (float dt)
{
	const maplamp_t	*lamp;
	int			chosen[SHADOW_SLOTS], n, i, k, size = ENHANCED (r_dynshadows) >= 2 ? 512 : 256;
	shslot_t	*sl;

	if (gl_cubearrays)
		CubeArrays (size);
	n = bound (0, (int)r_shadowlights.value, SHADOW_SLOTS);
	n = LampPlaces () && n ? ChooseLamps (chosen, n) : 0;
	TakeSlots (chosen, n);
	for (i=0, sl=slots ; i<SHADOW_SLOTS && shadow_ok ; i++, sl++)
	{
		slotcasters[i].num = 0;
		if (sl->light < 0)
			continue;
		sl->strength = bound (0, sl->strength + (sl->wanted ? dt : -dt) * LAMP_FADE, 1);
		if ((!sl->wanted && !sl->strength) || sl->light >= numlampplaces)
		{
			sl->light = -1;
			continue;
		}
		lamp = &cl.worldmodel->light.lamps[sl->light];
		VectorCopy (lamp->origin, sl->info.origin);
		sl->info.radius = lampreach[sl->light];
		sl->info.style = lamp->style;
		sl->stat = StaticCube (sl->light, size, &sl->info);
		if (!gl_cubearrays && sl->dynsize != size)
		{
			if (sl->dyntex)
				glDeleteTextures (1, &sl->dyntex);
			sl->dyntex = NewCube (size);
			sl->dynsize = size;
			for (k=0 ; k<6 ; k++)
				sl->facefilled[k] = true;
		}
		DrawCube (gl_cubearrays ? movingarray : sl->dyntex, gl_cubearrays ? i : -1, size, sl->info.origin, sl->info.radius,
			false, sl->facefilled, 63);
		slotcasters[i].num = numreached > LAMP_CASTERS ? -1 : numreached;
		for (k=0 ; k<slotcasters[i].num ; k++)
		{
			VectorSubtract (casters[reached[k]].center, sl->info.origin, slotcasters[i].spheres[k]);
			slotcasters[i].spheres[k][3] = casters[reached[k]].radius;
		}
	}
	if (shadow_ok)
		SunFrame ();
}

// light as it adds up as it's shown, 255 being all of a thing's own color
static void ShownLight (const float *light, float by, float *out)
{
	int		k;

	for (k=0 ; k<3 ; k++)
		out[k] = 128 * powf (fmaxf (light[k] * by, 0), 1 / 2.2f);
}

/*
================
BakedLampView

On a baked map, for Quake III's models alone, whose shadows are taken off
as they are on its own maps: the bake's lights with cubes, as lamps that
come near giving what they do
================
*/
static void BakedLampView (float *viewinverse)
{
	glshadowslot_t	gs[SHADOW_SLOTS];
	glsunshadow_t	sun;
	shslot_t	*sl;
	vec3_t		color;
	int			i, k;

	memset (gs, 0, sizeof(gs));
	for (i=0, sl=slots ; i<SHADOW_SLOTS ; i++, sl++)
	{
		gs[i].spot[3] = -2;
		if (gl_cubearrays)
		{
			gs[i].statictex = staticarray;
			gs[i].dynamictex = movingarray;
		}
		slotcasters[i].num = 0;
		if (sl->light < 0 || sl->strength <= 0 || !sl->stat)
			continue;
		for (k=0 ; k<6 ; k++)
			if (sl->facefilled[k])
				gs[i].moving = 1;
		if (!gs[i].moving)
			continue;
		slotcasters[i].num = -1;
		VectorCopy (sl->info.origin, gs[i].pos);
		gs[i].pos[3] = sl->info.radius;
		E_CurrentLightColor (sl->light, color);
		ShownLight (color, enh_stylescale[sl->info.style] * sl->strength, gs[i].color);
		if (sl->info.exponent >= 4)
			gs[i].color[3] = -sl->info.radius;
		else
		{	// it goes down faster: the same a third of the way
			gs[i].color[3] = sl->info.radius * sl->info.radius / 16;
			VectorScale (gs[i].color, 1.5f, gs[i].color);
		}
		if (sl->info.spot)
		{
			VectorCopy (sl->info.spotdir, gs[i].spot);
			gs[i].spot[3] = sl->info.cosouter;
		}
		gs[i].inner = max (r_shadowsourceradius.value, 0);
		if (gl_cubearrays)
			gs[i].layer = sl->stat - cache;
		else
		{
			gs[i].statictex = sl->stat->tex;
			gs[i].dynamictex = sl->dyntex;
		}
	}
	SunView (&sun);
	VectorCopy (sun.color, color);
	ShownLight (color, 1, sun.color);
	GLSL_SetLamps (viewinverse, ENHANCED (r_dynshadows) >= 2 ? 512 : 256, gs, &sun);
}

// for the shader
static void LampView (float *viewinverse)
{
	const maplamp_t	*lamp;
	glshadowslot_t	gs[SHADOW_SLOTS];
	glsunshadow_t	sun;
	shslot_t	*sl;
	float		scale;
	int			i, k;

	if (shadow_ok && ENHANCED (r_dynshadows) && !envmap && E_Active ())
	{
		BakedLampView (viewinverse);
		return;
	}
	if (!shadow_ok || !ENHANCED (r_dynshadows) || envmap || !R_ForeignLit ())
	{
		GLSL_SetLamps (NULL, 0, NULL, NULL);
		return;
	}
	memset (gs, 0, sizeof(gs));
	for (i=0, sl=slots ; i<SHADOW_SLOTS ; i++, sl++)
	{
		gs[i].spot[3] = -2;
		if (gl_cubearrays)
		{
			gs[i].statictex = staticarray;
			gs[i].dynamictex = movingarray;
		}
		if (sl->light < 0 || sl->light >= numlampplaces || sl->strength <= 0 || !sl->stat)
			continue;
		lamp = &cl.worldmodel->light.lamps[sl->light];
		scale = d_lightstylevalue[lamp->style] / 256.0f * sl->strength;
		VectorCopy (lamp->origin, gs[i].pos);
		gs[i].pos[3] = sl->info.radius;
		for (k=0 ; k<3 ; k++)
			gs[i].color[k] = lamp->color[k] * scale;
		gs[i].color[3] = lamp->area > 0 ? lamp->area : -max (max (lamp->color[0], lamp->color[1]), lamp->color[2]);
		if (!gl_cubearrays)
		{
			gs[i].statictex = sl->stat->tex;
			gs[i].dynamictex = sl->dyntex;
		}
		if (lamp->dir[0] || lamp->dir[1] || lamp->dir[2])
		{
			VectorCopy (lamp->dir, gs[i].spot);
			gs[i].spot[3] = lamp->cone;
		}
		gs[i].inner = lamp->texture >= 0 ? min (sqrtf (lamp->area) / 2, LAMP_SPREAD) : max (r_shadowsourceradius.value, 0);
		gs[i].layer = sl->stat - cache;
		for (k=0 ; k<6 ; k++)
			if (sl->facefilled[k])
				gs[i].moving = 1;
	}
	SunView (&sun);
	GLSL_SetLamps (viewinverse, ENHANCED (r_dynshadows) >= 2 ? 512 : 256, gs, &sun);
}

/*
================
R_ShadowFrame

Before the view is set up: which lights cast shadows this frame, and
their cubes
================
*/
void R_ShadowFrame (void)
{
	int			chosen[SHADOW_SLOTS], n, i, j, size, want;
	float		clear[4], dt;
	shslot_t	*sl;
	static double	lasttime;

	// fades go by real time, so they finish while the game is paused
	dt = bound (0, realtime - lasttime, 0.1);
	lasttime = realtime;
	if (!shadow_ok || !ENHANCED (r_dynshadows) || !E_Active () || envmap || !cl.worldmodel)
	{
		r_livedirect = livewas = false;
		if (shadow_ok && ENHANCED (r_dynshadows) && !envmap && R_ForeignLit ())
		{
			fenceframe = (int)(cl.time * 10) / TEXTURE_ANIM_CYCLE;
			GatherCasters ();
			BeginCubes (clear);
			LampFrame (dt);
			DrawFlashCubes ();
			EndCubes (clear);
			return;
		}
		for (i=0 ; i<SHADOW_SLOTS ; i++)
			slots[i].strength = 0;
		sunstrength = 0;
		return;
	}
	if (numlightleafs != E_NumLights () || layerbake != E_BakeCount ())
		R_ShadowNewMap ();		// enhanced lighting came on, or was rebaked
	size = ENHANCED (r_dynshadows) >= 2 ? 512 : 256;
	want = bound (0, (int)r_shadowlights.value, SHADOW_SLOTS);
	fenceframe = (int)(cl.time * 10) / TEXTURE_ANIM_CYCLE;

	GatherCasters ();
	n = lightleaf ? ChooseLights (chosen, want) : 0;

	TakeSlots (chosen, n);
	SendLayers ();

	BeginCubes (clear);
	if (gl_cubearrays)
		CubeArrays (size);

	// every light live: set up for the bake now, and its light in the
	// lightmaps' bake built afresh whenever drawing them live starts
	if (gl_cubearrays && ENHANCED (r_livelights) && GLSL_LiveReady ())
	{
		if (!maxtexsize)
			glGetIntegerv (GL_MAX_TEXTURE_SIZE, &maxtexsize);
		if (livebake != E_BakeCount ())
			LiveSetup ();
		if (cubeanimframe != fenceframe)
		{
			for (i=0 ; i<numrows && shadow_ok ; i++)
				if (rowanimated[i])
					DrawAtlasCube (i, cubesize);
			cubeanimframe = fenceframe;
		}
		r_livedirect = numrows > 0 && shadow_ok;
	}
	else
		r_livedirect = false;
	if (r_livedirect && !livewas)
		R_BuildDirectMaps ();
	livewas = r_livedirect;
	movingdrawn = 0;
	if (r_livedirect)
		LiveOn ();

	for (i=0, sl=slots ; i<SHADOW_SLOTS && shadow_ok ; i++, sl++)
	{
		if (sl->light < 0)
			continue;
		sl->strength += (sl->wanted ? dt : -dt) * (r_livedirect ? LIVE_FADE_RATE : FADE_RATE);
		sl->strength = bound (0, sl->strength, 1);
		if (!sl->wanted && !sl->strength)
		{
			// A recently promoted slot may still carry a full shadow.
			// Keep its cube until the row fades or an extra takes over.
			for (j=0 ; j<MOVING_EXTRA && extras[j].light != sl->light ; j++)
				;
			if (!r_livedirect || !R_ShadowLive (sl->light) || j < MOVING_EXTRA
				|| rowfade[liverow[sl->light]] <= 0)
			{
				sl->light = -1;
				continue;
			}
		}
		sl->stat = StaticCube (sl->light, size, &sl->info);
		if (gl_cubearrays)
		{
			DrawCube (movingarray, i, size, sl->info.origin, sl->info.radius, false, sl->facefilled, 63);
			continue;
		}
		if (sl->dyntex && sl->dynsize != size)
		{
			glDeleteTextures (1, &sl->dyntex);
			sl->dyntex = 0;
		}
		if (!sl->dyntex)
		{
			sl->dyntex = NewCube (size);
			sl->dynsize = size;
			for (j=0 ; j<6 ; j++)
				sl->facefilled[j] = true;		// not cleared yet
		}
		DrawCube (sl->dyntex, -1, size, sl->info.origin, sl->info.radius, false, sl->facefilled, 63);
	}

	// every light live: cubes of what moves beyond the slots
	if (r_livedirect && shadow_ok)
		LiveMoving (size, dt);

	if (shadow_ok)
		SunFrame ();
	DrawFlashCubes ();
	EndCubes (clear);
}

/*
================
R_ShadowView

Once the view is set up: the lights for the world shader
================
*/
void R_ShadowView (void)
{
	glshadowslot_t	gs[SHADOW_SLOTS];
	glsunshadow_t	sun;
	glflash_t		fl[FLASH_SLOTS];
	float		inv[16], *m = r_world_matrix, scale;
	shslot_t	*sl;
	int			i, k;

	// the view's inverse: its rotation transposed, and the eye
	inv[0] = m[0];	inv[4] = m[1];	inv[8] = m[2];
	inv[1] = m[4];	inv[5] = m[5];	inv[9] = m[6];
	inv[2] = m[8];	inv[6] = m[9];	inv[10] = m[10];
	inv[3] = 0;		inv[7] = 0;		inv[11] = 0;	inv[15] = 1;
	for (k=0 ; k<3 ; k++)
		inv[12+k] = r_origin[k];
	memcpy (viewinv, inv, sizeof(viewinv));

	memset (gs, 0, sizeof(gs));
	for (i=0, sl=slots ; i<SHADOW_SLOTS ; i++, sl++)
	{
		gs[i].spot[3] = -2;
		if (!E_Active ())
			continue;		// what they light is as the map has it (LampView)
		if (gl_cubearrays)
		{
			gs[i].statictex = staticarray;
			gs[i].dynamictex = movingarray;
		}
		if (!shadow_ok || sl->light < 0 || sl->strength <= 0 || !sl->stat)
			continue;
		scale = enh_stylescale[sl->info.style] * sl->strength;
		VectorCopy (sl->info.origin, gs[i].pos);
		gs[i].pos[3] = sl->info.radius;
		gs[i].cover = BrushCover (sl->light, sl->info.origin);
		E_CurrentLightColor (sl->light, gs[i].color);
		VectorScale (gs[i].color, scale, gs[i].color);
		gs[i].color[3] = sl->info.exponent;
		if (sl->info.spot)
		{
			VectorCopy (sl->info.spotdir, gs[i].spot);
			gs[i].spot[3] = sl->info.cosouter;
			gs[i].inner = sl->info.cosinner;
		}
		if (gl_cubearrays)
			gs[i].layer = sl->stat - cache;
		else
		{
			gs[i].statictex = sl->stat->tex;
			gs[i].dynamictex = sl->dyntex;
		}
		for (k=0 ; k<6 ; k++)
			if (sl->facefilled[k])
				gs[i].moving = 1;
	}
	SunView (&sun);
	if (!E_Active ())
		memset (&sun, 0, sizeof(sun));		// it's only taken off (LampView)
	memset (fl, 0, sizeof(fl));
	for (i=0 ; i<FLASH_SLOTS ; i++)
		if (shadow_ok && i < numflashslots && flashes[i].index >= 0 && flashes[i].tex)
		{
			dlight_t	*dl = &cl_dlights[flashes[i].index];

			VectorCopy (dl->origin, fl[i].pos);
			fl[i].pos[3] = dl->radius;
			fl[i].minlight = dl->minlight;
			fl[i].strength = flashhistory[flashes[i].index].strength;
			VectorCopy (dl->color, fl[i].color);
			fl[i].tex = flashes[i].tex;
		}
	if (r_livedirect)
	{
		LiveTable ();
		liveframe++;		// the surfaces' lists made again as they're drawn
		framelisted = 0;
		livesent = livecut = 0;
	}
	GLSL_SetLive (r_livedirect, cubeatlas, rowdata, numrows, cubesize, cubeacross);
	GLSL_SetShadows (inv, r_origin, ENHANCED (r_dynshadows) >= 2 ? 512 : 256, gs, &sun,
		fl, ENHANCED (r_dynshadows) >= 2 ? 256 : 128, !E_Active () && R_ForeignLit () ? R_ForeignScale () : r_maplights.value);
	LampView (inv);
}

/*
================
R_ShadowSunNow

The sun's maps and where they lie this frame, and the view, for the air
(gl_atmosphere.c); allow an inactive view for the first offscreen draw
================
*/
qboolean R_ShadowSunNow (glsunshadow_t *sun, float *viewinverse, qboolean warmup)
{
	if (!shadow_ok || !sunstatic || !ENHANCED (r_dynshadows) || envmap)
		return false;
	memset (sun, 0, sizeof(*sun));
	memcpy (viewinverse, viewinv, sizeof(viewinv));
	if (!sunon || sunstrength <= 0 || !(E_Active () || (R_Quake3World () && ENHANCED (r_enhancedlighting))))
		return warmup;
	VectorCopy (suneye, sun->pos);
	sun->pos[3] = 1;
	VectorCopy (sundir, sun->dir);
	VectorCopy (sunu, sun->u);
	sun->u[3] = 1.0f / SUN_EXTENT;
	VectorCopy (sunv, sun->v);
	sun->v[3] = sunsize;
	VectorScale (suncolor, sunstrength * (E_Active () ? 1 : SUN_FOREIGN), sun->color);
	sun->statictex = sunstatic;
	sun->dynamictex = sundynamic;
	return true;
}

/*
================
R_ShadowShares

How much of the light a model takes at "point" (the floor under it, where
its light is sampled, and so facing up) comes from each casting light,
and the sun after them: that much goes where the model is in one's
shadow
================
*/
void R_ShadowShares (vec3_t point, vec3_t light, float *share)
{
	shslot_t	*sl;
	vec3_t		d, color;
	float		dist, x, f, total, lum;
	int			i;

	if (!E_Active ())
	{	// what a model gets of each lamp there isn't known
		memset (share, 0, (SHADOW_SLOTS + 1) * sizeof(*share));
		return;
	}
	total = 0.3f * light[0] + 0.59f * light[1] + 0.11f * light[2];

	// the sun's, from the floor it's sampled on
	share[SHADOW_SLOTS] = 0;
	if (shadow_ok && ENHANCED (r_dynshadows) && sunon && sunstrength > 0 && sundir[2] > 0 && total > 0.001f)
		share[SHADOW_SLOTS] = min (1, sunstrength * sundir[2]
			* (0.3f * suncolor[0] + 0.59f * suncolor[1] + 0.11f * suncolor[2]) / total);

	for (i=0, sl=slots ; i<SHADOW_SLOTS ; i++, sl++)
	{
		share[i] = 0;
		if (!shadow_ok || !ENHANCED (r_dynshadows) || sl->light < 0 || sl->strength <= 0 || total <= 0.001f)
			continue;
		VectorSubtract (sl->info.origin, point, d);
		dist = Length (d);
		if (dist >= sl->info.radius || dist < 0.001f || d[2] <= 0)
			continue;
		x = dist / sl->info.radius;
		f = powf (1 - x * x, sl->info.exponent) * d[2] / E_DiffuseDistance (dist, sl->info.radius);
		if (sl->info.spot)
		{
			x = -DotProduct (d, sl->info.spotdir) / dist;
			if (x <= sl->info.cosouter)
				continue;
			if (x < sl->info.cosinner)
			{
				x = (x - sl->info.cosouter) / (sl->info.cosinner - sl->info.cosouter);
				f *= x * x * (3 - 2 * x);
			}
		}
		E_CurrentLightColor (sl->light, color);
		lum = 0.3f * color[0] + 0.59f * color[1] + 0.11f * color[2];
		share[i] = min (1, lum * enh_stylescale[sl->info.style] * sl->strength * f / total);
	}
}

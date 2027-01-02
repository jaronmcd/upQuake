/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-16 and 2026-12-17 for water rendering and wet models.
Modified 2026-12-18 for enhanced lighting.
Modified 2026-12-20 for underwater visibility and water quality.
Modified 2026-12-29 for Quake III fog, sun shafts and lamp shadows.
Modified 2026-12-30 for Quake III caustics and liquid surfaces, and marks on its walls.
Modified 2027-01-01 for shared water settings and caustics that follow the surface.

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
// gl_shader.c -- GLSL programs for lit world surfaces and models
//
// The software renderer lights through the colormap, which can brighten a
// texel up to twice its colour ("overbright") and leaves the last 32
// palette colours unlit.  Fixed-function GLQuake could do neither: lightmaps
// were clamped at their midpoint and glowing texels were darkened like the
// rest.  These shaders restore both.
//
// Lightmaps hold light/2, so 128 is normal brightness and 255 is double.
// World textures and model skins carry a fullbright mask in alpha: 0 for
// palette indices 224-255, 255 otherwise.

#include <SDL.h>

#include "quakedef.h"

cvar_t	gl_overbright = {"gl_overbright", "1", true};	// 0: clamp light at 1x, as GLQuake did
cvar_t	gl_fullbrights = {"gl_fullbrights", "1", true};	// 0: light glowing texels like the rest
cvar_t	r_lit = {"r_lit", "1", true};		// Quake's light in the colour of the map's .lit, when it has one
cvar_t r_shadowsourceradius = {"r_shadowsourceradius", "4", true};	// emitter radius for moving shadows

static PFNGLCREATESHADERPROC		qglCreateShader;
static PFNGLSHADERSOURCEPROC		qglShaderSource;
static PFNGLCOMPILESHADERPROC		qglCompileShader;
static PFNGLGETSHADERIVPROC			qglGetShaderiv;
static PFNGLGETSHADERINFOLOGPROC	qglGetShaderInfoLog;
static PFNGLDELETESHADERPROC		qglDeleteShader;
static PFNGLDELETEPROGRAMPROC		qglDeleteProgram;
static PFNGLCREATEPROGRAMPROC		qglCreateProgram;
static PFNGLATTACHSHADERPROC		qglAttachShader;
static PFNGLLINKPROGRAMPROC			qglLinkProgram;
static PFNGLGETPROGRAMIVPROC		qglGetProgramiv;
static PFNGLGETPROGRAMINFOLOGPROC	qglGetProgramInfoLog;
static PFNGLUSEPROGRAMPROC			qglUseProgram;
static PFNGLGETUNIFORMLOCATIONPROC	qglGetUniformLocation;
static PFNGLUNIFORM1IPROC			qglUniform1i;
static PFNGLUNIFORM1FPROC			qglUniform1f;

static PFNGLUNIFORM3FPROC			qglUniform3f;
static PFNGLUNIFORM2FPROC			qglUniform2f;
static PFNGLUNIFORM4IVPROC			qglUniform4iv;
static PFNGLUNIFORM4FPROC			qglUniform4f;
static PFNGLUNIFORM4FVPROC			qglUniform4fv;
static PFNGLUNIFORM3FVPROC			qglUniform3fv;
static PFNGLUNIFORMMATRIX4FVPROC	qglUniformMatrix4fv;
static PFNGLACTIVETEXTUREPROC		qglActiveTexture;
static PFNGLGENBUFFERSPROC			qglGenBuffers;
static PFNGLBINDBUFFERPROC			qglBindBuffer;
static PFNGLBUFFERDATAPROC			qglBufferData;
static PFNGLBUFFERSUBDATAPROC		qglBufferSubData;
static PFNGLBINDBUFFERBASEPROC		qglBindBufferBase;
static PFNGLGETUNIFORMBLOCKINDEXPROC	qglGetUniformBlockIndex;
static PFNGLUNIFORMBLOCKBINDINGPROC	qglUniformBlockBinding;

typedef struct
{
	GLuint	program;
	GLint	u_maxlight;
	GLint	u_fullbrights;
	GLint	u_enhanced;
	GLint	u_baked;
	GLint	u_contrast;
	GLint	u_enhlight;
	GLint	u_cube;
	GLint	u_grid, u_maplamps;
	GLint	u_texsize, u_animated;
	GLint	u_fence;
	int		fence, texwidth, texheight, animated;	// last values sent to this linked program
	GLint	u_pixellight;

	// shadows of moving things (gl_shadow.c), world only
	GLint	u_viewinverse, u_campos, u_shadowsize, u_shadowsourceradius;
	GLint	u_shpos, u_shcol, u_shspot, u_shmore, u_shcount, u_shmask;	// a slot each
	GLint	u_shshare[2];		// four slots each
	GLint	u_sunpos, u_sundir, u_sunu, u_sunv, u_suncol, u_sunshare, u_sunplane, u_along;
	GLint	u_flpos[FLASH_SLOTS], u_flcol[FLASH_SLOTS], u_flminlight, u_flsize, u_flscale, u_flforeign;
	GLint	u_flplane, u_flsaxis, u_fltaxis, u_fllm;
	GLint	u_shlayered;
	GLint	u_livelist, u_livecount, u_livescale, u_liveatlas;	// every map light drawn live, world only
	GLint	u_reliefk;
	GLint	u_classiclit;
	GLint	u_bakeshape, u_facenormal, u_pooltop;
	GLint	u_wornedges;

	// walls wet beside water (gl_liquid.c), world only
	GLint	u_waterline, u_shore, u_wettime;
	GLint	u_simplace;
	GLint	u_lineglow, u_linestain;		// lava's and slime's band up the wall, and their stain
	GLint	u_waves, u_wetrim;		// r_waterwaves, r_wetrim
	GLint	u_wetfilm, u_murk, u_top, u_boxmin, u_boxmax;
	GLint	u_burn;				// a body lava or slime is eating (gl_ragdoll.c), models only
	GLint	u_wounded;			// the body drawn has wounds (gl_wounds.c), models only

	// weapons' marks and blood (gl_marks.c), world only
	GLint	u_markat;

	// each texel's light worked out once a frame (gl_texel.c)
	GLint	u_texelat, u_texelext, u_texelflat;	// the world surface's place in the atlas of it, and its part there
	GLint	u_texelstamp, u_texelcap, u_texelslot;	// marking the texels seen
} glprogram_t;

// The world's: without Quake's dynamic lights, with them; the same drawing
// every map light live; then all four again taking their light from each
// texel's, worked out once a frame (TEXEL)
static glprogram_t	world_programs[8];
static glprogram_t	*world_program = &world_programs[0];	// this frame's, as now drawn
static glprogram_t	*pixel_program = &world_programs[0];	// this frame's lighting each pixel
static glprogram_t	texel_computes[2];		// lighting each texel seen: the slots' lights and the sun, or every light live
static glprogram_t	texel_mark;				// marking the texels seen
static qboolean		texel_ready;			// all made (needs OpenGL 4.3)
static glprogram_t	alias_program;
static qboolean		lamps_on, lamps_bound;	// the map's lamps have shadows this frame, and their cubes are bound
static glprogram_t	litter_program;		// the model shader, its light by the vertex
static glprogram_t	distance_program;
static GLint		shadow_cutout;
static glprogram_t	picture_program;	// a place pictured (gl_teleport.c)
static glprogram_t	particle_program;	// enhanced particles (gl_part.c)
static qboolean		particle_ready;
qboolean			gl_cubearrays;	// the lights' cubes are in cube-map arrays
static GLuint		current_program;
static float		current_waterline, current_pooltop;
static const float	*current_shore;
static const float	*current_line;
static const float	*current_sim;
static GLuint		current_simtex;		// bound on SIM_UNIT
static qboolean		flashes_on;		// the world shader draws dynamic lights this frame
static qboolean		shadows_on;		// ...and the map's lights
static qboolean		sun_on;			// ...and the sun
static GLuint		current_layer;	// bound beside the lightmap
static GLuint		current_sunlayer;
static int			current_relief = -1;
static GLuint		reliefflat;		// for textures with none
static qboolean		lit_drawn;		// the world shader reads Quake's light in colour
static GLuint		current_lit;	// bound beside the lightmap
static qboolean		lit_unit;		// there's a texture unit for it
static qboolean		sim_unit;		// and for the liquids' bodies moving
static qboolean		mark_unit;		// and for weapons' marks and blood
static float		current_markat[4];	// the surface's table of them, as last sent
static GLuint		current_dir;	// the bake's light's way, bound beside the lightmap
static qboolean		current_recessed;
static float		current_bakeshape, current_brushmix;
static vec3_t		current_facenormal;
static qboolean		facenormal_sent;
static qboolean		dir_unit;		// there's a texture unit for it
static float		current_layered;
static int			current_sunplane;
static int			current_mask;	// the lights reaching the surface drawn, -1 not given yet
static qboolean		live_on;		// every map light drawn live this frame (gl_shadow.c)
static int			*current_list;	// the surface's list of them, as last sent
static int			current_count;
static float		current_scale[LIVE_STYLES];	// their styles' brightness on the surface, as last sent
static int			live_rows;		// how many the shader's table holds: 0, none drawn live
static GLuint		live_buffer;	// the table, a uniform buffer
static GLuint		current_direct;	// their light in the bake, bound beside the lightmap
static float		slotpos[SHADOW_SLOTS][4];	// where this frame's shadow lights are, and their reach

static void GLSL_InitLiquids (void);
static void GLSL_InitMist (void);
static void GLSL_InitFogVolumes (void);
static void GLSL_InitShafts (void);
static void GLSL_InitLamps (void);
static void BindLamps (qboolean on);
static void GLSL_InitContacts (void);
static void GLSL_InitGamma (void);
static void GLSL_InitSim (void);

static const char *vertex_source =
	"#version 120\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"	gl_TexCoord[1] = gl_MultiTexCoord1;\n"
	"	gl_FrontColor = gl_Color;\n"
	"}\n";

// The world's: its position in the world too, for shadows
static const char *world_vertex_source =
	"#version 120\n"
	"uniform mat4 viewinverse;\n"
	"varying vec3 worldpos;\n"
	"varying vec3 worldnormal;\n"		// the face's, or a worn corner's rounding's (gl_relief.c)
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	worldpos = (viewinverse * (gl_ModelViewMatrix * gl_Vertex)).xyz;\n"
	"	worldnormal = mat3 (viewinverse) * (gl_NormalMatrix * gl_Normal);\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"	gl_TexCoord[1] = gl_MultiTexCoord1;\n"
	"	gl_FrontColor = gl_Color;\n"
	"}\n";

// Models: position and normal in the world too, for shadows.  The guns'
// litter (gl_litter.c), many pieces in one draw, brings each one's
// enhanced light with its vertices (LITTER).
static const char *alias_vertex_source =
	"#version 120\n"
	"uniform mat4 viewinverse;\n"
	"varying vec3 worldpos;\n"
	"varying vec3 worldnormal;\n"
	"#if LITTER\n"
	"varying vec3 enhlight;\n"
	"#endif\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	worldpos = (viewinverse * (gl_ModelViewMatrix * gl_Vertex)).xyz;\n"
	"	worldnormal = mat3 (viewinverse) * (gl_NormalMatrix * gl_Normal);\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"#if LITTER\n"
	"	enhlight = gl_MultiTexCoord1.xyz;\n"
	"#endif\n"
	"	gl_FrontColor = gl_Color;\n"
	"}\n";

// Shadow cubes: each texel the distance to the nearest thing seen from the
// light at the cube's centre
static const char *distance_vertex_source =
	"#version 120\n"
	"varying vec3 eye;\n"
	"varying vec2 uv;\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	eye = (gl_ModelViewMatrix * gl_Vertex).xyz;\n"
	"	uv = gl_MultiTexCoord0.xy;\n"
	"}\n";

static const char *distance_fragment_source =
	"#version 120\n"
	"uniform float along;\n"		// the sun's map: depth along the view, not distance
	"uniform sampler2D tex;\n"
	"uniform vec2 cutout;\n"		// textured fence, caster opacity
	"varying vec3 eye;\n"
	"varying vec2 uv;\n"
	"void main ()\n"
	"{\n"
	"	if (cutout.x > 0.5 && texture2D (tex, uv).a < 0.5) discard;\n"
	"	if (cutout.y < 1.0) {\n"
	"		vec2 p = floor (gl_FragCoord.xy);\n"
	"		float coverage = fract (52.9829189 * fract (dot (p, vec2 (0.06711056, 0.00583715))));\n"
	"		if (coverage >= cutout.y) discard;\n"
	"	}\n"
	"	gl_FragColor = vec4 (along > 0.5 ? -eye.z : length (eye), 0.0, 0.0, 1.0);\n"
	"}\n";

// the most a mark's glow goes to (GLOW_RANGE in gl_marks.c)
#define MARK_GLOW	"2.0"

// How much of what's drawn the fog leaves (gl_fog.c): OpenGL's own fog
// state, which has density 0 without fog, over the depth from the eye
// that OpenGL's fog takes too (1/w, with the view's perspective)
#define FOG_KEPT	"exp (-pow (gl_Fog.density / gl_FragCoord.w, 2.0))"

#define GLSL_STRING_VALUE(x) #x
#define GLSL_STRING(x) GLSL_STRING_VALUE (x)

// Shared by both: uniforms and the enhanced mix.  Enhanced light is
// linear; Quake's lighting is in display values, so it is linearised,
// blended, then brought back through a contrast curve (deeper darks
// around 0.25, a soft shoulder above 0.7) in place of a tonemapper.
// stays: how much of Quake's own there is, baked but where Held says more
#define FRAGMENT_COMMON \
	"#version 120\n" \
	"uniform sampler2D tex;\n" \
	"uniform float maxlight;\n" \
	"uniform float fullbrights;\n" \
	"uniform float enhanced;\n" \
	"uniform float baked;\n" \
	"uniform float contrast;\n" \
	"vec3 Enhance (vec3 tex, float glow, vec3 classic, vec3 light, vec3 stays)\n" \
	"{\n" \
	"	vec3 albedo = pow (tex, vec3 (2.2));\n" \
	"	vec3 c = mix (albedo * glow, pow (classic, vec3 (2.2)), stays) + albedo * light;\n" \
	"	c = 0.25 * pow (max (c, 0.0) / 0.25, vec3 (contrast));\n" \
	"	vec3 o = max (c - 0.7, 0.0);\n" \
	"	c = min (c, 0.7) + 0.3 * o / (o + 0.3);\n" \
	"	c = pow (c, vec3 (1.0 / 2.2));\n" \
	"	float shade = 1.0 - smoothstep (0.0, 0.24, max (c.r, max (c.g, c.b)));\n" \
	"	return c * (1.0 + 0.14 * shade * clamp ((contrast - 1.0) * 5.0, 0.0, 1.0));\n" \
	"}\n"

// How much of the enhanced light there is where the map's own (lm, lc: the
// lightmap there, and its place) is darker: added whole, it would fill in the
// shadows the map's makers left black and grey them.  The more of the map's own
// stays in the mix, the more that holds; and what's held back, the map's own
// has in its place.  By each color where the map's own has
// any, as gl_quake3bake.c's Blend does.  Only what's baked and the lamps it's
// of: flashes and rockets light the dark as they did
#define LIGHT_HELD \
	"vec3 Held (vec4 lm, vec2 lc)\n" \
	"{\n" \
	"	bool colored = classiclit > 0.5;\n" \
	"	vec3 own = pow (2.0 * (colored ? texture2D (litmap, lc).rgb : vec3 (lm.a)), vec3 (2.2));\n" \
	"	vec3 had = colored ? lm.rgb : vec3 (dot (lm.rgb, vec3 (0.3, 0.59, 0.11)));\n" \
	"	return (baked * baked * min (own / max (had, vec3 (1e-4)), vec3 (1.0)) + 0.02) / (baked * baked + 0.02);\n" \
	"}\n"

// texture (unit 0) and lightmap (unit 1): Quake's light/2 in alpha,
// enhanced light in RGB.  With pixellight, the lightmap is read at the
// centre of the texel being drawn, so each texel takes one light value as
// in the software renderer (lightmap texels are 16 texture texels, in a
// 128-wide block).
//
// The map's lights drawn with shadows (gl_shadow.c): for each, its own
// share of the bake, kept beside the lightmap (shlayer, a channel per
// light, blended as the lightmap is), is taken out exactly, and the light
// drawn here instead, falling off as the bake has it: shadowed by the
// static world from its cube, finer than the bake's samples, and by what
// moves, where something is nearer the light than this point.  The sun
// likewise, from its maps over the area around the view.  Taps around the
// direction soften the edges.  With pixellight the point is
// the texel's centre too, so shadows keep Quake's texels.  Quake's own
// light changes by the same share.
//
// The lights' cubes: with cube-map arrays (CUBE_ARRAYS), the static
// world's are layers of one array, the cache's (shmore.z says which), and
// the moving things' of another, a layer for each slot; the lights are
// drawn in a loop, so the shader holds one light's code, which keeps it
// small enough to draw as many pixels at once as it can.  Without, each
// slot has two cubes of its own, passed in, and the lights are drawn one
// after another.  ST and DY read light c's static and moving cubes.
#define SHADOW_CUBES(i) \
	"uniform samplerCube shst" #i ", shdy" #i ";\n"

#define SHADOW_LIT(i) \
	"shcol[" #i "].rgb * Lit (" #i ", shst" #i ", shdy" #i ", p, side)"

#define SHADOW_SHADE(i) \
	"Shade (" #i ", shst" #i ", shdy" #i ", n)"

// Both shaders: the lights casting shadows, and how much of one is blocked
// in a direction from it (none if the static world blocks it, which the
// bake already has)
#define SHADOW_COMMON \
	"#define SHADOW_SLOTS " GLSL_STRING (SHADOW_SLOTS) "\n" \
	"#define SHADOW_DEPTH 0.85\n"		/* light bounced into a shadow keeps the rest */ \
	"uniform float shadowsize;\n" \
	"uniform vec4 shpos[SHADOW_SLOTS], shcol[SHADOW_SLOTS], shspot[SHADOW_SLOTS];\n" \
	"uniform vec4 shmore[SHADOW_SLOTS];\n"	/* cos inner; 1 if something's in its cube of moving things; its static cube's layer */ \
	"uniform int shcount;\n"			/* slots to look at, the last lit one's and those before */ \
	"uniform int shmask;\n"			/* in cube-map arrays, a bit for each light reaching the world surface drawn */ \
	"#if CUBE_ARRAYS\n" \
	"uniform samplerCubeArray shst, shdy;\n" \
	"#define CUBE_PARAMS\n" \
	"#define CUBE_PASS\n" \
	"#define ST(d) texture (shst, vec4 (d, shmore[c].z)).r\n" \
	"#define DY(d) texture (shdy, vec4 (d, float (c))).r\n" \
	"#else\n" \
	SHADOW_CUBES (0) SHADOW_CUBES (1) \
	"#if SHADOW_SLOTS > 2\n" \
	SHADOW_CUBES (2) SHADOW_CUBES (3) \
	SHADOW_CUBES (4) SHADOW_CUBES (5) SHADOW_CUBES (6) SHADOW_CUBES (7) \
	"#endif\n" \
	"#define CUBE_PARAMS , samplerCube st, samplerCube dy\n" \
	"#define CUBE_PASS , st, dy\n" \
	"#define ST(d) textureCube (st, d).r\n" \
	"#define DY(d) textureCube (dy, d).r\n" \
	"#endif\n" \
	/* light c's channel of two four-channel values */ \
	"float Channel (int c, vec4 a, vec4 b)\n" \
	"{\n" \
	"	return dot (c < 4 ? a : b, vec4 (equal (ivec4 (c < 4 ? c : c - 4), ivec4 (0, 1, 2, 3))));\n" \
	"}\n" \
	"float Dynamic (int c CUBE_PARAMS, vec3 dir, float dist)\n" \
	"{\n" \
	"	if (ST (dir) < dist * 0.97 - 3.0)\n" \
	"		return 0.0;\n" \
	"	vec3 a = normalize (cross (dir, abs (dir.z) < 0.9 * dist ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0)));\n" \
	"	vec3 b = normalize (cross (dir, a));\n" \
	"	float k = 1.2 * dist / shadowsize;\n" \
	"	vec4 edge = vec4 (dist - 2.0 - 0.02 * dist);\n" \
	"	vec4 d1 = vec4 (DY (dir + a * k), DY (dir - a * k), DY (dir + b * k), DY (dir - b * k));\n" \
	"	vec4 d2 = vec4 (DY (dir + (a + b) * (1.6 * k)), DY (dir - (a + b) * (1.6 * k)),\n" \
	"		DY (dir + (a - b) * (1.6 * k)), DY (dir - (a - b) * (1.6 * k)));\n" \
	"	return SHADOW_DEPTH * max (shmore[c].w, dot (step (d1, edge) + step (d2, edge), vec4 (0.125)));\n" \
	"}\n" \
	"uniform vec4 sunpos;\n" \
	"uniform vec3 sundir;\n" \
	"uniform vec4 sunu;\n" \
	"uniform vec4 sunv;\n" \
	"uniform vec3 suncol;\n" \
	"uniform sampler2D sunst;\n" \
	"uniform sampler2D sundy;\n" \
	"float SunShadow (vec3 p)\n" \
	"{\n" \
	"	vec3 rel = p - sunpos.xyz;\n" \
	"	vec2 uv = 0.5 + vec2 (dot (rel, sunu.xyz), dot (rel, sunv.xyz)) * sunu.w;\n" \
	"	if (sunpos.w <= 0.0 || uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0)\n" \
	"		return 0.0;\n" \
	"	float depth = -dot (rel, sundir);\n" \
	"	if (texture2D (sunst, uv).r < depth - 6.0)\n" \
	"		return 0.0;\n" \
	/* Quadratic weights vanish as each tap leaves the footprint. */ \
	"	vec2 cell = uv * sunv.w;\n" \
	"	vec2 f = fract (cell);\n" \
	"	vec2 lo = 0.5 * (1.0 - f) * (1.0 - f), hi = 0.5 * f * f;\n" \
	"	vec2 mid = 1.0 - lo - hi;\n" \
	"	vec3 wx = vec3 (lo.x, mid.x, hi.x), wy = vec3 (lo.y, mid.y, hi.y);\n" \
	"	float blocked = 0.0;\n" \
	"	for (int y = 0; y < 3; ++y)\n" \
	"		for (int x = 0; x < 3; ++x)\n" \
	"		{\n" \
	"			vec2 at = (floor (cell) + vec2 (float (x), float (y)) - 0.5) / sunv.w;\n" \
	"			float gap = depth - 3.0 - texture2D (sundy, at).r;\n" \
	"			blocked += wx[x] * wy[y] * smoothstep (-1.5, 1.5, gap);\n" \
	"		}\n" \
	"	return SHADOW_DEPTH * blocked;\n" \
	"}\n"

// Quake II's and III's maps: how much of its color lamp c would give a point
// turned n if nothing were in the way (MapLight_Lamp).  A lamp's row: shcol.a
// its area, or less than 0 how bright it is and fades from.  And what of that
// something moving stops on a model, which may be the model itself
#define LAMP_COMMON \
	"float LampGives (int c, vec3 to, vec3 n, out float dist)\n" \
	"{\n" \
	"	float square = dot (to, to), from = 1.0;\n" \
	"	dist = sqrt (square);\n" \
	"	float slope = dot (n, to) / dist;\n" \
	"	if (shmore[c].y < 0.5 || slope <= 0.0 || dist >= shpos[c].w)\n" \
	"		return 0.0;\n" \
	"	if (shspot[c].w > -2.0)\n" \
	"	{\n" \
	"		from = -dot (to, shspot[c].xyz) / dist;\n" \
	"		if (from <= max (shspot[c].w, 0.001))\n" \
	"			return 0.0;\n" \
	"	}\n" \
	"	float area = shcol[c].a;\n" \
	"	return slope * (area > 0.0 ? from * area / max (square, area) : max (0.0, 1.0 + dist / area));\n" \
	"}\n" \
	"vec3 ModelTaken (int c CUBE_PARAMS, vec3 p, vec3 n)\n" \
	"{\n" \
	"	vec3 to = shpos[c].xyz - p;\n" \
	"	float dist, gives = LampGives (c, to, n, dist);\n" \
	"	if (gives <= 0.0)\n" \
	"		return vec3 (0.0);\n" \
	"	return shcol[c].rgb * (gives * Dynamic (c CUBE_PASS, -to, dist) / SHADOW_DEPTH);\n" \
	"}\n"

#define MODEL_TAKEN(i) \
	"		if (shpos[" #i "].w > 0.0) taken += ModelTaken (" #i ", shst" #i ", shdy" #i ", worldpos, n);\n"

// Quake's dynamic lights nearest the view (gl_shadow.c), where the light
// can see the point.  The light itself is what the lightmaps would hold:
// worked out at the four lightmap samples around the point as
// R_AddDynamicLights does, from the surface's own plane, texture axes and
// lightmap corner (GLSL_SetSurface): the light's reach, less its distance
// off the plane and its distance along it in whole texels, eight-sided.
// Each sample's Quake light is capped as the lightmap caps it, and the
// samples blended as the lightmap is.  So without a shadow it's the light
// the lightmaps would give, and a light passing between the two is
// unchanged.
#define FLASH_LIGHT(i) \
	"uniform vec4 flpos" #i ";\n" \
	"uniform vec4 flcol" #i ";\n" \
	"uniform samplerCube flcube" #i ";\n"

// How a still liquid stirs of its own, as a breeze would raise it over a
// body this size and shape (body: the long way across it, in the world's x
// and y, and how far it reaches along that and across; gl_liquid.c's
// FindBodies): waves grow with the open water they cross, higher and longer
// the further, so a channel or a small pool barely stirs and open water
// more, its waves running the long way, their crests across it.  stir is
// how much the liquid lets them, a thick one less, and slower.  Two fields
// of small swells drift different ways at their own speeds, so what they
// make between them never comes round again.  Its rise (units) and its
// slope in the world's x and y; the liquid shader draws its surface by it,
// and the world shader the wet stone at its edge, so the two go together.
// waves: how high it rises, of what it would (r_waterwaves), not how fast.
#define LIQUID_SWELL \
	"uniform float waves;\n" \
	"float LiquidHash (vec2 p)\n" \
	"{\n" \
	"	vec3 h = fract (p.xyx * 0.1031);\n" \
	"	h += dot (h, h.yzx + 33.33);\n" \
	"	return fract ((h.x + h.y) * h.z);\n" \
	"}\n" \
	/* smooth noise, going from one value to the next a unit apart, and its slope */ \
	"vec3 LiquidNoise (vec2 x)\n" \
	"{\n" \
	"	vec2 i = floor (x), f = x - i;\n" \
	"	vec2 u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f);\n" \
	"	float a = LiquidHash (i), b = LiquidHash (i + vec2 (1.0, 0.0)), c = LiquidHash (i + vec2 (0.0, 1.0)), d = LiquidHash (i + vec2 (1.0, 1.0));\n" \
	"	float k = a - b - c + d;\n" \
	"	return vec3 (a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * vec2 (b - a + k * u.y, c - a + k * u.x));\n" \
	"}\n" \
	"vec3 Swell (vec2 p, float time, vec4 body, float stir)\n" \
	"{\n" \
	"	vec2 along = body.xy, across = vec2 (-along.y, along.x);\n" \
	"	vec2 q = vec2 (dot (p, along), dot (p, across));\n" \
	"	float height = stir * waves * clamp (sqrt (sqrt (body.z * body.w) / 512.0), 0.12, 1.5);\n" /* a long, narrow body's open water is less than its length */ \
	"	float len = 32.0 * pow (body.z / 256.0, 0.333);\n" /* the waves' length */ \
	"	vec2 crest = len * vec2 (1.0, clamp (sqrt (body.z / body.w), 1.0, 2.5));\n" \
	"	float t = time * sqrt (stir);\n" \
	"	vec3 a = LiquidNoise ((q - vec2 (1.8 * sqrt (len) * t, 0.0)) / crest);\n" \
	"	a.yz /= crest;\n" \
	/* a shorter chop, turned 35 degrees from the long way */ \
	"	float chop = len * 0.37;\n" \
	"	vec2 r = vec2 (0.82 * q.x - 0.57 * q.y, 0.57 * q.x + 0.82 * q.y);\n" \
	"	vec3 c = LiquidNoise ((r - vec2 (1.8 * sqrt (chop) * t, 0.0)) / chop + 17.0);\n" \
	"	c.yz = vec2 (0.82 * c.y + 0.57 * c.z, 0.82 * c.z - 0.57 * c.y) / chop;\n" \
	"	vec3 h = (1.6 * (a - vec3 (0.5, 0.0, 0.0)) + 0.5 * (c - vec3 (0.5, 0.0, 0.0))) * height;\n" \
	"	return vec3 (h.x, along * h.y + across * h.z);\n" \
	"}\n"

// Trace the light back through the same swell and disturbances that tilt
// the water. A raised surface shifts the intersection along the slant.
// Exaggerate the slope a little so the motion reads through the ripples,
// easing into an eight-unit limit on steep splashes. Reflected light
// travels the other way, so its signed depth is negative.
#define CAUSTIC_FOCUS "72.0"
#define CAUSTIC_WARP \
	"vec2 CausticPoint (vec2 at, vec2 slant, float depth, float time, vec4 body, float stir)\n" \
	"{\n" \
	"	vec3 surface = Swell (at, time, body, stir);\n" \
	"	if (simplace.x != 0.0)\n" \
	"		surface += texture2D (sim, at * simplace.xy + simplace.zw).zxy;\n" \
	"	vec2 offset = surface.x * slant - 0.5 * depth * surface.yz;\n" \
	"	return at + offset * inversesqrt (1.0 + dot (offset, offset) / 64.0);\n" \
	"}\n"

// BSP walls shade the bank in the world pass. Clipped Quake III triangles
// use the same wet edge and reflected light in the caustics pass.
#define LIQUID_BANK \
	"float BankWet (vec2 p, vec2 facing, float z, float time, vec4 body, float stir, float amount)\n" \
	"{\n" \
	"	float reach = 0.0;\n" \
	"	if (stir > 0.0 && z < 16.0)\n" \
	"		reach = 6.0 * max (Swell (p, time, body, stir).x, Swell (p, time - 0.8, body, stir).x - 0.3);\n" \
	"	if (simplace.x != 0.0 && z < 64.0)\n" \
	"		reach += 1.5 * max (texture2D (sim, (p + facing * 3.0) * simplace.xy + simplace.zw).w, 0.0);\n" \
	"	float lap = 8.0 + 3.0 * sin (p.x * 0.06 + p.y * 0.045);\n" \
	"	return 0.4 * amount * max (0.7 * (1.0 - smoothstep (lap - 3.0, lap + 3.0, z)), 1.0 - clamp ((z - reach) / 3.0, 0.0, 1.0));\n" \
	"}\n" \
	"float WaterBounce (vec3 pos, vec3 facing, float top, float time, vec4 body, float stir, float strength)\n" \
	"{\n" \
	"	float h = pos.z - top, limit = float (" GLSL_STRING (WATER_BOUNCE_HEIGHT) ");\n" \
	"	if (strength <= 0.0 || h <= 0.0 || h >= limit || facing.z >= 0.5) return 0.0;\n" \
	"	vec2 slant = 0.45 * facing.xy;\n" \
	"	vec2 p = CausticPoint (pos.xy + slant * h, -slant, -min (h, " CAUSTIC_FOCUS "), time, body, stir);\n" \
	"	vec2 q = vec2 (dot (p, body.xy), dot (p, vec2 (-body.y, body.x)));\n" \
	"	vec2 crest = sin (q * vec2 (0.12, 0.16) + vec2 (-1.3, 0.9) * time + sin (q.yx * 0.06 + time));\n" \
	"	float net = 1.0 - smoothstep (0.0, 0.46, abs (crest.x + crest.y));\n" \
	"	return 0.13 * strength * min (waves, 1.4) * net * (1.0 - smoothstep (8.0, limit, h));\n" \
	"}\n"

// The world surfaces whose texels are lit once a frame (gl_texel.c's
// texelsurf_t), as the marking pass and the compute shader read them:
// corner, xyz its plane at its first texel's corner, w its texture's width;
// s and t, xyz a texel along each of its texture's axes, s.w its texture's
// height; n, xyz its normal toward the eye, w the slots' lights reaching it,
// a bit each; rect, its first texel's place in the atlas and how many texels
// across and down; lights, xy from its texels to their places in the atlas,
// zw its live lights' first in their list and how many.  Then the texels
// seen: how many, the compute shader's groups for them, and each one's place
// in the atlas, x and y in 16 bits each.
#define TEXEL_SURFACES \
	"struct TexelSurface\n" \
	"{\n" \
	"	vec4 corner, s, t, n;\n" \
	"	ivec4 rect, lights;\n" \
	"};\n" \
	"layout (std430, binding = 1) readonly buffer TexelSurfaces\n" \
	"{\n" \
	"	TexelSurface surfs[];\n" \
	"};\n" \
	"layout (std430, binding = 3) buffer TexelList\n" \
	"{\n" \
	"	uint texelcount, texelgroups, texelgy, texelgz;\n" \
	"	uint texels[];\n" \
	"};\n" \
	"uniform int texelcap;\n"			/* how many the list holds */

// How much of a light reaches the point, for Lit and LiveLit below, in
// parts: pos, spot and its falloff's EXPONENT, the spot's INNER cone, its
// static cube's SIZE and whether it has a cube of what's MOVING, each as
// they say.
//
// LIT_FALLOFF: the light's falloff and spot at the point, f.  Whether it
// reaches the point at all, and its side of the surface, are found before
// any square root, so each of a surface's lights that doesn't reach a pixel
// costs it little.  The falloff's exponent is 3 or 4 for every light the
// bake makes (gl_enhance.c), so it's multiplied out, not raised by pow,
// which takes two of the GPU's slowest instructions.
#define LIT_FALLOFF \
	"	vec3 n = facenormal * side;\n" \
	"	vec3 d = pos.xyz - p;\n" \
	"	float dd = dot (d, d), dn = dot (d, n);\n" \
	"	if (dd >= pos.w * pos.w || dd < 1e-6 || dn <= 0.0)\n" \
	"		return 0.0;\n" \
	"	float rinv = inversesqrt (dd), dist = dd * rinv;\n" \
	"	float t = 1.0 - dd / (pos.w * pos.w), f = t * t * t;\n" \
	"	if (EXPONENT != 3.0)\n" \
	"		f = EXPONENT == 4.0 ? f * t : pow (t, EXPONENT);\n" \
	"	float width = min (48.0, pos.w * 0.16) * t;\n" \
	"	f *= dn * inversesqrt (dd + width * width);\n" \
	"	if (spot.w > -1.5)\n" \
	"	{\n" \
	"		float x = -dot (d, spot.xyz) * rinv;\n" \
	"		if (x <= spot.w)\n" \
	"			return 0.0;\n" \
	"		float inner = INNER;\n" \
	"		if (x < inner)\n" \
	"		{\n" \
	"			x = (x - spot.w) / (inner - spot.w);\n" \
	"			f *= x * x * (3.0 - 2.0 * x);\n" \
	"		}\n" \
	"	}\n"

// LIT_OFFSET: q, from the light to a texel's width of its cube off the
// surface toward it, so the surface doesn't shadow itself, qd its length
#define LIT_OFFSET \
	"	float texel = 2.0 * dist / SIZE;\n" \
	"	vec3 q = p + n * texel - pos.xyz;\n" \
	"	float qd = length (q);\n"

// LIT_AXES: two directions across q, a and b, and k, about a texel of the
// cube at qd, for the taps round q
#define LIT_AXES \
	"	vec3 a = normalize (cross (q, abs (q.z) < 0.9 * qd ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0)));\n" \
	"	vec3 b = normalize (cross (q, a));\n" \
	"	float k = 1.2 * qd / SIZE;\n"

// LIT_CUBE_SEEN: how much of the static world's cube (ST) lets the light
// through to the point, into seen; near a shadow's edge, at more taps
#define LIT_CUBE_SEEN \
	"	vec4 edge = vec4 (qd - 1.0 - texel);\n" \
	"	vec4 s1 = step (edge, vec4 (ST (q + a * k), ST (q - a * k), ST (q + b * k), ST (q - b * k)));\n" \
	"	seen = dot (s1, vec4 (0.25));\n" \
	"	if (seen > 0.0 && seen < 1.0)\n" \
	"		seen = 0.5 * seen + dot (step (edge, vec4 (ST (q + (a + b) * (1.6 * k)),\n" \
	"			ST (q - (a + b) * (1.6 * k)), ST (q + (a - b) * (1.6 * k)), ST (q - (a - b) * (1.6 * k)))), vec4 (0.125));\n"

// Moving casters are stored as distances from the light (DY). With a finite
// source, use nearby blockers to estimate how wide the shadow edge is at
// this receiver. A blocker close to the receiver leaves a sharp edge.
// Limit the filter footprint to one source radius so a close blocker
// cannot smear the shadow across narrow gaps between separate solids.
// This pass adds direct light only. Bounce is already in the lightmap,
// so a fully covered source should contribute nothing at full weight.
#define LIT_MOVING(weight,cover) \
	"		vec4 near = vec4 (qd - 2.0 - 0.02 * qd);\n" \
	"		float penumbra = 0.0;\n" \
	"		if (shadowsourceradius > 0.0)\n" \
	"		{\n" \
	"			float search = min (shadowsourceradius, 0.25 * qd);\n" \
	"			vec3 m = q / max (0.5 * search, k);\n" \
	"			vec4 depths = vec4 (DY (m + a), DY (m - a), DY (m + b), DY (m - b));\n" \
	"			float center = DY (q);\n" \
	"			vec4 hits = step (depths, near);\n" \
	"			float hit = step (center, near.x);\n" \
	"			float count = dot (hits, vec4 (1.0)) + hit;\n" \
	"			if (count > 0.0)\n" \
	"			{\n" \
	"				float blocker = (dot (depths, hits) + center * hit) / count;\n" \
	"				penumbra = min (search, shadowsourceradius * (qd - blocker) / max (blocker, 1.0));\n" \
	"			}\n" \
	"		}\n" \
	"		float blocked;\n" \
	"		if (penumbra > 2.26 * k)\n" \
	"		{\n" \
	"			vec3 m = q / penumbra;\n" \
	"			vec4 inner = vec4 (DY (m + 0.4 * a), DY (m - 0.4 * a), DY (m + 0.4 * b), DY (m - 0.4 * b));\n" \
	"			vec3 x = 0.85 * a + 0.35 * b, y = 0.35 * a - 0.85 * b;\n" \
	"			vec4 outer1 = vec4 (DY (m + x), DY (m - x), DY (m + y), DY (m - y));\n" \
	"			x = 0.85 * a - 0.35 * b; y = 0.35 * a + 0.85 * b;\n" \
	"			vec4 outer2 = vec4 (DY (m + x), DY (m - x), DY (m + y), DY (m - y));\n" \
	"			blocked = dot (step (inner, near) + step (outer1, near) + step (outer2, near), vec4 (1.0 / 12.0));\n" \
	"		}\n" \
	"		else\n" \
	"		{\n" \
	"			vec3 m = q / k;\n" \
	"			blocked = dot (step (vec4 (DY (m + a), DY (m - a), DY (m + b), DY (m - b)), near), vec4 (0.25));\n" \
	"			if (blocked > 0.0 && blocked < 1.0)\n" \
	"				blocked = 0.5 * blocked + dot (step (vec4 (DY (m + (a + b) * 1.6),\n" \
	"					DY (m - (a + b) * 1.6), DY (m + (a - b) * 1.6), DY (m - (a - b) * 1.6)), near), vec4 (0.125));\n" \
	"		}\n" \
	"		f *= 1.0 - max (blocked, " cover ") * " weight ";\n"

// Shared by the cutaway overlay and model skins. Blend the sightline
// through the pool with depth so adjacent pool bounds and overhangs
// have less influence. Ease in at the waterline and lose red first.
#define CUTAWAY_FOG \
	"vec4 CutawayFog (vec3 wpos, vec3 eye, out vec3 middle)\n" \
	"{\n" \
	"	float depth = max (top - wpos.z, 0.0);\n" \
	"	vec3 ray = wpos - eye;\n" \
	"	vec3 inv = (2.0 * step (vec3 (0.0), ray) - 1.0) / max (abs (ray), vec3 (0.001));\n" \
	"	vec3 a = (boxmin - eye) * inv, b = (vec3 (boxmax.xy, min (top, boxmax.z)) - eye) * inv;\n" \
	"	vec3 lo = min (a, b), hi = max (a, b);\n" \
	"	float first = max (max (lo.x, lo.y), max (lo.z, 0.0));\n" \
	"	float last = min (min (hi.x, hi.y), min (hi.z, 1.0));\n" \
	"	float path = length (ray) * max (last - first, 0.0);\n" \
	"	middle = mix (wpos, eye + ray * (0.5 * (first + last)), smoothstep (0.0, 48.0, path));\n" \
	"	float deep = smoothstep (0.0, 192.0, depth);\n" \
	"	float distance = depth + 0.55 * max (path - depth, 0.0);\n" \
	"	float opacity = (1.0 - exp (-murk.a * distance * (1.0 + 0.85 * deep))) * smoothstep (0.0, 24.0, depth);\n" \
	"	vec3 tint = murk.rgb * mix (vec3 (1.0), vec3 (0.52, 0.88, 1.05), deep);\n" \
	"	return vec4 (tint, opacity);\n" \
	"}\n"

#define MODEL_FOG \
	"uniform vec4 murk;\n" \
	"uniform vec3 boxmin, boxmax;\n" \
	"uniform float top;\n" \
	CUTAWAY_FOG

#define APPLY_MODEL_FOG \
	"	if (murk.a > 0.0 && worldpos.z < top)\n" \
	"	{\n" \
	"		vec3 middle;\n" \
	"		vec4 fog = CutawayFog (worldpos, campos, middle);\n" \
	"		c = mix (c, fog.rgb, fog.a);\n" \
	"	}\n"

static const char *world_fragment_source =
	FRAGMENT_COMMON
	SHADOW_COMMON
	"#define FLASH_SLOTS " GLSL_STRING (FLASH_SLOTS) "\n"
	"uniform float shadowsourceradius;\n"
	"uniform sampler2D lightmap;\n"
	"uniform bool animated;\n"
	"uniform vec2 texsize;\n"
	"uniform float pixellight;\n"
	"#if !COMPUTE\n"
	MODEL_FOG
	"#endif\n"
	"uniform vec3 campos;\n"
	"uniform sampler2D shlayer, shlayer2;\n"	// each light's share of the bake, beside the lightmap
	"uniform sampler2D sunlayer;\n"		// the sun's, likewise
	"#if TEXEL\n"
	// each texel's light this frame, worked out once (gl_texel.c): the lights
	// drawn here, with the sun's light in its maps, and how far in them it is
	"uniform sampler2D texellight;\n"
	"uniform vec4 texelat;\n"			// from the surface's texels to their place in that; its first texel's place
	"uniform vec2 texelext;\n"			// its last's, from its first's
	"uniform int texelflat;\n"			// its triangles on its plane, before any worn corners' roundings
	"#endif\n"
	"#if LIVE\n"
	// a row of four for each light: where and how far it reaches, its
	// colour now and falloff, its spot, its cube of what moves (gl_shadow.c)
	"layout (std140) uniform LiveLights\n"
	"{\n"
	"	vec4 livelight[LIVE_ROWS * 4];\n"
	"};\n"
	"uniform ivec4 livelist[LIVE_PER_SURFACE / 4];\n"	// the surface's lights, as rows, four to an element
	"uniform int livecount;\n"			// how many
	"uniform sampler2D livecubes;\n"		// every live light's cube of the static world, its faces three across and two down
	"uniform vec4 liveatlas;\n"			// their faces' size, the cubes to a row, and one over the atlas's width and height
	"uniform sampler2DArray livedirect;\n"	// their light in the bake, beside the lightmap, a layer for each style (gl_rsurf.c)
	"uniform vec4 livescale;\n"			// those styles' brightness now
	"#endif\n"
	"uniform sampler2D relief;\n"			// brightness's and joints' slopes along s and t (gl_relief.c)
	"uniform sampler2D litmap;\n"			// Quake's light in colour, from the map's .lit (gl_rsurf.c)
	"uniform sampler2D bakedir;\n"			// which way the bake's light comes from (rgb), how much of it that way (a) (gl_enhance.c)
	"uniform vec2 bakeshape;\n"			// direction texture enabled, blend to current lighting
	"#if !COMPUTE && !TEXEL\n"
	"vec3 incident = vec3 (0.0);\n"
	"void AddDirection (vec3 dir, vec3 color)\n"
	"{\n"
	"	if (bakeshape.y > 0.0)\n"
	"		incident += dir * dot (color, vec3 (0.3, 0.59, 0.11));\n"
	"}\n"
	"#else\n"
	"#define AddDirection(dir, color)\n"
	"#endif\n"
	"#if COMPUTE\n"
	"const float pooltop = -100000.0;\n"
	"vec3 facenormal;\n"					// the texel's surface's, toward the eye
	"#else\n"
	"uniform float pooltop;\n"
	"uniform vec3 facenormal;\n"			// the surface's own, flat
	"#endif\n"
	"uniform float classiclit;\n"			// 1: read it, not the lightmap's alpha
	LIGHT_HELD
	"uniform vec2 reliefk;\n"				// how strongly brightness stands out, how deep joints sit
	"uniform float wornedges;\n"			// how worn the corners are (gl_relief.c)
	"uniform float shlayered;\n"			// 1: the surface's light is the bake's (the world's own)
	"uniform bool sunplane;\n"			// flat world geometry in the static sun map
	FLASH_LIGHT (0)
	"#if FLASH_SLOTS > 1\n"
	FLASH_LIGHT (1) FLASH_LIGHT (2) FLASH_LIGHT (3)
	"#endif\n"
	"uniform vec4 flminlight;\n"
	"uniform float flsize;\n"
	"uniform float flscale;\n"
	"uniform vec4 flplane, flsaxis, fltaxis, fllm;\n"
	"uniform vec3 waterline;\n"			// liquid height, surface motion and reflected light strength
	"uniform vec4 shore;\n"				// its body (LIQUID_SWELL)
	"uniform vec4 lineglow;\n"			// lava's or slime's glow up the wall from it, and how high (w 0: none)
	"uniform vec4 linestain;\n"			// what the stone is taken to where it's wet through (water: black); how much the glow outshines that
	"uniform float wetrim;\n"			// how strongly all of that shows (r_wetrim)
	"uniform float wettime;\n"
	"uniform sampler2D sim;\n"			// its body moving (gl_liquidsim.c): slope, level and the highest mark lately
	"uniform vec4 simplace;\n"			// from the world's x and y to where in that (x 0: still)
	"uniform sampler2D marks;\n"			// weapons' marks and blood (gl_marks.c)
	"uniform vec4 markat;\n"				// the surface's table of them in that, its texturemins; x -1: none
	"uniform float fence;\n"				// a fence's texture: its alpha says where its holes are (gl_draw.c), not its glow
	"#if !COMPUTE\n"
	"varying vec3 worldpos;\n"
	"varying vec3 worldnormal;\n"
	"#endif\n"
	LIQUID_SWELL
	CAUSTIC_WARP
	LIQUID_BANK
	FLASH_SEEN
	"#if FLASHES\n"
	// on Quake II's maps, which have no bake: a light at each pixel, on the
	// side of the surface that's seen
	"uniform float flforeign;\n"
	FLASH_GIVES
	"vec3 ForeignFlash (vec4 pos, vec4 col, samplerCube c, vec3 p)\n"
	"{\n"
	"	vec3 n = dot (flplane.xyz, campos) < flplane.w ? -flplane.xyz : flplane.xyz, d = pos.xyz - p;\n"
	"	float far = length (d), slope = dot (n, d) / max (far, 0.001);\n"
	"	if (far >= pos.w || slope <= 0.0)\n"
	"		return vec3 (0.0);\n"
	"	vec3 q = n * (2.0 * far / flsize) - d;\n"
	"	return col.rgb * (flscale * Gives (pos.w, far, slope) * mix (1.0, Seen (c, q, length (q)), col.a));\n"
	"}\n"
	// the four lightmap samples round g (in samples, the nearer at a whole
	// number), each one's weight
	"vec4 FlashWeights (vec2 g)\n"
	"{\n"
	"	vec2 f = fract (g);\n"
	"	return vec4 ((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n"
	"}\n"
	// one light at those four samples: Quake's light into ql, the enhanced
	// into light, as much as p sees of it.  Where the samples are in the
	// surface's texture, and their weights, are worked out here from g, not
	// kept through the four lights: kept, they were too many registers for
	// Intel's driver to draw 16 pixels at once.  Its cube is read a texel's
	// width off the surface toward the light, as the map lights' are: a
	// blast against a wall lights the wall almost along it, where a texel of
	// the cube spans a long way of the wall and its far part shadows itself,
	// in rings parallel to the edges of the cube's faces.
	"void Flash (vec4 pos, float minlight, vec4 col, samplerCube c, vec3 p, vec2 g, inout vec4 ql, inout vec3 light)\n"
	"{\n"
	"	float pd = dot (pos.xyz, flplane.xyz) - flplane.w;\n"
	"	float rad = pos.w - abs (pd);\n"
	"	if (rad <= minlight)\n"
	"		return;\n"
	"	vec3 impact = pos.xyz - flplane.xyz * pd;\n"
	"	vec2 at = vec2 (dot (impact, flsaxis.xyz) + flsaxis.w - fllm.x, dot (impact, fltaxis.xyz) + fltaxis.w - fllm.y)\n"
	"		- (floor (g) - fllm.zw) * 16.0;\n"	// from the first sample, in the texture's units
	"	vec4 sd = floor (abs (at.x - vec4 (0.0, 16.0, 0.0, 16.0)));\n"
	"	vec4 td = floor (abs (at.y - vec4 (0.0, 0.0, 16.0, 16.0)));\n"
	"	vec4 lit = rad - max (sd, td) - floor (min (sd, td) * 0.5);\n"
	"	lit *= vec4 (greaterThan (lit, vec4 (minlight)));\n"
	"	if (lit == vec4 (0.0))\n"
	"		return;\n"
	"	float texel = 2.0 * distance (pos.xyz, p) / flsize;\n"
	"	vec3 q = p + flplane.xyz * (pd < 0.0 ? -texel : texel) - pos.xyz;\n"
	"	float s = mix (1.0, Seen (c, q, length (q)), col.a);\n"
	"	ql += lit * s;\n"
	"	light += dot (FlashWeights (g), flscale * pow (lit / 128.0, vec4 (2.2)) * s) * col.rgb;\n"
	"}\n"
	"#endif\n"
	// how much of light c reaches the point.  The static world's cube is
	// read a texel's width off the surface toward the light, so the
	// surface doesn't shadow itself.  side: 1 or -1, as the face is seen
	// from its front or its back, its normal turned that way here; a
	// turned copy kept through the lights was one too many registers for
	// Intel's driver to draw 16 pixels at once.
	"#define EXPONENT shcol[c].a\n"
	"#define INNER shmore[c].x\n"
	"#define SIZE shadowsize\n"
	"#define MOVING (shmore[c].y > 0.5)\n"
	"float Lit (int c CUBE_PARAMS, vec3 p, float side)\n"
	"{\n"
	"	vec4 pos = shpos[c], spot = shspot[c];\n"
	"	float seen;\n"
	LIT_FALLOFF
	LIT_OFFSET
	LIT_AXES
	LIT_CUBE_SEEN
	"	if (seen <= 0.0)\n"
	"		return 0.0;\n"
	"	if (MOVING)\n"
	"	{\n"
	LIT_MOVING ("1.0", "shmore[c].w")
	"	}\n"
	"	AddDirection (d * rinv, shcol[c].rgb * (f * seen));\n"
	"	return f * seen;\n"
	"}\n"
	// every light drawn live: the light's own row of the table, its cube
	// of the static world in the atlas, and its cube of what moves if it
	// has one (gl_shadow.c), the slots' size (shadowsize)
	"#if LIVE\n"
	"#undef EXPONENT\n"
	"#undef INNER\n"
	"#undef SIZE\n"
	"#undef MOVING\n"
	"#undef ST\n"
	"#undef DY\n"
	"#define EXPONENT col.a\n"
	"#define INNER more.x\n"
	"#define SIZE shadowsize\n"
	"#define MOVING (more.y > 0.5)\n"
	"#define DY(d) texture (shdy, vec4 (d, more.y - 1.0)).r\n"
	// how much of the light's cube (row of the atlas's lights) lets it
	// through to q, edge its distance less a little: its face picked once,
	// as a cube map's would be, and the four texels round q read at once,
	// each lit or not, weighed by how near q is to it.  Faces 0 to 5 (+x,
	// -x, +y, -y, +z, -z) lie three across and two down.  One read, not
	// one at each tap round q, each picking its face: those were two
	// thirds of the time every light live took.
	"float LiveCube (vec3 q, float edge, float row, float depth)\n"
	"{\n"
	"	vec3 a = abs (q), sm;\n"			// the face's s and t, and the major axis
	"	vec2 face;\n"						// its place among the six
	"	if (a.x >= a.y && a.x >= a.z)\n"
	"	{\n"
	"		sm = vec3 (q.x > 0.0 ? -q.z : q.z, -q.y, a.x);\n"
	"		face = vec2 (q.x > 0.0 ? 0.0 : 1.0, 0.0);\n"
	"	}\n"
	"	else if (a.y >= a.z)\n"
	"	{\n"
	"		sm = vec3 (q.x, q.y > 0.0 ? q.z : -q.z, a.y);\n"
	"		face = q.y > 0.0 ? vec2 (2.0, 0.0) : vec2 (0.0, 1.0);\n"
	"	}\n"
	"	else\n"
	"	{\n"
	"		sm = vec3 (q.z > 0.0 ? q.x : -q.x, -q.y, a.z);\n"
	"		face = vec2 (q.z > 0.0 ? 1.0 : 2.0, 1.0);\n"
	"	}\n"
	"	float size = liveatlas.x, across = mod (row, liveatlas.y);\n"
	"	vec2 uv = clamp ((sm.xy / sm.z * 0.5 + 0.5) * size - 0.5, 0.0, size - 1.0);\n"	// from the first texel's centre
	"	vec2 i = min (floor (uv), size - 2.0), w = uv - i;\n"
	"	vec2 at = vec2 (across * 3.0 + face.x, (row - across) / liveatlas.y * 2.0 + face.y) * size + i + 1.0;\n"
	"	vec4 s = step (vec4 (edge), textureGather (livecubes, at * liveatlas.zw));\n"	// (i, i+1), (i+1, i+1), (i+1, i), (i, i)
	// Fade in a six-texel tent under water. Each axis sums to nine.
	// Keep gathers inside this face and bias for the wider footprint.
	"	float seen = mix (mix (s.w, s.z, w.x), mix (s.x, s.y, w.x), w.y);\n"
	"#if !COMPUTE\n"
	"	if (depth > 0.0 && shadowsourceradius > 0.0)\n"
	"	{\n"
	"		float sum = 0.0;\n"
	"		float bias = 6.0 * sm.z / size;\n"
	"		for (int y = -2; y <= 2; y += 2)\n"
	"		for (int x = -2; x <= 2; x += 2)\n"
	"		{\n"
	"			vec2 off = vec2 (x, y);\n"
	"			vec2 tap = clamp (i + off, 0.0, size - 2.0);\n"
	"			vec4 lit = (x == 0 && y == 0) ? s : step (vec4 (edge - bias),\n"
	"				textureGather (livecubes, (at - i + tap) * liveatlas.zw));\n"
	"			vec4 wx = 3.0 - abs (off.x + vec4 (0,1,1,0) - w.x);\n"
	"			vec4 wy = 3.0 - abs (off.y + vec4 (1,1,0,0) - w.y);\n"
	"			sum += dot (lit, wx * wy);\n"
	"		}\n"
	"		seen = mix (seen, sum / 81.0, smoothstep (0.0, 64.0, depth) * min (1.0, shadowsourceradius * 0.25));\n"
	"	}\n"
	"#endif\n"
	"	return seen;\n"
	"}\n"
	// every light drawn live, from its row of the table: from its cube
	// (row of the atlas), and its cube of what moves (layer more.y - 1) if
	// it has one, the slots' lights as the rest.  Each cube is read a texel
	// of its own off the surface.
	"float LiveLit (vec4 pos, vec4 col, vec4 spot, vec4 more, vec3 p, float side, float row)\n"
	"{\n"
	"	float seen;\n"
	LIT_FALLOFF
	"	{\n"
	"		float texel = 2.0 * dist / liveatlas.x;\n"
	"		vec3 q = p + n * texel - pos.xyz;\n"
	"		seen = LiveCube (q, length (q) - 1.0 - texel, row, pooltop - p.z);\n"
	"	}\n"
	"	if (seen <= 0.0)\n"
	"		return 0.0;\n"
	"	if (MOVING)\n"
	"	{\n"
	LIT_OFFSET
	LIT_AXES
	LIT_MOVING ("more.z", "more.w")
	"	}\n"
	"	AddDirection (d * rinv, col.rgb * (f * seen));\n"
	"	return f * seen;\n"
	"}\n"
	"#endif\n"
	// Compare at each shadow-map texel centre, where its depth was rasterized.
	// A flat receiver has a different expected depth at each tap.
	"float SunTapGap (vec2 cell, vec2 offset, float depth, vec2 slope)\n"
	"{\n"
	"	vec2 at = clamp (floor (cell + offset) + 0.5, vec2 (0.5), vec2 (sunv.w - 0.5));\n"
	"	return depth + dot (at - cell, slope) - texture2D (sunst, at / sunv.w).r;\n"
	"}\n"
	// Taps behind the receiver plane see geometry beyond its edge or empty
	// space. Leave those taps out of the filter.
	"vec2 SunCoverage (vec4 gap, bool plane)\n"
	"{\n"
	"	vec4 valid = plane ? step (vec4 (-0.25), gap) : vec4 (1.0);\n"
	"	return vec2 (dot (step (gap, vec4 (plane ? 0.08 : 0.0)), valid), dot (valid, vec4 (1.0)));\n"
	"}\n"
	// The static map contains the flat world receiver. Moving brushes and
	// nonplanar surfaces use the existing normal offset and depth bias.
	"float SunLit (vec3 p, vec3 n, bool plane, out float inmap)\n"
	"{\n"
	"	float texel = 1.0 / (sunu.w * sunv.w);\n"
	"	vec3 rel = p + n * (plane ? -0.5 : texel) - sunpos.xyz;\n"
	"	vec2 uv = 0.5 + vec2 (dot (rel, sunu.xyz), dot (rel, sunv.xyz)) * sunu.w;\n"
	"	vec2 e = abs (uv - 0.5);\n"
	"	inmap = clamp ((0.5 - max (e.x, e.y)) * 20.0, 0.0, 1.0);\n"
	"	float ndotl = dot (n, sundir);\n"
	"	if (sunpos.w <= 0.0 || inmap <= 0.0 || ndotl <= 0.0)\n"
	"		return 0.0;\n"
	"	float depth = -dot (rel, sundir) - (plane ? 0.0 : 1.0 + texel);\n"
	"	vec2 slope = plane ? texel * vec2 (dot (n, sunu.xyz), dot (n, sunv.xyz)) / ndotl : vec2 (0.0);\n"
	"	vec2 cell = uv * sunv.w;\n"
	"	vec2 cover = SunCoverage (vec4 (SunTapGap (cell, vec2 (1.2, 0.0), depth, slope),\n"
	"		SunTapGap (cell, vec2 (-1.2, 0.0), depth, slope), SunTapGap (cell, vec2 (0.0, 1.2), depth, slope),\n"
	"		SunTapGap (cell, vec2 (0.0, -1.2), depth, slope)), plane);\n"
	"	if (cover.y < 4.0 || (cover.x > 0.0 && cover.x < cover.y))\n"
	"	{\n"
	"		cover += SunCoverage (vec4 (SunTapGap (cell, vec2 (1.92, 1.92), depth, slope),\n"
	"			SunTapGap (cell, vec2 (-1.92, -1.92), depth, slope), SunTapGap (cell, vec2 (1.92, -1.92), depth, slope),\n"
	"			SunTapGap (cell, vec2 (-1.92, 1.92), depth, slope)), plane);\n"
	"	}\n"
	// When the shadow map misses every tap, keep the baked sunlight.
	"	if (cover.y <= 0.0)\n"
	"	{\n"
	"		inmap = 0.0;\n"
	"		return 0.0;\n"
	"	}\n"
	"	if (cover.x <= 0.0)\n"
	"		return 0.0;\n"
	"	return ndotl * (cover.x / cover.y) * (1.0 - SunShadow (p));\n"
	"}\n"
	"#if COMPUTE\n"
	TEXEL_SURFACES
	// each texel seen this frame (gl_texel.c): the lights drawn here and the
	// sun lit as the world shader would light them at the texel's centre,
	// half a unit off its surface toward the eye, but once for all the pixels
	// it covers; the world shader takes the light they had in the bake out
	"layout (std430, binding = 2) readonly buffer TexelLights\n"
	"{\n"
	"	int texellights[];\n"				// the surfaces' live lights, as rows of their table
	"};\n"
	"layout (r32ui, binding = 0) readonly uniform uimage2D texelmarks;\n"
	"layout (rgba16f, binding = 1) writeonly uniform image2D texellit;\n"
	"layout (local_size_x = 64) in;\n"
	"void main ()\n"
	"{\n"
	"	uint i = gl_GlobalInvocationID.x;\n"
	"	if (i >= min (texelcount, uint (texelcap)))\n"
	"		return;\n"
	"	ivec2 a = ivec2 (texels[i] & 0xffffu, texels[i] >> 16);\n"
	"	TexelSurface s = surfs[imageLoad (texelmarks, a).r & 0xfffu];\n"
	"	vec2 c = vec2 (a - s.rect.xy) + 0.5;\n"
	"	facenormal = s.n.xyz;\n"
	"	vec3 p = s.corner.xyz + c.x * s.s.xyz + c.y * s.t.xyz + facenormal * 0.5;\n"
	"	vec3 light = vec3 (0.0);\n"
	"	float inmap = 0.0;\n"
	"#if LIVE\n"
	"	for (int j = 0; j < s.lights.w; j++)\n"
	"	{\n"
	"		int r = texellights[s.lights.z + j], k = r * 4;\n"
	"		vec4 pos = livelight[k], col = livelight[k + 1], spot = livelight[k + 2], more = livelight[k + 3];\n"
	"		if (col.r + col.g + col.b > 0.0)\n"
	"			light += col.rgb * LiveLit (pos, col, spot, more, p, 1.0, float (r));\n"
	"	}\n"
	"#else\n"
	"	int mask = int (s.n.w);\n"
	"	for (int j = 0; j < shcount; j++)\n"
	"		if ((mask & (1 << j)) != 0)\n"
	"			light += shcol[j].rgb * Lit (j, p, 1.0);\n"
	"#endif\n"
	"	if (sunpos.w > 0.0)\n"
	"	{\n"
	"		float lit = SunLit (p, facenormal, s.t.w > 0.5, inmap);\n"
	"		light += suncol * inmap * lit;\n"
	"	}\n"
	"	imageStore (texellit, a, vec4 (light, inmap));\n"
	"}\n"
	"#else\n"
	"float SurfaceShape (vec2 lc, vec3 p, vec3 nr, float side, float wet, vec3 light, inout float sheen)\n"
	"{\n"
	"	float shape = 1.0;\n"
	"	if (bakeshape.x > 0.5)\n"
	"	{\n"
	"		vec4 bd = texture2D (bakedir, lc);\n"
	"		vec3 bl = bd.rgb * 2.0 - 1.0;\n"
	// Translate and rotate away from the bake without snapping. Opposing
	// lights cancel and diffuse bounce reduces the directional contrast.
	"#if !TEXEL\n"
	"		if (bakeshape.y > 0.0)\n"
	"		{\n"
	"			float lum = max (dot (light, vec3 (0.3, 0.59, 0.11)), 0.0001);\n"
	"			vec3 current = incident / max (lum, length (incident));\n"
	"			float blend = bakeshape.y;\n"
	"#if !LIVE\n"
	// With a limited set of shadow lights the bake still supplies the rest.
	"			blend *= length (current);\n"
	"#endif\n"
	"			bl = mix (bl * bd.a, current, blend);\n"
	"			bd.a = min (length (bl), 1.0);\n"
	"			bl /= max (length (bl), 0.0001);\n"
	"		}\n"
	"#endif\n"
	// The wet film above the water reflects the dominant light. Use the
	// relief normal for broken highlights and the final shadowed light below.
	"		if (wet > 0.0 && lineglow.w == 0.0 && worldpos.z >= waterline.x)\n"
	"		{\n"
	"			vec3 v = normalize (campos - p), normal = normalize (nr);\n"
	"			float spec = clamp (dot (reflect (-v, normal), bl), 0.0, 1.0);\n"
	"			float grazing = 1.0 - clamp (dot (v, normal), 0.0, 1.0);\n"
	"			sheen = wet * bd.a * (0.75 * pow (spec, 16.0) + 0.14 * grazing * grazing);\n"
	"		}\n"
	"		shape = mix (1.0, clamp (dot (nr, bl) / max (side * dot (facenormal, bl), max (0.2 * length (bl), 0.0001)), 0.0, 2.0), bd.a);\n"
	"	}\n"
	"	return shape;\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 st = gl_TexCoord[0].xy * texsize;\n"
	"	vec2 off = (floor (st) + 0.5 - st) * pixellight;\n"
	"	vec2 lc = gl_TexCoord[1].xy + off / (16.0 * 128.0);\n"
	"	vec4 lm = texture2D (lightmap, lc);\n"
	"	vec3 light = lm.rgb;\n"
	"	float keep = 1.0, flash = 0.0, wear = gl_TexCoord[1].z;\n"	// a worn corner's, 1 along its rounding's middle
	// stone beside water is darker where it's wet: under the water's level,
	// which rises and falls with its swell, running up the stone six times
	// as high; fresh just above, where the swell last reached; and damp in a
	// band above that, higher in places.  Worked out first, so the position
	// needn't be kept through the lighting: kept, it was enough for Intel's
	// driver to draw 8 pixels at a time, not 16.  Taken at the texel's
	// centre, as the light is (below), worked out here on its own: kept from
	// here for the light, the slopes across the screen tipped it too.
	"	float sheen = 0.0, wet = 0.0;\n"
	"	if (waterline.x > -60000.0)\n"
	"	{\n"
	"		vec2 wx = dFdx (st), wy = dFdy (st);\n"
	"		float wd = wx.x * wy.y - wx.y * wy.x;\n"
	"		vec3 at = worldpos;\n"
	"		if (abs (wd) > 1e-6)\n"
	"			at += (dFdx (worldpos) * (off.x * wy.y - off.y * wy.x) + dFdy (worldpos) * (off.y * wx.x - off.x * wx.y)) / wd;\n"
	"		float z = at.z - waterline.x;\n"
	"		wet = BankWet (at.xy, facenormal.xy, z, wettime, shore, waterline.y, wetrim);\n"
	// lava's glow, or slime's, up the wall from where it meets it,
	// fading as it goes, and under it to the depth it's seen: light of
	// its own, eleven times the stone's colour (Quake's light
	// too, so the share drawn here stays as it was), lying over the
	// stone's char or stain as strongly as it is.  All here, so nothing
	// more is held through the lighting.
	"		if (lineglow.w > 0.0)\n"
	"		{\n"
	"			float band = clamp (1.0 - max (z, 0.0) / lineglow.w, 0.0, 1.0);\n"
	"			band *= band * clamp ((z + 8.0) / 8.0, 0.0, 1.0) * wetrim;\n"
	"			lm.rgb += lineglow.rgb * (band * 11.0) / Held (lm, lc);\n"		// it's the liquid's own: nothing holds it
	"			light = lm.rgb;\n"
	"			wet *= 1.0 - band * linestain.a;\n"
	"		}\n"
	"	}\n"
	// only the brightness of Quake's light is kept for the lights below to
	// be weighed against, not its colour
	"	float lmlum = dot (lm.rgb, vec3 (0.3, 0.59, 0.11)) + 1e-4;\n"
	"	vec3 held = vec3 (1.0);\n"
	"	vec2 dsx = dFdx (st), dsy = dFdy (st);\n"
	"	vec3 dpx = dFdx (worldpos), dpy = dFdy (worldpos);\n"
	"	if (enhanced > 0.5)\n"
	"	{\n"
	// how far across and down the screen, in pixels, the texel's centre is
	// from here: what changes over the surface (where it is, a worn
	// corner's rounding and wear) is taken there, along its change across
	// the screen, so each texel shows one value
	"		float det = dsx.x * dsy.y - dsx.y * dsy.x;\n"
	"		vec2 tocentre = abs (det) > 1e-6 ? vec2 (off.x * dsy.y - off.y * dsy.x, off.y * dsx.x - off.x * dsx.y) / det : vec2 (0.0);\n"
	"		vec3 p = worldpos + tocentre.x * dpx + tocentre.y * dpy;\n"
	"		vec3 n = normalize (worldnormal + tocentre.x * dFdx (worldnormal) + tocentre.y * dFdy (worldnormal));\n"	// a worn corner's rounding's
	"		float side = 1.0;\n"		// the flat face's normal is facenormal * side
	"		wear += tocentre.x * dFdx (wear) + tocentre.y * dFdy (wear);\n"
	"		if (dot (facenormal, campos - worldpos) < 0.0)\n"
	"		{\n"
	"			n = -n;\n"
	"			side = -1.0;\n"
	"		}\n"
	"		p += n * 0.5;\n"
	// the relief: the slope between this texel and its neighbours along the
	// texture's axes, at the mip level the texels' size on screen picks
	"		vec3 nr = n;\n"
	"		vec4 rf = (texture2D (relief, st / texsize) * 255.0 - 127.0) / 127.0;\n"	// still where every pixel goes alike: its mip level needs the slope across the screen
	"		if (reliefk.x + reliefk.y > 0.0 && abs (det) > 1e-6)\n"
	"		{\n"
	"			vec2 slope = reliefk.x * rf.xy + reliefk.y * rf.zw;\n"
	"			vec3 ws = normalize ((dpx * dsy.y - dpy * dsx.y) / det), wt = normalize ((dpy * dsx.x - dpx * dsy.x) / det);\n"
	// left long, not normalised: a slope toward a light gains what one away
	// loses, so the wall keeps its brightness and only its light moves
	"			nr = 3.0 * (slope.x * ws + slope.y * wt) + n;\n"
	"		}\n"
	// The texel atlas only draws static surfaces. Finish their shape
	// before the light loop to keep the relief normal out of its registers.
	"#if TEXEL\n"
	"		float shape = SurfaceShape (lc, p, nr, side, wet, light, sheen);\n"
	"#endif\n"
	// lit once a texel (TEXEL): all but worn corners' roundings, which lie
	// off the face's plane and are lit here by the pixel as without it
	"#if TEXEL\n"
	"		bool fromtexel = gl_PrimitiveID < texelflat;\n"
	"#else\n"
	"		const bool fromtexel = false;\n"
	"#endif\n"
	// every light drawn live: their light in the bake out, style by style,
	// then each light reaching the surface, from its row; one switched off
	// is passed by
	"#if LIVE\n"
	"		if (shlayered > 0.5 && (livecount > 0 || any(notEqual(livescale, vec4(0.0)))))\n"
	"		{\n"
	"			light -= texture (livedirect, vec3 (lc, 0.0)).rgb * livescale.x;\n"
	"			if (livescale.y != 0.0)\n"
	"				light -= texture (livedirect, vec3 (lc, 1.0)).rgb * livescale.y;\n"
	"			if (livescale.z != 0.0)\n"
	"				light -= texture (livedirect, vec3 (lc, 2.0)).rgb * livescale.z;\n"
	"			if (livescale.w != 0.0)\n"
	"				light -= texture (livedirect, vec3 (lc, 3.0)).rgb * livescale.w;\n"
	// each light's row read whole at once, so the loop waits on one read a
	// light, not one for its colour and then one for the rest
	"			if (!fromtexel)\n"
	"				for (int i = 0; i < livecount; i++)\n"
	"				{\n"
	"					int r = livelist[i >> 2][i & 3], c = r * 4;\n"
	"					vec4 pos = livelight[c], col = livelight[c + 1], spot = livelight[c + 2], more = livelight[c + 3];\n"
	"					if (col.r + col.g + col.b > 0.0)\n"
	"						light += col.rgb * LiveLit (pos, col, spot, more, p, side, float (r));\n"
	"				}\n"
	"		}\n"
	"#else\n"
	"		if (shlayered > 0.5 && shcount > 0)\n"
	"		{\n"
	"			vec4 baked = texture2D (shlayer, lc);\n"
	// their shares of the bake out first, so they aren't kept while the
	// lights are drawn
	"			vec3 direct = shcol[0].rgb * baked.x + shcol[1].rgb * baked.y;\n"
	"#if SHADOW_SLOTS > 2\n"
	"			vec4 baked2 = texture2D (shlayer2, lc);\n"
	"			direct += shcol[2].rgb * baked.z + shcol[3].rgb * baked.w\n"
	"				+ shcol[4].rgb * baked2.x + shcol[5].rgb * baked2.y + shcol[6].rgb * baked2.z + shcol[7].rgb * baked2.w;\n"
	"#endif\n"
	"			light -= direct;\n"
	"#if CUBE_ARRAYS\n"
	"			if (!fromtexel)\n"
	"				for (int i = 0; i < shcount; i++)\n"
	"					if ((shmask & (1 << i)) != 0)\n"
	"						light += shcol[i].rgb * Lit (i, p, side);\n"
	"#else\n"
	"			light += " SHADOW_LIT (0) ";\n"
	"			light += " SHADOW_LIT (1) ";\n"
	"#if SHADOW_SLOTS > 2\n"
	"			light += " SHADOW_LIT (2) ";\n"
	"			light += " SHADOW_LIT (3) ";\n"
	"			light += " SHADOW_LIT (4) ";\n"
	"			light += " SHADOW_LIT (5) ";\n"
	"			light += " SHADOW_LIT (6) ";\n"
	"			light += " SHADOW_LIT (7) ";\n"
	"#endif\n"
	"#endif\n"
	"		}\n"
	"#endif\n"
	// lit once a texel, every light's and the sun's in its maps as worked out
	// for it, the sun's share of the bake out by how far in them it is; or
	// the sun's here
	"#if TEXEL\n"
	"		if (fromtexel)\n"
	"		{\n"
	"			if (shlayered > 0.5)\n"
	"			{\n"
	"				vec4 tl = texelFetch (texellight, ivec2 (clamp (floor (st) + texelat.xy, texelat.zw, texelat.zw + texelext)), 0);\n"
	"				light += tl.rgb;\n"
	"				if (sunpos.w > 0.0)\n"
	"					light -= suncol * tl.a * texture2D (sunlayer, lc).r;\n"
	"			}\n"
	"		}\n"
	"		else\n"
	"#endif\n"
	"		if (shlayered > 0.5 && sunpos.w > 0.0)\n"
	"		{\n"
	"			bool plane = sunplane && fence < 0.5 && dot (n, facenormal * side) > 0.9999;\n"
	"			float inmap, lit = SunLit (p, facenormal * side, plane, inmap);\n"
	"			AddDirection (sundir, suncol * (inmap * lit));\n"
	"			light += suncol * inmap * (lit - texture2D (sunlayer, lc).r);\n"
	"		}\n"
	"#if !TEXEL\n"
	"		float shape = SurfaceShape (lc, p, nr, side, wet, light, sheen);\n"
	"#endif\n"
	"		light = max (light * shape, vec3 (0.0));\n"
	"		keep = min ((dot (light, vec3 (0.3, 0.59, 0.11)) + 1e-4) / lmlum, 2.0);\n"
	"		held = Held (texture2D (lightmap, lc), lc);\n"
	"		light *= held;\n"
	"#if FLASHES\n"
	"		float reach = flpos0.w;\n"
	"#if FLASH_SLOTS > 1\n"
	"		reach += flpos1.w + flpos2.w + flpos3.w;\n"
	"#endif\n"
	"		if (reach > 0.0)\n"
	"		{\n"
	"			vec2 g = lc * 128.0 - 0.5;\n"		// lightmap samples, the nearer at a whole number
	"			vec4 ql = vec4 (0.0);\n"
	"			Flash (flpos0, flminlight.x, flcol0, flcube0, p, g, ql, light);\n"
	"#if FLASH_SLOTS > 1\n"
	"			Flash (flpos1, flminlight.y, flcol1, flcube1, p, g, ql, light);\n"
	"			Flash (flpos2, flminlight.z, flcol2, flcube2, p, g, ql, light);\n"
	"			Flash (flpos3, flminlight.w, flcol3, flcube3, p, g, ql, light);\n"
	"#endif\n"
	"			if (ql != vec4 (0.0))\n"
	"			{\n"
	"				vec2 b = (floor (g) + 0.5) / 128.0;\n"
	"				vec4 a = keep * vec4 (texture2D (lightmap, b).a, texture2D (lightmap, b + vec2 (1.0 / 128.0, 0.0)).a,\n"
	"					texture2D (lightmap, b + vec2 (0.0, 1.0 / 128.0)).a, texture2D (lightmap, b + vec2 (1.0 / 128.0)).a);\n"
	"				flash = dot (FlashWeights (g), min (a + floor (ql) / 255.0, 1.0) - a);\n"
	"			}\n"
	"		}\n"
	"#endif\n"
	"	}\n"
	// only now, so the lighting has its registers; and from st, as the
	// relief is, so the texture's place and the texel's aren't both kept
	// through the lighting
	"	vec4 t = texture2D (tex, st / texsize);\n"
	"	if (fence > 0.5)\n"
	"	{\n"
	"		if (t.a < 0.5)\n"
	"			discard;\n"
	"		t.a = 1.0;\n"
	"	}\n"
	"	float glow = (1.0 - t.a) * fullbrights;\n"
	// Sample the bound animation frame before decals. Alpha marks the
	// non-emitting fraction. Keep spill on the surrounding material.
	"	if (animated && enhanced > 0.5 && fullbrights > 0.0)\n"
	"	{\n"
	"		vec2 uv = st / texsize, d = 2.0 / texsize;\n"
	"		vec4 a = texture2D (tex, uv + vec2 (d.x, 0.0));\n"
	"		vec4 b = texture2D (tex, uv - vec2 (d.x, 0.0));\n"
	"		vec4 c = texture2D (tex, uv + vec2 (0.0, d.y));\n"
	"		vec4 e = texture2D (tex, uv - vec2 (0.0, d.y));\n"
	"		vec3 emit = a.rgb * (1.0 - a.a) + b.rgb * (1.0 - b.a)\n"
	"			+ c.rgb * (1.0 - c.a) + e.rgb * (1.0 - e.a);\n"
	"		light += 0.045 * emit * (1.0 - glow);\n"
	"	}\n"
	// a mark or blood on this texel: its colour over the texture's, as much
	// as it covers, lit as the wall is; a weld while it's hot, or a drop of
	// lava or slime, covers it wholly and glows, past its own colour when
	// it's hottest.  The surface's table says which tile of the layer holds
	// each 32 texels square of it.
	"	float hot = 0.0;\n"
	"	if (markat.x >= 0.0)\n"
	"	{\n"
	"		vec2 m = floor (st - markat.zw);\n"		// texturemins are whole: floor (st) isn't kept from the top for this
	"		vec2 cell = floor (m / 32.0);\n"
	"		if (cell.x >= 0.0 && cell.y >= 0.0 && cell.x < 16.0 && cell.y < 16.0)\n"
	"		{\n"
	"			vec4 e = texture2D (marks, (markat.xy + cell + 0.5) / 2048.0);\n"
	"			if (e.a > 0.5)\n"
	"			{\n"
	"				vec4 k = texture2D (marks, (floor (e.xy * 255.0 + 0.5) * 32.0 + m - cell * 32.0 + 0.5) / 2048.0);\n"
	"				float a = k.a * (255.0 / 127.0), cover = min (a, 1.0) * e.b, g = (a - 128.0 / 127.0) * " MARK_GLOW ";\n"
	"				t.rgb = mix (t.rgb, k.rgb, cover);\n"
	"				glow = max (glow * (1.0 - cover), min (g, 1.0) * e.b);\n"
	"				hot = max (g - 1.0, 0.0) * e.b;\n"
	"			}\n"
	"		}\n"
	"	}\n"
	"	vec3 classic = classiclit > 0.5 ? texture2D (litmap, lc).rgb : vec3 (lm.a);\n"
	"	vec3 c = mix (t.rgb * min (min (classic * keep + flash, 1.0) * 2.0, maxlight), t.rgb, glow);\n"
	"#if FLASHES\n"
	"	if (flforeign > 0.5)\n"
	"	{\n"
	"		vec3 more = ForeignFlash (flpos0, flcol0, flcube0, worldpos);\n"
	"#if FLASH_SLOTS > 1\n"
	"		more += ForeignFlash (flpos1, flcol1, flcube1, worldpos);\n"
	"		more += ForeignFlash (flpos2, flcol2, flcube2, worldpos);\n"
	"		more += ForeignFlash (flpos3, flcol3, flcube3, worldpos);\n"
	"#endif\n"
	"		c += t.rgb * more * (1.0 - glow);\n"
	"	}\n"
	"#endif\n"
	"	if (enhanced > 0.5)\n"
	"	{\n"
	"		vec3 steady = vec3 (1.0);\n"
	// the part of Quake's light that's a flash's is as much as it ever is
	"#if FLASHES\n"
	"		if (flash > 0.0)\n"
	"			steady = pow (classic * keep / (classic * keep + flash), vec3 (2.2));\n"
	"#endif\n"
	"		c = Enhance (t.rgb, glow, c, light, baked + (1.0 - baked) * (1.0 - held) * steady);\n"
	"	}\n"
	// a worn corner catches the light, and its wear shows paler stone or
	// barer metal: a little lighter toward the edge, under any light
	"	c *= 1.0 + 0.25 * min (wornedges, 2.0) * clamp (wear, 0.0, 1.0) * (1.0 - glow);\n"
	// where it's wet, the stone darker, stained or charred
	"	c *= mix (vec3 (1.0), linestain.rgb, wet * (1.0 - glow)) * (1.0 + hot);\n"
	"	if (sheen > 0.0) c += sheen * (1.0 - glow) * light / (1.0 + light);\n"
	"	float bounce = WaterBounce (worldpos, worldnormal, waterline.x, wettime, shore, waterline.y, waterline.z);\n"
	"	c += min (c, vec3 (0.45)) * (1.0 - glow) * bounce;\n"
	APPLY_MODEL_FOG
	"	gl_FragColor = vec4 (mix (gl_Fog.color.rgb, c, " FOG_KEPT "), 1.0);\n"
	"}\n"
	"#endif\n";

// Marking the texels seen (gl_texel.c): each world surface in the atlas
// drawn as the world pass draws it, depth tested first, a draw each, its
// place from its number in the list (texelslot).  Not one call for all of
// them, each its number within it (gl_DrawIDARB): Intel's driver (Mesa 25
// on the Iris Xe) lost those numbers part way through, in some views once
// the shadowed lights there had faded in, and the far surfaces then marked
// the near ones' texels and went unlit.  The first fragment to mark a
// texel this frame adds it to the list, and counts a group of the compute
// shader's for each 64 listed.  The stamp in the marks' top 20
// bits says which frame marked them, the surface in the rest; a mark is
// read before it's exchanged, as most fragments find theirs made already
// (a quarter off the marking's time at 1080p on the 3080).  A fragment
// within a 256th of its texel's edge marks the texel across it too, in
// case the world pass, a different shader, puts it there.  Built as GLSL
// 4.50 where there's OpenGL 4.5, for the 2 by 2 pixels' sharing (QUADS).
static const char *texel_mark_vertex_source =
	"#version 430 compatibility\n"
	TEXEL_SURFACES
	"uniform int texelslot;\n"		// the surface's number in the list
	"flat out int slot;\n"
	"flat out ivec4 rect;\n"		// its first texel's place in the atlas, and its last's
	"flat out ivec2 offset;\n"		// from its texels to their places
	"out vec2 st;\n"
	"void main ()\n"
	"{\n"
	"	TexelSurface s = surfs[texelslot];\n"
	"	gl_Position = ftransform ();\n"
	"	st = gl_MultiTexCoord0.xy * vec2 (s.corner.w, s.s.w);\n"	// as the world shader takes it
	"	slot = texelslot;\n"
	"	rect = ivec4 (s.rect.xy, s.rect.xy + s.rect.zw - 1);\n"
	"	offset = s.lights.xy;\n"
	"}\n";

static const char *texel_mark_fragment_source =
	"#version 430 compatibility\n"	// (replaced, with QUADS)
	"layout (early_fragment_tests) in;\n"
	TEXEL_SURFACES
	"layout (r32ui, binding = 0) uniform uimage2D texelmarks;\n"
	"uniform int texelstamp;\n"
	"flat in int slot;\n"
	"flat in ivec4 rect;\n"
	"flat in ivec2 offset;\n"
	"in vec2 st;\n"
	"void Mark (ivec2 a)\n"
	"{\n"
	"	uint stamp = uint (texelstamp);\n"
	"	bool add = (imageLoad (texelmarks, a).r & 0xfffff000u) != stamp\n"
	"		&& (imageAtomicExchange (texelmarks, a, stamp | uint (slot)) & 0xfffff000u) != stamp;\n"
	"	if (!add)\n"
	"		return;\n"
	"	uint i = atomicAdd (texelcount, 1u);\n"
	"	if (i >= uint (texelcap))\n"
	"		return;\n"
	"	texels[i] = uint (a.x) | (uint (a.y) << 16);\n"
	"	if ((i & 63u) == 0u)\n"
	"		atomicAdd (texelgroups, 1u);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 f = floor (st), e = st - f;\n"
	"	ivec2 a = clamp (ivec2 (f) + offset, rect.xy, rect.zw);\n"
	"	ivec2 d = ivec2 (e.x < 1.0 / 256.0 ? -1 : e.x > 255.0 / 256.0 ? 1 : 0, e.y < 1.0 / 256.0 ? -1 : e.y > 255.0 / 256.0 ? 1 : 0);\n"
	// with OpenGL 4.5 (QUADS), the texel left to the one beside it in its 2
	// by 2 pixels (to its left, else below it) when that one marks the same
	// texel: it does, unless it's only there for the derivatives.  So most
	// texels are marked a quarter as often, and wait on each other less
	"#if QUADS\n"
	"	vec2 at = vec2 (a);\n"
	"	float helper = gl_HelperInvocation ? 1.0 : 0.0;\n"
	"	vec2 dx = dFdxFine (at), dy = dFdyFine (at);\n"
	"	float hx = dFdxFine (helper), hy = dFdyFine (helper);\n"
	"	bvec2 odd = notEqual (ivec2 (gl_FragCoord.xy) & 1, ivec2 (0));\n"
	"	if (odd.x ? hx != 0.0 || dx != vec2 (0.0) : !odd.y || hy != 0.0 || dy != vec2 (0.0))\n"
	"#endif\n"
	"		Mark (a);\n"
	"	if (d.x != 0)\n"
	"		Mark (clamp (a + ivec2 (d.x, 0), rect.xy, rect.zw));\n"
	"	if (d.y != 0)\n"
	"		Mark (clamp (a + ivec2 (0, d.y), rect.xy, rect.zw));\n"
	"	if (d.x != 0 && d.y != 0)\n"
	"		Mark (clamp (a + d, rect.xy, rect.zw));\n"
	"}\n";

// A place pictured (gl_teleport.c): the world as its own light shows it,
// Quake's and the enhanced bake's, with what glows; none of the lights
// that come and go, or of the shadows of what moves.  Texture (unit 0) and
// lightmap (unit 1), as the world shader takes them.
// Enhanced particles (gl_part.c): squares of solid colour that dissolve by
// dropping their pixels (those of Quake's 320 across, in the texture
// coordinates) as their alpha falls, in a 4x4 ordered pattern offset by
// each particle's own place in it (r), so one a single pixel across goes
// at its own moment; fogged as the world is
static const char *particle_vertex_source =
	"#version 120\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	gl_FrontColor = gl_Color;\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"}\n";

static const char *particle_fragment_source =
	"#version 120\n"
	"float Bayer2 (vec2 a)\n"
	"{\n"
	"	a = floor (a);\n"
	"	return fract (a.x * 0.5 + a.y * a.y * 0.75);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 cell = floor (gl_TexCoord[0].xy);\n"
	"	float t = fract (Bayer2 (cell * 0.5) * 0.25 + Bayer2 (cell) + gl_TexCoord[0].z);\n"
	"	if (gl_Color.a < 1.0 && gl_Color.a <= t + 1.0 / 32.0)\n"
	"		discard;\n"
	"	gl_FragColor = vec4 (mix (gl_Fog.color.rgb, gl_Color.rgb, " FOG_KEPT "), 1.0);\n"
	"}\n";

static const char *picture_vertex_source =
	"#version 120\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"	gl_TexCoord[1] = gl_MultiTexCoord1;\n"
	"}\n";

static const char *picture_fragment_source =
	FRAGMENT_COMMON
	"uniform sampler2D lightmap;\n"
	"uniform sampler2D litmap;\n"
	"uniform float classiclit;\n"
	LIGHT_HELD
	"uniform vec2 texsize;\n"
	"uniform float pixellight;\n"
	"uniform float fence;\n"
	"void main ()\n"
	"{\n"
	"	vec2 st = gl_TexCoord[0].xy * texsize;\n"
	"	vec2 lc = gl_TexCoord[1].xy + (floor (st) + 0.5 - st) * pixellight / (16.0 * 128.0);\n"
	"	vec4 lm = texture2D (lightmap, lc);\n"
	"	vec4 t = texture2D (tex, gl_TexCoord[0].xy);\n"
	"	if (fence > 0.5)\n"
	"	{\n"
	"		if (t.a < 0.5)\n"
	"			discard;\n"
	"		t.a = 1.0;\n"
	"	}\n"
	"	float glow = (1.0 - t.a) * fullbrights;\n"
	"	vec3 classic = classiclit > 0.5 ? texture2D (litmap, lc).rgb : vec3 (lm.a);\n"
	"	vec3 c = mix (t.rgb * min (min (classic, 1.0) * 2.0, maxlight), t.rgb, glow);\n"
	"	if (enhanced > 0.5)\n"
	"	{\n"
	"		vec3 held = Held (lm, lc);\n"
	"		c = Enhance (t.rgb, glow, c, lm.rgb * held, mix (vec3 (1.0), vec3 (baked), held));\n"
	"	}\n"
	"	gl_FragColor = vec4 (c, 1.0);\n"
	"}\n";

// skin times vertex light, which arrives at half scale because
// fixed-function vertex colours are clamped to 1.  Alpha carries the
// normal's shading factor (also halved) to shade the enhanced light, which
// is the same for the whole model.
//
// Shadows: each casting light's share of the model's light (shshare,
// worked out where the model takes its light) goes wherever the model
// faces that light and something moving blocks it.  On Quake II's and III's
// maps it's what the lamp itself gives that goes, never more than what comes
// from one way (gridlight).
static const char *alias_fragment_source =
	FRAGMENT_COMMON
	SHADOW_COMMON
	LAMP_COMMON
	"#if LITTER\n"
	"varying vec3 enhlight;\n"
	"#else\n"
	"uniform vec3 enhlight;\n"
	"#endif\n"
	// held back where Quake's own (1 for all of a skin's color) is darker, as the walls' is (LIGHT_HELD)
	"vec3 EnhanceModel (vec3 tex, float glow, vec3 classic, vec3 own, vec3 light, float lit)\n"
	"{\n"
	"	const vec3 grey = vec3 (0.3, 0.59, 0.11);\n"
	"	float held = (baked * baked * min (dot (pow (max (own, 0.0), vec3 (2.2)), grey) / max (dot (light, grey), 1e-4), 1.0) + 0.02) / (baked * baked + 0.02);\n"
	"	return Enhance (tex, glow, classic, light * (held * lit), vec3 (mix (1.0, baked, held)));\n"
	"}\n"
	"uniform vec4 shshare, shshare2;\n"
	"uniform float sunshare;\n"
	"varying vec3 worldpos;\n"
	"varying vec3 worldnormal;\n"
	"#if !LITTER\n"
	"uniform vec3 cube[6];\n"		// the enhanced light on a face turned +x, -x, +y, -y, +z, -z; cube[0].x < 0: the floor's, shaded as Quake shades
	"uniform vec3 gridlight[3];\n"	// a Quake III map's (gl_lightgrid.c): from all round, from one way, and that way; none if that's 0
	"uniform vec2 maplamps;\n"		// of that, what 1 of a lamp's light (of 255) is: 0 with none to take off.  1: the sun's too
	"uniform vec3 campos;\n"
	MODEL_FOG
	"uniform vec2 wetfilm;\n"	// remaining water, highest wet point in world space
	"uniform vec4 burn;\n"		// a body being eaten: how far (0 to 1), the liquid's height, 1 lava or 2 slime, the time
	"uniform sampler2D wounds;\n"	// its wounds over its skin (gl_wounds.c): colour times cover, cover
	"uniform float wounded;\n"
	"#endif\n"
	// how much of the model's light is left by what moves between it and
	// light c
	"float Shade (int c CUBE_PARAMS, vec3 n)\n"
	"{\n"
	"	vec3 d = shpos[c].xyz - worldpos;\n"
	"	float dist = length (d), share = Channel (c, shshare, shshare2);\n"
	"	if (share <= 0.0 || dist >= shpos[c].w || dot (d, n) <= 0.0)\n"
	"		return 1.0;\n"
	"	return 1.0 - share * Dynamic (c CUBE_PASS, -d, dist);\n"
	"}\n"
	// the enhanced light on a face turned n: the sides of the cube it
	// faces, each by the square of that part of n
	"#if !LITTER\n"
	"vec3 ModelLight (vec3 n)\n"
	"{\n"
	"	if (cube[0].x < 0.0)\n"
	"		return enhlight * gl_Color.a * 1.2;\n"
	"	vec3 n2 = n * n;\n"
	"	return n2.x * (n.x >= 0.0 ? cube[0] : cube[1]) + n2.y * (n.y >= 0.0 ? cube[2] : cube[3])\n"
	"		+ n2.z * (n.z >= 0.0 ? cube[4] : cube[5]);\n"
	"}\n"
	"vec3 QuakeLight (vec3 n)\n"
	"{\n"
	"	if (dot (gridlight[2], gridlight[2]) < 0.5)\n"
	"		return gl_Color.rgb * 2.0;\n"
	"	return min (gridlight[0] + gridlight[1] * max (dot (n, gridlight[2]), 0.0), vec3 (1.0));\n"
	"}\n"
	"#endif\n"
	"void main ()\n"
	"{\n"
	"	vec4 t = texture2D (tex, gl_TexCoord[0].xy);\n"
	// a wound over a fullbright texel puts its glow out
	"#if !LITTER\n"
	"	if (wounded > 0.5)\n"
	"	{\n"
	"		vec4 w = texture2D (wounds, gl_TexCoord[0].xy);\n"
	"		t = vec4 (t.rgb * (1.0 - w.a) + w.rgb, t.a + (1.0 - t.a) * w.a);\n"
	"	}\n"
	"#endif\n"
	"	float glow = (1.0 - t.a) * fullbrights;\n"
	"	float lit = 1.0;\n"
	"	if (enhanced > 0.5 && dot (shshare + shshare2, vec4 (1.0)) + sunshare > 0.0)\n"
	"	{\n"
	"		vec3 n = normalize (worldnormal);\n"
	"#if CUBE_ARRAYS\n"
	"		for (int i = 0; i < shcount; i++)\n"
	"			lit *= Shade (i, n);\n"
	"#else\n"
	"		lit = " SHADOW_SHADE (0) " * " SHADOW_SHADE (1) ";\n"
	"#if SHADOW_SLOTS > 2\n"
	"		lit *= " SHADOW_SHADE (2) " * " SHADOW_SHADE (3) "\n"
	"			* " SHADOW_SHADE (4) " * " SHADOW_SHADE (5) " * " SHADOW_SHADE (6) " * " SHADOW_SHADE (7) ";\n"
	"#endif\n"
	"#endif\n"
	"		if (sunshare > 0.0 && dot (n, sundir) > 0.0)\n"
	"			lit *= 1.0 - sunshare * SunShadow (worldpos);\n"
	"	}\n"
	"#if LITTER\n"
	"	vec3 light = gl_Color.rgb * 2.0;\n"
	"#else\n"
	"	vec3 light = QuakeLight (normalize (worldnormal));\n"
	"	if (maplamps.x > 0.0)\n"
	"	{\n"
	"		vec3 n = normalize (worldnormal), taken = vec3 (0.0);\n"
	"#if CUBE_ARRAYS\n"
	"		for (int i = 0; i < shcount; i++)\n"
	"			if ((shmask & (1 << i)) != 0)\n"
	"				taken += ModelTaken (i, worldpos, n);\n"
	"#else\n"
	MODEL_TAKEN (0) MODEL_TAKEN (1)
	"#if SHADOW_SLOTS > 2\n"
	MODEL_TAKEN (2) MODEL_TAKEN (3) MODEL_TAKEN (4) MODEL_TAKEN (5) MODEL_TAKEN (6) MODEL_TAKEN (7)
	"#endif\n"
	"#endif\n"
	"		float facing = dot (n, sundir);\n"
	"		if (maplamps.y > 0.5 && facing > 0.0)\n"
	"			taken += suncol * (facing * SunShadow (worldpos) / SHADOW_DEPTH);\n"
	"		light = max (light - taken * (maplamps.x * SHADOW_DEPTH), min (light, gridlight[0]));\n"
	"	}\n"
	"#endif\n"
	"	vec3 c = mix (t.rgb * min (light * lit, vec3 (maxlight)), t.rgb, glow);\n"
	"	if (enhanced > 0.5)\n"
	"#if LITTER\n"
	"		c = EnhanceModel (t.rgb, glow, c, light, enhlight * gl_Color.a * 1.2, lit);\n"
	"#else\n"
	"		c = EnhanceModel (t.rgb, glow, c, light, ModelLight (normalize (worldnormal)), lit);\n"
	"#endif\n"
	// a body lava or slime is eating: from where it lies in the liquid,
	// creeping up it as it goes, lava chars it black, with the heat
	// showing through in its cracks (its skin's darker texels) and all
	// along where it's in the lava; slime bleaches it and stains it olive
	"#if !LITTER\n"
	"	if (wetfilm.x > 0.0)\n"
	"	{\n"
	"		float film = wetfilm.x * (1.0 - smoothstep (wetfilm.y - 3.0, wetfilm.y + 1.0, worldpos.z)) * (1.0 - glow);\n"
	"		vec3 n = normalize (worldnormal), v = normalize (campos - worldpos);\n"
	"		vec3 reflected = reflect (-v, n);\n"
	"		float edge = 1.0 - clamp (dot (n, v), 0.0, 1.0);\n"
	"		vec3 glint = enhanced > 0.5 ? ModelLight (reflected) : QuakeLight (reflected) * 0.5;\n"
	"		c = c * (1.0 - 0.14 * film) + film * lit * (0.08 + 0.36 * edge * edge) * glint / (1.0 + glint);\n"
	"	}\n"
	"	if (burn.z > 0.5)\n"
	"	{\n"
	"		float up = worldpos.z - burn.y, reach = 4.0 + burn.x * 72.0;\n"
	"		float k = min (burn.x * 2.5, 1.0) * clamp (1.0 - up / reach, 0.0, 1.0);\n"
	"		if (burn.z < 1.5)\n"
	"		{\n"
	"			float crack = 1.0 - smoothstep (0.08, 0.3, dot (t.rgb, vec3 (0.3, 0.59, 0.11)));\n"
	"			float heat = clamp (1.0 - up / 5.0, 0.0, 1.0) * 1.6 + crack * k * (0.6 + 0.4 * sin (burn.w * 5.0 + worldpos.x * 0.4 + worldpos.y * 0.3));\n"
	"			c = c * (1.0 - 0.88 * k) + vec3 (1.0, 0.3, 0.05) * heat * min (burn.x * 6.0, 1.0) * (1.25 - burn.x);\n"
	"		}\n"
	"		else\n"
	"			c = mix (c, dot (c, vec3 (0.3, 0.59, 0.11)) * vec3 (0.75, 0.95, 0.35) + vec3 (0.01, 0.03, 0.0), k * 0.6);\n"
	"	}\n"
	APPLY_MODEL_FOG
	"#endif\n"
	"	gl_FragColor = vec4 (mix (gl_Fog.color.rgb, c, " FOG_KEPT "), 1.0);\n"
	"}\n";

static void *GLSL_GetProc (const char *name)
{
	void	*p;

	p = SDL_GL_GetProcAddress (name);
	if (!p)
		Sys_Error ("OpenGL 2.0 is required (missing %s)", name);
	return p;
}

// a shader, or (unless it must) 0 if it won't compile
static GLuint GLSL_TryShader (GLenum type, const char *source, const char *name, qboolean must)
{
	GLuint	shader;
	GLint	ok;
	char	log[2048];

	shader = qglCreateShader (type);
	qglShaderSource (shader, 1, &source, NULL);
	qglCompileShader (shader);
	qglGetShaderiv (shader, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		qglGetShaderInfoLog (shader, sizeof(log), NULL, log);
		if (must)
			Sys_Error ("Couldn't compile %s shader:\n%s", name, log);
		Con_DPrintf ("Couldn't compile %s shader:\n%s", name, log);
		qglDeleteShader (shader);
		return 0;
	}
	return shader;
}

static GLuint GLSL_CompileShader (GLenum type, const char *source, const char *name)
{
	return GLSL_TryShader (type, source, name, true);
}

// a shader's source with its #version line replaced by these lines
static char *WithHeader (const char *source, const char *header)
{
	const char	*rest = strchr (source, '\n');
	char		*out;

	rest = rest ? rest + 1 : source;
	out = malloc (strlen (header) + strlen (rest) + 1);
	if (!out)
		Sys_Error ("WithHeader: out of memory");
	strcpy (out, header);
	strcat (out, rest);
	return out;
}

static void GLSL_Locations (glprogram_t *prog);

// a program of these shaders (one or two), which are deleted; false (unless
// it must work) if it won't link
static qboolean GLSL_Link (glprogram_t *prog, GLuint *shaders, int count, const char *name, qboolean must)
{
	GLint	ok;
	char	log[2048];
	int		i;

	prog->program = qglCreateProgram ();
	for (i=0 ; i<count ; i++)
		qglAttachShader (prog->program, shaders[i]);
	qglLinkProgram (prog->program);
	for (i=0 ; i<count ; i++)
		qglDeleteShader (shaders[i]);
	qglGetProgramiv (prog->program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		qglGetProgramInfoLog (prog->program, sizeof(log), NULL, log);
		if (must)
			Sys_Error ("Couldn't link %s shader:\n%s", name, log);
		Con_DPrintf ("Couldn't link %s shader:\n%s", name, log);
		qglDeleteProgram (prog->program);
		prog->program = 0;
		return false;
	}
	GLSL_Locations (prog);
	return true;
}

// false (unless it must work) if it won't compile or link
static qboolean GLSL_TryProgram (glprogram_t *prog, const char *vsource, const char *fragment_source, const char *name,
	qboolean must)
{
	GLuint	shaders[2];

	shaders[0] = GLSL_TryShader (GL_VERTEX_SHADER, vsource, name, must);
	shaders[1] = shaders[0] ? GLSL_TryShader (GL_FRAGMENT_SHADER, fragment_source, name, must) : 0;
	if (!shaders[1])
	{
		if (shaders[0])
			qglDeleteShader (shaders[0]);
		return false;
	}
	return GLSL_Link (prog, shaders, 2, name, must);
}

// a compute shader's program, false if it won't compile or link
static qboolean GLSL_TryCompute (glprogram_t *prog, const char *source, const char *name)
{
	GLuint	shader = GLSL_TryShader (GL_COMPUTE_SHADER, source, name, false);

	return shader && GLSL_Link (prog, &shader, 1, name, false);
}

// a program's uniforms, found once it's linked, and its samplers' units
static void GLSL_Locations (glprogram_t *prog)
{
	int		i;
	char	uname[32];

	// samplers never change: tex on unit 0, lightmap on unit 1, then each
	// shadow light's static and dynamic cubes
	qglUseProgram (prog->program);
	qglUniform1i (qglGetUniformLocation (prog->program, "tex"), 0);
	qglUniform1i (qglGetUniformLocation (prog->program, "lightmap"), 1);
	qglUniform1i (qglGetUniformLocation (prog->program, "wounds"), 1);	// models' (gl_wounds.c), which have no lightmap
	// (in cube-map arrays, the two arrays on the first slot's units)
	qglUniform1i (qglGetUniformLocation (prog->program, "shst"), SHADOW_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "shdy"), SHADOW_UNIT + SHADOW_SLOTS);
	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		sprintf (uname, "shst%i", i);
		qglUniform1i (qglGetUniformLocation (prog->program, uname), SHADOW_UNIT + i);
		sprintf (uname, "shdy%i", i);
		qglUniform1i (qglGetUniformLocation (prog->program, uname), SHADOW_UNIT + SHADOW_SLOTS + i);
	}
	prog->u_shpos = qglGetUniformLocation (prog->program, "shpos");
	prog->u_shcol = qglGetUniformLocation (prog->program, "shcol");
	prog->u_shspot = qglGetUniformLocation (prog->program, "shspot");
	prog->u_shmore = qglGetUniformLocation (prog->program, "shmore");
	prog->u_shcount = qglGetUniformLocation (prog->program, "shcount");
	if (prog->u_shcount >= 0)
		qglUniform1i (prog->u_shcount, 0);
	prog->u_shmask = qglGetUniformLocation (prog->program, "shmask");
	if (prog->u_shmask >= 0)
		qglUniform1i (prog->u_shmask, (1 << SHADOW_SLOTS) - 1);
	for (i=0 ; i<FLASH_SLOTS ; i++)
	{
		sprintf (uname, "flcube%i", i);
		qglUniform1i (qglGetUniformLocation (prog->program, uname), FLASH_UNIT + i);
		sprintf (uname, "flcol%i", i);
		prog->u_flcol[i] = qglGetUniformLocation (prog->program, uname);
		sprintf (uname, "flpos%i", i);
		prog->u_flpos[i] = qglGetUniformLocation (prog->program, uname);
		if (prog->u_flpos[i] >= 0)
			qglUniform4f (prog->u_flpos[i], 0, 0, 0, 0);
	}
	prog->u_flminlight = qglGetUniformLocation (prog->program, "flminlight");
	prog->u_flsize = qglGetUniformLocation (prog->program, "flsize");
	prog->u_flscale = qglGetUniformLocation (prog->program, "flscale");
	prog->u_flforeign = qglGetUniformLocation (prog->program, "flforeign");
	prog->u_flplane = qglGetUniformLocation (prog->program, "flplane");
	prog->u_flsaxis = qglGetUniformLocation (prog->program, "flsaxis");
	prog->u_fltaxis = qglGetUniformLocation (prog->program, "fltaxis");
	prog->u_fllm = qglGetUniformLocation (prog->program, "fllm");
	qglUniform1i (qglGetUniformLocation (prog->program, "sunst"), SUN_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "shlayer"), LAYER_UNIT);
	if (SHADOW_SLOTS > 4)
		qglUniform1i (qglGetUniformLocation (prog->program, "shlayer2"), LAYER_UNIT + 1);
	qglUniform1i (qglGetUniformLocation (prog->program, "sunlayer"), SUNLAYER_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "livecubes"), LIVE_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "livedirect"), LIVE_UNIT + 1);
	prog->u_livelist = qglGetUniformLocation (prog->program, "livelist");
	prog->u_livecount = qglGetUniformLocation (prog->program, "livecount");
	prog->u_livescale = qglGetUniformLocation (prog->program, "livescale");
	if (prog->u_livecount >= 0)
		qglUniform1i (prog->u_livecount, 0);
	if (qglGetUniformBlockIndex && qglUniformBlockBinding)
	{
		GLuint	block = qglGetUniformBlockIndex (prog->program, "LiveLights");

		if (block != GL_INVALID_INDEX)
			qglUniformBlockBinding (prog->program, block, 0);
	}
	prog->u_liveatlas = qglGetUniformLocation (prog->program, "liveatlas");
	qglUniform1i (qglGetUniformLocation (prog->program, "texellight"), TEXEL_UNIT);
	prog->u_texelat = qglGetUniformLocation (prog->program, "texelat");
	prog->u_texelext = qglGetUniformLocation (prog->program, "texelext");
	prog->u_texelflat = qglGetUniformLocation (prog->program, "texelflat");
	prog->u_texelstamp = qglGetUniformLocation (prog->program, "texelstamp");
	prog->u_texelcap = qglGetUniformLocation (prog->program, "texelcap");
	prog->u_texelslot = qglGetUniformLocation (prog->program, "texelslot");
	qglUniform1i (qglGetUniformLocation (prog->program, "relief"), RELIEF_UNIT);
	prog->u_reliefk = qglGetUniformLocation (prog->program, "reliefk");
	qglUniform1i (qglGetUniformLocation (prog->program, "litmap"), LIT_UNIT);
	prog->u_classiclit = qglGetUniformLocation (prog->program, "classiclit");
	qglUniform1i (qglGetUniformLocation (prog->program, "bakedir"), DIR_UNIT);
	if (sim_unit)
		qglUniform1i (qglGetUniformLocation (prog->program, "sim"), SIM_UNIT);
	if (mark_unit)
		qglUniform1i (qglGetUniformLocation (prog->program, "marks"), MARK_UNIT);
	prog->u_markat = qglGetUniformLocation (prog->program, "markat");
	if (prog->u_markat >= 0)
		qglUniform4f (prog->u_markat, -1, 0, 0, 0);
	prog->u_bakeshape = qglGetUniformLocation (prog->program, "bakeshape");
	prog->u_pooltop = qglGetUniformLocation (prog->program, "pooltop");
	prog->u_facenormal = qglGetUniformLocation (prog->program, "facenormal");
	if (prog->u_bakeshape >= 0)
		qglUniform2f (prog->u_bakeshape, 0, 0);
	prog->u_wornedges = qglGetUniformLocation (prog->program, "wornedges");
	prog->u_shlayered = qglGetUniformLocation (prog->program, "shlayered");
	qglUniform1i (qglGetUniformLocation (prog->program, "sundy"), SUN_UNIT + 1);
	prog->u_sunpos = qglGetUniformLocation (prog->program, "sunpos");
	prog->u_sundir = qglGetUniformLocation (prog->program, "sundir");
	prog->u_sunu = qglGetUniformLocation (prog->program, "sunu");
	prog->u_sunv = qglGetUniformLocation (prog->program, "sunv");
	prog->u_suncol = qglGetUniformLocation (prog->program, "suncol");
	prog->u_sunshare = qglGetUniformLocation (prog->program, "sunshare");
	prog->u_sunplane = qglGetUniformLocation (prog->program, "sunplane");
	prog->u_along = qglGetUniformLocation (prog->program, "along");
	if (prog->u_sunpos >= 0)
		qglUniform4f (prog->u_sunpos, 0, 0, 0, 0);
	if (prog->u_sunshare >= 0)
		qglUniform1f (prog->u_sunshare, 0);
	prog->u_shshare[0] = qglGetUniformLocation (prog->program, "shshare");
	prog->u_shshare[1] = qglGetUniformLocation (prog->program, "shshare2");
	for (i=0 ; i<2 ; i++)
		if (prog->u_shshare[i] >= 0)
			qglUniform4f (prog->u_shshare[i], 0, 0, 0, 0);
	prog->u_viewinverse = qglGetUniformLocation (prog->program, "viewinverse");
	prog->u_campos = qglGetUniformLocation (prog->program, "campos");
	prog->u_shadowsize = qglGetUniformLocation (prog->program, "shadowsize");
	prog->u_shadowsourceradius = qglGetUniformLocation (prog->program, "shadowsourceradius");
	qglUseProgram (0);
	current_program = 0;

	prog->u_maxlight = qglGetUniformLocation (prog->program, "maxlight");
	prog->u_fullbrights = qglGetUniformLocation (prog->program, "fullbrights");
	prog->u_enhanced = qglGetUniformLocation (prog->program, "enhanced");
	prog->u_baked = qglGetUniformLocation (prog->program, "baked");
	prog->u_contrast = qglGetUniformLocation (prog->program, "contrast");
	prog->u_enhlight = qglGetUniformLocation (prog->program, "enhlight");
	prog->u_cube = qglGetUniformLocation (prog->program, "cube");
	prog->u_grid = qglGetUniformLocation (prog->program, "gridlight");
	prog->u_maplamps = qglGetUniformLocation (prog->program, "maplamps");
	prog->u_animated = qglGetUniformLocation (prog->program, "animated");
	prog->animated = 0;
	prog->u_texsize = qglGetUniformLocation (prog->program, "texsize");
	prog->u_fence = qglGetUniformLocation (prog->program, "fence");
	prog->fence = -1;
	prog->texwidth = prog->texheight = 0;
	prog->u_pixellight = qglGetUniformLocation (prog->program, "pixellight");
	prog->u_waterline = qglGetUniformLocation (prog->program, "waterline");
	prog->u_wettime = qglGetUniformLocation (prog->program, "wettime");
	prog->u_shore = qglGetUniformLocation (prog->program, "shore");
	prog->u_simplace = qglGetUniformLocation (prog->program, "simplace");
	prog->u_lineglow = qglGetUniformLocation (prog->program, "lineglow");
	prog->u_linestain = qglGetUniformLocation (prog->program, "linestain");
	prog->u_waves = qglGetUniformLocation (prog->program, "waves");
	prog->u_wetrim = qglGetUniformLocation (prog->program, "wetrim");
	prog->u_murk = qglGetUniformLocation (prog->program, "murk");
	prog->u_top = qglGetUniformLocation (prog->program, "top");
	prog->u_boxmin = qglGetUniformLocation (prog->program, "boxmin");
	prog->u_boxmax = qglGetUniformLocation (prog->program, "boxmax");
	prog->u_wetfilm = qglGetUniformLocation (prog->program, "wetfilm");
	prog->u_burn = qglGetUniformLocation (prog->program, "burn");
	prog->u_wounded = qglGetUniformLocation (prog->program, "wounded");
}

static void GLSL_CreateProgram (glprogram_t *prog, const char *vsource, const char *fragment_source, const char *name)
{
	GLSL_TryProgram (prog, vsource, fragment_source, name, true);
}

/*
===============
GLSL_LitPrograms

The world's shaders and the models', which draw the map's lights: with
the lights' cubes in cube-map arrays (which may not compile), or one
after another
===============
*/
#define ARRAYS_HEADER	"#version 130\n#extension GL_ARB_texture_cube_map_array : require\n#define CUBE_ARRAYS 1\n"
#define SLOTS_HEADER	"#version 120\n#define CUBE_ARRAYS 0\n"

static qboolean GLSL_LitPrograms (qboolean arrays)
{
	const char	*header = arrays ? ARRAYS_HEADER : SLOTS_HEADER;
	const char	*names[6] = {"world", "world with dynamic lights", "model", "litter",
		"world with every light", "world with every light and dynamic lights"};
	glprogram_t	*progs[6] = {&world_programs[0], &world_programs[1], &alias_program, &litter_program,
		&world_programs[2], &world_programs[3]};
	char		*vs, *fs, head[512];
	int			i;
	qboolean	ok = true;

	// the dynamic lights make the world's shader too big to draw as many
	// pixels at once, so it's made without them as well, for frames with
	// none; and with cube-map arrays, both again drawing every map light
	// live, which needn't compile for the rest to be drawn
	for (i=0 ; i<6 && ok ; i++)
	{
		if (i >= 4 && (!arrays || !live_rows))
			break;
		sprintf (head, "%s%s#define FLASHES %i\n#define LITTER %i\n#define LIVE %i\n#define LIVE_ROWS %i\n#define LIVE_PER_SURFACE %i\n"
			"#define TEXEL 0\n#define COMPUTE 0\n",
			header, i >= 4 ? "#extension GL_ARB_uniform_buffer_object : require\n#extension GL_ARB_texture_gather : require\n" : "",
			i == 1 || i == 5, i == 3, i >= 4, live_rows, LIVE_PER_SURFACE);
		vs = WithHeader (i < 2 || i >= 4 ? world_vertex_source : alias_vertex_source, head);
		fs = WithHeader (i < 2 || i >= 4 ? world_fragment_source : alias_fragment_source, head);
		if (i < 4)
			ok = GLSL_TryProgram (progs[i], vs, fs, names[i], !arrays);
		else if (!GLSL_TryProgram (progs[i], vs, fs, names[i], false))
		{
			if (i == 5)
			{
				qglDeleteProgram (progs[4]->program);
				progs[4]->program = 0;
			}
			Con_Printf ("Every map light can't be drawn live: its world shader won't compile\n");
			live_rows = 0;
			i = 6;
		}
		free (vs);
		free (fs);
	}
	if (!ok)
		while (--i > 0)
		{
			qglDeleteProgram (progs[i-1]->program);
			progs[i-1]->program = 0;
		}
	return ok;
}

// whether the world shaders that draw every map light live were made
qboolean GLSL_LiveReady (void)
{
	return live_rows && world_programs[2].program && world_programs[3].program;
}

// how many lights their table holds
int GLSL_LiveRows (void)
{
	return live_rows;
}

/*
===============
GLSL_TexelPrograms

Each texel's light worked out once a frame (gl_texel.c): the world shaders
again, taking it from there (TEXEL); the compute shaders working it out,
from the same source (COMPUTE), for the slots' lights or every light live;
and the marking of the texels seen.  OpenGL 4.3's compute shaders, storage
buffers and images' atomics, with cube-map arrays
===============
*/
static void GLSL_TexelPrograms (void)
{
	const char	*names[4] = {"world by the texel", "world by the texel with dynamic lights",
		"world by the texel with every light", "world by the texel with every light and dynamic lights"};
	char		head[768], *vs, *fs, *cs;
	int			i, major = atoi (gl_version), minor = atoi (gl_version + 2);
	qboolean	ok = true;

	texel_ready = false;
	if (!gl_cubearrays || COM_CheckParm ("-notexellight")
		|| major < 4 || (major == 4 && minor < 3))
		return;
	for (i=0 ; i<4 && ok ; i++)
	{
		if (i >= 2 && !GLSL_LiveReady ())
			break;
		// GLSL 1.50's, for the fragment's triangle within its draw
		sprintf (head, "#version 150 compatibility\n#extension GL_ARB_texture_cube_map_array : require\n#define CUBE_ARRAYS 1\n"
			"%s#define FLASHES %i\n#define LITTER 0\n#define LIVE %i\n#define LIVE_ROWS %i\n#define LIVE_PER_SURFACE %i\n"
			"#define TEXEL 1\n#define COMPUTE 0\n",
			i >= 2 ? "#extension GL_ARB_uniform_buffer_object : require\n#extension GL_ARB_texture_gather : require\n" : "",
			i & 1, i >> 1, live_rows, LIVE_PER_SURFACE);
		vs = WithHeader (world_vertex_source, head);
		fs = WithHeader (world_fragment_source, head);
		ok = GLSL_TryProgram (&world_programs[4 + i], vs, fs, names[i], false);
		free (vs);
		free (fs);
	}
	for (i=0 ; i<2 && ok ; i++)
	{
		if (i && !GLSL_LiveReady ())
			break;
		sprintf (head, "#version 430\n#define CUBE_ARRAYS 1\n#define FLASHES 0\n#define LITTER 0\n#define LIVE %i\n"
			"#define LIVE_ROWS %i\n#define LIVE_PER_SURFACE %i\n#define TEXEL 0\n#define COMPUTE 1\n"
			"#define texture2D texture\n#define textureCube texture\n", i, live_rows > 0 ? live_rows : 1, LIVE_PER_SURFACE);
		cs = WithHeader (world_fragment_source, head);
		ok = GLSL_TryCompute (&texel_computes[i], cs, i ? "texels lit, every light live" : "texels lit");
		free (cs);
	}
	if (ok)
	{
		fs = WithHeader (texel_mark_fragment_source, major > 4 || minor >= 5 ? "#version 450 compatibility\n#define QUADS 1\n"
			: "#version 430 compatibility\n#define QUADS 0\n");
		ok = GLSL_TryProgram (&texel_mark, texel_mark_vertex_source, fs, "texels marked", false);
		free (fs);
	}
	if (!ok)
	{
		Con_Printf ("The world's light can't be worked out once a texel: its shaders won't compile\n");
		for (i=4 ; i<8 ; i++)
			if (world_programs[i].program)
			{
				qglDeleteProgram (world_programs[i].program);
				world_programs[i].program = 0;
			}
		for (i=0 ; i<2 ; i++)
			if (texel_computes[i].program)
			{
				qglDeleteProgram (texel_computes[i].program);
				texel_computes[i].program = 0;
			}
		return;
	}
	texel_ready = true;
}

// whether each texel's light can be worked out once a frame
qboolean GLSL_TexelReady (void)
{
	return texel_ready;
}

// whether every map light is drawn live this frame (GLSL_SetLive)
qboolean GLSL_LiveOn (void)
{
	return live_on;
}

/*
===============
GLSL_TexelMark

The texels seen marked (gl_texel.c): its program, this frame's stamp and
how many the list holds
===============
*/
void GLSL_TexelMark (int stamp, int cap)
{
	qglUseProgram (texel_mark.program);
	current_program = texel_mark.program;
	qglUniform1i (texel_mark.u_texelstamp, stamp);
	qglUniform1i (texel_mark.u_texelcap, cap);
}

// the surface marked next: its number in the list
void GLSL_TexelSlot (int slot)
{
	qglUniform1i (texel_mark.u_texelslot, slot);
}

/*
===============
GLSL_TexelLight

Their light worked out (gl_texel.c): the program for this frame's lights,
with this frame's lights and sun already set (GLSL_SetShadows), false if
there's none for them
===============
*/
qboolean GLSL_TexelLight (int cap)
{
	glprogram_t	*p = &texel_computes[live_on];

	if (!texel_ready || !p->program)
		return false;
	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform1i (p->u_texelcap, cap);
	return true;
}

/*
===============
GLSL_TexelWorld

The world's surfaces in the atlas drawn taking their light from it, or the
rest lighting each pixel again, this frame's way (GLSL_SetShadows); the
atlas bound for them
===============
*/
qboolean GLSL_TexelWorld (qboolean on, GLuint atlas)
{
	glprogram_t	*p = world_programs + 4 + (pixel_program - world_programs);
	GLint		active;

	if (on && (!texel_ready || !p->program))
		return false;
	world_program = on ? p : pixel_program;
	if (on)
	{
		glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
		qglActiveTexture (GL_TEXTURE0 + TEXEL_UNIT);
		glBindTexture (GL_TEXTURE_2D, atlas);
		qglActiveTexture (active);
	}
	return true;
}

/*
===============
GLSL_SetLive

Every map light drawn live this frame, or not (gl_shadow.c): the atlas of
their cubes, their table of rows (four vec4 each), how many; the cubes'
size and how many to a row of the atlas.  The table is a
uniform buffer, the surfaces' lists uniforms, so the shader reads each
light once for all the pixels it draws together, not once a pixel
===============
*/
void GLSL_SetLive (qboolean on, GLuint atlas, float *table, int rows, int size, int across)
{
	GLint	active;
	int		i;

	live_on = on && GLSL_LiveReady ();
	current_direct = 0;
	if (!live_on)
		return;
	for (i=0 ; i<5 ; i++)
	{
		glprogram_t	*live[5] = {&world_programs[2], &world_programs[3], &world_programs[6], &world_programs[7],
			&texel_computes[1]}, *p = live[i];

		if (!p->program)
			continue;
		qglUseProgram (p->program);
		qglUniform4f (p->u_liveatlas, size, across, 1.0 / (across * 3 * size),
			1.0 / (((rows + across - 1) / across) * 2 * size));
	}
	qglUseProgram (0);
	current_program = 0;
	if (!live_buffer)
		qglGenBuffers (1, &live_buffer);
	qglBindBuffer (GL_UNIFORM_BUFFER, live_buffer);
	qglBufferData (GL_UNIFORM_BUFFER, live_rows * 64, NULL, GL_STREAM_DRAW);	// a new store, not one still being drawn from
	qglBufferSubData (GL_UNIFORM_BUFFER, 0, (rows < live_rows ? rows : live_rows) * 64, table);
	qglBindBuffer (GL_UNIFORM_BUFFER, 0);
	qglBindBufferBase (GL_UNIFORM_BUFFER, 0, live_buffer);
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + LIVE_UNIT);
	glBindTexture (GL_TEXTURE_2D, atlas);
	qglActiveTexture (active);
}

static void GLSL_InitFunctions (void)
{
	qglCreateShader = GLSL_GetProc ("glCreateShader");
	qglShaderSource = GLSL_GetProc ("glShaderSource");
	qglCompileShader = GLSL_GetProc ("glCompileShader");
	qglGetShaderiv = GLSL_GetProc ("glGetShaderiv");
	qglGetShaderInfoLog = GLSL_GetProc ("glGetShaderInfoLog");
	qglDeleteShader = GLSL_GetProc ("glDeleteShader");
	qglCreateProgram = GLSL_GetProc ("glCreateProgram");
	qglAttachShader = GLSL_GetProc ("glAttachShader");
	qglLinkProgram = GLSL_GetProc ("glLinkProgram");
	qglGetProgramiv = GLSL_GetProc ("glGetProgramiv");
	qglGetProgramInfoLog = GLSL_GetProc ("glGetProgramInfoLog");
	qglUseProgram = GLSL_GetProc ("glUseProgram");
	qglGetUniformLocation = GLSL_GetProc ("glGetUniformLocation");
	qglUniform1i = GLSL_GetProc ("glUniform1i");
	qglUniform1f = GLSL_GetProc ("glUniform1f");
	qglUniform3f = GLSL_GetProc ("glUniform3f");
	qglUniform2f = GLSL_GetProc ("glUniform2f");
	qglUniform4iv = GLSL_GetProc ("glUniform4iv");
	qglUniform4f = GLSL_GetProc ("glUniform4f");
	qglUniform4fv = GLSL_GetProc ("glUniform4fv");
	qglUniform3fv = GLSL_GetProc ("glUniform3fv");
	qglUniformMatrix4fv = GLSL_GetProc ("glUniformMatrix4fv");
	qglActiveTexture = GLSL_GetProc ("glActiveTexture");

	qglDeleteProgram = GLSL_GetProc ("glDeleteProgram");
	{
		GLint	units = 0;

		glGetIntegerv (GL_MAX_TEXTURE_IMAGE_UNITS, &units);
		lit_unit = units > LIT_UNIT;
		sim_unit = units > SIM_UNIT;
		mark_unit = units > MARK_UNIT;
		dir_unit = units > DIR_UNIT;
	}
}

/*
===============
GLSL_Init

Called once the GL context exists
===============
*/
void GLSL_Init (void)
{
	Cvar_RegisterVariable (&gl_overbright);
	Cvar_RegisterVariable (&gl_fullbrights);
	Cvar_RegisterVariable (&r_lit);
	Cvar_RegisterVariable (&r_shadowsourceradius);

	GLSL_InitFunctions ();
	// cube-map arrays are core from OpenGL 4.0; the frame buffer's layers
	// and 3D textures from before
	gl_cubearrays = (atoi (gl_version) >= 4 || strstr (gl_extensions, "GL_ARB_texture_cube_map_array"))
		&& SDL_GL_GetProcAddress ("glTexImage3D") && SDL_GL_GetProcAddress ("glFramebufferTextureLayer")
		&& !COM_CheckParm ("-nocubearrays");
	// every map light drawn live: their table a uniform buffer, as many
	// rows of four vec4 as one holds, up to 1024; their cubes read four
	// texels at once
	qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
	qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
	qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
	qglBufferSubData = SDL_GL_GetProcAddress ("glBufferSubData");
	qglBindBufferBase = SDL_GL_GetProcAddress ("glBindBufferBase");
	qglGetUniformBlockIndex = SDL_GL_GetProcAddress ("glGetUniformBlockIndex");
	qglUniformBlockBinding = SDL_GL_GetProcAddress ("glUniformBlockBinding");
	live_rows = 0;
	if (gl_cubearrays && qglUniform4iv && qglGenBuffers && qglBindBuffer && qglBufferData && qglBufferSubData
		&& qglBindBufferBase && qglGetUniformBlockIndex && qglUniformBlockBinding
		&& (atoi (gl_version) >= 4 || (((atoi (gl_version) == 3 && atoi (gl_version + 2) >= 1)
		|| strstr (gl_extensions, "GL_ARB_uniform_buffer_object")) && strstr (gl_extensions, "GL_ARB_texture_gather"))))
	{
		GLint	block = 0;

		glGetIntegerv (GL_MAX_UNIFORM_BLOCK_SIZE, &block);
		live_rows = block / 64 < 1024 ? block / 64 : 1024;
		if (live_rows < 64)
			live_rows = 0;
	}
	if (gl_cubearrays && !GLSL_LitPrograms (true))
		gl_cubearrays = false;
	if (!gl_cubearrays)
	{
		Con_Printf ("No cube-map arrays: the map's lights are drawn one after another, more slowly\n");
		GLSL_LitPrograms (false);
	}
	GLSL_TexelPrograms ();
	GLSL_CreateProgram (&distance_program, distance_vertex_source, distance_fragment_source, "shadow distance");
	shadow_cutout = qglGetUniformLocation (distance_program.program, "cutout");
	GLSL_CreateProgram (&picture_program, picture_vertex_source, picture_fragment_source, "place pictured");
	particle_ready = GLSL_TryProgram (&particle_program, particle_vertex_source, particle_fragment_source, "particles", false);
	GLSL_InitLiquids ();
	GLSL_InitMist ();
	GLSL_InitFogVolumes ();
	GLSL_InitSim ();
	GLSL_InitShafts ();
	GLSL_InitContacts ();
	GLSL_InitLamps ();
	GLSL_InitGamma ();
}

// how high water's and slime's own swell rises, of what it would
// (LIQUID_SWELL's waves)
static float LiquidWaves (void)
{
	float	w = ENHANCED (r_waterwaves);

	return w < 0 ? 0 : w > 2 ? 2 : w;
}

static void GLSL_Use (glprogram_t *prog)
{
	if (current_program == prog->program)
		return;

	qglUseProgram (prog->program);
	current_program = prog->program;

	// the program is switched at least once a frame, so cvar changes
	// show up immediately
	qglUniform1f (prog->u_maxlight, gl_overbright.value ? 2.0 : 1.0);
	qglUniform1f (prog->u_fullbrights, gl_fullbrights.value ? 1.0 : 0.0);
	qglUniform1f (prog->u_enhanced, E_Active () ? 1.0 : 0.0);
	qglUniform1f (prog->u_baked, E_Baked ());
	qglUniform1f (prog->u_contrast, E_Contrast ());
	qglUniform1f (prog->u_pixellight, r_pixellight.value < 0 ? 0 : r_pixellight.value > 1 ? 1 : r_pixellight.value);
	if (prog->u_waterline >= 0)
	{
		qglUniform3f (prog->u_waterline, NO_WATERLINE, 0, 0);
		qglUniform1f (prog->u_wettime, animtime);
		qglUniform4f (prog->u_simplace, 0, 0, 0, 0);
		qglUniform4f (prog->u_lineglow, 0, 0, 0, 0);
		qglUniform4f (prog->u_linestain, 0, 0, 0, 0);
		qglUniform1f (prog->u_waves, LiquidWaves ());
		qglUniform1f (prog->u_wetrim, ENHANCED (r_wetrim) < 0 ? 0 : ENHANCED (r_wetrim) > 1 ? 1 : ENHANCED (r_wetrim));
		current_waterline = NO_WATERLINE;
		current_shore = NULL;
		current_line = NULL;
		current_sim = NULL;
		current_simtex = 0;
	}
	if (prog->u_burn >= 0)
		qglUniform4f (prog->u_burn, 0, 0, 0, 0);
	if (prog->u_wounded >= 0)
		qglUniform1f (prog->u_wounded, 0);
	if (prog->u_classiclit >= 0)
	{
		lit_drawn = lit_on && lit_unit && r_lit.value;
		qglUniform1f (prog->u_classiclit, lit_drawn);
		current_lit = 0;
	}
	if (prog->u_bakeshape >= 0)
	{
		qglUniform2f (prog->u_bakeshape, 0, 0);
		current_bakeshape = current_brushmix = 0;
		current_dir = 0;
	}
	if (prog->u_reliefk >= 0)
	{
		qglUniform2f (prog->u_reliefk, r_relief.value > 0 ? r_relief.value : 0,
			r_reliefjoints.value > 0 ? 0.8f * r_reliefjoints.value : 0);
		current_recessed = false;
	}
	if (prog->u_wornedges >= 0)
		qglUniform1f (prog->u_wornedges, ENHANCED (r_wornedges) > 0 ? ENHANCED (r_wornedges) : 0);
	if (prog->u_markat >= 0)
	{
		current_markat[0] = -1;
		current_markat[1] = current_markat[2] = current_markat[3] = 0;
		qglUniform4fv (prog->u_markat, 1, current_markat);
	}
	current_mask = -1;
	current_pooltop = NO_WATERLINE;
	if (prog->u_pooltop >= 0)
		qglUniform1f (prog->u_pooltop, current_pooltop);
	facenormal_sent = false;
	current_layered = -1;		// each of the world's programs keeps its own
	current_sunplane = -1;
	if (prog->u_livecount >= 0)
	{
		qglUniform1i (prog->u_livecount, 0);
		current_list = NULL;
		current_count = 0;
		memset (current_scale, 0, sizeof(current_scale));
		qglUniform4fv (prog->u_livescale, 1, current_scale);
	}
}

// what's drawn of a moving body of liquid (gl_liquidsim.c), on SIM_UNIT
static void GLSL_BindSim (GLuint tex)
{
	GLint active;

	if (tex == current_simtex)
		return;
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + SIM_UNIT);
	glBindTexture (GL_TEXTURE_2D, tex);
	qglActiveTexture (active);
	current_simtex = tex;
}

// the height of the water, slime or lava beside the world surface about
// to be drawn, NO_WATERLINE for none; its body, how it stirs (axis x and
// y, how far it reaches along and across, how much it stirs of its own),
// NULL for still; its body moving (R_LiquidSimPlace: where, and its
// texture), NULL for still; and lava's or slime's band up the wall
// (R_SurfaceLine), NULL for water's
void GLSL_SetWaterline (float z, const float *shore, const float *sim, GLuint simtex, const float *line)
{
	if (current_program != world_program->program
	|| (z == current_waterline && shore == current_shore && line == current_line
		&& sim == current_sim && (!sim || simtex == current_simtex)))
		return;
	qglUniform3f (world_program->u_waterline, z, shore ? shore[4] : 0,
		!line && shore ? R_CausticStrength () : 0);
	if (line != current_line)
	{
		if (line)
		{
			qglUniform4f (world_program->u_lineglow, line[0], line[1], line[2], line[3]);
			qglUniform4f (world_program->u_linestain, line[4], line[5], line[6], line[7]);
		}
		else
		{
			qglUniform4f (world_program->u_lineglow, 0, 0, 0, 0);
			qglUniform4f (world_program->u_linestain, 0, 0, 0, 0);
		}
		current_line = line;
	}
	if (shore)
		qglUniform4f (world_program->u_shore, shore[0], shore[1], shore[2], shore[3]);
	if (sim)
	{
		qglUniform4f (world_program->u_simplace, sim[0], sim[1], sim[2], sim[3]);
		GLSL_BindSim (simtex);
	}
	else if (current_sim)
		qglUniform4f (world_program->u_simplace, 0, 0, 0, 0);
	current_waterline = z;
	current_shore = shore;
	current_sim = sim;
}

void GLSL_UseWorld (void)
{
	GLSL_Use (world_program);
}

// the relief beside the texture about to be drawn (gl_relief.c), or flat
void GLSL_SetRelief (int texnum)
{
	GLint	active;
	byte	flat[4] = {127, 127, 127, 127};

	if (current_program != world_program->program || texnum == current_relief
		|| (r_relief.value <= 0 && r_reliefjoints.value <= 0))
		return;
	if (!texnum)
	{
		if (!reliefflat)
		{
			reliefflat = texture_extension_number++;
			glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
			qglActiveTexture (GL_TEXTURE0 + RELIEF_UNIT);
			glBindTexture (GL_TEXTURE_2D, reliefflat);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, flat);
			qglActiveTexture (active);
		}
	}
	// both of the world's draws have the lightmap's unit, 1, active here
	qglActiveTexture (GL_TEXTURE0 + RELIEF_UNIT);
	glBindTexture (GL_TEXTURE_2D, texnum ? texnum : reliefflat);
	qglActiveTexture (GL_TEXTURE0 + 1);
	current_relief = texnum;
}

/*
===============
GLSL_SetSurface

The world surface about to be drawn.  For the map's lights and the sun
the world shader draws: their share of the bake beside its lightmap, if
it's the world's own (instanced brush models, such as ammo boxes, were
never baked).  For the dynamic lights: its plane, its texture's axes and where
its lightmap starts, as R_AddDynamicLights reads them.  A brush entity's
are carried into the world by its origin and angles.
===============
*/
static void TurnToWorld (vec3_t v, vec3_t forward, vec3_t right, vec3_t up, vec3_t out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = forward[i] * v[0] - right[i] * v[1] + up[i] * v[2];
}

// a surface's middle and how far from it a light's reach must come to
// light it, found once (its polygons don't change): its polygons' bounds
// and a margin.  Each pixel lights the point at its texel's centre, as
// much as half a texel off the polygon (stretched where the texture lies
// at a slant to the surface), and half a unit out from it, and a surface
// under water waves up to 8 units each way; the margin is generous with
// these, as a light passed by wrongly would be missed.
static qboolean SurfaceReach (msurface_t *s)
{
	glpoly_t	*poly;
	float		*v, margin;
	vec3_t		mins, maxs, d;
	int			i, j;

	for (j=0 ; j<3 ; j++)
	{
		mins[j] = 999999;
		maxs[j] = -999999;
	}
	for (poly=s->polys ; poly ; poly=poly->next)
		for (i=0, v=poly->verts[0] ; i<poly->numverts ; i++, v+=VERTEXSIZE)
			for (j=0 ; j<3 ; j++)
			{
				if (v[j] < mins[j])
					mins[j] = v[j];
				if (v[j] > maxs[j])
					maxs[j] = v[j];
			}
	if (mins[0] > maxs[0])
		return false;
	for (j=0 ; j<3 ; j++)
		s->lightmid[j] = (mins[j] + maxs[j]) * 0.5f;
	VectorSubtract (maxs, s->lightmid, d);
	margin = 4 + 2 * (1 / Length (s->texinfo->vecs[0]) + 1 / Length (s->texinfo->vecs[1]));
	if (s->flags & SURF_UNDERWATER)
		margin += 12;
	s->lightreach = Length (d) + margin;
	return true;
}

// a bit for each of this frame's shadow lights that reaches the surface,
// so the shader passes the rest by: its middle (moved by a brush entity's
// origin and angles) within the light's reach and its own
static int SurfaceLights (msurface_t *s, entity_t *e, vec3_t forward, vec3_t right, vec3_t up, qboolean turned)
{
	vec3_t		c, d;
	int			i, mask;

	if (!s->lightreach && !SurfaceReach (s))
		return (1 << SHADOW_SLOTS) - 1;
	if (turned)
		TurnToWorld (s->lightmid, forward, right, up, c);
	else
		VectorCopy (s->lightmid, c);
	if (e)
		VectorAdd (c, e->origin, c);
	mask = 0;
	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		if (slotpos[i][3] <= 0)
			continue;
		VectorSubtract (slotpos[i], c, d);
		if (Length (d) < slotpos[i][3] + s->lightreach)
			mask |= 1 << i;
	}
	return mask;
}

// a world surface's: the bits of this frame's shadow lights reaching it,
// for its texels lit once (gl_texel.c)
int GLSL_SurfaceSlots (msurface_t *s)
{
	return SurfaceLights (s, NULL, NULL, NULL, NULL, false);
}

// whether the world shader draws any light of its own this frame, the
// map's lights or the sun, which its texels could take once
qboolean GLSL_WorldLit (void)
{
	return shadows_on || sun_on;
}

// Both faces use the same texture, lightmap block and oriented plane.
// Check the uniforms that can still differ between them.
qboolean GLSL_SameWorldLighting (msurface_t *a, msurface_t *b)
{
	float marks[4];

	if (flashes_on || (mark_unit && (R_SurfaceMarks (a, marks) || R_SurfaceMarks (b, marks))))
		return false;
	if (live_on)
	{
		int *alights = NULL, *blights = NULL;
		byte *astyles = NULL, *bstyles = NULL;
		int na = R_ShadowLiveList (a, &alights, &astyles);
		int nb = R_ShadowLiveList (b, &blights, &bstyles);

		return na == nb && (!na || (!memcmp (alights, blights, na*sizeof(*alights))
			&& !memcmp (astyles, bstyles, LIVE_STYLES)));
	}
	return !shadows_on || GLSL_SurfaceSlots (a) == GLSL_SurfaceSlots (b);
}

void GLSL_SetSurface (msurface_t *s)
{
	entity_t	*e = currententity;
	mtexinfo_t	*tex = s->texinfo;
	vec3_t		n, sv, tv, forward, right, up;
	float		d, sw, tw, layered, brushmix = 0;
	GLuint		layer, sunlayer;
	int			k;
	qboolean	turned, listed, recessed, sunplane;

	if (current_program != world_program->program)
		return;

	if (world_program->u_pooltop >= 0)
	{
		float top = (s->flags & SURF_UNDERWATER) && e && e->model == cl.worldmodel
			&& ENHANCED (r_liquids) ? s->pooltop : NO_WATERLINE;
		if (top != current_pooltop)
		{
			qglUniform1f (world_program->u_pooltop, top);
			current_pooltop = top;
		}
	}
	recessed = s->worn && s->worn->recessed;
	if (sun_on && world_program->u_sunplane >= 0)
	{
		sunplane = e && e->model == cl.worldmodel && !(s->flags & SURF_UNDERWATER) && !recessed;
		if ((int)sunplane != current_sunplane)
		{
			qglUniform1i (world_program->u_sunplane, sunplane);
			current_sunplane = sunplane;
		}
	}
	if (world_program->u_reliefk >= 0 && recessed != current_recessed)
	{
		qglUniform2f (world_program->u_reliefk, fmaxf (0, r_relief.value),
			recessed ? 0 : 0.8f * fmaxf (0, r_reliefjoints.value));
		current_recessed = recessed;
	}

	// its place in the atlas of each texel's light (gl_texel.c), drawn from
	// there
	if (world_program->u_texelat >= 0)
	{
		float	at[6];

		if (R_TexelPlace (s, at))
		{
			qglUniform4f (world_program->u_texelat, at[0], at[1], at[2], at[3]);
			qglUniform2f (world_program->u_texelext, at[4], at[5]);
		}
		qglUniform1i (world_program->u_texelflat, s->worn ? s->worn->firstrounding : 0x40000000);
	}

	// the weapons' marks and blood on it, if any (gl_marks.c)
	if (world_program->u_markat >= 0)
	{
		float	at[4];

		if (!mark_unit || !R_SurfaceMarks (s, at))
		{
			at[0] = -1;
			at[1] = at[2] = at[3] = 0;
		}
		if (memcmp (at, current_markat, sizeof(at)))
		{
			qglUniform4fv (world_program->u_markat, 1, at);
			memcpy (current_markat, at, sizeof(at));
		}
	}

	// the flat face's normal, in the world; and the way the bake's light
	// comes from, for the shape (the world's own surfaces, which were baked)
	VectorCopy (s->plane->normal, n);
	if (s->flags & SURF_PLANEBACK)
		VectorScale (n, -1, n);
	if (e && (e->angles[0] || e->angles[1] || e->angles[2]))
	{
		AngleVectors (e->angles, forward, right, up);
		TurnToWorld (n, forward, right, up, sv);
		VectorCopy (sv, n);
	}
	if (!facenormal_sent || !VectorCompare (n, current_facenormal))
	{
		qglUniform3f (world_program->u_facenormal, n[0], n[1], n[2]);
		VectorCopy (n, current_facenormal);
		facenormal_sent = true;
	}
	layer = dir_unit && (r_relief.value > 0 || r_reliefjoints.value > 0 || ENHANCED (r_wornedges) > 0)
		&& cl.worldmodel && s >= cl.worldmodel->surfaces && s < cl.worldmodel->surfaces + cl.worldmodel->numsurfaces
		? E_BakeDirTexture (s->lightmaptexturenum) : 0;
	if (layer != current_dir)
	{
		if (layer)
		{
			qglActiveTexture (GL_TEXTURE0 + DIR_UNIT);
			glBindTexture (GL_TEXTURE_2D, layer);
			qglActiveTexture (GL_TEXTURE0 + 1);
		}
		current_dir = layer;
	}
	// Consecutive entities can share the same direction texture.
	if (layer && (shadows_on || sun_on) && e && e->model != cl.worldmodel)
	{
		brushmix = fminf (1, Length (e->origin) / 32);
		for (k=0 ; k<3 ; k++)
			brushmix = fmaxf (brushmix, fminf (1, fabsf (remainderf (e->angles[k], 360)) / 15));
		brushmix *= brushmix * (3 - 2 * brushmix);
	}
	if ((layer != 0) != current_bakeshape || brushmix != current_brushmix)
	{
		qglUniform2f (world_program->u_bakeshape, layer != 0, brushmix);
		current_bakeshape = layer != 0;
		current_brushmix = brushmix;
	}

	if (lit_drawn)
	{
		layer = R_LitTexture (s->lightmaptexturenum);
		if (layer != current_lit)
		{
			qglActiveTexture (GL_TEXTURE0 + LIT_UNIT);
			glBindTexture (GL_TEXTURE_2D, layer);
			qglActiveTexture (GL_TEXTURE0 + 1);
			current_lit = layer;
		}
	}
	if (shadows_on || sun_on)
	{
		layered = cl.worldmodel && s >= cl.worldmodel->surfaces
			&& s < cl.worldmodel->surfaces + cl.worldmodel->numsurfaces;
		if (layered != current_layered)
		{
			qglUniform1f (world_program->u_shlayered, layered);
			current_layered = layered;
		}
		turned = e && (e->angles[0] || e->angles[1] || e->angles[2]);
		if (turned)
			AngleVectors (e->angles, forward, right, up);
		if (live_on && layered)
		{
			int		*list = NULL, count, brushlist[LIVE_PER_SURFACE] = {0};
			vec3_t	center;
			byte	*styles = NULL;
			float	scale[LIVE_STYLES];

			// its lights drawn live, their styles' brightness now, and their
			// light in its bake
			// (lit once a texel, only worn corners' roundings loop over them)
			if (e && e->model != cl.worldmodel && (turned || !VectorCompare (e->origin, vec3_origin))
				&& (s->lightreach || SurfaceReach (s)))
			{
				if (turned)
					TurnToWorld (s->lightmid, forward, right, up, center);
				else
					VectorCopy (s->lightmid, center);
				VectorAdd (center, e->origin, center);
				list = brushlist;
				count = R_ShadowBrushLights (s, center, n, list, &styles);
			}
			else
				count = R_ShadowLiveList (s, &list, &styles);
			listed = world_program->u_livelist >= 0 && (world_program->u_texelat < 0 || s->worn);
			if (count != current_count || (listed && count && list != current_list))
			{
				if (listed && count)
					qglUniform4iv (world_program->u_livelist, (count + 3) / 4, list);	// in fours: past count, the next surface's, not read
				qglUniform1i (world_program->u_livecount, count);
				// Only the map's persistent lists can be cached by address.
				current_list = listed && list != brushlist ? list : NULL;
				current_count = count;
			}
			for (k=0 ; k<LIVE_STYLES ; k++)
				scale[k] = (count || list == brushlist) && styles[k] != 255 ? enh_stylescale[styles[k]] : 0;
			if (memcmp (scale, current_scale, sizeof(scale)))
			{
				qglUniform4fv (world_program->u_livescale, 1, scale);
				memcpy (current_scale, scale, sizeof(scale));
			}
			layer = R_DirectTexture (s->lightmaptexturenum);
			if (layer != current_direct)
			{
				qglActiveTexture (GL_TEXTURE0 + LIVE_UNIT + 1);
				glBindTexture (GL_TEXTURE_2D_ARRAY, layer);
				qglActiveTexture (GL_TEXTURE0 + 1);
				current_direct = layer;
			}
		}
		else if (shadows_on && layered && world_program->u_shmask >= 0 && (world_program->u_texelat < 0 || s->worn))
		{
			k = SurfaceLights (s, e, forward, right, up, turned);
			if (k != current_mask)
			{
				qglUniform1i (world_program->u_shmask, k);
				current_mask = k;
			}
		}
		layer = R_ShadowLayer (0, s->lightmaptexturenum);
		sunlayer = R_ShadowSunLayer (s->lightmaptexturenum);
		if (layered && (layer != current_layer || sunlayer != current_sunlayer))
		{
			qglActiveTexture (GL_TEXTURE0 + LAYER_UNIT);
			glBindTexture (GL_TEXTURE_2D, layer);
			if (SHADOW_SLOTS > 4)
			{
				qglActiveTexture (GL_TEXTURE0 + LAYER_UNIT + 1);
				glBindTexture (GL_TEXTURE_2D, R_ShadowLayer (1, s->lightmaptexturenum));
			}
			qglActiveTexture (GL_TEXTURE0 + SUNLAYER_UNIT);
			glBindTexture (GL_TEXTURE_2D, sunlayer);
			qglActiveTexture (GL_TEXTURE0 + 1);
			current_layer = layer;
			current_sunlayer = sunlayer;
		}
	}
	if (!flashes_on)
		return;
	VectorCopy (s->plane->normal, n);
	VectorCopy (tex->vecs[0], sv);
	VectorCopy (tex->vecs[1], tv);
	d = s->plane->dist;
	sw = tex->vecs[0][3];
	tw = tex->vecs[1][3];
	if (e && (e->angles[0] || e->angles[1] || e->angles[2]))
	{
		AngleVectors (e->angles, forward, right, up);
		TurnToWorld (s->plane->normal, forward, right, up, n);
		TurnToWorld (tex->vecs[0], forward, right, up, sv);
		TurnToWorld (tex->vecs[1], forward, right, up, tv);
	}
	if (e)
	{
		d += DotProduct (n, e->origin);
		sw -= DotProduct (sv, e->origin);
		tw -= DotProduct (tv, e->origin);
	}
	qglUniform4f (world_program->u_flplane, n[0], n[1], n[2], d);
	qglUniform4f (world_program->u_flsaxis, sv[0], sv[1], sv[2], sw);
	qglUniform4f (world_program->u_fltaxis, tv[0], tv[1], tv[2], tw);
	qglUniform4f (world_program->u_fllm, s->texturemins[0], s->texturemins[1], s->light_s, s->light_t);
}

// Brush entities share the world program. Clear their tint before
// drawing any other surfaces with it.
static qboolean ModelFog (glprogram_t *prog, vec3_t mins, vec3_t maxs)
{
	const float *box;
	float murk[4], top;

	if (!R_CutawayModel (mins, maxs, murk, &box, &top))
		return false;
	GLSL_Use (prog);
	qglUniform4fv (prog->u_murk, 1, murk);
	qglUniform1f (prog->u_top, top);
	qglUniform3fv (prog->u_boxmin, 1, box);
	qglUniform3fv (prog->u_boxmax, 1, box + 3);
	return true;
}

qboolean GLSL_BrushFog (vec3_t mins, vec3_t maxs)
{
	return ModelFog (world_program, mins, maxs);
}

void GLSL_EndBrushFog (void)
{
	GLSL_Use (world_program);
	qglUniform4f (world_program->u_murk, 0, 0, 0, 0);
}

static vec3_t	alias_mid;			// the model being drawn, for the lamps whose shadows fall on it
static float	alias_reach;

void GLSL_UseAlias (vec3_t mins, vec3_t maxs)
{
	static qboolean tinted;
	vec3_t	reach;

	GLSL_Use (&alias_program);
	VectorAdd (mins, maxs, alias_mid);
	VectorScale (alias_mid, 0.5f, alias_mid);
	VectorSubtract (maxs, alias_mid, reach);
	alias_reach = Length (reach);
	if (ModelFog (&alias_program, mins, maxs))
		tinted = true;
	else if (tinted)
	{
		qglUniform4f (alias_program.u_murk, 0, 0, 0, 0);
		tinted = false;
	}
}

// the guns' litter (gl_litter.c): the model shader, its enhanced light in
// texture coordinates 1 and no shadows of its own
void GLSL_UseLitter (void)
{
	GLSL_Use (&litter_program);
}

// enough texture units for Quake's light in colour beside the lightmap
qboolean GLSL_LitUnit (void)
{
	return lit_unit;
}

// whether the texture about to be drawn is a fence's, its alpha its holes
void GLSL_SetFence (qboolean fence)
{
	if (current_program != world_program->program || world_program->u_fence < 0)
		return;
	if (fence == world_program->fence)
		return;
	qglUniform1f (world_program->u_fence, fence ? 1.0 : 0.0);
	world_program->fence = fence;
}

// size of the world texture being drawn, for pixellight
void GLSL_SetWorldTexture (const texture_t *texture)
{
	int width = texture->width, height = texture->height;
	int animated = texture->anim_total != 0 && !texture->fence && r_glowlights.value > 0;

	if (current_program != world_program->program)
		return;
	if (animated != world_program->animated)
	{
		qglUniform1i (world_program->u_animated, animated);
		world_program->animated = animated;
	}
	if (width == world_program->texwidth && height == world_program->texheight)
		return;
	qglUniform2f (world_program->u_texsize, width, height);
	world_program->texwidth = width;
	world_program->texheight = height;
}

// enhanced particles (gl_part.c); false if their shader wasn't made
qboolean GLSL_UseParticles (void)
{
	if (!particle_ready)
		return false;
	GLSL_Use (&particle_program);
	return true;
}

// a place pictured (gl_teleport.c): the world's surfaces as its own light
// shows them
void GLSL_UsePicture (void)
{
	GLSL_Use (&picture_program);
}

// the surface about to be pictured: its texture's size, and Quake's light
// in colour beside its lightmap (R_LitTexture, 0 for none), and whether
// it's a fence's, its alpha its holes
void GLSL_SetPictureSurface (int width, int height, GLuint lit, qboolean fence)
{
	GLint	active;

	if (current_program != picture_program.program)
		return;
	qglUniform2f (picture_program.u_texsize, width, height);
	if (picture_program.u_fence >= 0)
		qglUniform1f (picture_program.u_fence, fence ? 1.0 : 0.0);
	if (lit_drawn && lit != current_lit)
	{
		glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
		qglActiveTexture (GL_TEXTURE0 + LIT_UNIT);
		glBindTexture (GL_TEXTURE_2D, lit);
		qglActiveTexture (active);
		current_lit = lit;
	}
}

// Set the water film for the skin and any weapon drawn with it.
void GLSL_SetModelWet (float amount, float line)
{
	static qboolean waswet;
	qboolean wet = amount > 0 && ENHANCED (r_liquids) && ENHANCED (r_wetrim) > 0;

	if (current_program != alias_program.program || (!wet && !waswet))
		return;
	qglUniform2f (alias_program.u_wetfilm, wet ? fminf (1, amount) * fminf (1, ENHANCED (r_wetrim)) : 0, line);
	waswet = wet;
}

// a body lava or slime (its contents) is eating, amount of the way
// through, lying in it at height line; nothing for other contents
void GLSL_SetModelBurn (float amount, float line, int contents)
{
	if (current_program == alias_program.program && alias_program.u_burn >= 0)
		qglUniform4f (alias_program.u_burn, amount, line,
			contents == CONTENTS_LAVA ? 1 : contents == CONTENTS_SLIME ? 2 : 0, cl.time);
}

// the wounds on the body about to be drawn (gl_wounds.c), bound on unit 1;
// 0 for none
void GLSL_SetModelWounds (GLuint tex)
{
	if (current_program != alias_program.program || alias_program.u_wounded < 0)
		return;
	if (tex)
	{
		GL_SelectTexture (TEXTURE1_SGIS);
		GL_Bind (tex);
		GL_SelectTexture (TEXTURE0_SGIS);
	}
	qglUniform1f (alias_program.u_wounded, tex ? 1 : 0);
}

// enhanced light at the model being drawn (linear RGB): on each side of a
// cube round it (E_ModelLight), or where that's NULL, the floor's.  grid is
// a Quake III map's in place of Quake's own, or NULL
void GLSL_SetModelLight (vec3_t light, float *cube, const gridlight_t *grid)
{
	static const float	none[18] = {-1};
	static const gridlight_t	ungridded;

	if (current_program != alias_program.program)
		return;
	qglUniform3f (alias_program.u_enhlight, light[0], light[1], light[2]);
	if (alias_program.u_cube >= 0)
		qglUniform3fv (alias_program.u_cube, 6, cube ? cube : none);
	if (alias_program.u_grid >= 0)
		qglUniform3fv (alias_program.u_grid, 3, grid ? grid->ambient : ungridded.ambient);
	if (alias_program.u_maplamps >= 0)
	{
		int		mask = 0;

		if (grid && grid->lamp > 0 && lamps_on && !r_fullbright.value && !mirror && !envmap)
			mask = R_ShadowLampMask (alias_mid, alias_reach);
		if (mask && !lamps_bound)
			BindLamps (true);
		if (alias_program.u_shmask >= 0)
			qglUniform1i (alias_program.u_shmask, mask & ((1 << SHADOW_SLOTS) - 1));
		qglUniform2f (alias_program.u_maplamps, mask ? grid->lamp : 0, (mask >> SHADOW_SLOTS) & 1);
	}
}

// shadow cubes are drawn with this, and the sun's map (along)
void GLSL_UseShadowDistance (qboolean along)
{
	if (current_program != distance_program.program)
	{
		qglUseProgram (distance_program.program);
		current_program = distance_program.program;
	}
	qglUniform1f (distance_program.u_along, along ? 1.0f : 0.0f);
	GLSL_SetShadowCutout (false, 1.0f);
}

void GLSL_SetShadowCutout (qboolean fence, float alpha)
{
	qglUniform2f (shadow_cutout, fence ? 1.0f : 0.0f, alpha);
}

void GLSL_BindShadowMask (int texnum)
{
	GLint active;

	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	if (active == GL_TEXTURE0)
	{
		GL_Bind (texnum);
		return;
	}
	qglActiveTexture (GL_TEXTURE0);
	glBindTexture (GL_TEXTURE_2D, texnum);
	qglActiveTexture (active);
	cnttextures[0] = currenttexture = -1;
}

/*
===============
GLSL_SetShadows

This frame's shadow lights for the world shader, after the view is set
===============
*/
// this frame's lights with shadows and sun, kept for the liquids' glints;
// the sun goes past the lights, as GLSL_GlintSun puts it
static float	glint_pos[4*(SHADOW_SLOTS+1)], glint_col[4*(SHADOW_SLOTS+1)], glint_spot[4*(SHADOW_SLOTS+1)],
	glint_more[4*(SHADOW_SLOTS+1)];
static int		glint_count;
static float	glint_facesize;
static float	glint_flashpos[FLASH_SLOTS][4], glint_flashcol[FLASH_SLOTS][4];
static int		glint_flashes;
static glsunshadow_t	glint_sun;

// the sun as the liquid shader's last light: its way back toward the sun
// and its depth from the map's plane through the origin; the map's two rows,
// texture coordinates from position; its colour and a texel's size
static void GLSL_GlintSun (glsunshadow_t *sun)
{
	float	*pos = glint_pos + 4*SHADOW_SLOTS, *col = glint_col + 4*SHADOW_SLOTS;
	float	*u = glint_spot + 4*SHADOW_SLOTS, *v = glint_more + 4*SHADOW_SLOTS;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		pos[i] = -sun->dir[i];
		u[i] = sun->u[i] * sun->u[3];
		v[i] = sun->v[i] * sun->u[3];
		col[i] = sun->color[i];
	}
	pos[3] = DotProduct (sun->dir, sun->pos);
	u[3] = 0.5 - DotProduct (u, sun->pos);
	v[3] = 0.5 - DotProduct (v, sun->pos);
	col[3] = sun->v[3] > 0 ? 1.0 / (sun->u[3] * sun->v[3]) : 0;
}

void GLSL_SetShadows (float *viewinverse, vec3_t campos, float facesize, glshadowslot_t *slots, glsunshadow_t *sun,
	glflash_t *flashes, float flashsize, float flashscale)
{
	glprogram_t	*progs[11] = {&world_programs[0], &world_programs[1], &alias_program, &world_programs[2], &world_programs[3],
		&world_programs[4], &world_programs[5], &world_programs[6], &world_programs[7], &texel_computes[0], &texel_computes[1]}, *p;
	GLint		active;
	int			i, k, count;
	float		pos[4*SHADOW_SLOTS], col[4*SHADOW_SLOTS], spot[4*SHADOW_SLOTS], more[4*SHADOW_SLOTS];

	count = 0;
	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		memcpy (pos + 4*i, slots[i].pos, sizeof(slots[i].pos));
		memcpy (col + 4*i, slots[i].color, sizeof(slots[i].color));
		memcpy (spot + 4*i, slots[i].spot, sizeof(slots[i].spot));
		more[4*i] = slots[i].inner;
		more[4*i+1] = slots[i].moving;
		more[4*i+2] = slots[i].layer;
		more[4*i+3] = slots[i].cover;
		if (slots[i].pos[3] > 0)
			count = i + 1;
		memcpy (slotpos[i], slots[i].pos, sizeof(slotpos[i]));
	}
	memcpy (glint_pos, pos, sizeof(pos));		// unused slots have no radius, and are passed over
	memcpy (glint_col, col, sizeof(col));
	memcpy (glint_spot, spot, sizeof(spot));
	memcpy (glint_more, more, sizeof(more));
	glint_flashes = 0;
	for (i=0 ; i<FLASH_SLOTS ; i++)
	{
		glflash_t *f = &flashes[i];

		memcpy (glint_flashpos[i], f->pos, sizeof(f->pos));
		glint_flashpos[i][3] = fmaxf (0, f->pos[3] - f->minlight);
		VectorScale (f->color, flashscale * f->strength, glint_flashcol[i]);
		glint_flashcol[i][3] = 2.0f / fmaxf (flashsize, 1);
		if (glint_flashpos[i][3] > 0)
			glint_flashes++;
	}
	glint_count = count;
	glint_facesize = facesize;
	glint_sun = *sun;

	for (k=0 ; k<11 ; k++)
	{
		p = progs[k];
		if (!p->program)
			continue;
		qglUseProgram (p->program);
		qglUniformMatrix4fv (p->u_viewinverse, 1, GL_FALSE, viewinverse);
		qglUniform3f (p->u_campos, campos[0], campos[1], campos[2]);
		qglUniform1f (p->u_shadowsize, facesize);
		qglUniform1f (p->u_shadowsourceradius, r_shadowsourceradius.value);
		qglUniform4fv (p->u_shpos, SHADOW_SLOTS, pos);
		qglUniform4fv (p->u_shcol, SHADOW_SLOTS, col);
		qglUniform4fv (p->u_shspot, SHADOW_SLOTS, spot);
		qglUniform4fv (p->u_shmore, SHADOW_SLOTS, more);
		qglUniform1i (p->u_shcount, count);
		qglUniform4f (p->u_sunpos, sun->pos[0], sun->pos[1], sun->pos[2], sun->pos[3]);
		qglUniform3f (p->u_sundir, sun->dir[0], sun->dir[1], sun->dir[2]);
		qglUniform4f (p->u_sunu, sun->u[0], sun->u[1], sun->u[2], sun->u[3]);
		qglUniform4f (p->u_sunv, sun->v[0], sun->v[1], sun->v[2], sun->v[3]);
		qglUniform3f (p->u_suncol, sun->color[0], sun->color[1], sun->color[2]);
		if (p != &alias_program)
		{
			float minlight[4] = {0};

			shadows_on = count > 0 || live_on;
			sun_on = sun->pos[3] > 0;
			current_layer = 0;		// bound again, once a frame at least
			current_sunlayer = 0;
			current_relief = -1;
			current_layered = -1;
			flashes_on = false;
			for (i=0 ; i<FLASH_SLOTS ; i++)
			{
				qglUniform4f (p->u_flpos[i], flashes[i].pos[0], flashes[i].pos[1], flashes[i].pos[2], flashes[i].pos[3]);
				qglUniform4f (p->u_flcol[i], flashes[i].color[0], flashes[i].color[1], flashes[i].color[2], flashes[i].strength);
				minlight[i] = flashes[i].minlight;
				if (flashes[i].pos[3] > 0)
					flashes_on = true;
			}
			qglUniform4fv (p->u_flminlight, 1, minlight);
			qglUniform1f (p->u_flsize, flashsize);
			qglUniform1f (p->u_flscale, flashscale);
			qglUniform1f (p->u_flforeign, !E_Active () && R_ForeignLit ());
		}
	}

	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	if (gl_cubearrays)
	{
		// every slot's are the arrays
		qglActiveTexture (GL_TEXTURE0 + SHADOW_UNIT);
		glBindTexture (GL_TEXTURE_CUBE_MAP_ARRAY, slots[0].statictex);
		qglActiveTexture (GL_TEXTURE0 + SHADOW_UNIT + SHADOW_SLOTS);
		glBindTexture (GL_TEXTURE_CUBE_MAP_ARRAY, slots[0].dynamictex);
	}
	else
		for (i=0 ; i<SHADOW_SLOTS ; i++)
		{
			qglActiveTexture (GL_TEXTURE0 + SHADOW_UNIT + i);
			glBindTexture (GL_TEXTURE_CUBE_MAP, slots[i].statictex);
			qglActiveTexture (GL_TEXTURE0 + SHADOW_UNIT + SHADOW_SLOTS + i);
			glBindTexture (GL_TEXTURE_CUBE_MAP, slots[i].dynamictex);
		}
	for (i=0 ; i<FLASH_SLOTS ; i++)
		if (flashes[i].tex)
		{
			qglActiveTexture (GL_TEXTURE0 + FLASH_UNIT + i);
			glBindTexture (GL_TEXTURE_CUBE_MAP, flashes[i].tex);
		}
	qglActiveTexture (GL_TEXTURE0 + SUN_UNIT);
	glBindTexture (GL_TEXTURE_2D, sun->statictex);
	qglActiveTexture (GL_TEXTURE0 + SUN_UNIT + 1);
	glBindTexture (GL_TEXTURE_2D, sun->dynamictex);
	qglActiveTexture (active);

	// the world shader with the dynamic lights only when there are some,
	// and drawing every map light live when they are
	world_program = pixel_program = &world_programs[flashes_on + 2 * live_on];

	// the next GLSL_Use sets the cvar uniforms
	qglUseProgram (0);
	current_program = 0;
}

// each casting light's share of the light on the model being drawn, and
// the sun's after them
void GLSL_SetModelShadow (float *share)
{
	if (current_program == alias_program.program)
	{
		float modelshare[8] = {0};

		memcpy (modelshare, share, SHADOW_SLOTS * sizeof(*share));
		qglUniform4fv (alias_program.u_shshare[0], 1, modelshare);
		qglUniform4fv (alias_program.u_shshare[1], 1, modelshare + 4);
		qglUniform1f (alias_program.u_sunshare, share[SHADOW_SLOTS]);
	}
}

void GLSL_Disable (void)
{
	// Arena restores its own texture bindings between views. Even when
	// the simulation hasn't stepped, the next pass must bind its field.
	current_simtex = 0;
	if (current_program)
	{
		qglUseProgram (0);
		current_program = 0;
	}
	if (lamps_bound)
		BindLamps (false);
}

/*
=============================================================================

LIQUIDS (gl_liquid.c)

The scene behind is copied before the liquids are drawn: its colour on
unit 2 and its depth on unit 3, as eye distances worked back out of the
depth buffer with depthrange (the buffer's range, then the projection's
near and far).  Positions on the screen are taken within the view's
viewport (x, y, width, height).

=============================================================================
*/

#define LIQUID_COMMON \
	"#version 120\n" \
	"uniform sampler2D scene, scenedepth;\n" \
	"uniform vec4 viewport, depthrange;\n" \
	"float EyeDepth (float d)\n" \
	"{\n" \
	"	float z = (d - depthrange.x) / (depthrange.y - depthrange.x) * 2.0 - 1.0;\n" \
	"	return 2.0 * depthrange.z * depthrange.w / (depthrange.w + depthrange.z - z * (depthrange.w - depthrange.z));\n" \
	"}\n"

// The light in the water (gl_waterlight.c): each cell's light in RGB and
// how much of it is water in alpha, over a field from lightfrom, lightper
// one over its size.  WaterLight steps along a view ray from p, len units
// through the water, as far as 576, in quality-dependent steps (a short way
// takes few), at most lightsteps of them (0: there's no light in it),
// adding up the light the water scatters toward the eye at each, as much of
// it as gets back through the murk (extinct, per unit) in front of it;
// scatter is how much it turns toward the eye, per unit.  A step out of the
// water ends it once it's been in (only a step or two first, where the ray
// starts at the surface).  The count is a uniform so the loop isn't
// unrolled, which would take the liquid shader past running sixteen pixels
// at once.  Glow adds it to what's seen as light, in linear terms, rolled
// off where it's bright so it never burns out.
#define LIQUID_LIGHT_FIELD \
	"uniform sampler3D waterlight;\n" \
	"uniform vec3 lightfrom, lightper;\n" \
	"uniform int lightsteps;\n" \
	"uniform float scatter;\n"

#define LIQUID_GLOW \
	"vec3 Glow (vec3 c, vec3 s)\n" \
	"{\n" \
	"	s /= 1.0 + max (s.r, max (s.g, s.b));\n" \
	"	return pow (pow (c, vec3 (2.2)) + s, vec3 (1.0 / 2.2));\n" \
	"}\n"

#define LIQUID_LIGHT \
	LIQUID_LIGHT_FIELD \
	"vec3 WaterLight (vec3 p, vec3 dir, float len, float extinct)\n" \
	"{\n" \
	"	vec3 lit = vec3 (0.0);\n" \
	"	float through = 1.0;\n" \
	"	len = min (len, 576.0);\n" \
	"	extinct = max (extinct, 0.00001);\n" /* clear water still holds its light */ \
	"	float n = ceil (len * float (lightsteps) / 576.0), step = len / max (n, 1.0);\n" \
	"	bool entered = false;\n" \
	"	for (int i = 0 ; i < lightsteps ; i++)\n" \
	"	{\n" \
	"		if (float (i) >= n)\n" \
	"			break;\n" \
	"		vec4 cell = texture3D (waterlight, (p + dir * ((float (i) + 0.5) * step) - lightfrom) * lightper);\n" \
	"		if (cell.a < 0.03)\n" \
	"		{\n" \
	"			if (entered || i > 1)\n" \
	"				break;\n" \
	"			continue;\n" \
	"		}\n" \
	"		entered = true;\n" \
	"		float t = exp (-extinct * step * cell.a);\n" \
	"		lit += through * (1.0 - t) / extinct * cell.rgb;\n" /* the light per unit of water, times the water's share of the step */ \
	"		through *= t;\n" \
	"	}\n" \
	"	return lit * scatter;\n" \
	"}\n" \
	LIQUID_GLOW

// Blood in the water and slime (gl_waterblood.c): how much each cell holds,
// over a field from bloodfrom, bloodper one over its size.  Blood steps
// along a view ray from p, len units, as far as 640, a cell or so at a
// step, at most bloodsteps of them (0: there's none), starting each pixel's
// steps a different way into the first so the cells don't show as bands,
// and adds up how thick it is on the way (blood.a: per unit, for a cell's
// worth), in wisps: a grain of noise (bloodgrain, tiling every 96 units)
// drifting slowly through it, thicker where it's high and clear where it's
// low.  The cells are 16 units across, so the blood in the one a body lies
// in is round the body, not over it: the last 10 units in front of what the
// ray ends on count less, down to a quarter, so what lies in a cloud is
// seen in it, not under it.  What's seen through it, c, goes dark and red, red getting through
// best, and the blood's own colour as lit there (blood.rgb) comes up over
// it.
#define LIQUID_BLOOD \
	"uniform sampler3D bloodfield, bloodgrain;\n" \
	"uniform vec3 bloodfrom, bloodper;\n" \
	"uniform int bloodsteps;\n" \
	"uniform vec4 blood;\n" \
	"vec3 Blood (vec3 c, vec3 p, vec3 dir, float len)\n" \
	"{\n" \
	"	float end = len;\n" \
	"	len = min (len, 640.0);\n" \
	"	float n = min (ceil (len / 12.0), float (bloodsteps)), step = len / max (n, 1.0);\n" \
	"	float first = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));\n" \
	"	float od = 0.0;\n" \
	"	for (int i = 0 ; i < bloodsteps ; i++)\n" \
	"	{\n" \
	"		if (float (i) >= n)\n" \
	"			break;\n" \
	"		float t = (float (i) + first) * step;\n" \
	"		vec3 q = p + dir * t;\n" \
	"		float g = texture3D (bloodgrain, q / 96.0 + vec3 (0.0, time * 0.004, time * 0.009)).r;\n" \
	"		od += texture3D (bloodfield, (q - bloodfrom) * bloodper).r * (0.3 + 1.4 * g) * clamp ((end - t) / 10.0, 0.25, 1.0);\n" \
	"	}\n" \
	"	od *= step * blood.a;\n" \
	"	return c * exp (-od * vec3 (0.4, 1.1, 1.2)) + blood.rgb * (1.0 - exp (-od));\n" \
	"}\n"

// Glints: the map's lights drawn per pixel (gl_shadow.c) and the sun,
// shining off the surface where its slope (the swell, its waves) turns
// them toward the eye, as sharp highlights.  Glint is how much of a light
// from l the surface sends toward the eye: Beckmann's spread of the
// surface's facets, so rough (a) as the surface is fine-rippled
// (GLINT_ROUGH) plus how big the light looks from here (a lamp about
// GLINT_LAMP units across over its distance; the sun next to nothing), so a
// lamp near the water spreads a soft gleam and one far off a hard spark;
// times Schlick's Fresnel for water.  Beckmann's falls away fast past its
// width, so a lamp shows where it's mirrored and not, faintly, over all the
// water it lights, as a pool.  A light glints only where it reaches the
// surface: read from its cube of the static world and its cube of what
// moves (as the world shader reads them), a texel off the surface toward
// it, and the sun from its map, its nine texels nearest weighed by how
// near (SunSeen), so the glint fades out where the sun's light ends rather
// than stopping a texel at a time.  Only with the lights' cubes in cube-map
// arrays (GLINTS), where they're read in a loop; one after another, eight
// of them would take the liquid shader past drawing sixteen pixels at once.
#define	GLINT_ROUGH	"0.02"
#define	GLINT_LAMP	"1.5"
#define LIQUID_GLINTS \
	"#if GLINTS\n" \
	"#define SHADOW_SLOTS " GLSL_STRING (SHADOW_SLOTS) "\n" \
	"uniform samplerCubeArray shst, shdy;\n" \
	/* the lights as the world shader has them; the last, the sun (GLSL_GlintSun): its way back and */ \
	/* its depth, its map's two rows from position to where to read it, its colour and a texel's size */ \
	"uniform vec4 shpos[SHADOW_SLOTS + 1], shcol[SHADOW_SLOTS + 1], shspot[SHADOW_SLOTS + 1], shmore[SHADOW_SLOTS + 1];\n" \
	"uniform int shcount;\n" /* lights to look at, including the sun */ \
	"uniform float shadowsize;\n" \
	"uniform sampler2D sunst;\n" \
	"uniform float glints;\n" /* how strongly (r_glints) */ \
	/* how much of the sun's map round uv sees past depth: its texels within a texel and a half, */ \
	/* weighed down to nothing at that, so the share moves smoothly as uv crosses from texel to texel */ \
	"float SunSeen (vec2 uv, float depth)\n" \
	"{\n" \
	"	vec2 size = vec2 (textureSize (sunst, 0)), tc = uv * size, r = floor (tc), d = tc - r - 0.5;\n" \
	"	vec3 wx = vec3 (0.5 - d.x, 1.5 - abs (d.x), 0.5 + d.x), wy = vec3 (0.5 - d.y, 1.5 - abs (d.y), 0.5 + d.y);\n" \
	"	float seen = 0.0;\n" \
	"	for (int j = 0; j < 3; j++)\n" \
	"		for (int i = 0; i < 3; i++)\n" \
	"			seen += wx[i] * wy[j] * step (depth, texture2D (sunst, (r + vec2 (float (i), float (j)) - 0.5) / size).r);\n" \
	"	return seen / (dot (wx, vec3 (1.0)) * dot (wy, vec3 (1.0)));\n" \
	"}\n" \
	"float Glint (vec3 n, vec3 v, vec3 l, float a)\n" \
	"{\n" \
	"	vec3 h = normalize (l + v);\n" \
	"	float nh = max (dot (n, h), 0.01), c2 = nh * nh, a2 = a * a;\n" \
	"	float f = 0.02 + 0.98 * pow (1.0 - max (dot (v, h), 0.0), 5.0);\n" \
	"	return f * exp ((c2 - 1.0) / (c2 * a2)) / (3.14159 * a2 * c2 * c2 * 4.0 * max (dot (n, v), 0.1));\n" \
	"}\n" \
	/* p on the surface, n its normal as it tilts (standing for its own, near enough, for which side */ \
	/* a light is on and to read the cubes off it), v toward the eye.  The sun is one more light, */ \
	/* so the shader holds the code of one */ \
	"uniform vec4 flashPos[4], flashCol[4];\n" \
	"uniform samplerCube flashMap0, flashMap1, flashMap2, flashMap3;\n" \
	"vec3 FlashGlint (vec3 p, vec3 n, vec3 v, vec4 pos, vec4 col, samplerCube cube)\n" \
	"{\n" \
	"	if (pos.w <= 0.0) return vec3 (0.0);\n" \
	"	vec3 delta = pos.xyz - p;\n" \
	"	float dist = length (delta);\n" \
	"	if (dist >= pos.w || dist < 0.01 || dot (delta, n) <= 0.0)\n" \
	"		return vec3 (0.0);\n" \
	"	vec3 q = n * (dist * col.a) - delta;\n" \
	"	float visible = smoothstep (-2.0, 2.0, textureCube (cube, q).r - length (q) + 2.0);\n" \
	"	float falloff = min (1.0, (pos.w - dist) / 128.0);\n" \
	"	float g = Glint (n, v, delta / dist, 0.065 + 2.0 / dist);\n" \
	"	return col.rgb * (visible * falloff * falloff * min (g, 1.0));\n" \
	"}\n" \
	"vec3 Glints (vec3 p, vec3 n, vec3 v)\n" \
	"{\n" \
	"	vec3 s = vec3 (0.0);\n" \
	"	for (int c = 0; c < shcount; c++)\n" \
	"	{\n" \
	"		vec4 pos = shpos[c];\n" \
	"		vec3 l = -pos.xyz;\n" /* the sun's way */ \
	"		float g = 1.0, a = " GLINT_ROUGH ";\n" \
	"		if (c < SHADOW_SLOTS)\n" \
	"		{\n" \
	"			vec3 d = pos.xyz - p;\n" \
	"			float dist = length (d);\n" \
	"			if (dist >= pos.w)\n" \
	"				continue;\n" \
	"			l = d / dist;\n" \
	"			float x = dist / pos.w;\n" \
	"			g = pow (1.0 - x * x, shcol[c].a);\n" \
	"			a += " GLINT_LAMP " / dist;\n" \
	"			if (shspot[c].w > -1.5)\n" \
	"				g *= smoothstep (shspot[c].w, shmore[c].x, -dot (l, shspot[c].xyz));\n" \
	"		}\n" \
	"		if (dot (l, n) <= 0.0)\n" \
	"			continue;\n" \
	"		g *= Glint (n, v, l, a);\n" \
	"		g -= 0.002;\n" /* what's too faint to see isn't looked for: from nothing, not cut off */ \
	"		if (g <= 0.0)\n" \
	"			continue;\n" \
	"		if (c < 8)\n" \
	"		{\n" \
	"			float texel = 2.0 * distance (pos.xyz, p) / shadowsize;\n" \
	"			vec3 q = p + n * texel - pos.xyz;\n" \
	"			float qd = length (q);\n" \
	"			if (texture (shst, vec4 (q, shmore[c].z)).r < qd - 1.0 - texel\n" \
	"				|| (shmore[c].y > 0.5 && texture (shdy, vec4 (q, float (c))).r < qd - 2.0 - 0.02 * qd))\n" \
	"				continue;\n" \
	"		}\n" \
	"		else\n" \
	"		{\n" \
	"			float texel = shcol[c].a;\n" \
	"			vec3 q = p + n * texel;\n" \
	"			vec2 uv = vec2 (dot (shspot[c].xyz, q) + shspot[c].w, dot (shmore[c].xyz, q) + shmore[c].w);\n" \
	"			if (abs (uv.x - 0.5) >= 0.5 || abs (uv.y - 0.5) >= 0.5)\n" \
	"				continue;\n" \
	"			g *= SunSeen (uv, dot (pos.xyz, q) + pos.w - 1.0 - texel);\n" \
	"		}\n" \
	"		s += shcol[c].rgb * g;\n" \
	"	}\n" \
	"	s += FlashGlint (p, n, v, flashPos[0], flashCol[0], flashMap0);\n" \
	"#if " GLSL_STRING (FLASH_SLOTS) " > 1\n" \
	"	s += FlashGlint (p, n, v, flashPos[1], flashCol[1], flashMap1);\n" \
	"	s += FlashGlint (p, n, v, flashPos[2], flashCol[2], flashMap2);\n" \
	"	s += FlashGlint (p, n, v, flashPos[3], flashCol[3], flashMap3);\n" \
	"#endif\n" \
	"	return s * glints;\n" \
	"}\n" \
	"#endif\n"

// Quake's swirl on lava and teleporters, as its software renderer drew it
// at each pixel: each texel moved up to 16 along s by a wave down t, and
// along t by one across s, 128 texels long, travelling 20 texels a
// second.  GLQuake's wave was 50 texels long, which sheared the texture
// 45 degrees at its steepest, drawing its specks out into streaks; GLQuake
// worked it out only at corners 64 units apart, so never showed that.
#define QUAKE_TURB(st, time) \
	"(8.0 + 8.0 * sin (mod ((" st ").yx + (" time ") * 20.0, 128.0) * (6.2831853 / 128.0)))"

// Two more of a teleporter's swirl over its own, as Quake III's portals
// stack their stages: larger and smaller, turned, each sliding its own way,
// adding their light (linear), as much as layers says
#define TELEPORT_LAYERS \
	"uniform float layers;\n" \
	"vec3 Layers (vec2 st, float time)\n" \
	"{\n" \
	"	vec2 a = mat2 (0.45, 0.31, -0.31, 0.45) * st + time * vec2 (5.0, -3.0);\n" \
	"	vec2 b = mat2 (0.93, -1.17, 1.17, 0.93) * st + time * vec2 (-6.0, 9.0);\n" \
	"	a += " QUAKE_TURB ("a", "time * 0.6") ";\n" \
	"	b += " QUAKE_TURB ("b", "time * 1.3") ";\n" \
	"	return (1.5 * pow (texture2D (tex, a / 64.0).rgb, vec3 (2.2)) + 0.9 * pow (texture2D (tex, b / 64.0).rgb, vec3 (2.2))) * layers;\n" \
	"}\n"

// A body of liquid moving as a whole (gl_liquidsim.c), for the liquid
// shader, the caustics under it and the wet stone beside it (the world
// shader's own): its texture holds the slope of its level in the world's x
// and y, the level, and the highest the level's been lately; simplace
// takes the world's x and y to where in it (x 0: still, and it isn't read)
#define LIQUID_SIM \
	"uniform sampler2D sim;\n" \
	"uniform vec4 simplace;\n" \
	"vec4 Moved (vec2 p)\n" \
	"{\n" \
	"	return texture2D (sim, p * simplace.xy + simplace.zw);\n" \
	"}\n"

// A moving body's surface (gl_liquidsim.c) comes as a fine mesh, each
// point raised or lowered with the level there, as much as its fourth
// coordinate says
static const char *liquid_vertex_source =
	"#version 120\n"
	"uniform sampler2D sim;\n"
	"uniform vec4 simplace;\n"
	"varying vec3 wpos;\n"
	"varying float plainz;\n"
	"varying vec2 st;\n"
	"void main ()\n"
	"{\n"
	"	vec4 p = vec4 (gl_Vertex.xyz, 1.0);\n"
	"	plainz = p.z;\n"
	"	if (simplace.x != 0.0)\n"
	"		p.z += texture2DLod (sim, p.xy * simplace.xy + simplace.zw, 0.0).z * gl_Vertex.w;\n"
	"	gl_Position = gl_ModelViewProjectionMatrix * p;\n"
	"	wpos = p.xyz;\n"
	"	st = gl_MultiTexCoord0.st;\n"
	"	gl_FrontColor = gl_Color;\n"
	"}\n";

// Tint light travelling through deep water without changing fog density.
// waterDepth is zero at the surface, the eye's depth when submerged,
// and negative for other liquids.
// Work in full-brightness color for nonlinear glow and foam. Decode only
// copied scene colors and encode the result once. Their scales cancel for
// transmitted and reflected scenery, including Arena's overbright modes.
#define WATER_TINT \
	"uniform float waterDepth, identityLight;\n" \
	"vec3 WaterTint (vec3 color, vec3 tint, float depth, float path)\n" \
	"{\n" \
	"	if (waterDepth < 0.0) return color;\n" \
	"	vec3 hue = tint / max (max (tint.r, tint.g), max (tint.b, 0.001));\n" \
	"	float level = dot (hue, vec3 (0.30, 0.59, 0.11));\n" \
	"	float amount = smoothstep (16.0, 176.0, depth) * smoothstep (0.0, 96.0, path);\n" \
	/* Red light is absorbed first. Cap the optical path so distant
	   silhouettes keep their contrast against the existing fog. */ \
	"	vec3 transmission = exp (-vec3 (0.00068, 0.00024, 0.00009) * min (path, 480.0));\n" \
	"	return color * transmission * (1.0 + 0.32 * amount * (hue - level));\n" \
	"}\n"

#define LAVA_COVER \
	"uniform sampler3D coverField;\n" \
	"uniform vec3 coverFrom, coverPer;\n" \
	"float Cover (vec3 p)\n" \
	"{\n" \
	"	if (coverPer.x == 0.0) return 0.0;\n" \
	"	vec3 uv = (p - coverFrom) * coverPer;\n" \
	"	return texture3D (coverField, uv).r;\n" \
	"}\n"

// A liquid's surface.  gl_Color is the light it's in.  Water and slime are
// clear, with a film of Quake's own texture on top; what's under them fades
// into their murk the further it is.  murk is the liquid's colour (by that
// light), with how quickly it swallows what's behind (per unit); look is how
// it's seen: x 1 to be seen through, y the waves' height, z how far they
// bend what's behind, w how much of the texture shows looking straight
// down.  fog is the murk's colour by the light at the eye, when the eye is
// under the surface.  boxmin and boxmax: what the liquid fills, a brush
// entity's liquid its box (the world's, everywhere).  paint: slime's own
// glow, its colour where the texture is as bright as it is on average,
// and (a) one over that average (0: none). Film tints the source texture.
static const char *liquid_fragment_source =
	LIQUID_COMMON
	LAVA_COVER
	WATER_TINT
	"uniform sampler2D tex;\n"
	"uniform vec3 eye, fog, film;\n"
	"uniform vec4 murk, look, paint;\n"
	"uniform vec4 motion;\n"		// Quake's warp, always going; how much its waves show; how much it stirs of its own; how much it breaks white
	"uniform float shorefoam;\n"	// how much foam where it meets the shore (r_shorefoam)
	// The eight nearest impact rings, matching LIQUID_DRAW_RINGS.
	"uniform int foamCount, liquidContents, waterQuality;\n"
	"uniform vec4 foamPos[8], foamShape[8];\n"
	"uniform vec4 body;\n"			// the long way across its body (the world's x and y), how far along that and across
	"uniform vec4 texaxes;\n"		// its texture's s and t along the world's x and y
	"uniform vec3 boxmin, boxmax;\n"
	"uniform float time, under;\n"
	"uniform vec2 waterpixels;\n"
	"uniform sampler2D waterPage, layerTwo, layerThree;\n"
	"uniform int waterLayers;\n"
	"uniform vec3 meanGain;\n"
	"uniform float pageScale, pixelGroup;\n"
	"uniform vec4 lightST[2], layerST[6];\n"
	// Keep the cells on the moving texture. Soften their edges over a
	// screen pixel and return to ordinary filtering in the distance.
	"vec2 PixelUV (vec2 w, vec2 size)\n"
	"{\n"
	"	if (size.x <= 0.0) return w;\n"
	"	vec2 cell = w / size;\n"
	"	vec2 width = max (fwidth (cell), vec2 (0.001));\n"
	"	vec2 edge = floor (cell + 0.5);\n"
	"	vec2 snapped = edge + clamp ((cell - edge) / width, -0.5, 0.5);\n"
	"	return mix (snapped * size, w, smoothstep (0.5, 1.0, max (width.x, width.y)));\n"
	"}\n"
	"vec2 LayerUV (vec3 base, vec4 s, vec4 t)\n"
	"{\n"
	"	return PixelUV (vec2 (dot (base, s.xyz), dot (base, t.xyz)), pixelGroup * vec2 (s.w, t.w));\n"
	"}\n"
	"varying vec3 wpos;\n"
	"varying float plainz;\n"
	"varying vec2 st;\n"
	LIQUID_SIM
	LIQUID_LIGHT
	LIQUID_BLOOD
	LIQUID_GLINTS
	// The liquid's own stir (LIQUID_SWELL), its rise and its slope; and two
	// broader fields carrying the texture about, slowly, a few texels this
	// way and that rather than round in a swirl
	LIQUID_SWELL
	TELEPORT_LAYERS
	"vec3 Drift (vec2 p, out vec2 carry)\n"
	"{\n"
	"	carry = vec2 (0.0);\n"
	"	if (motion.z <= 0.0)\n"
	"		return vec3 (0.0);\n"
	"	vec2 along = body.xy, across = vec2 (-along.y, along.x);\n"
	"	vec2 q = vec2 (dot (p, along), dot (p, across));\n"
	"	vec2 r = vec2 (0.82 * q.x - 0.57 * q.y, 0.57 * q.x + 0.82 * q.y);\n"
	"	float len = 32.0 * pow (body.z / 256.0, 0.333), t = time * sqrt (motion.z);\n"
	"	vec2 c = LiquidNoise ((q + vec2 (0.0, 1.5 * sqrt (len) * t)) / (len * 4.0) + 41.0).yz * 5.0\n"
	"		+ LiquidNoise ((r - vec2 (2.0 * sqrt (len) * t, 0.0)) / (len * 1.7) + 73.0).yz * 2.5;\n"
	"	carry = (along * c.x + across * c.y) * motion.z * waves * clamp (sqrt (sqrt (body.z * body.w) / 512.0), 0.12, 1.5);\n"
	"	return Swell (p, time, body, motion.z);\n"
	"}\n"
	// a few waves crossing at angles, as the surface's slope
	"vec2 WaveSlope (vec2 p)\n"
	"{\n"
	"	vec2 s = vec2 (0.0), d;\n"
	"	d = vec2 (0.83, 0.56);   s += d * 0.050 * cos (dot (d, p) * 0.050 + time * 1.1);\n"
	"	d = vec2 (-0.45, 0.89);  s += d * 0.049 * cos (dot (d, p) * 0.081 + time * 1.7);\n"
	"	d = vec2 (0.97, -0.24);  s += d * 0.047 * cos (dot (d, p) * 0.135 + time * 2.3);\n"
	"	d = vec2 (-0.71, -0.70); s += d * 0.042 * cos (dot (d, p) * 0.210 + time * 2.9);\n"
	"	return s;\n"
	"}\n"
	// What the surface mirrors: the scene along the reflected ray, found in
	// the copy of it, marching out until the ray goes behind what's drawn
	// there.  Alpha is confidence, fading where the ray
	// leaves what's on screen, so what isn't there fades rather than cuts.
	"vec4 Mirror (vec3 from, vec3 dir, float roughness)\n"
	"{\n"
	// Project origin and direction once for the entire march.
	"	vec4 origin = gl_ModelViewProjectionMatrix * vec4 (from, 1.0);\n"
	"	vec4 delta = gl_ModelViewProjectionMatrix * vec4 (dir, 0.0);\n"
	"	float t = 0.0, step = 4.0;\n"
	"	for (int i = 0; i < 28; i++)\n"
	"	{\n"
	"		t += step;\n"
	"		step *= 1.15;\n"
	"		vec4 clip = origin + delta * t;\n"
	"		if (clip.w < 1.0)\n"
	"			break;\n"
	"		vec2 uv = clip.xy / clip.w * 0.5 + 0.5;\n"
	"		if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0)\n"
	"			break;\n"
	"		float behind = clip.w - EyeDepth (texture2D (scenedepth, uv).r);\n"
	"		if (behind > 0.0)\n"
	"		{\n"
	"			if (behind > step * 2.0 + 24.0)\n"
	"				break;\n"		// gone behind something nearer: not what it mirrors
	"			vec2 edge = min (uv, 1.0 - uv);\n"
	"			float confidence = smoothstep (0.0, 0.1, min (edge.x, edge.y));\n"
	"			if (waterDepth < 0.0) return vec4 (texture2D (scene, uv).rgb, confidence);\n"
	// Small ripples spread distant reflections more than nearby ones.
	// Filter only the reflected image, mostly along the screen vertical.
	"			vec2 spread = vec2 (viewport.w / viewport.z, 1.0) * min (t / clip.w, 1.0) * roughness;\n"
	"			vec2 a = spread * vec2 (0.0016, 0.0035), b = vec2 (-a.x, a.y);\n"
	"			vec3 blurred = texture2D (scene, uv + a).rgb + texture2D (scene, uv - a).rgb\n"
	"				+ texture2D (scene, uv + b).rgb + texture2D (scene, uv - b).rgb;\n"
	"			return vec4 (mix (texture2D (scene, uv).rgb, blurred * 0.25, 0.75), confidence);\n"
	"		}\n"
	"	}\n"
	"	return vec4 (0.0);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec3 dpx = dFdx (wpos), dpy = dFdy (wpos);\n"
	// a moving body's surface is level but for its level's slope, which
	// is had from its texture; the mesh it's drawn with only stands for it
	"	vec3 n = simplace.x != 0.0 ? vec3 (0.0, 0.0, 1.0) : normalize (cross (dpx, dpy));\n"
	"	vec3 toeye = eye - wpos;\n"
	"	float dist = length (toeye);\n"
	"	vec3 v = toeye / dist;\n"
	"	if (dot (n, v) < 0.0)\n"
	"		n = -n;\n"
	"	vec3 t = normalize (cross (n, abs (n.z) < 0.9 ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0)));\n"
	"	vec3 b = cross (n, t);\n"
	"	vec2 carry;\n"
	"	vec3 swell = Drift (wpos.xy, carry);\n"
	// its body's own waves: their slope, the level, and how far under the
	// highest it's lately been, for how much they've stirred it here
	"	vec4 moved = vec4 (0.0);\n"
	"	if (simplace.x != 0.0)\n"
	"		moved = Moved (wpos.xy);\n"
	"	float lift = moved.z, stir = max (moved.w - moved.z, 0.0) * 0.5;\n"
	"	vec3 world = vec3 (moved.xy * motion.y + swell.yz, 0.0);\n"
	// Water and slime already have slopes from the simulation. Skip
	// the extra four travelling waves when their amplitude is zero.
	"	vec2 slope = vec2 (dot (world, t), dot (world, b));\n"
	"	if (look.y > 0.0) slope += WaveSlope (vec2 (dot (wpos, t), dot (wpos, b))) * look.y;\n"
	// seen from under liquid hanging over air, the surface rises and falls
	// with the level as it does over it, which tilts it the other way to
	// the eye under it
	"	vec3 nw = normalize (n - slope.x * t - slope.y * b + (n.z < -0.5 ? 2.0 : 0.0) * world);\n"

	// Quake's warp as its software renderer drew it (QUAKE_TURB), rising
	// and falling with the waves; on a still liquid, its own stir and its
	// waves push its texture about instead
	"	vec2 push = 40.0 * world.xy + carry;\n"
	"	vec2 w = st + vec2 (dot (push, texaxes.xy), dot (push, texaxes.zw));\n"
	"	if (motion.x > 0.0) w = mix (w, st + " QUAKE_TURB ("st", "time") ", motion.x);\n"
	"	vec3 surf, gain = vec3 (1.0);\n"
	"	if (waterLayers > 0)\n"
	"	{\n"
	// Each destination-color/one stage multiplies the transmitted scene
	// by (1 + texture). The final lightmap modulates that product.
	"		vec3 base = vec3 (w / 64.0, 1.0);\n"
	"		surf = texture2D (tex, LayerUV (base, layerST[0], layerST[1])).rgb;\n"
	"		gain = 1.0 + surf;\n"
	"		if (waterLayers > 1) gain *= 1.0 + texture2D (layerTwo, LayerUV (base, layerST[2], layerST[3])).rgb;\n"
	"		if (waterLayers > 2) gain *= 1.0 + texture2D (layerThree, LayerUV (base, layerST[4], layerST[5])).rgb;\n"
	"		vec4 plane = vec4 (wpos.xy, plainz, 1.0);\n"
	"		vec2 lm = vec2 (dot (plane, lightST[0]), dot (plane, lightST[1]));\n"
	// r_watertexture adjusts contrast around the material's mean.
	// At the default 0.3, use the original layers at full strength.
	"		gain = max (mix (meanGain, gain, look.w / 0.30), vec3 (0.0));\n"
	"		gain *= min (texture2D (waterPage, lm).rgb * pageScale, vec3 (1.0));\n"
	"	}\n"
	"	else surf = texture2D (tex, PixelUV (w, waterpixels) / 64.0).rgb;\n"
	"	surf *= film * gl_Color.rgb * (1.0 + clamp (dot (slope, vec2 (1.6, 1.1)), -0.5, 0.6));\n"
	// Hot seams give off most of their own light. The cooler crust reflects more.
	"	if (liquidContents == " GLSL_STRING (CONTENTS_LAVA) " && under < 0.5)\n"
	"	{\n"
	"		float reflected = mix (0.32, 0.08, smoothstep (0.1, 0.85, surf.g));\n"
	"		surf *= 1.0 - reflected * Cover (vec3 (wpos.xy, plainz));\n"
	"	}\n"

	"	if (layers > 0.0)\n"		// a teleporter with no view in it
	"		surf = pow (pow (surf, vec3 (2.2)) + Layers (st, time) * gl_Color.rgb, vec3 (1.0 / 2.2));\n"

	// the air's fog (gl_fog.c), over what's of the liquid itself: what's
	// behind it, copied from the scene, has its own already; from under
	// the surface there's no air between
	// a wave breaking white in patches where it stands steep, or heaves up
	// high
	"	float white = (max (lift - 3.0, 0.0) / 24.0 + max (length (moved.xy) - 0.35, 0.0) * 1.5) * motion.y * motion.w;\n"
	"	if (white > 0.0)\n"
	"		surf = mix (surf, clamp (surf * 1.9 + 0.035, 0.0, 1.0), min (white, 0.6) * smoothstep (0.3, 0.7, LiquidNoise (wpos.xy * 0.15 + lift * 0.05).x));\n"
	"	float impact = 0.0, wake = 0.0;\n"
	"	if (under < 0.5 && abs (n.z) > 0.75)\n"
	"		for (int i = 0; i < 8; i++)\n"
	"		{\n"
	"			if (i >= foamCount) break;\n"
	"			if (foamShape[i].z != float (liquidContents) || abs (foamPos[i].z - plainz) > 1.5) continue;\n"
	"			if (foamPos[i].w < 0.0)\n"
	"			{\n"
	"				vec2 heading = foamShape[i].xy, d = wpos.xy - foamPos[i].xy + carry;\n"
	"				d /= dot (heading, heading);\n"	// scale the wake length and width with the body
	"				float along = dot (d, heading) / -foamPos[i].w;\n"
	"				float across = abs (dot (d, vec2 (-heading.y, heading.x)));\n"
	"				float trail = (1.0 - smoothstep (0.25, 1.0, abs (along)))\n"
	"					* (1.0 - smoothstep (0.0, 10.0, abs (across - (9.0 - 5.0 * along))));\n"
	"				wake += trail * foamShape[i].w;\n"
	"				continue;\n"
	"			}\n"
	"			vec2 radial = wpos.xy - foamPos[i].xy;\n"
	"			float radius = length (radial), band = radius - foamPos[i].w;\n"
	"			float ring = 1.0 - smoothstep (0.0, foamShape[i].x, abs (band));\n"
	"			impact = max (impact, foamShape[i].y * ring);\n"
	// Opposite flanks bend light in opposite directions. Overlapping
	// rings add their slopes before the reflection and refraction rays.
	"			if (foamShape[i].w > 0.0 && ring > 0.0)\n"
	"				nw.xy += radial * (foamShape[i].w * ring * band / max (radius, 0.1));\n"
	"		}\n"
	"	if (foamCount > 0) nw = normalize (nw);\n"
	"	wake = min (wake, 0.45);\n"
	"	impact = max (impact, wake);\n"
	"	if (impact > 0.0)\n"
	"		impact *= mix (0.42, 1.0, LiquidNoise (wpos.xy * 0.3).x);\n"
	"	float air = under > 0.5 ? 1.0 : " FOG_KEPT ";\n"
	"	surf = mix (gl_Fog.color.rgb, surf, air);\n"

	"	if (look.x < 0.5)\n"
	"	{\n"	// lava and teleporters: not seen through; lava drawn down
	// into a hollow is stretched thin over it and cools dark
	"		vec3 c = surf * (1.0 - 0.45 * clamp (-lift / 6.0, 0.0, 1.0));\n"
	"		c = mix (c, clamp (c * 1.7 + air * vec3 (0.10, 0.025, 0.0), 0.0, 1.0), min (impact * shorefoam, 1.0));\n"
	"		if (under > 0.5)\n"
	"			c = mix (fog, c, exp (-dist * murk.a));\n"
	"		gl_FragColor = vec4 (c * identityLight, 1.0);\n"
	"		return;\n"
	"	}\n"

	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	"	float zw = EyeDepth (gl_FragCoord.z);\n"
	"	float ray = dist / zw;\n"	// along the view per unit of depth
	"	float thick = max (EyeDepth (texture2D (scenedepth, uv).r) - zw, 0.0) * ray;\n"
	// The water curves up against solid edges. Recover the direction
	// away from contact from the depth already read for refraction.
	"	float gap = thick / ray;\n"
	"	vec2 change = vec2 (dFdx (gap), dFdy (gap));\n"
	"	if (waterDepth >= 0.0 && under < 0.5 && n.z > 0.75 && gap < 7.0)\n"
	"	{\n"
	"		vec3 inward = cross (change.x * dpy - change.y * dpx, n);\n"
	"		float curve = 0.12 * (1.0 - smoothstep (0.0, 7.0, gap));\n"
	"		nw = normalize (nw + inward * (curve * inversesqrt (dot (inward, inward) + 0.0001)));\n"
	"	}\n"
	// bent: what's under it is seen moved along the surface's slope, more
	// the deeper it is, found on screen where that is
	"	vec4 bc = gl_ModelViewProjectionMatrix * vec4 (wpos + vec3 (world.xy, 0.0) * look.z * (1.0 + under) * min (thick, 64.0) * 2.0, 1.0);\n"
	"	vec2 ruv = clamp (bc.xy / max (bc.w, 1.0) * 0.5 + 0.5, vec2 (0.0), vec2 (1.0));\n"
	"	float rz = EyeDepth (texture2D (scenedepth, ruv).r);\n"
	"	if (rz < zw)\n"
	"	{\n"	// that's in front of the surface: don't bend it in
	"		ruv = uv;\n"
	"		rz = zw + thick / ray;\n"
	"	}\n"
	"	vec3 behind = texture2D (scene, ruv).rgb / identityLight;\n"
	"	float rthick = max (rz - zw, 0.0) * ray;\n"
	// a brush entity's liquid fills only its box: the way through it ends
	// where the view leaves that (what's nearer behind still meets the
	// liquid as a shore does)
	"	vec3 room = mix (wpos - boxmin, boxmax - wpos, step (0.0, -v)) / max (abs (v), 1e-4);\n"
	"	rthick = min (rthick, max (min (min (room.x, room.y), room.z), 0.0));\n"
	"	vec3 hue = murk.rgb / max (max (murk.r, murk.g), max (murk.b, 0.001));\n"
	"	vec3 c, lightdir;\n"	// the way through the water for its light, how far, and how much of it shows
	"	float lightlen, lightshare;\n"
	"	if (under < 0.5)\n"
	"	{\n"	// clear, what's under it fading into the murk the longer the way
			// through: the colours the texture lacks first, so the shallows
			// are clear and the depths the liquid's own colour
	"		vec3 keep = exp (-rthick * murk.a * (1.5 - hue));\n"
	"		behind = WaterTint (behind, murk.rgb, max (v.z, 0.0) * rthick, rthick);\n"
	"		c = behind * keep + mix (gl_Fog.color.rgb, murk.rgb, air) * (1.0 - keep);\n"
	// with a share of the texture lying over it
	"		c = waterLayers > 0 ? c * gain : mix (c, surf, look.w);\n"
	// foam where it meets what stands in it or holds it, while something
	// stirs it, and a faint wash as its own swell comes in, and no hard
	// edge where it meets them, the edge drawing back off the shore as
	// the swell falls, leaving it wet: how much of each, worked out here
	// so that less is held through the march for the room in it
	"		float rise = 6.0 * swell.x + 1.5 * lift;\n"		// running up the shore six (its body's waves one and a half) times as high, as on the stone (the world shader)
	"		float edge = 0.0;\n"
	// A thin seam breaks into patches as the waves push against the wall.
	// Follow the texture's drift, softening finer bubbles in the distance.
	"		if (gap < 32.0 && shorefoam > 0.0)\n"
	"		{\n"
	"			float wash = clamp (stir * motion.y * 2.0 + 0.45 * max (rise, 0.0), 0.0, 1.0);\n"
	"			vec2 p = wpos.xy + carry + 0.25 * push;\n"
	"			float patchiness = LiquidNoise (p * 0.075).x;\n"
	"			float detail = 1.0 - smoothstep (0.6, 2.5, max (length (dpx), length (dpy)));\n"
	"			float bubbles = mix (0.5, LiquidNoise (p * 0.55).x, detail);\n"
	"			float width = (6.0 + 14.0 * wash) * (0.55 + patchiness);\n"
	"			float seam = 1.0 - smoothstep (1.0, 7.0, gap);\n"
	"			float flecks = smoothstep (0.32, 0.66, bubbles + 0.45 * patchiness - gap / width);\n"
	"			edge = (0.24 * seam + 0.76 * flecks) * (0.32 * motion.z * waves + 0.85 * wash);\n"
	"		}\n"
	"		float cv = max (dot (n, v), 0.05);\n"
	"		float shore = clamp ((thick * cv + min (rise, 0.0)) / (6.0 * cv), 0.0, 1.0);\n"
	"		lightlen = rthick;\n"
	// and the room in it: a little looking straight down, more at a glance
	// (Schlick's Fresnel for water); where it isn't on screen to be seen
	// in, the texture.  All of the rest is done before the march for it,
	// so that less is held through the march: the foam over it (the
	// liquid's own colour taken towards its palest), and the shore's edge;
	// mirror is how much of what it mirrors is left to add.
	"		float fres = 0.02 + 0.98 * pow (1.0 - max (dot (nw, v), 0.0), 5.0);\n"
	"		float foam = min (max (edge * (waterDepth >= 0.0 ? 0.55 : 0.8), impact) * shorefoam, 1.0), mirror = shore * (1.0 - foam);\n"
	"		vec3 froth = clamp (surf * 1.9 + 0.035, 0.0, 1.0);\n"
	"		vec3 contact = texture2D (scene, uv).rgb / identityLight;\n"
	"		if (waterDepth >= 0.0 && foam > 0.0)\n"
	"		{\n"
	// Pick up the wet wall's ambient colour and the lamps and flashes
	// reaching the water just below the foam. At a solid edge only part
	// of the filtered light cell is water.
	"			vec3 ambient = mix (surf, min (contact, vec3 (0.4)), 0.45);\n"
	"			froth = ambient + dot (ambient, vec3 (0.30, 0.59, 0.11)) * 0.85;\n"
	"			if (lightsteps > 0)\n"
	"			{\n"
	"				vec4 cell = texture3D (waterlight, (wpos - vec3 (0.0, 0.0, 12.0) - lightfrom) * lightper);\n"
	"				vec3 lit = cell.rgb / max (cell.a, 0.25);\n"
	"				froth += air * 0.24 * lit / (1.0 + lit);\n"
	"			}\n"
	"			froth = min (froth, vec3 (1.0));\n"
	"		}\n"
	"		c = mix (contact, mix (c * (1.0 - fres), froth, foam), shore);\n"
	// slime burns of itself, in place of its texture's share, as much as
	// there's of it to look into (all of it 24 units down), however it's
	// seen: one colour, by how bright each texel is, those differences
	// squared, as its texture is dull
	"		if (paint.a > 0.0)\n"
	"		{\n"
	"			float level = dot (surf, vec3 (0.3, 0.59, 0.11)) / max (dot (gl_Color.rgb, vec3 (0.3, 0.59, 0.11)), 0.001) * paint.a;\n"
	"			c += (paint.rgb * level * level - surf * look.w * (1.0 - fres)) * (clamp (thick / ray / 24.0, 0.0, 1.0) * shore * (1.0 - foam));\n"
	"		}\n"
	// the light in the water shows as much as the texture over it and the
	// room in it let through
	"		lightshare = air * (1.0 - look.w) * (1.0 - fres) * shore;\n"
	"		vec3 rdir = reflect (-v, nw);\n"
	// Fade fine ripples before their wavelength falls below a few pixels.
	"		vec3 reflected = rdir;\n"
	"		if (waterDepth >= 0.0 && waterQuality >= 2)\n"
	"		{\n"
	"			float detail = 1.0 - smoothstep (1.0, 4.0, max (length (dpx), length (dpy)));\n"
	"			vec2 grad = LiquidNoise ((wpos.xy + carry) * 0.12 + time * vec2 (0.26, -0.19)).yz;\n"
	"			if (waterQuality == 3)\n"
	"				grad += 0.38 * LiquidNoise ((wpos.xy + carry) * 0.24 + time * vec2 (-0.31, 0.23)).yz\n"
	"					* (1.0 - smoothstep (0.5, 2.0, max (length (dpx), length (dpy))));\n"
	"			vec3 micro = normalize (nw - vec3 (grad, 0.0) * ((0.017 * waves + 0.22 * wake) * detail));\n"
	"			reflected = reflect (-v, micro);\n"
	"		}\n"
	"		float roughness = 1.0 + 1.5 * min (1.0, stir * motion.y + wake);\n"
	"		vec4 m = vec4 (0.0);\n"
	"		if (waterQuality >= 2 || waterDepth < 0.0) m = Mirror (wpos, reflected, roughness);\n"
	"		c += mix (surf, m.rgb / identityLight, m.a) * (mirror * fres);\n"
	// The march holds the way it mirrors, and from that and the view the
	// surface's slope is had again here, rather than held through the
	// march, which would take the shader past drawing sixteen pixels at
	// once.
	"		vec3 toward = normalize (eye - wpos);\n"
	"		nw = normalize (rdir + toward);\n"
	// the lights and the sun glinting off it, through the air's fog, as
	// much as the foam and the shore let them show; here, past the march,
	// for the room
	"#if GLINTS\n"
	"		if (glints > 0.0)\n"
	"			c = Glow (c, Glints (wpos, nw, toward) * (air * mirror));\n"
	"#endif\n"
	// the light in the water is seen on the way down to what's under it,
	// along the view bent into the water
	"		lightdir = refract (-toward, nw, 0.75);\n"
	"	}\n"
	"	else\n"
	"	{\n"	// from underneath: the world above, all across the surface, bent
			// where the waves pass, with the texture's share over it, the
			// more the lower the look along it, until at a glance it's all
			// texture
	"		float along = 1.0 - max (dot (n, v), 0.0);\n"
	"		c = WaterTint (behind, murk.rgb, wpos.z - eye.z, dist);\n"
	"		c = mix (c * gain, surf, mix (waterLayers > 0 ? 0.0 : look.w, 1.0, along * along * along * along));\n"
	"		c = mix (fog, c, exp (-dist * murk.a));\n"
	// the light in the water between the eye and the surface
	"		lightdir = -v;\n"
	"		lightlen = dist;\n"
	"		lightshare = 1.0;\n"
	"	}\n"
	// last, when little else is held, as stepping through it takes room
	"	if (lightsteps > 0)\n"
	"		c = Glow (c, WaterLight (under < 0.5 ? wpos : eye, lightdir, lightlen, murk.a) * hue * lightshare);\n"
	// and the blood in it, on the same way, over as much of it as is
	// seen into the liquid
	"	if (bloodsteps > 0)\n"
	"		c = mix (c, Blood (c, under < 0.5 ? wpos : eye, lightdir, lightlen), lightshare);\n"
	"	gl_FragColor = vec4 (c * identityLight, 1.0);\n"
	"}\n";

// A teleporter showing where it leads (gl_teleport.c).  A look into its
// face carries on from the same place on the way out (turn: from the way
// into the face to the way out of the place pictured, middle: the face's
// middle, where the eye it was pictured from stands for), as far as a ball
// around that eye (portal.z), which is what makes the view shift as the eye
// moves.  It shows through what's dark in the teleporter's own swirling
// texture, which stays over it, fainter (portal.x: how much it shows), and
// brightened (portal.y), as Quake's dark rooms need to read through that;
// in linear light, as light adds.  The air's fog over it, or the murk
// around an eye in a liquid (fog, by murk.a per unit), as over the liquids.
static const char *teleport_vertex_source =
	"#version 120\n"
	"varying vec3 wpos;\n"
	"varying vec2 st;\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	wpos = gl_Vertex.xyz;\n"
	"	st = gl_MultiTexCoord0.st;\n"
	"	gl_FrontColor = gl_Color;\n"
	"}\n";

static const char *teleport_fragment_source =
	"#version 120\n"
	"uniform sampler2D tex;\n"
	"uniform samplerCube view;\n"
	"uniform vec3 eye, fog, middle;\n"
	"uniform mat3 turn;\n"
	"uniform vec4 murk, portal;\n"
	"uniform float time, under;\n"
	"varying vec3 wpos;\n"
	"varying vec2 st;\n"
	TELEPORT_LAYERS
	"void main ()\n"
	"{\n"
	// Quake's swirl (QUAKE_TURB), as on lava
	"	vec3 warp = pow (texture2D (tex, (st + " QUAKE_TURB ("st", "time") ") / 64.0).rgb * gl_Color.rgb, vec3 (2.2));\n"
	"	if (layers > 0.0) warp += Layers (st, time) * gl_Color.rgb;\n"
	"	vec3 look = wpos - eye;\n"
	"	float dist = length (look);\n"
	"	vec3 way = turn * (look / dist), from = turn * (wpos - middle);\n"
	"	float along = dot (from, way);\n"
	"	vec3 seen = textureCube (view, from + way * (sqrt (max (along * along - dot (from, from) + portal.z * portal.z, 0.0)) - along)).rgb;\n"
	"	float specks = clamp (dot (warp, vec3 (0.3, 0.59, 0.11)) * 4.0, 0.0, 1.0);\n"
	"	vec3 c = pow (warp * (1.0 - 0.4 * portal.x) + pow (seen, vec3 (2.2)) * (portal.y * portal.x * (1.0 - 0.7 * specks)), vec3 (1.0 / 2.2));\n"
	"	if (under > 0.5)\n"
	"		c = mix (fog, c, exp (-dist * murk.a));\n"
	"	else\n"
	"		c = mix (gl_Fog.color.rgb, c, " FOG_KEPT ");\n"
	"	gl_FragColor = vec4 (c, 1.0);\n"
	"}\n";

static const char *underwater_vertex_source =
	"#version 120\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = gl_Vertex;\n"
	"}\n";

#define LIQUID_TRANSMISSION \
	"float LiquidTransmission (float distance, float density)\n" \
	"{\n" \
	"	return exp (-distance * density);\n" \
	"}\n"

// The mist over a pool (gl_mist.c), drawn on the far sides of its box: a
// few steps along the view through its cells (field: how thick, how light),
// from where that enters the box to where it leaves it or meets what's
// drawn.  Noise drifting two ways makes it lie in wisps, and each pixel's
// steps start a different way in, so they don't show as bands.  near keeps
// it off the eye; MIST_MOST is the most it hides.
#define MIST_MOST "0.42"
static const char *mist_vertex_source =
	"#version 120\n"
	"varying vec3 wpos;\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	wpos = gl_Vertex.xyz;\n"
	"}\n";

static const char *mist_fragment_source =
	LIQUID_COMMON
	"uniform sampler3D field;\n"
	"uniform vec3 eye, viewforward, boxmin, boxmax, color;\n"
	"uniform float time, amount;\n"
	"varying vec3 wpos;\n"
	"float Hash (vec2 p)\n"
	"{\n"
	"	vec3 q = fract (p.xyx * 0.1031);\n"
	"	q += dot (q, q.yzx + 33.33);\n"
	"	return fract ((q.x + q.y) * q.z);\n"
	"}\n"
	"float Noise (vec2 p)\n"
	"{\n"
	"	vec2 i = floor (p), f = p - i;\n"
	"	f = f * f * (3.0 - 2.0 * f);\n"
	"	return mix (mix (Hash (i), Hash (i + vec2 (1.0, 0.0)), f.x), mix (Hash (i + vec2 (0.0, 1.0)), Hash (i + 1.0), f.x), f.y);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec3 way = normalize (wpos - eye);\n"
	"	vec3 inv = 1.0 / mix (vec3 (1e-5), way, step (1e-5, abs (way)));\n"
	"	vec3 a = (boxmin - eye) * inv, b = (boxmax - eye) * inv, near = min (a, b), far = max (a, b);\n"
	"	float from = max (max (max (near.x, near.y), near.z), 0.0), to = min (min (far.x, far.y), far.z);\n"
	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	"	to = min (to, EyeDepth (texture2D (scenedepth, uv).r) / max (dot (way, viewforward), 0.01));\n"
	"	if (to <= from) discard;\n"
	"	float len = (to - from) / 7.0, t = from + len * fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));\n"
	"	float thick = 0.0, light = 0.0;\n"
	// the finer wisps once, halfway: they only break up the broad ones
	"	float fine = 0.35 * Noise ((eye.xy + way.xy * 0.5 * (from + to)) * 0.047 - time * vec2 (0.06, 0.13));\n"
	"	for (int i = 0; i < 7; i++)\n"
	"	{\n"
	"		vec3 p = eye + way * t;\n"
	"		vec2 cell = texture3D (field, (p - boxmin) / (boxmax - boxmin)).rg;\n"
	"		if (cell.r > 0.0)\n"
	"		{\n"
	"			float wisps = 0.65 * Noise (p.xy * 0.018 + time * vec2 (0.09, 0.05) + p.z * 0.01) + fine;\n"
	"			float d = cell.r * smoothstep (0.15, 0.85, wisps) * smoothstep (32.0, 160.0, t) * len;\n"
	"			thick += d;\n"
	"			light += d * cell.g;\n"
	"		}\n"
	"		t += len;\n"
	"	}\n"
	"	if (thick <= 0.0) discard;\n"
	"	light /= thick;\n"
	"	float kept = exp (-pow (gl_Fog.density * from, 2.0));\n"	// the air's fog in front of it
	"	gl_FragColor = vec4 (color * (0.08 + 0.92 * light), " MIST_MOST " * (1.0 - exp (-thick * amount * 0.006)) * kept);\n"
	"}\n";

// The fog in a brush of one of Quake III's maps (gl_fogvol.c), drawn on the
// far sides of its box, for what's in it at each pixel by the depth there:
// Quake III's sum, which goes by how far ahead of the eye that is, not how
// far away, and from out of the fog takes the share of the way under its
// surface.  With the eye under that, what's seen out through it is hidden
// by the fog as far as there.
static const char *fogvol_fragment_source =
	LIQUID_COMMON
	"uniform vec3 eye, viewforward;\n"
	"uniform vec4 planes[" GLSL_STRING (Q3FOG_PLANES) "], surface, thick;\n"
	"uniform int numplanes;\n"
	"varying vec3 wpos;\n"
	"bool Inside (vec3 p)\n"
	"{\n"
	"	for (int i = 0; i < numplanes; i++)\n"
	"		if (dot (p, planes[i].xyz) > planes[i].w + 0.3)\n"
	"			return false;\n"
	"	return true;\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	float z = EyeDepth (texture2D (scenedepth, (gl_FragCoord.xy - viewport.xy) / viewport.zw).r);\n"
	"	vec3 way = wpos - eye;\n"
	"	way /= max (dot (way, viewforward), 0.0001);\n"		// a unit ahead
	"	vec3 p = eye + way * z;\n"
	"	float eyeunder = surface.w - dot (eye, surface.xyz), under = surface.w - dot (p, surface.xyz);\n"
	"	if (!Inside (p))\n"
	"	{\n"
	"		float up = dot (way, surface.xyz);\n"
	"		if (up <= 0.0 || eyeunder < 0.0 || eyeunder / up > z)\n"
	"			discard;\n"
	"		z = eyeunder / up;\n"
	"		if (!Inside (eye + way * z))\n"
	"			discard;\n"
	"		under = 0.0;\n"
	"	}\n"
	"	if (eyeunder < 0.0)\n"
	"		z *= under < 1.0 ? 0.0 : under / (under - eyeunder);\n"
	"	gl_FragColor = vec4 (thick.rgb, sqrt (clamp (z * thick.w, 0.0, 1.0)));\n"
	"}\n";

// The view from inside a liquid: the scene swims a little (warp), and
// fades into the murk with distance, with the light in the water along the
// way.  tanhalf is the field of view's half-width and -height as tangents,
// to turn depth into distance; eye and viewforward, viewright and viewup
// where the view is and its axes, to find each pixel's ray.
static const char *underwater_fragment_source =
	LIQUID_COMMON
	WATER_TINT
	"uniform vec4 murk;\n"
	"uniform vec2 tanhalf;\n"
	"uniform float time, warp, emerging;\n"
	"uniform vec3 eye, viewforward, viewright, viewup;\n"
	LIQUID_LIGHT
	LIQUID_BLOOD
	LIQUID_TRANSMISSION
	"void main ()\n"
	"{\n"
	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	// A film drains down the view for a fraction of a second on exit.
	"	if (emerging > 0.0)\n"
	"	{\n"
	"		float front = uv.y - emerging + 0.035 * sin (uv.x * 21.0 + time * 3.0);\n"
	"		vec2 bend = vec2 (0.002 * sin (uv.x * 38.0 + front * 9.0), 0.006 * cos (front * 19.0));\n"
	"		vec2 through = uv + bend * warp * emerging * (1.0 - smoothstep (-0.15, 0.15, front));\n"
	"		gl_FragColor = vec4 (texture2D (scene, through).rgb, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	vec2 w = uv + warp * 0.003 * vec2 (sin (uv.y * 23.0 + time * 2.0), sin (uv.x * 19.0 + time * 1.6));\n"
	"	w = clamp (w, vec2 (0.002), vec2 (0.998));\n"
	"	vec3 c = texture2D (scene, w).rgb / identityLight;\n"
	"	vec2 at = (w * 2.0 - 1.0) * tanhalf;\n"
	"	float d = EyeDepth (texture2D (scenedepth, w).r) * length (vec3 (at, 1.0));\n"
	"	vec3 dir = normalize (viewforward + viewright * at.x + viewup * at.y);\n"
	// The average submerged depth along the ray controls haze. Use the
	// far end for light loss so looking up still reveals the surface.
	"	float target = max (0.0, waterDepth - dir.z * d);\n"
	"	float meanDepth = 0.5 * (max (0.0, waterDepth) + target);\n"
	"	float deep = waterDepth < 0.0 ? 0.0 : 1.0 - exp (-meanDepth / 192.0);\n"
	"	float dim = waterDepth < 0.0 ? 0.0 : 1.0 - exp (-target / 192.0);\n"
	"	c = WaterTint (c, murk.rgb, target, d);\n"
	"	c *= 1.0 - 0.32 * dim * smoothstep (0.0, 48.0, d);\n"
	"	c = mix (murk.rgb * (1.0 - 0.35 * deep), c, LiquidTransmission (d, murk.a * (1.0 + 0.45 * deep)));\n"
	"	if (lightsteps > 0)\n"
	"	{\n"
	"		vec3 hue = murk.rgb / max (max (murk.r, murk.g), max (murk.b, 0.001));\n"
	"		c = Glow (c, WaterLight (eye, dir, d, murk.a) * hue);\n"
	"	}\n"
	"	if (bloodsteps > 0)\n"
	"		c = Blood (c, eye, dir, d);\n"
	"	gl_FragColor = vec4 (c * identityLight, 1.0);\n"
	"}\n";

// A breeze's ripples on water, far finer than its swell: noise on a
// lattice of triangles, each point taking from the three corners round it
// a ramp that dies away smoothly well before the next (simplex noise).  It
// drifts the long way across the body, and each corner's ramp slowly turns,
// some one way and some the other, so the net the ripples gather the light
// into changes its shape as it goes.  A field on a square lattice, as the
// swell's is, bends least along its cells' edges, and caustics show that as
// straight lines; this shows no lattice.  Breeze gives the ripples' slope
// at p in the world's x and y, and adds their bend to bend.
#define LIQUID_BREEZE \
	"vec2 BreezeCorner (vec2 d, vec2 cell, float time, inout vec3 bend)\n" \
	"{\n" \
	"	float h = LiquidHash (cell), a = 6.2831853 * h + time * (fract (h * 37.0) - 0.5) * 2.4;\n" \
	"	vec2 g = vec2 (cos (a), sin (a));\n" \
	"	float t = max (0.5 - dot (d, d), 0.0), t2 = t * t, t3 = t2 * t, gd = dot (g, d);\n" \
	"	bend += vec3 (48.0 * t2 * gd * d.x * d.x - 16.0 * t3 * g.x * d.x - 8.0 * t3 * gd,\n" \
	"		48.0 * t2 * gd * d.x * d.y - 8.0 * t3 * (g.x * d.y + g.y * d.x),\n" \
	"		48.0 * t2 * gd * d.y * d.y - 16.0 * t3 * g.y * d.y - 8.0 * t3 * gd);\n" \
	"	return t2 * t2 * g - 8.0 * t3 * gd * d;\n" \
	"}\n" \
	/* the noise's slope at x, and its bend (xx, xy, yy) */ \
	"vec2 BreezeNoise (vec2 x, float time, out vec3 bend)\n" \
	"{\n" \
	"	vec2 i = floor (x + (x.x + x.y) * 0.3660254);\n" \
	"	vec2 d = x - i + (i.x + i.y) * 0.2113249;\n" \
	"	vec2 o = d.x > d.y ? vec2 (1.0, 0.0) : vec2 (0.0, 1.0);\n" \
	"	bend = vec3 (0.0);\n" \
	"	return BreezeCorner (d, i, time, bend) + BreezeCorner (d - o + 0.2113249, i + o, time, bend)\n" \
	"		+ BreezeCorner (d - 0.5773503, i + 1.0, time, bend);\n" \
	"}\n" \
	"vec2 Breeze (vec2 p, float time, vec4 body, float stir, inout mat2 bend)\n" \
	"{\n" \
	"	mat2 onto = mat2 (body.x, -body.y, body.y, body.x);\n" /* the body's long way from the world's */ \
	"	float t = time * sqrt (stir), rise = 4.7 * stir * waves, len = 16.0;\n" \
	"	vec3 b;\n" \
	"	vec2 s = BreezeNoise ((onto * p - vec2 (10.0 * t, 0.0)) / len, t, b);\n" \
	"	bend += transpose (onto) * mat2 (b.x, b.y, b.y, b.z) * onto * (rise / len);\n" \
	"	return transpose (onto) * s * rise;\n" \
	"}\n"

// Caustics: the light the surface of water gathers onto what lies under
// it, drawn over each face under open water after the world (gl_liquid.c)
// and multiplying what's there, so only what's lit takes it.  Light coming
// straight down through the surface bends towards its slope, and lands
// moved along that slope by depth*(1 - 1/1.33).  Where the slope changes,
// that move crowds the light together or spreads it out: under a crest,
// which is a lens, it gathers; under a trough it thins.  How much is one
// over the change in area, the determinant of the move's Jacobian, worked
// out from how the slope bends where the light came in, found by one step
// back along the move from where it lands.  (Taken where it lands instead,
// the pattern comes out inside out, bright patches round dark holes, and
// brighter on the whole than the light that came in.)  The swell and
// simulated waves shift the whole pattern before either sample of the
// fine ripples (LIQUID_BREEZE). Only the ripples and simulated waves
// contribute curvature, so the swell's square grid never shows up as
// lines of light. Past the depth where the ripples
// first bring it to a focus, the light crosses itself ever more often and
// what shows is a finer, fainter net than this can draw: the move is taken
// no further than about CAUSTIC_FOCUS down.  Light falling straight down
// would draw on a wall only the same few points drawn out down it, in
// streaks, so it's taken as coming in aslant, CAUSTIC_SLANT across for each
// unit down, the same way everywhere so the net runs on unbroken from a
// floor up the walls it meets; across the world's x and y alike, as most
// walls run along one or the other.  Each face shows it as squarely as the
// slanting light meets it (either way, so walls on both sides of a pool
// take it): a floor wholly, a wall a part, a wall along the slant, whose
// net would streak, and the underside of a ledge not at all.
// top: the water's height over the face; body and stir: its body's, as the
// liquid shader's; strength: r_caustics, scaling the move. Fading out by
// 256 units down, and where the water the light came in by isn't open to
// the air (openwater, a map of it from above: openplace its least corner
// and one over its size), softening with depth.  Written at half, to be doubled by the blend, so it can
// brighten as well as darken, up to twice what's there.
#define	CAUSTIC_SLANT	"vec2 (0.42, 0.42)"

static const char *caustics_vertex_source =
	"#version 120\n"
	"varying vec3 wpos;\n"
	"varying vec3 facing;\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	wpos = gl_Vertex.xyz;\n"
	"	facing = gl_Normal;\n"
	"}\n";

static const char *caustics_fragment_source =
	"#version 120\n"
	"uniform float time, top, stir, strength;\n"
	"uniform vec2 rim;\n"	// wetness and reflected light
	"uniform vec3 stain;\n"			// what the stone just over the liquid is taken to where it's wet through
	"uniform bool cutaway;\n"
	"uniform vec4 body, openplace, murk;\n"
	"uniform vec3 eye, boxmin, boxmax;\n"
	"uniform int casterCount;\n"
	"uniform vec4 caster[" GLSL_STRING (WATER_CASTERS) "];\n"
	"uniform sampler2D openwater;\n"
	"varying vec3 wpos;\n"
	"varying vec3 facing;\n"
	LIQUID_SIM
	LIQUID_SWELL
	CAUSTIC_WARP
	LIQUID_BANK
	LIQUID_BREEZE
	LIQUID_LIGHT_FIELD
	LIQUID_GLOW
	"float CausticLight ()\n"
	"{\n"
	// Keep the moving light continuous across the receiver's texture grid.
	"	vec3 p = wpos;\n"
	"	float depth = top - p.z;\n"
	"	float fade = clamp (1.0 - depth / 256.0, 0.0, 1.0) * " FOG_KEPT "\n"
	"		* clamp (facing.z + abs (dot (facing.xy, " CAUSTIC_SLANT ")), 0.0, 1.0);\n"
	"	if (depth <= 0.0 || fade <= 0.0)\n"
	"		return 1.0;\n"
	"	float e = exp (-2.0 * depth / " CAUSTIC_FOCUS ");\n"
	"	float travel = " CAUSTIC_FOCUS " * (1.0 - e) / (1.0 + e);\n" /* the depth, until near the focus */
	"	float reach = 0.248 * strength * travel;\n"
	"	vec2 at = p.xy + depth * " CAUSTIC_SLANT ";\n" /* above here, as the light comes */
	"	if (openplace.z > 0.0)\n"
	"	{\n"	/* none where it came in under cover, the edge the softer the deeper */
	"		vec2 way = dot (facing.xy, " CAUSTIC_SLANT ") < 0.0 ? -" CAUSTIC_SLANT " : " CAUSTIC_SLANT ";\n"	/* from the side it faces, as it's taken */
	"		vec2 uv = (p.xy + depth * way + facing.xy * 4.0 - openplace.xy) * openplace.zw, r = (2.0 + 0.06 * depth) * openplace.zw;\n"
	// Feather the floor under the opening independently of the ray's
	// sideways travel. Vertical walls meet the opening at its rim.
	"		if (facing.z > 0.0)\n"
	"			fade *= mix (1.0, texture2D (openwater, (p.xy - openplace.xy) * openplace.zw).g, facing.z);\n"
	"		fade *= 0.25 * (texture2D (openwater, uv + r).r + texture2D (openwater, uv - r).r\n"
	"			+ texture2D (openwater, uv + vec2 (r.x, -r.y)).r + texture2D (openwater, uv + vec2 (-r.x, r.y)).r);\n"
	"		if (fade <= 0.0)\n"
	"			return 1.0;\n"
	"	}\n"
	// Sample on the water side of the receiver, away from the solid cell.
	"	if (lightsteps > 0)\n"
	"	{\n"
	"		vec3 samplepos = p + facing * 10.0;\n"
	"		samplepos.z = min (samplepos.z, top - 2.0);\n"
	"		vec4 cell = texture3D (waterlight, (samplepos - lightfrom) * lightper);\n"
	"		float energy = dot (cell.rgb, vec3 (0.30, 0.59, 0.11)) / max (cell.a, 0.25);\n"
	"		fade *= mix (0.42, 1.35, energy / (energy + 0.14));\n"
	"	}\n"
	// Occlude only the gathered light along its existing slanted ray.
	"	for (int i = 0; i < casterCount; i++)\n"
	"	{\n"
	// Fade with the fraction of the caster between receiver and surface.
	// A widening penumbra loses contrast with distance from the caster.
	"		float h = caster[i].z - p.z, radius = caster[i].w;\n"
	"		if (h <= 0.0 || h >= depth + radius) continue;\n"
	"		vec2 d = p.xy + min (h, depth) * " CAUSTIC_SLANT " - caster[i].xy;\n"
	"		float r = radius + 0.06 * h;\n"
	"		float cover = smoothstep (0.0, radius, h) * smoothstep (-radius, radius, depth - h);\n"
	"		cover *= 1.0 - smoothstep (0.25 * radius * radius, r * r, dot (d, d));\n"
	"		fade *= 1.0 - 0.90 * cover * radius / r;\n"
	"	}\n"
	"	at = CausticPoint (at, " CAUSTIC_SLANT ", travel, time, body, stir);\n"
	"	mat2 here = mat2 (0.0), bend = mat2 (0.0);\n"
	"	vec2 slope = Breeze (at, time, body, stir, here);\n"
	"	vec2 from = at - reach * slope;\n" /* where the light landing here came in */
	"	Breeze (from, time, body, stir, bend);\n"
	/* the body's bend across a column each way, so it runs on smoothly from one to the next */
	"	if (simplace.x != 0.0)\n"
	"		bend += mat2 (Moved (from + vec2 (4.0, 0.0)).xy - Moved (from - vec2 (4.0, 0.0)).xy,\n"
	"			Moved (from + vec2 (0.0, 4.0)).xy - Moved (from - vec2 (0.0, 4.0)).xy) / 8.0;\n"
	"	mat2 move = mat2 (1.0) + reach * bend;\n"
	"	float area = move[0][0] * move[1][1] - move[1][0] * move[0][1];\n"
	"	float gather = min (1.0 / max (abs (area), 0.25), 4.0);\n"
	"	return clamp (mix (1.0, gather, fade), 0.0, 2.0);\n"
	"}\n"
	CUTAWAY_FOG
	"void main ()\n"
	"{\n"
	"	if (cutaway)\n"
	"	{\n"
	"		float depth = top - wpos.z;\n"
	"		if (depth <= 0.0)\n"
	"			discard;\n"
	"		vec3 middle;\n"
	"		vec4 fog = CutawayFog (wpos, eye, middle);\n"
	"		if (lightsteps > 0)\n"
	"		{\n"
	// One sample of the existing light field accounts for local glow
	// along the path. Alpha already supplies the integrated transmission.
	"			vec4 cell = texture3D (waterlight, (middle - lightfrom) * lightper);\n"
	"			fog.rgb = Glow (fog.rgb, cell.rgb * cell.a * scatter / max (murk.a, 0.001));\n"
	"		}\n"
	"		gl_FragColor = vec4 (fog.rgb, fog.a * " FOG_KEPT ");\n"
	"		return;\n"
	"	}\n"
	"	if (rim.x > 0.0 || rim.y > 0.0)\n"
	"	{\n"
	"		float wet = BankWet (wpos.xy, facing.xy, wpos.z - top, time, body, stir, rim.x);\n"
	"		float bounce = WaterBounce (wpos, facing, top, time, body, stir, rim.y);\n"
	"		vec3 bank = mix (vec3 (1.0), stain, wet) * (1.0 + bounce);\n"
	"		gl_FragColor = vec4 (mix (vec3 (1.0), bank, " FOG_KEPT ") * 0.5, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	float light = CausticLight ();\n"
	"	if (light == 1.0)\n"
	"		discard;\n"
	"	gl_FragColor = vec4 (vec3 (light * 0.5), 1.0);\n"
	"}\n";

typedef struct
{
	GLuint	program;
	GLint	u_viewport, u_depthrange, u_eye, u_fog, u_murk, u_look, u_motion, u_body, u_texaxes, u_time, u_under, u_tanhalf, u_warp, u_emerging;
	GLint	u_paint, u_film;
	GLint	u_waterlayers, u_meangain, u_lightst, u_layerst, u_pagescale, u_pixelgroup;
	GLint	u_boxmin, u_boxmax;
	GLint	u_waves, u_shorefoam, u_waterpixels, u_waterdepth, u_identitylight;
	GLint	u_waterquality, u_foamcount, u_foampos, u_foamshape, u_contents;
	GLint	u_casters, u_castercount;
	GLint	u_top, u_stir, u_strength, u_rim, u_stain, u_simplace, u_openplace, u_cutaway;
	GLint	u_lightfrom, u_lightper, u_lightsteps, u_scatter, u_viewforward, u_viewright, u_viewup;
	GLint	u_bloodfrom, u_bloodper, u_bloodsteps, u_blood;
	GLint	u_flashpos, u_flashcol;
	GLint	u_shpos, u_shcol, u_shspot, u_shmore, u_shcount, u_shadowsize, u_glints;		// glints
	GLint	u_turn, u_middle, u_portal;		// a teleporter's view
	GLint	u_layers;
} glliquidprogram_t;

static PFNGLUNIFORM4FVPROC		qglUniform4fv;

static PFNGLUNIFORMMATRIX3FVPROC	qglUniformMatrix3fv;

typedef struct {GLint from, per;} coveruniforms_t;
static coveruniforms_t liquidcover, contactcover;

static void CoverUniforms (GLuint program, coveruniforms_t *u)
{
	u->from = qglGetUniformLocation (program, "coverFrom");
	u->per = qglGetUniformLocation (program, "coverPer");
	qglUniform1i (qglGetUniformLocation (program, "coverField"), CAUSTIC_OPEN_UNIT);
}

static void BindCover (const coveruniforms_t *u, GLuint tex, vec3_t from, vec3_t per)
{
	if (!tex)
	{
		qglUniform3f (u->per, 0, 0, 0);
		return;
	}
	qglUniform3fv (u->from, 1, from);
	qglUniform3fv (u->per, 1, per);
	qglActiveTexture (GL_TEXTURE0 + CAUSTIC_OPEN_UNIT);
	glBindTexture (GL_TEXTURE_3D, tex);
	qglActiveTexture (GL_TEXTURE0);
}

// Texture units unused by the surface pass, including its glint maps.
#define WATER_PAGE_UNIT 12
#define WATER_SECOND_UNIT 9
#define WATER_THIRD_UNIT 11

static glliquidprogram_t	liquid_program, underwater_program, caustics_program, teleport_program;

// false (unless it must work) if it won't compile or link
static qboolean GLSL_CreateLiquidProgram (glliquidprogram_t *prog, const char *vsource, const char *fsource, const char *name,
	qboolean must)
{
	GLuint	vs, fs;
	GLint	ok;
	char	log[2048];

	vs = GLSL_TryShader (GL_VERTEX_SHADER, vsource, name, must);
	fs = vs ? GLSL_TryShader (GL_FRAGMENT_SHADER, fsource, name, must) : 0;
	if (!fs)
	{
		if (vs)
			qglDeleteShader (vs);
		return false;
	}
	prog->program = qglCreateProgram ();
	qglAttachShader (prog->program, vs);
	qglAttachShader (prog->program, fs);
	qglLinkProgram (prog->program);
	qglDeleteShader (vs);
	qglDeleteShader (fs);
	qglGetProgramiv (prog->program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		qglGetProgramInfoLog (prog->program, sizeof(log), NULL, log);
		if (must)
			Sys_Error ("Couldn't link %s shader:\n%s", name, log);
		Con_DPrintf ("Couldn't link %s shader:\n%s", name, log);
		qglDeleteProgram (prog->program);
		prog->program = 0;
		return false;
	}

	qglUseProgram (prog->program);
	qglUniform1i (qglGetUniformLocation (prog->program, "tex"), 0);
	qglUniform1i (qglGetUniformLocation (prog->program, "scene"), LIQUID_SCENE_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "scenedepth"), LIQUID_SCENE_UNIT + 1);
	qglUniform1i (qglGetUniformLocation (prog->program, "waterlight"), LIQUID_LIGHT_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "bloodfield"), LIQUID_BLOOD_UNIT);
	qglUniform1i (qglGetUniformLocation (prog->program, "bloodgrain"), LIQUID_BLOOD_UNIT + 1);
	qglUniform1i (qglGetUniformLocation (prog->program, "openwater"), CAUSTIC_OPEN_UNIT);
	if (prog == &liquid_program)
	{
		CoverUniforms (prog->program, &liquidcover);
		qglUniform1i (qglGetUniformLocation (prog->program, "waterPage"), WATER_PAGE_UNIT);
		qglUniform1i (qglGetUniformLocation (prog->program, "layerTwo"), WATER_SECOND_UNIT);
		qglUniform1i (qglGetUniformLocation (prog->program, "layerThree"), WATER_THIRD_UNIT);
		prog->u_waterlayers = qglGetUniformLocation (prog->program, "waterLayers");
		prog->u_meangain = qglGetUniformLocation (prog->program, "meanGain");
		prog->u_lightst = qglGetUniformLocation (prog->program, "lightST[0]");
		prog->u_layerst = qglGetUniformLocation (prog->program, "layerST[0]");
		prog->u_pagescale = qglGetUniformLocation (prog->program, "pageScale");
		prog->u_pixelgroup = qglGetUniformLocation (prog->program, "pixelGroup");
	}
	qglUniform1i (qglGetUniformLocation (prog->program, "shst"), SHADOW_UNIT);		// the lights' cubes and the sun's map, where GLSL_SetShadows binds them
	qglUniform1i (qglGetUniformLocation (prog->program, "shdy"), SHADOW_UNIT + SHADOW_SLOTS);
	qglUniform1i (qglGetUniformLocation (prog->program, "sunst"), SUN_UNIT);
	for (int i=0 ; i<FLASH_SLOTS ; i++)
	{
		char name[32];
		sprintf (name, "flashMap%d", i);
		qglUniform1i (qglGetUniformLocation (prog->program, name), FLASH_UNIT + i);
	}
	if (sim_unit)
		qglUniform1i (qglGetUniformLocation (prog->program, "sim"), SIM_UNIT);
	qglUseProgram (0);
	current_program = 0;

	prog->u_viewport = qglGetUniformLocation (prog->program, "viewport");
	prog->u_depthrange = qglGetUniformLocation (prog->program, "depthrange");
	prog->u_eye = qglGetUniformLocation (prog->program, "eye");
	prog->u_fog = qglGetUniformLocation (prog->program, "fog");
	prog->u_murk = qglGetUniformLocation (prog->program, "murk");
	prog->u_look = qglGetUniformLocation (prog->program, "look");
	prog->u_paint = qglGetUniformLocation (prog->program, "paint");
	prog->u_film = qglGetUniformLocation (prog->program, "film");
	prog->u_motion = qglGetUniformLocation (prog->program, "motion");
	prog->u_body = qglGetUniformLocation (prog->program, "body");
	prog->u_texaxes = qglGetUniformLocation (prog->program, "texaxes");
	prog->u_boxmin = qglGetUniformLocation (prog->program, "boxmin");
	prog->u_boxmax = qglGetUniformLocation (prog->program, "boxmax");
	prog->u_time = qglGetUniformLocation (prog->program, "time");
	prog->u_under = qglGetUniformLocation (prog->program, "under");
	prog->u_tanhalf = qglGetUniformLocation (prog->program, "tanhalf");
	prog->u_emerging = qglGetUniformLocation (prog->program, "emerging");
	prog->u_warp = qglGetUniformLocation (prog->program, "warp");
	prog->u_simplace = qglGetUniformLocation (prog->program, "simplace");
	prog->u_casters = qglGetUniformLocation (prog->program, "caster[0]");
	prog->u_castercount = qglGetUniformLocation (prog->program, "casterCount");
	prog->u_top = qglGetUniformLocation (prog->program, "top");
	prog->u_stir = qglGetUniformLocation (prog->program, "stir");
	prog->u_strength = qglGetUniformLocation (prog->program, "strength");
	prog->u_rim = qglGetUniformLocation (prog->program, "rim");
	prog->u_stain = qglGetUniformLocation (prog->program, "stain");
	prog->u_openplace = qglGetUniformLocation (prog->program, "openplace");
	prog->u_cutaway = qglGetUniformLocation (prog->program, "cutaway");
	prog->u_lightfrom = qglGetUniformLocation (prog->program, "lightfrom");
	prog->u_lightper = qglGetUniformLocation (prog->program, "lightper");
	prog->u_lightsteps = qglGetUniformLocation (prog->program, "lightsteps");
	prog->u_scatter = qglGetUniformLocation (prog->program, "scatter");
	prog->u_bloodfrom = qglGetUniformLocation (prog->program, "bloodfrom");
	prog->u_bloodper = qglGetUniformLocation (prog->program, "bloodper");
	prog->u_bloodsteps = qglGetUniformLocation (prog->program, "bloodsteps");
	prog->u_blood = qglGetUniformLocation (prog->program, "blood");
	prog->u_viewforward = qglGetUniformLocation (prog->program, "viewforward");
	prog->u_viewright = qglGetUniformLocation (prog->program, "viewright");
	prog->u_viewup = qglGetUniformLocation (prog->program, "viewup");
	prog->u_shpos = qglGetUniformLocation (prog->program, "shpos");
	prog->u_shcol = qglGetUniformLocation (prog->program, "shcol");
	prog->u_shspot = qglGetUniformLocation (prog->program, "shspot");
	prog->u_shmore = qglGetUniformLocation (prog->program, "shmore");
	prog->u_shcount = qglGetUniformLocation (prog->program, "shcount");
	prog->u_shadowsize = qglGetUniformLocation (prog->program, "shadowsize");
	prog->u_flashpos = qglGetUniformLocation (prog->program, "flashPos[0]");
	prog->u_flashcol = qglGetUniformLocation (prog->program, "flashCol[0]");
	prog->u_glints = qglGetUniformLocation (prog->program, "glints");
	prog->u_turn = qglGetUniformLocation (prog->program, "turn");
	prog->u_middle = qglGetUniformLocation (prog->program, "middle");
	prog->u_portal = qglGetUniformLocation (prog->program, "portal");
	prog->u_layers = qglGetUniformLocation (prog->program, "layers");
	prog->u_waves = qglGetUniformLocation (prog->program, "waves");
	prog->u_shorefoam = qglGetUniformLocation (prog->program, "shorefoam");
	prog->u_waterquality = qglGetUniformLocation (prog->program, "waterQuality");
	prog->u_waterdepth = qglGetUniformLocation (prog->program, "waterDepth");
	prog->u_identitylight = qglGetUniformLocation (prog->program, "identityLight");
	prog->u_waterpixels = qglGetUniformLocation (prog->program, "waterpixels");
	prog->u_foamcount = qglGetUniformLocation (prog->program, "foamCount");
	prog->u_foampos = qglGetUniformLocation (prog->program, "foamPos[0]");
	prog->u_foamshape = qglGetUniformLocation (prog->program, "foamShape[0]");
	prog->u_contents = qglGetUniformLocation (prog->program, "liquidContents");
	return true;
}

static qboolean GLSL_LiquidSurfaceProgram (qboolean glints, qboolean must)
{
	char		*vs, *fs;
	qboolean	ok;

	vs = WithHeader (liquid_vertex_source, glints ? ARRAYS_HEADER "#define GLINTS 1\n" : SLOTS_HEADER "#define GLINTS 0\n");
	fs = WithHeader (liquid_fragment_source, glints ? ARRAYS_HEADER "#define GLINTS 1\n" : SLOTS_HEADER "#define GLINTS 0\n");
	ok = GLSL_CreateLiquidProgram (&liquid_program, vs, fs, "liquid", must);
	free (vs);
	free (fs);
	return ok;
}

static qboolean GLSL_WaterPrograms (qboolean must)
{
	qglUniform4fv = GLSL_GetProc ("glUniform4fv");
	// the liquids' surfaces glint with the lights' cubes in cube-map
	// arrays, which may not compile here
	if (!gl_cubearrays || !GLSL_LiquidSurfaceProgram (true, false))
	{
		if (gl_cubearrays)
			Con_Printf ("The liquids' surfaces are drawn without glints\n");
		if (!GLSL_LiquidSurfaceProgram (false, must))
			return false;
	}
	return GLSL_CreateLiquidProgram (&underwater_program, underwater_vertex_source, underwater_fragment_source, "underwater", must)
		&& GLSL_CreateLiquidProgram (&caustics_program, caustics_vertex_source, caustics_fragment_source, "caustics", must);
}

// Arena has a GL context but has not started the rest of GLQuake.
qboolean GLSL_InitWater (void)
{
	const char *version = (const char *)glGetString (GL_VERSION);

	if (!version || atoi (version) < 2)
		return false;
	GLSL_InitFunctions ();
	if (!sim_unit || !GLSL_WaterPrograms (false))
		return false;
	GLSL_InitSim ();
	return true;
}

static void GLSL_InitLiquids (void)
{
	GLSL_WaterPrograms (true);
	qglUniformMatrix3fv = GLSL_GetProc ("glUniformMatrix3fv");
	if (GLSL_CreateLiquidProgram (&teleport_program, teleport_vertex_source, teleport_fragment_source, "teleporter", true))
	{
		qglUseProgram (teleport_program.program);
		qglUniform1i (qglGetUniformLocation (teleport_program.program, "view"), TELEPORT_UNIT);
		qglUseProgram (0);
	}
}

static struct
{
	GLuint	program;
	GLint	u_viewport, u_depthrange, u_time, u_eye, u_viewforward, u_amount, u_boxmin, u_boxmax, u_color;
} mist_program;

static void GLSL_InitMist (void)
{
	glliquidprogram_t	made;

	GLSL_CreateLiquidProgram (&made, mist_vertex_source, mist_fragment_source, "mist", true);
	mist_program.program = made.program;
	mist_program.u_viewport = made.u_viewport;
	mist_program.u_depthrange = made.u_depthrange;
	mist_program.u_time = made.u_time;
	mist_program.u_eye = made.u_eye;
	mist_program.u_viewforward = made.u_viewforward;
	mist_program.u_boxmin = made.u_boxmin;
	mist_program.u_boxmax = made.u_boxmax;
	mist_program.u_amount = qglGetUniformLocation (made.program, "amount");
	mist_program.u_color = qglGetUniformLocation (made.program, "color");
	qglUseProgram (made.program);
	qglUniform1i (qglGetUniformLocation (made.program, "field"), 0);
	qglUseProgram (0);
}

static struct
{
	GLuint	program;
	GLint	u_viewport, u_depthrange, u_eye, u_viewforward, u_planes, u_numplanes, u_surface, u_fog;
} fogvol_program;

static void GLSL_InitFogVolumes (void)
{
	glliquidprogram_t	made;

	GLSL_CreateLiquidProgram (&made, mist_vertex_source, fogvol_fragment_source, "Quake III fog", true);
	fogvol_program.program = made.program;
	fogvol_program.u_viewport = made.u_viewport;
	fogvol_program.u_depthrange = made.u_depthrange;
	fogvol_program.u_eye = made.u_eye;
	fogvol_program.u_viewforward = made.u_viewforward;
	fogvol_program.u_planes = qglGetUniformLocation (made.program, "planes");
	fogvol_program.u_numplanes = qglGetUniformLocation (made.program, "numplanes");
	fogvol_program.u_surface = qglGetUniformLocation (made.program, "surface");
	fogvol_program.u_fog = qglGetUniformLocation (made.program, "thick");
}

// for a frame's fog in Quake III's maps (gl_fogvol.c)
void GLSL_UseFogVolumes (float *viewport, float *depthrange, const vec3_t eye, const vec3_t forward)
{
	qglUseProgram (fogvol_program.program);
	current_program = fogvol_program.program;
	qglUniform4f (fogvol_program.u_viewport, viewport[0], viewport[1], viewport[2], viewport[3]);
	qglUniform4f (fogvol_program.u_depthrange, depthrange[0], depthrange[1], depthrange[2], depthrange[3]);
	qglUniform3f (fogvol_program.u_eye, eye[0], eye[1], eye[2]);
	qglUniform3f (fogvol_program.u_viewforward, forward[0], forward[1], forward[2]);
}

void GLSL_SetFogVolume (const q3fog_t *fog)
{
	const float	*s = fog->surface >= 0 ? fog->planes[fog->surface] : NULL;

	qglUniform4fv (fogvol_program.u_planes, fog->numplanes, fog->planes[0]);
	qglUniform1i (fogvol_program.u_numplanes, fog->numplanes);
	if (s)
		qglUniform4f (fogvol_program.u_surface, s[0], s[1], s[2], s[3]);
	else		// as if it were always just over everything
		qglUniform4f (fogvol_program.u_surface, 0, 0, 0, 1);
	qglUniform4f (fogvol_program.u_fog, fog->color[0], fog->color[1], fog->color[2], 1 / fog->opaque);
}

// for a frame's mist over pools (gl_mist.c)
void GLSL_UseMist (float *viewport, float *depthrange, float time, vec3_t eye, vec3_t forward, float amount)
{
	qglUseProgram (mist_program.program);
	current_program = mist_program.program;
	qglUniform4f (mist_program.u_viewport, viewport[0], viewport[1], viewport[2], viewport[3]);
	qglUniform4f (mist_program.u_depthrange, depthrange[0], depthrange[1], depthrange[2], depthrange[3]);
	qglUniform1f (mist_program.u_time, time);
	qglUniform3f (mist_program.u_eye, eye[0], eye[1], eye[2]);
	qglUniform3f (mist_program.u_viewforward, forward[0], forward[1], forward[2]);
	qglUniform1f (mist_program.u_amount, amount);
}

// for each pool in turn, its cells bound
void GLSL_SetMist (vec3_t mins, vec3_t maxs, vec3_t color)
{
	qglUniform3f (mist_program.u_boxmin, mins[0], mins[1], mins[2]);
	qglUniform3f (mist_program.u_boxmax, maxs[0], maxs[1], maxs[2]);
	qglUniform3f (mist_program.u_color, color[0], color[1], color[2]);
}

static void GLSL_UseLiquidProgram (glliquidprogram_t *prog, float *viewport, float *depthrange, float time, float identityLight)
{
	qglUseProgram (prog->program);
	current_program = prog->program;
	qglUniform1f (prog->u_identitylight, identityLight);
	qglUniform4f (prog->u_viewport, viewport[0], viewport[1], viewport[2], viewport[3]);
	qglUniform4f (prog->u_depthrange, depthrange[0], depthrange[1], depthrange[2], depthrange[3]);
	qglUniform1f (prog->u_time, time);
}

static float TeleportLayers (void)
{
	return fminf (2, fmaxf (0, ENHANCED (r_teleportlayers)));
}

// for a frame's liquid surfaces; glints: how strongly the lights glint
// off them (0: not at all)
void GLSL_UseLiquid (float *viewport, float *depthrange, float time, vec3_t eye, qboolean under, vec3_t fog, float glints, float identityLight)
{
	glliquidprogram_t	*p = &liquid_program;
	float				foampos[LIQUID_DRAW_RINGS][4], foamshape[LIQUID_DRAW_RINGS][4];
	int					foamcount;
	vec3_t				from, per;
	GLuint				cover = R_LavaCover (from, per);

	GLSL_UseLiquidProgram (p, viewport, depthrange, time, identityLight);
	qglUniform1i (p->u_waterlayers, 0);
	BindCover (&liquidcover, cover, from, per);
	qglUniform3f (p->u_eye, eye[0], eye[1], eye[2]);
	qglUniform1f (p->u_under, under ? 1.0 : 0.0);
	qglUniform3f (p->u_fog, fog[0], fog[1], fog[2]);
	qglUniform1f (p->u_waves, LiquidWaves ());
	qglUniform1i (p->u_waterquality, R_WaterQuality ());
	qglUniform1f (p->u_shorefoam, R_WaterQuality () == WATER_LOW ? 0 :
		fminf (2, fmaxf (0, ENHANCED (r_shorefoam))));
	foamcount = under || R_WaterQuality () == WATER_LOW ? 0 : R_LiquidFoamRings (eye, foampos, foamshape);
	qglUniform1i (p->u_foamcount, foamcount);
	if (foamcount)
	{
		qglUniform4fv (p->u_foampos, foamcount, foampos[0]);
		qglUniform4fv (p->u_foamshape, foamcount, foamshape[0]);
	}
	if (p->u_glints < 0)
		return;		// made without them
	if (!glint_flashes && !glint_count && glint_sun.pos[3] <= 0)
		glints = 0;
	qglUniform1f (p->u_glints, glints);
	if (glints <= 0)
		return;
	qglUniform4fv (p->u_flashpos, FLASH_SLOTS, glint_flashpos[0]);
	qglUniform4fv (p->u_flashcol, FLASH_SLOTS, glint_flashcol[0]);
	GLSL_GlintSun (&glint_sun);
	qglUniform4fv (p->u_shpos, SHADOW_SLOTS + 1, glint_pos);
	qglUniform4fv (p->u_shcol, SHADOW_SLOTS + 1, glint_col);
	qglUniform4fv (p->u_shspot, SHADOW_SLOTS + 1, glint_spot);
	qglUniform4fv (p->u_shmore, SHADOW_SLOTS + 1, glint_more);
	qglUniform1i (p->u_shcount, glint_sun.pos[3] > 0 ? SHADOW_SLOTS + 1 : glint_count);
	qglUniform1f (p->u_shadowsize, glint_facesize);
}

// for a frame's teleporters showing where they lead (gl_teleport.c), drawn
// with the liquids
void GLSL_UseTeleporter (float time, vec3_t eye, qboolean under, vec3_t fog)
{
	glliquidprogram_t	*p = &teleport_program;

	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform1f (p->u_time, time);
	qglUniform3f (p->u_eye, eye[0], eye[1], eye[2]);
	qglUniform1f (p->u_under, under ? 1.0 : 0.0);
	qglUniform3f (p->u_fog, fog[0], fog[1], fog[2]);
	qglUniform1f (p->u_layers, TeleportLayers ());
}

// for each teleporter's face in turn: the view into it, and how quickly the
// murk around an eye in a liquid swallows it
void GLSL_SetTeleporter (const glteleview_t *view, float density)
{
	glliquidprogram_t	*p = &teleport_program;
	GLint				active;

	if (current_program != p->program)
		return;
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + TELEPORT_UNIT);
	glBindTexture (GL_TEXTURE_CUBE_MAP, view->cube);
	qglActiveTexture (active);
	qglUniformMatrix3fv (p->u_turn, 1, GL_FALSE, view->turn);
	qglUniform3f (p->u_middle, view->middle[0], view->middle[1], view->middle[2]);
	qglUniform4f (p->u_murk, 0, 0, 0, density);
	qglUniform4f (p->u_portal, view->portal[0], view->portal[1], view->portal[2], view->portal[3]);
}

// what's drawn of the body of the liquid surface about to be drawn, or of
// the water over the surface under it about to be lit (the caustics),
// moving (gl_liquidsim.c's R_LiquidSimPlace: where, and its texture); NULL
// for still
void GLSL_SetSim (const float *place, GLuint tex)
{
	glliquidprogram_t	*prog;

	if (current_program == liquid_program.program)
		prog = &liquid_program;
	else if (current_program == caustics_program.program)
		prog = &caustics_program;
	else
		return;
	if (!place)
	{
		qglUniform4f (prog->u_simplace, 0, 0, 0, 0);
		return;
	}
	qglUniform4f (prog->u_simplace, place[0], place[1], place[2], place[3]);
	GLSL_BindSim (tex);
}

// Use the caustic shader for gathered light or for cutaway murk.
void GLSL_UseCaustics (float time, float strength, qboolean cutaway, const float *openplace, GLuint opentex)
{
	float spheres[WATER_CASTERS][4];
	int count;

	qglUseProgram (caustics_program.program);
	current_program = caustics_program.program;
	qglUniform1f (caustics_program.u_time, time);
	qglUniform1f (caustics_program.u_strength, strength);
	qglUniform2f (caustics_program.u_rim, 0, 0);
	qglUniform1i (caustics_program.u_cutaway, cutaway);
	if (cutaway)
	{
		qglUniform3f (caustics_program.u_eye, r_origin[0], r_origin[1], r_origin[2]);
		return;
	}
	count = R_WaterCasters (spheres);
	qglUniform1i (caustics_program.u_castercount, count);
	if (count)
		qglUniform4fv (caustics_program.u_casters, count, spheres[0]);
	qglUniform1f (caustics_program.u_waves, LiquidWaves ());
	if (openplace)
		qglUniform4f (caustics_program.u_openplace, openplace[0], openplace[1], openplace[2], openplace[3]);
	else
		qglUniform4f (caustics_program.u_openplace, 0, 0, 0, 0);
	qglActiveTexture (GL_TEXTURE0 + CAUSTIC_OPEN_UNIT);
	glBindTexture (GL_TEXTURE_2D, opentex);
	qglActiveTexture (GL_TEXTURE0);
}

// What's drawn next with the caustic shader is what's wet just over the
// liquid, for how strongly it shows and what the stone's taken to; 0, what
// its light falls on
void GLSL_SetRim (float rim, const float *stain, qboolean water)
{
	if (current_program != caustics_program.program)
		return;
	qglUniform2f (caustics_program.u_rim, rim, water ? R_CausticStrength () : 0);
	if (rim > 0)
		qglUniform3f (caustics_program.u_stain, stain[0], stain[1], stain[2]);
}

// Set the waterline and either the wave body or a new murk color.
void GLSL_SetCaustics (float top, const float *body, const float *murk, const float *box)
{
	static const float emptybox[6] = {0};

	if (current_program != caustics_program.program)
		return;
	qglUniform1f (caustics_program.u_top, top);
	if (body)
	{
		qglUniform4f (caustics_program.u_body, body[0], body[1], body[2], body[3]);
		qglUniform1f (caustics_program.u_stir, body[4]);
	}
	if (murk)
	{
		if (!box)
			box = emptybox;
		qglUniform4f (caustics_program.u_murk, murk[0], murk[1], murk[2], murk[3]);
		qglUniform3f (caustics_program.u_boxmin, box[0], box[1], box[2]);
		qglUniform3f (caustics_program.u_boxmax, box[3], box[4], box[5]);
	}
}

// for each liquid surface in turn; box: what a brush entity's liquid
// fills (mins, then maxs), NULL for the world's; paint: slime's own glow
// (the liquid shader's paint)
void GLSL_SetLiquid (float *murk, float *look, float *motion, float *body, float texvecs[2][4], float *box, float *paint, float *film, int contents)
{
	static const float	everywhere[6] = {-1e6, -1e6, -1e6, 1e6, 1e6, 1e6};

	if (current_program != liquid_program.program)
		return;
	if (!box)
		box = (float *)everywhere;
	qglUniform3f (liquid_program.u_boxmin, box[0], box[1], box[2]);
	qglUniform3f (liquid_program.u_boxmax, box[3], box[4], box[5]);
	qglUniform4f (liquid_program.u_murk, murk[0], murk[1], murk[2], murk[3]);
	qglUniform4f (liquid_program.u_look, look[0], look[1], look[2], look[3]);
	qglUniform4f (liquid_program.u_paint, paint[0], paint[1], paint[2], paint[3]);
	qglUniform3f (liquid_program.u_film, film[0], film[1], film[2]);
	qglUniform4f (liquid_program.u_motion, motion[0], motion[1], motion[2], motion[3]);
	qglUniform4f (liquid_program.u_body, body[0], body[1], body[2], body[3]);
	qglUniform4f (liquid_program.u_texaxes, texvecs[0][0], texvecs[0][1], texvecs[1][0], texvecs[1][1]);
	qglUniform1i (liquid_program.u_contents, contents);
	qglUniform1f (liquid_program.u_layers, contents < CONTENTS_LAVA ? TeleportLayers () : 0);
	qglUniform1f (liquid_program.u_waterdepth, contents == CONTENTS_WATER ? 0 : -1);
}

// Once per texture change. Other liquids have a zero texel size here.
void GLSL_SetWaterPixels (const float texel[2])
{
	float pixels = floorf (fminf (4, fmaxf (0, r_waterpixels.value)) + 0.5f);

	if (current_program == liquid_program.program)
	{
		qglUniform1f (liquid_program.u_pixelgroup, pixels);
		qglUniform2f (liquid_program.u_waterpixels, pixels * texel[0], pixels * texel[1]);
	}
}

void GLSL_SetWaterMaterial (const watermaterial_t *m)
{
	glliquidprogram_t *p = &liquid_program;

	if (current_program != p->program)
		return;
	qglUniform1i (p->u_waterlayers, m ? m->layers : 0);
	if (!m)
		return;
	qglUniform1f (p->u_pagescale, m->pageScale);
	qglUniform3fv (p->u_meangain, 1, m->mean);
	qglUniform4fv (p->u_lightst, 2, m->axes[0]);
	qglUniform4fv (p->u_layerst, 2 * m->layers, m->coords[0]);
	qglActiveTexture (GL_TEXTURE0 + WATER_PAGE_UNIT);
	glBindTexture (GL_TEXTURE_2D, m->page);
	if (m->layers > 1)
	{
		qglActiveTexture (GL_TEXTURE0 + WATER_SECOND_UNIT);
		glBindTexture (GL_TEXTURE_2D, m->images[1]);
	}
	if (m->layers > 2)
	{
		qglActiveTexture (GL_TEXTURE0 + WATER_THIRD_UNIT);
		glBindTexture (GL_TEXTURE_2D, m->images[2]);
	}
	qglActiveTexture (GL_TEXTURE0);
}

// for the view from inside a liquid, drawn over the whole view: where the
// eye is, and the view's axes
void GLSL_UseUnderwater (float *viewport, float *depthrange, float time, float *murk, float *tanhalf, float warp, float emerging,
	vec3_t eye, vec3_t forward, vec3_t right, vec3_t up, float identityLight)
{
	GLSL_UseLiquidProgram (&underwater_program, viewport, depthrange, time, identityLight);
	qglUniform4f (underwater_program.u_murk, murk[0], murk[1], murk[2], murk[3]);
	qglUniform2f (underwater_program.u_tanhalf, tanhalf[0], tanhalf[1]);
	qglUniform1f (underwater_program.u_warp, warp);
	qglUniform1f (underwater_program.u_emerging, emerging);
	qglUniform1f (underwater_program.u_waterdepth, R_LiquidMedium (r_viewcontents) == CONTENTS_WATER ?
		fmaxf (0, R_LiquidTop (eye) - eye[2]) : -1);
	qglUniform3f (underwater_program.u_eye, eye[0], eye[1], eye[2]);
	qglUniform3f (underwater_program.u_viewforward, forward[0], forward[1], forward[2]);
	qglUniform3f (underwater_program.u_viewright, right[0], right[1], right[2]);
	qglUniform3f (underwater_program.u_viewup, up[0], up[1], up[2]);
}

// the light in the water (gl_waterlight.c), for the liquid surfaces or the
// view from inside or a cutaway: where its field lies, how many steps to take through it
// (0: none), and how much of it the water scatters, per unit
void GLSL_SetWaterLight (float *from, float *per, int steps, float scatter)
{
	glliquidprogram_t	*prog;

	if (current_program == liquid_program.program)
		prog = &liquid_program;
	else if (current_program == underwater_program.program)
		prog = &underwater_program;
	else if (current_program == caustics_program.program)
		prog = &caustics_program;
	else
		return;
	qglUniform1i (prog->u_lightsteps, steps);
	if (!steps)
		return;
	qglUniform3f (prog->u_lightfrom, from[0], from[1], from[2]);
	qglUniform3f (prog->u_lightper, per[0], per[1], per[2]);
	qglUniform1f (prog->u_scatter, scatter);
}

// the field's texture, beside the scene's
void GLSL_BindWaterLight (GLuint tex)
{
	qglActiveTexture (GL_TEXTURE0 + LIQUID_LIGHT_UNIT);
	glBindTexture (GL_TEXTURE_3D, tex);
	qglActiveTexture (GL_TEXTURE0);
}

// the blood in the water (gl_waterblood.c), likewise: where its field lies,
// how many steps to take through it (0: none), its colour as lit where
// it's seen, and how thick a cell's worth of it is, per unit
void GLSL_SetWaterBlood (float *from, float *per, int steps, float *color, float thick)
{
	glliquidprogram_t	*prog;

	if (current_program == liquid_program.program)
		prog = &liquid_program;
	else if (current_program == underwater_program.program)
		prog = &underwater_program;
	else
		return;
	qglUniform1i (prog->u_bloodsteps, steps);
	if (!steps)
		return;
	qglUniform3f (prog->u_bloodfrom, from[0], from[1], from[2]);
	qglUniform3f (prog->u_bloodper, per[0], per[1], per[2]);
	qglUniform4f (prog->u_blood, color[0], color[1], color[2], thick);
}

void GLSL_BindWaterBlood (GLuint tex, GLuint grain)
{
	qglActiveTexture (GL_TEXTURE0 + LIQUID_BLOOD_UNIT);
	glBindTexture (GL_TEXTURE_3D, tex);
	qglActiveTexture (GL_TEXTURE0 + LIQUID_BLOOD_UNIT + 1);
	glBindTexture (GL_TEXTURE_3D, grain);
	qglActiveTexture (GL_TEXTURE0);
}

/*
=============================================================================

BODIES OF LIQUID MOVING (gl_liquidsim.c)

Each body's columns, on grids drawn over whole, one texel to a column.

=============================================================================
*/

// One step of a band of a body's columns.  state: each column's level (x),
// the flow out across its right and top sides (y, z), and how near the
// liquid it is (w: 1 in it; beside it, less the further, as it holds what's
// beside it, so the level reads on smoothly past the liquid's edge).
// ground: for the flow across its right and top sides, how fast it
// gathers for the level's fall across them (x, y: the band's wave speed
// squared, 0 where there's no liquid across); the floor's drag (z); and
// how deep it is (w, 0: no liquid; below 0, under a lid: how many times
// as much its level rises for what it takes in, and it doesn't break).
// rates: the step in seconds, and over a column's width; how much the
// flow slows a second, and how much the level settles of its own.  A wave breaks, and slows the more, where it
// stands too high for the depth, or too steep for the band's wavenumber
// (wavek).  What disturbs it this step: where (in columns), one over twice
// its spread squared, and how much; way: pushed which way, z 1 (a rise
// ahead and a trough behind), else a hat (a rise ringed by a trough, which
// adds no liquid), the height given in its middle.  press: what lies on
// it, as the height of the liquid its weight stands for (x); the flow
// gathers for the fall of the level and that together, so the liquid
// moves out from under it until they're even, and back as it goes.
static const char *simstep_fragment_source =
	"#version 120\n"
	"uniform sampler2D state, ground, press;\n"
	"uniform vec2 texel;\n"
	"uniform vec4 rates;\n"
	"uniform float wavek;\n"
	"uniform int sources;\n"
	"uniform vec4 source[" SIM_SOURCES_STRING "], sourceway[" SIM_SOURCES_STRING "];\n"
	"float Slows (float level, vec4 g)\n"
	"{\n"
	"	float h = abs (level);\n"
	"	return rates.z + g.z + (g.w > 0.0 ? 8.0 * max (max (h / max (g.w, 1.0), h * wavek) - 0.4, 0.0) : 0.0);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 uv = gl_FragCoord.xy * texel;\n"
	"	vec4 c = texture2D (state, uv), g = texture2D (ground, uv);\n"
	"	vec4 l = texture2D (state, uv - vec2 (texel.x, 0.0)), r = texture2D (state, uv + vec2 (texel.x, 0.0));\n"
	"	vec4 d = texture2D (state, uv - vec2 (0.0, texel.y)), u = texture2D (state, uv + vec2 (0.0, texel.y));\n"
	"	if (g.w == 0.0)\n"
	"	{\n"	// no liquid: what's beside it, the nearer to the liquid the more
	"		vec4 near = vec4 (l.w, r.w, d.w, u.w);\n"
	"		float n = dot (near, vec4 (1.0));\n"
	"		gl_FragColor = vec4 (n > 0.0 ? dot (vec4 (l.x, r.x, d.x, u.x), near) / n : 0.0, 0.0, 0.0,\n"
	"			max (max (max (near.x, near.y), max (near.z, near.w)) - 0.3, 0.0));\n"
	"		return;\n"
	"	}\n"
	// the flow across each side, a step on: across the left and bottom
	// sides as the columns there work it out, so it's the same flow
	"	vec4 gl = texture2D (ground, uv - vec2 (texel.x, 0.0)), gd = texture2D (ground, uv - vec2 (0.0, texel.y));\n"
	"	float pc = c.x + texture2D (press, uv).x;\n"
	"	float pl = l.x + texture2D (press, uv - vec2 (texel.x, 0.0)).x, pr = r.x + texture2D (press, uv + vec2 (texel.x, 0.0)).x;\n"
	"	float pd = d.x + texture2D (press, uv - vec2 (0.0, texel.y)).x, pu = u.x + texture2D (press, uv + vec2 (0.0, texel.y)).x;\n"
	"	float k = rates.y, dt = rates.x, slows = 1.0 / (1.0 + dt * Slows (pc, g));\n"
	"	float right = (c.y - k * g.x * (pr - pc)) * slows;\n"
	"	float top = (c.z - k * g.y * (pu - pc)) * slows;\n"
	"	float left = (l.y - k * gl.x * (pc - pl)) / (1.0 + dt * Slows (pl, gl));\n"
	"	float bottom = (d.z - k * gd.y * (pc - pd)) / (1.0 + dt * Slows (pd, gd));\n"
	"	float level = c.x * (1.0 - dt * rates.w) - k * (right - left + top - bottom) * max (-g.w, 1.0);\n"
	"	for (int i = 0; i < sources; i++)\n"
	"	{\n"
	"		vec2 p = gl_FragCoord.xy - source[i].xy;\n"
	"		float x = dot (p, p) * source[i].z, e = exp (-x);\n"
	"		level += source[i].w * e * (sourceway[i].z > 0.5 ? dot (p, sourceway[i].xy) * sqrt (2.0 * source[i].z) * 1.6487 : 1.0 - x);\n"
	"	}\n"
	"	gl_FragColor = vec4 (level, right, top, 1.0);\n"
	"}\n";

// What's drawn of a body: on the short band's grid, the three bands'
// levels summed (the coarser ones read between their columns), the slope
// of that across a column each way, and the highest it's been lately,
// fallen by shown.y since the last (before).  shown.x: a column's width.
static const char *simshow_fragment_source =
	"#version 120\n"
	"uniform sampler2D banda, bandb, bandc, before;\n"
	"uniform vec2 texel, shown;\n"
	"float Level (vec2 uv)\n"
	"{\n"
	"	return texture2D (banda, uv).x + texture2D (bandb, uv).x + texture2D (bandc, uv).x;\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 uv = gl_FragCoord.xy * texel;\n"
	"	float c = Level (uv);\n"
	"	vec2 slope = vec2 (Level (uv + vec2 (texel.x, 0.0)) - Level (uv - vec2 (texel.x, 0.0)),\n"
	"		Level (uv + vec2 (0.0, texel.y)) - Level (uv - vec2 (0.0, texel.y))) / (2.0 * shown.x);\n"
	"	gl_FragColor = vec4 (slope, c, max (c, texture2D (before, uv).w - shown.y));\n"
	"}\n";

// What lies on a band of a body: each press (in source: where, in
// columns; one over twice its spread squared; how deep it presses, in
// its middle, below 0 drawing it up), together, where they overlap, no
// more than a third again the most of them, so a body's parts press one
// hollow between them, not a pit
static const char *simpress_fragment_source =
	"#version 120\n"
	"uniform int sources;\n"
	"uniform vec4 source[" SIM_PRESSES_STRING "];\n"
	"void main ()\n"
	"{\n"
	"	float p = 0.0, most = 0.0;\n"
	"	for (int i = 0; i < sources; i++)\n"
	"	{\n"
	"		vec2 d = gl_FragCoord.xy - source[i].xy;\n"
	"		float e = source[i].w * exp (-dot (d, d) * source[i].z);\n"
	"		p += e;\n"
	"		most = max (most, abs (e));\n"
	"	}\n"
	"	gl_FragColor = vec4 (clamp (p, -most * 1.35, most * 1.35), 0.0, 0.0, 0.0);\n"
	"}\n";

typedef struct
{
	GLuint	program;
	GLint	u_texel, u_rates, u_wavek, u_sources, u_source, u_sourceway, u_shown;
} glsimprogram_t;

static glsimprogram_t	simstep_program, simshow_program, simpress_program;
static qboolean			sim_ready;

static qboolean GLSL_SimProgram (glsimprogram_t *p, const char *fsource, const char *name, const char **samplers)
{
	GLuint	vs, fs;
	GLint	ok;
	int		i;

	vs = GLSL_TryShader (GL_VERTEX_SHADER, underwater_vertex_source, name, false);
	fs = vs ? GLSL_TryShader (GL_FRAGMENT_SHADER, fsource, name, false) : 0;
	if (!fs)
	{
		if (vs)
			qglDeleteShader (vs);
		return false;
	}
	p->program = qglCreateProgram ();
	qglAttachShader (p->program, vs);
	qglAttachShader (p->program, fs);
	qglLinkProgram (p->program);
	qglDeleteShader (vs);
	qglDeleteShader (fs);
	qglGetProgramiv (p->program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		Con_DPrintf ("Couldn't link the %s shader\n", name);
		qglDeleteProgram (p->program);
		p->program = 0;
		return false;
	}
	qglUseProgram (p->program);
	for (i=0 ; samplers[i] ; i++)
		qglUniform1i (qglGetUniformLocation (p->program, samplers[i]), SIM_PASS_UNIT + i);
	qglUseProgram (0);
	current_program = 0;
	p->u_texel = qglGetUniformLocation (p->program, "texel");
	p->u_rates = qglGetUniformLocation (p->program, "rates");
	p->u_wavek = qglGetUniformLocation (p->program, "wavek");
	p->u_sources = qglGetUniformLocation (p->program, "sources");
	p->u_source = qglGetUniformLocation (p->program, "source");
	p->u_sourceway = qglGetUniformLocation (p->program, "sourceway");
	p->u_shown = qglGetUniformLocation (p->program, "shown");
	return true;
}

static void GLSL_InitSim (void)
{
	static const char	*step[] = {"state", "ground", "press", NULL};
	static const char	*show[] = {"banda", "bandb", "bandc", "before", NULL};
	static const char	*press[] = {NULL};

	sim_ready = sim_unit && GLSL_SimProgram (&simstep_program, simstep_fragment_source, "liquid step", step)
		&& GLSL_SimProgram (&simshow_program, simshow_fragment_source, "liquid shown", show)
		&& GLSL_SimProgram (&simpress_program, simpress_fragment_source, "liquid pressed", press);
}

// whether the bodies' passes are there to be drawn, and a unit to draw
// from what they make
qboolean GLSL_SimReady (void)
{
	return sim_ready;
}

// a step of a band of a body's columns, texel one over its grid's size;
// count things disturbing it, four each of source and way
void GLSL_UseSimStep (float texelx, float texely, float *rates, float wavek, int count, float *source, float *way)
{
	glsimprogram_t	*p = &simstep_program;

	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform2f (p->u_texel, texelx, texely);
	qglUniform4f (p->u_rates, rates[0], rates[1], rates[2], rates[3]);
	qglUniform1f (p->u_wavek, wavek);
	qglUniform1i (p->u_sources, count);
	if (count)
	{
		qglUniform4fv (p->u_source, count, source);
		qglUniform4fv (p->u_sourceway, count, way);
	}
}

// what lies on a band of a body: count presses, four each in press
void GLSL_UseSimPress (int count, float *press)
{
	glsimprogram_t	*p = &simpress_program;

	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform1i (p->u_sources, count);
	if (count)
		qglUniform4fv (p->u_source, count, press);
}

// what's drawn of a body, from its bands: cell a column's width, and how
// far the highest mark falls
void GLSL_UseSimShow (float texelx, float texely, float cell, float fall)
{
	glsimprogram_t	*p = &simshow_program;

	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform2f (p->u_texel, texelx, texely);
	qglUniform2f (p->u_shown, cell, fall);
}

/*
=============================================================================

SUN SHAFTS (gl_atmosphere.c)

Sunlight the air scatters toward the eye: along each pixel's look as far
as what's drawn there, points a step apart are tested against the sun's
maps, the static world's and the moving things', and those in sunlight
add their share, more looking toward the sun.  Where the sky can't be seen
the air stays dark, so a shaft is sunlight through a window or a gap.  A
little jitter from pixel to pixel turns the steps' bands into grain.

Water scatters it too, more thickly: with the eye in it, all the way to
what's drawn; from the air, where water's drawn over what was there
before it (behind), from its surface on down to that.  The sunlight in it
came down from the surface along the way the surface bent it, so each
point is lit where the sun reaches the surface straight up that way from
it (where it came in), and dimmed by the water it came down through and
the water back to the eye (or the surface), the colours the water's murk
lacks first.

=============================================================================
*/

static const char *shafts_fragment_source =
	LIQUID_COMMON
	"uniform vec2 tanhalf;\n"
	"uniform mat4 viewinverse;\n"
	"uniform vec4 sunpos, sunu, sunv;\n"
	"uniform vec3 sundir, suncol;\n"
	"uniform sampler2D sunst, sundy;\n"
	"uniform vec4 shafts;\n"				// how thick the air is (per unit), the frame for the jitter; the water seen from the air, and the water with the eye in it (per unit, 0: none)
	"uniform sampler2D history;\n"
	"uniform int watersteps;\n"
	// The previous camera axes are columns of its inverse view matrix.
	// Project the current receiver into that camera and check its depth.
	"uniform mat4 lastview;\n"
	"vec4 Previous (vec3 ray, float z)\n"
	"{\n"
	"	if (shafts.y >= 0.0)\n"
	"	{\n"
	"		vec3 delta = viewinverse[3].xyz - lastview[3].xyz;\n"
	"		vec3 prev = (ray + delta) * mat3 (lastview);\n"
	"		vec2 uv = 0.5 - 0.5 * prev.xy / (min (prev.z, -0.01) * tanhalf);\n"
	"		if (prev.z < 0.0 && all (lessThan (abs (uv - 0.5), vec2 (0.5))))\n"
	"		{\n"
	"			vec4 old = texture2D (history, uv);\n"
	"			float error = abs (old.a + prev.z) / max (1.0, -prev.z * 0.015);\n"
	"			float valid = 1.0 - smoothstep (0.1, 1.0, error);\n"
	"			float parallax = length (delta) / max (z, 32.0);\n"
	"			valid *= 1.0 - smoothstep (0.0, 0.12, parallax);\n"
	"			return vec4 (old.rgb, valid);\n"
	"		}\n"
	"	}\n"
	"	return vec4 (0.0);\n"
	"}\n"
	"vec4 Resolve (vec3 light, vec4 old, float z)\n"
	"{\n"
	"	light = mix (light, clamp (old.rgb, light - 0.04, light + 0.04), 0.72 * old.a);\n"
	"	return vec4 (light, min (z, 65000.0));\n"
	"}\n"
	"uniform vec4 water;\n"				// the way toward the sun in the water, and the height of its surface over the eye in it
	"uniform sampler2D behind;\n"			// the depth before the water's surfaces were drawn
	"uniform vec3 watermurk;\n"			// how fast the water swallows each colour, per unit
	"uniform sampler3D airfield;\n"		// the air's cells: the walls' hue round each, and the share of the sky in view
	"uniform sampler3D airthick;\n"		// and how thick the air (r) and the water (g) are to sunlight, as roots
	"uniform vec4 airfrom, airper;\n"		// its least corner, and how strongly the shafts take the walls' hue (w); one over its size
	"uniform vec3 skyglow;\n"				// the sky's light in the air, all of it in view
	// where p is in the sun's maps, and its depth in them; and how that
	// moves along d.  It moves evenly along a straight line, so the
	// marches step it rather than work it out again at each point.
	"vec3 SunMap (vec3 p)\n"
	"{\n"
	"	vec3 rel = p - sunpos.xyz;\n"
	"	return vec3 (0.5 + vec2 (dot (rel, sunu.xyz), dot (rel, sunv.xyz)) * sunu.w, -dot (rel, sundir));\n"
	"}\n"
	"vec3 SunMapAlong (vec3 d)\n"
	"{\n"
	"	return vec3 (vec2 (dot (d, sunu.xyz), dot (d, sunv.xyz)) * sunu.w, -dot (d, sundir));\n"
	"}\n"
	// Reject shadowed samples before fetching the 3D fields or computing
	// the wall tint. The static world often blocks the sun on its own.
	"bool Sunlit (vec3 m)\n"
	"{\n"
	"	if (m.x <= 0.0 || m.y <= 0.0 || m.x >= 1.0 || m.y >= 1.0)\n"
	"		return false;\n"
	"	if (m.z - 4.0 > texture2D (sunst, m.xy).r)\n"
	"		return false;\n"
	"	return m.z - 2.0 <= texture2D (sundy, m.xy).r;\n"
	"}\n"
	"float Phase (float c)\n"			// forward scattering, g 0.6
	"{\n"
	"	return 0.25 * 0.64 / pow (1.36 - 1.2 * c, 1.5);\n"
	"}\n"
	// Distance to the submerged segment of the refracted sunlight ray.
	// The same bounded set of spheres casts shadows on the pool floor.
	"uniform int casterCount;\n"
	"uniform vec4 caster[" GLSL_STRING (WATER_CASTERS) "];\n"
	"float WaterVisibility (vec3 at, float top)\n"
	"{\n"
	"	float visible = 1.0, path = max (0.0, (top - at.z) / water.z);\n"
	"	for (int i = 0; i < casterCount; ++i)\n"
	"	{\n"
	"		vec3 d = caster[i].xyz - at;\n"
	"		float along = clamp (dot (d, water.xyz), 0.0, path);\n"
	"		vec3 offset = d - along * water.xyz;\n"
	"		float r = caster[i].w, outer = r + 0.06 * along;\n"
	"		float cover = 1.0 - smoothstep (0.25 * r * r, outer * outer, dot (offset, offset));\n"
	"		visible *= 1.0 - 0.90 * cover * r / outer;\n"
	"	}\n"
	"	return visible;\n"
	"}\n"
	// The sunlight in the water along dir from p for len, its surface at
	// the height top: at n points (jittered by j), each as lit as the sun
	// reaches where its light came in, as thick as the water is there, and
	// as much of it as is left, averaged.
	// What's left (after the water it came down through and the water back
	// along dir) shrinks by the same share from point to point, since both
	// ways grow evenly with how far along it is.
	"vec3 WaterShafts (vec3 p, vec3 dir, float len, float top, float j, int n)\n"
	"{\n"
	"	float step = len / float (n), down = (top - p.z) / water.z, slope = 1.0 - dir.z / water.z;\n"
	"	vec3 left = exp (-watermurk * (down + slope * step * j)), less = exp (-watermurk * (slope * step));\n"
	// where the light came in, straight up the way it came from each point
	"	vec3 dm = SunMapAlong (dir - water.xyz * (dir.z / water.z)) * step;\n"
	"	vec3 m = SunMap (p + water.xyz * down) + dm * j, lit = vec3 (0.0);\n"
	"	vec3 dq = dir * step * airper.xyz, q = (p - airfrom.xyz) * airper.xyz + dq * j;\n"
	"	for (int i = 0; i < n; i++)\n"
	"	{\n"
	"		if (Sunlit (m))\n"
	"		{\n"
	"			float t = texture3D (airthick, q).g;\n"
	"			if (t > 0.0 && casterCount > 0)\n"
	"				lit += (t * t) * left * WaterVisibility (p + dir * (step * (float (i) + j)), top);\n"
	"			else\n"
	"				lit += (t * t) * left;\n"
	"		}\n"
	"		m += dm;\n"
	"		q += dq;\n"
	"		left *= less;\n"
	"	}\n"
	"	return lit / float (n);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	"	float z = EyeDepth (texture2D (scenedepth, uv).r);\n"
	"	vec3 eye = viewinverse[3].xyz;\n"
	"	vec3 ray = (viewinverse * vec4 ((uv * 2.0 - 1.0) * tanhalf * z, -z, 1.0)).xyz - eye;\n"
	"	float len = length (ray);\n"
	"	vec3 dir = ray / len;\n"
	"	float j = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715)) + max (shafts.y, 0.0)));\n"
	"	vec4 old = Previous (ray, z);\n"
	"	if (shafts.w > 0.0)\n"
	"	{\n"	// the eye in the water
	"		len = min (len, 1024.0);\n"
	"		int n = int (min (float (watersteps), 3.0 + len / 32.0));\n"
	"		vec3 lit = WaterShafts (eye, dir, len, water.w, j, n);\n"
	"		gl_FragColor = Resolve (suncol * lit * len * shafts.w * Phase (dot (dir, water.xyz)), old, z);\n"
	"		return;\n"
	"	}\n"
	"	float alen = min (len, 1536.0);\n"
	"	int steps = int (min (24.0, 6.0 + alen / 32.0));\n"
	// A dim, depth-matched history permits a coarser march. Still sample
	// the entire ray every frame so newly exposed light can appear.
	"	if (old.a > 0.8 && max (old.r, max (old.g, old.b)) < 0.01)\n"
	"		steps -= steps / 3;\n"
	"	float stride = alen / float (steps);\n"
	"	vec3 dm = SunMapAlong (dir) * stride, m = SunMap (eye) + dm * j, lit = vec3 (0.0);\n"
	"	vec3 dp = dir * stride * airper.xyz, p = (eye - airfrom.xyz) * airper.xyz + dp * j;\n"
	"	vec3 sun = suncol * Phase (dot (dir, sundir));\n"
	// in sunlight, as thick as the air is there (outdoors and where the
	// sun floods a room, hardly at all), the sun's colour taken toward the
	// walls' round it, and the sky's light by how much of the sky's in view
	"	for (int i = 0; i < steps; i++)\n"
	"	{\n"
	"		if (Sunlit (m))\n"
	"		{\n"
	"			float t = texture3D (airthick, p).r;\n"
	"			if (t > 0.0)\n"
	"			{\n"
	"				vec4 air = texture3D (airfield, p);\n"
	"				lit += (t * t) * (sun * pow (max (air.rgb, vec3 (0.001)), vec3 (airfrom.w)) + skyglow * air.a);\n"
	"			}\n"
	"		}\n"
	"		m += dm;\n"
	"		p += dp;\n"
	"	}\n"
	"	vec3 c = (lit / float (steps)) * alen * shafts.x;\n"
	"	float zb = shafts.z > 0.0 ? EyeDepth (texture2D (behind, uv).r) : z;\n"
	"	if (shafts.z > 0.0 && zb > z + 1.0)\n"
	"	{\n"	// water drawn over what's behind: on into it, from its surface
	"		float wlen = min (len * (zb / z - 1.0), 576.0);\n"
	"		int n = int (min (float (watersteps), 3.0 + wlen / 24.0));\n"
	"		c += suncol * WaterShafts (eye + ray, dir, wlen, eye.z + ray.z, j, n) * wlen * shafts.z * Phase (dot (dir, water.xyz));\n"
	"	}\n"
	"	gl_FragColor = Resolve (c, old, z);\n"
	"}\n";

// Rebuild bilinear weights at full resolution, rejecting samples on
// other surfaces. Missing coverage fades to zero on thin silhouettes.
static const char *spread_fragment_source =
	LIQUID_COMMON
	"uniform sampler2D tex;\n"
	"void main ()\n"
	"{\n"
	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	"	float z = EyeDepth (texture2D (scenedepth, uv).r);\n"
	"	vec2 size = max (floor (viewport.zw * 0.5), vec2 (1.0));\n"
	"	vec2 pos = uv * size - 0.5;\n"
	"	vec2 f = fract (pos);\n"
	"	vec4 sum = vec4 (0.0);\n"
	"	for (int i = 0; i < 4; ++i)\n"
	"	{\n"
	"		vec2 offset = vec2 (float (i - 2 * (i / 2)), float (i / 2));\n"
	"		vec4 tap = texture2D (tex, (floor (pos) + offset + 0.5) / size);\n"
	"		vec2 w = mix (1.0 - f, f, offset);\n"
	"		float diff = abs (tap.a - z) / max (4.0, z * 0.06);\n"
	"		sum += vec4 (tap.rgb, 1.0) * (w.x * w.y / (1.0 + diff * diff));\n"
	"	}\n"
	"	gl_FragColor = vec4 (sum.rgb / max (sum.a, 0.16), 1.0);\n"
	"}\n";

typedef struct
{
	GLuint	program;
	GLint	u_viewport, u_depthrange, u_tanhalf, u_viewinverse, u_lastview;
	GLint	u_sunpos, u_sunu, u_sunv, u_sundir, u_suncol, u_shafts, u_watersteps, u_water, u_watermurk;
	GLint	u_airfrom, u_airper, u_skyglow, u_castercount, u_casters;
} glshaftsprogram_t;

static glshaftsprogram_t	shafts_program;
static GLuint				spread_program;
static GLint				spread_viewport, spread_range;

static void GLSL_InitShafts (void)
{
	glshaftsprogram_t	*p = &shafts_program;
	GLuint	vs, fs;
	GLint	ok;
	char	log[2048];

	vs = GLSL_CompileShader (GL_VERTEX_SHADER, underwater_vertex_source, "sun shafts");
	fs = GLSL_CompileShader (GL_FRAGMENT_SHADER, shafts_fragment_source, "sun shafts");
	p->program = qglCreateProgram ();
	qglAttachShader (p->program, vs);
	qglAttachShader (p->program, fs);
	qglLinkProgram (p->program);
	qglGetProgramiv (p->program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		qglGetProgramInfoLog (p->program, sizeof(log), NULL, log);
		Sys_Error ("Couldn't link the sun shafts shader:\n%s", log);
	}
	qglDeleteShader (vs);
	qglDeleteShader (fs);
	qglUseProgram (p->program);
	qglUniform1i (qglGetUniformLocation (p->program, "scenedepth"), LIQUID_SCENE_UNIT + 1);
	qglUniform1i (qglGetUniformLocation (p->program, "behind"), LIQUID_SCENE_UNIT);
	qglUniform1i (qglGetUniformLocation (p->program, "sunst"), SUN_UNIT);
	qglUniform1i (qglGetUniformLocation (p->program, "sundy"), SUN_UNIT + 1);
	qglUniform1i (qglGetUniformLocation (p->program, "airfield"), AIR_UNIT);
	qglUniform1i (qglGetUniformLocation (p->program, "airthick"), AIR_UNIT + 1);
	p->u_airfrom = qglGetUniformLocation (p->program, "airfrom");
	p->u_airper = qglGetUniformLocation (p->program, "airper");
	p->u_skyglow = qglGetUniformLocation (p->program, "skyglow");
	p->u_viewport = qglGetUniformLocation (p->program, "viewport");
	p->u_depthrange = qglGetUniformLocation (p->program, "depthrange");
	p->u_tanhalf = qglGetUniformLocation (p->program, "tanhalf");
	p->u_viewinverse = qglGetUniformLocation (p->program, "viewinverse");
	p->u_lastview = qglGetUniformLocation (p->program, "lastview");
	p->u_sunpos = qglGetUniformLocation (p->program, "sunpos");
	p->u_sunu = qglGetUniformLocation (p->program, "sunu");
	p->u_sunv = qglGetUniformLocation (p->program, "sunv");
	p->u_sundir = qglGetUniformLocation (p->program, "sundir");
	p->u_suncol = qglGetUniformLocation (p->program, "suncol");
	qglUniform1i (qglGetUniformLocation (p->program, "history"), 0);
	p->u_castercount = qglGetUniformLocation (p->program, "casterCount");
	p->u_casters = qglGetUniformLocation (p->program, "caster[0]");
	p->u_watersteps = qglGetUniformLocation (p->program, "watersteps");
	p->u_shafts = qglGetUniformLocation (p->program, "shafts");
	p->u_water = qglGetUniformLocation (p->program, "water");
	p->u_watermurk = qglGetUniformLocation (p->program, "watermurk");

	vs = GLSL_CompileShader (GL_VERTEX_SHADER, underwater_vertex_source, "spread");
	fs = GLSL_CompileShader (GL_FRAGMENT_SHADER, spread_fragment_source, "spread");
	spread_program = qglCreateProgram ();
	qglAttachShader (spread_program, vs);
	qglAttachShader (spread_program, fs);
	qglLinkProgram (spread_program);
	qglGetProgramiv (spread_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		qglGetProgramInfoLog (spread_program, sizeof(log), NULL, log);
		Sys_Error ("Couldn't link the spread shader:\n%s", log);
	}
	qglDeleteShader (vs);
	qglDeleteShader (fs);
	qglUseProgram (spread_program);
	qglUniform1i (qglGetUniformLocation (spread_program, "tex"), 0);
	qglUniform1i (qglGetUniformLocation (spread_program, "scenedepth"), LIQUID_SCENE_UNIT + 1);
	spread_range = qglGetUniformLocation (spread_program, "depthrange");
	spread_viewport = qglGetUniformLocation (spread_program, "viewport");
	qglUseProgram (0);
	current_program = 0;
}

// a texture over the view, from unit 0 (the shafts, worked out smaller)
void GLSL_UseSpread (float *viewport, float *depthrange)
{
	qglUseProgram (spread_program);
	current_program = spread_program;
	qglUniform4f (spread_range, depthrange[0], depthrange[1], depthrange[2], depthrange[3]);
	qglUniform4f (spread_viewport, viewport[0], viewport[1], viewport[2], viewport[3]);
}

// Contact shadows from the opaque scene, before flashes, particles and the gun.
// Opposite samples have equal and opposite slopes on a plane (inverse depth
// is linear in screen space). Only inward corners contribute. Reject large
// gaps across silhouettes and use fixed pixel offsets to avoid crawling noise.
static cvar_t r_contactshadows = {"r_contactshadows", "1", true};
static glprogram_t contact_program;
static GLuint contact_depth;
static GLint contact_viewport, contact_range, contact_settings, contact_eye, contact_axes;
static int contact_width, contact_height;

static const char *contact_fragment_source =
	LIQUID_COMMON
	LAVA_COVER
	"uniform vec3 eye, axes[3];\n"
	"uniform vec3 settings; // focal length in pixels, sample spacing, strength\n"
	"float Pair (vec2 uv, vec2 stepUV, float z, float span)\n"
	"{\n"
	"	vec2 edge = min (uv, 1.0 - uv) - abs (stepUV);\n"
	"	if (min (edge.x, edge.y) <= 0.0) return 0.0;\n"
	"	float a = EyeDepth (texture2D (scenedepth, uv + stepUV).r);\n"
	"	float b = EyeDepth (texture2D (scenedepth, uv - stepUV).r);\n"
	"	vec2 dz = vec2 (z - a, z - b);\n"
	"	float gap = max (abs (dz.x), abs (dz.y));\n"
	"	float nearWeight = 1.0 - smoothstep (5.0, 16.0, length (vec2 (gap, span)));\n"
	"	vec2 slope = dz * (z / span) / vec2 (a, b);\n"
	"	vec2 horizon = slope * inversesqrt (1.0 + slope * slope);\n"
	"	return nearWeight * max (0.0, horizon.x + horizon.y - 0.035);\n"
	"}\n"
	// Stagger the middle ring by half a sector to avoid spokes at corners.
	"float Ring (vec2 uv, float z, float pixels, vec2 axis)\n"
	"{\n"
	"	vec2 side = vec2 (-axis.y, axis.x);\n"
	"	vec2 d = pixels / viewport.zw;\n"
	"	float span = pixels * z / settings.x;\n"
	"	return Pair (uv, axis * d, z, span) + Pair (uv, side * d, z, span)\n"
	"		 + Pair (uv, (axis + side) * d, z, span * 1.4142)\n"
	"		 + Pair (uv, (axis - side) * d, z, span * 1.4142);\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec2 uv = (gl_FragCoord.xy - viewport.xy) / viewport.zw;\n"
	"	float z = EyeDepth (texture2D (scenedepth, uv).r);\n"
	"	if (z <= 0.0 || z >= depthrange.w) discard;\n"
	"	bool nearEnough = z < 16.0 * settings.x / settings.y;\n"
	"	if (!nearEnough && coverPer.x == 0.0) discard;\n"
	"	vec2 at = uv * 2.0 - 1.0;\n"
	"	float cover = Cover (eye + z * (axes[0] + at.x * axes[1] + at.y * axes[2]));\n"
	"	float shade = 0.0;\n"
	"	if (settings.z > 0.0 && nearEnough)\n"
	"		shade = Ring (uv, z, settings.y, vec2 (1.0, 0.0)) + Ring (uv, z, 3.0 * settings.y, vec2 (0.92388, 0.38268))\n"
	"				+ Ring (uv, z, 6.0 * settings.y, vec2 (1.0, 0.0));\n"
	"	shade = min (0.32, shade * 0.024 * settings.z);\n"
	"	gl_FragColor = vec4 (0.0, 0.0, 0.0, mix (shade, 1.0, 0.22 * cover));\n"
	"}\n";

/*
================================================================================

SHADOWS ON MAPS THAT AREN'T BAKED

Quake II's and III's lightmaps have all of the light in one, so none of the
lamps' can be taken out and drawn afresh.  What each lamp gives a point is
worked out as the map's compiler did it (MapLight_Lamp), if its cube of the
static world has it in sight; where something moving is in the way, that
much is taken off what's drawn there, as a part of all the light the lightmap
has there.  Up close that can come to more than the lightmap has, so on Quake
III's maps the light from all round there, by its light grid, is left.  So
nothing's ever brighter than the map has it, or changed where nothing's in
the way.

================================================================================
*/

static const char *lamp_vertex_source =
	"#version 120\n"
	"uniform mat4 viewinverse;\n"
	"varying vec3 worldpos, worldnormal;\n"
	"void main ()\n"
	"{\n"
	"	gl_Position = ftransform ();\n"
	"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
	"	gl_FrontColor = gl_BackColor = gl_Color;\n"
	"	worldpos = (viewinverse * (gl_ModelViewMatrix * gl_Vertex)).xyz;\n"
	"	worldnormal = (viewinverse * vec4 ((gl_ModelViewMatrix * vec4 (gl_Normal, 0.0)).xyz, 0.0)).xyz;\n"
	"}\n";

#define LAMP_TAKEN(i) \
	"	if (shpos[" #i "].w > 0.0) taken += Taken (" #i ", shst" #i ", shdy" #i ", p, n);\n"

static const char *lamp_fragment_source =
	"#version 120\n"
	SHADOW_COMMON
	LAMP_COMMON
	"uniform sampler2D tex;\n"
	"uniform vec2 shown;\n"			// of the light drawn, what 1 is; 1: it's in the picture's alpha
	"uniform float sunhere;\n"
	"uniform vec4 least;\n"		// on a model (w is 1): the light from all round, that's left
	"uniform sampler3D around;\n"		// on Quake III's surfaces, the same by place, if aroundper.w is 1
	"uniform vec3 aroundfrom;\n"
	"uniform vec4 aroundper;\n"
	"varying vec3 worldpos, worldnormal;\n"
	"#define TAPS 16\n"
	// how much of what comes from there something moving stops.  spread: half as wide as the lamp is
	"float Stopped (int c CUBE_PARAMS, vec3 dir, float dist, float spread)\n"
	"{\n"
	"	vec3 a = normalize (cross (dir, abs (dir.z) < 0.9 * dist ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0)));\n"
	"	vec3 b = normalize (cross (dir, a));\n"
	"	float texel = 2.0 * dist / shadowsize, edge = dist - 2.0 - 0.02 * dist;\n"
	"	float near = 0.0, found = 0.0, wide = max (min (spread, 0.25 * dist), 1.5 * texel);\n"
	"	for (int i = 0; i < TAPS; i++)\n"
	"	{\n"
	"		float r = sqrt ((float (i) + 0.5) / float (TAPS)) * wide, t = float (i) * 2.39996;\n"
	"		float d = DY (dir + (a * cos (t) + b * sin (t)) * r);\n"
	"		if (d < edge)\n"
	"		{\n"
	"			near += d;\n"
	"			found += 1.0;\n"
	"		}\n"
	"	}\n"
	"	if (found == 0.0)\n"
	"		return 0.0;\n"
	"	near /= found;\n"
	"	wide = clamp (spread * (dist - near) / max (near, 1.0), 1.2 * texel, wide);\n"		// sharper the nearer what stops it is
	"	float stopped = 0.0;\n"
	"	for (int i = 0; i < TAPS; i++)\n"
	"	{\n"
	"		float r = sqrt ((float (i) + 0.5) / float (TAPS)) * wide, t = float (i) * 2.39996;\n"
	"		stopped += 1.0 - smoothstep (edge - 2.0, edge, DY (dir + (a * cos (t) + b * sin (t)) * r));\n"
	"	}\n"
	"	return stopped / float (TAPS);\n"
	"}\n"
	// what lamp c would give the point but for what's in its way
	"vec3 Taken (int c CUBE_PARAMS, vec3 p, vec3 n)\n"
	"{\n"
	"	if (least.w > 0.5)\n"
	"		return ModelTaken (c CUBE_PASS, p, n);\n"
	"	vec3 to = shpos[c].xyz - p;\n"
	"	float dist, gives = LampGives (c, to, n, dist);\n"
	"	if (gives <= 0.0)\n"
	"		return vec3 (0.0);\n"
	"	float texel = 2.0 * dist / shadowsize;\n"
	"	vec3 q = n * texel - to;\n"
	"	float far = length (q) - 1.0 - texel;\n"
	"	if (ST (q) < far - 2.0)\n"
	"		return vec3 (0.0);\n"
	"	return shcol[c].rgb * (gives * Stopped (c CUBE_PASS, q, length (q), shmore[c].x));\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	vec3 p = worldpos, n = normalize (worldnormal), taken = vec3 (0.0);\n"
	"#if CUBE_ARRAYS\n"
	"	for (int i = 0; i < shcount; i++)\n"
	"		if ((shmask & (1 << i)) != 0)\n"
	"			taken += Taken (i, p, n);\n"
	"#else\n"
	LAMP_TAKEN (0) LAMP_TAKEN (1)
	"#if SHADOW_SLOTS > 2\n"
	LAMP_TAKEN (2) LAMP_TAKEN (3) LAMP_TAKEN (4) LAMP_TAKEN (5) LAMP_TAKEN (6) LAMP_TAKEN (7)
	"#endif\n"
	"#endif\n"
	"	float facing = dot (n, sundir);\n"
	"	if (sunhere > 0.5 && facing > 0.0)\n"
	"		taken += suncol * (facing * SunShadow (p + n * (1.0 - least.w)) / SHADOW_DEPTH);\n"
	"	if (taken == vec3 (0.0))\n"
	"		discard;\n"
	"	vec4 t = texture2D (tex, gl_TexCoord[0].xy);\n"
	"	vec3 light = (shown.y > 0.5 ? vec3 (t.a) : t.rgb * gl_Color.rgb) * shown.x;\n"
	"	if (least.w > 0.5)\n"
	"		taken = min (taken, max (light - least.rgb, vec3 (0.0)));\n"
	"	else if (aroundper.w > 0.5)\n"
	"	{\n"
	"		vec4 all = texture3D (around, (p + n * 8.0 - aroundfrom) * aroundper.xyz);\n"		// off the wall, for what's in front of it
	"		if (all.a > 0.01)\n"
	"			taken = min (taken, light - min (all.rgb * 255.0 / all.a, light * 0.45));\n"		// the grid's coarse: some is always taken
	"	}\n"
	"	gl_FragColor = vec4 (1.0 - SHADOW_DEPTH * min (taken / max (light, vec3 (1.0)), vec3 (1.0)), 1.0);\n"
	"}\n";

static glprogram_t	lamp_program;
static GLint		lamp_shown, lamp_sunhere, lamp_least, lamp_aroundfrom, lamp_aroundper;

#define	LAMP_GRID_UNIT	1		// the lightmap's, which this has no use for

static void GLSL_InitLamps (void)
{
	char	head[256], *vs, *fs;
	int		i;

	for (i=gl_cubearrays ? 0 : 1 ; i<2 && !lamp_program.program ; i++)
	{
		sprintf (head, "%s", i ? SLOTS_HEADER : ARRAYS_HEADER);
		if (i && gl_cubearrays)
			break;		// its cubes are in arrays: there's nothing else to read them by
		vs = WithHeader (lamp_vertex_source, head);
		fs = WithHeader (lamp_fragment_source, head);
		GLSL_TryProgram (&lamp_program, vs, fs, "map lamps' shadows", false);
		free (vs);
		free (fs);
	}
	if (!lamp_program.program)
	{
		Con_Printf ("No shadows from Quake II's and III's lamps: their shader won't compile\n");
		return;
	}
	qglUseProgram (lamp_program.program);
	lamp_shown = qglGetUniformLocation (lamp_program.program, "shown");
	lamp_sunhere = qglGetUniformLocation (lamp_program.program, "sunhere");
	lamp_least = qglGetUniformLocation (lamp_program.program, "least");
	lamp_aroundfrom = qglGetUniformLocation (lamp_program.program, "aroundfrom");
	lamp_aroundper = qglGetUniformLocation (lamp_program.program, "aroundper");
	qglUniform1i (qglGetUniformLocation (lamp_program.program, "around"), LAMP_GRID_UNIT);
	qglUseProgram (0);
	current_program = 0;
}

// The lamps' cubes and the sun's maps are bound only while they're drawn with:
// just having them there slows the world's shader, that has no use for them
static GLuint	lamp_cubes[2][SHADOW_SLOTS], lamp_sunmaps[2];

static void BindLamps (qboolean on)
{
	GLenum	target = gl_cubearrays ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_CUBE_MAP;
	GLint	active;
	int		i, k;

	lamps_bound = on;
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	for (k=0 ; k<2 ; k++)
	{
		for (i=0 ; i<(gl_cubearrays ? 1 : SHADOW_SLOTS) ; i++)
		{
			qglActiveTexture (GL_TEXTURE0 + SHADOW_UNIT + k * SHADOW_SLOTS + i);
			glBindTexture (target, on ? lamp_cubes[k][i] : 0);
		}
		qglActiveTexture (GL_TEXTURE0 + SUN_UNIT + k);
		glBindTexture (GL_TEXTURE_2D, on ? lamp_sunmaps[k] : 0);
	}
	qglActiveTexture (active);
}

// the frame's lamps.  None: slots NULL
void GLSL_SetLamps (float *viewinverse, float facesize, glshadowslot_t *slots, glsunshadow_t *sun)
{
	glprogram_t	*progs[2] = {&lamp_program, &alias_program}, *p;
	float		pos[SHADOW_SLOTS][4], col[SHADOW_SLOTS][4], spot[SHADOW_SLOTS][4], more[SHADOW_SLOTS][4];
	int			i, k, count = 0;

	lamps_on = false;
	if (!lamp_program.program || !slots)
		return;
	for (i=0 ; i<SHADOW_SLOTS ; i++)
	{
		memcpy (pos[i], slots[i].pos, sizeof(pos[i]));
		memcpy (col[i], slots[i].color, sizeof(col[i]));
		memcpy (spot[i], slots[i].spot, sizeof(spot[i]));
		more[i][0] = slots[i].inner;
		more[i][1] = slots[i].moving;
		more[i][2] = slots[i].layer;
		more[i][3] = 0;
		lamp_cubes[0][i] = slots[i].statictex;
		lamp_cubes[1][i] = slots[i].dynamictex;
		if (slots[i].pos[3] > 0)
			count = i + 1;
	}
	lamp_sunmaps[0] = sun->statictex;
	lamp_sunmaps[1] = sun->dynamictex;
	for (k=0 ; k<(E_Active () ? 1 : 2) ; k++)		// on a baked map Quake's and II's models have the bake's own (GLSL_SetShadows)
	{
		p = progs[k];
		qglUseProgram (p->program);
		qglUniform4fv (p->u_shpos, SHADOW_SLOTS, pos[0]);
		qglUniform4fv (p->u_shcol, SHADOW_SLOTS, col[0]);
		qglUniform4fv (p->u_shspot, SHADOW_SLOTS, spot[0]);
		qglUniform4fv (p->u_shmore, SHADOW_SLOTS, more[0]);
		qglUniform1i (p->u_shcount, count);
		qglUniform1f (p->u_shadowsize, facesize);
		qglUniformMatrix4fv (p->u_viewinverse, 1, GL_FALSE, viewinverse);
		qglUniform4f (p->u_sunpos, sun->pos[0], sun->pos[1], sun->pos[2], sun->pos[3]);
		qglUniform3f (p->u_sundir, sun->dir[0], sun->dir[1], sun->dir[2]);
		qglUniform4f (p->u_sunu, sun->u[0], sun->u[1], sun->u[2], sun->u[3]);
		qglUniform4f (p->u_sunv, sun->v[0], sun->v[1], sun->v[2], sun->v[3]);
		qglUniform3f (p->u_suncol, sun->color[0], sun->color[1], sun->color[2]);
	}
	qglUseProgram (0);
	current_program = 0;
	lamps_on = count || sun->pos[3] > 0;
}

/*
Weapons' marks and blood over a Quake III map (R_DrawSheets): smoothed, as its
own pictures are, where Quake's keep to its texels.  First by how much they
darken and tint what's there, half being none, then what they glow.
*/
static const char *sheet_vertex_source =
	"varying vec2 st;\n"
	"void main ()\n"
	"{\n"
	"	st = gl_MultiTexCoord0.xy;\n"
	"	gl_Position = ftransform ();\n"
	"}\n";

static const char *sheet_fragment_source =
	"varying vec2 st;\n"
	"uniform sampler2D marks;\n"
	"uniform vec2 table;\n"
	"uniform float glowing;\n"
	"void Add (vec2 m, float part, inout vec3 shade, inout vec3 light)\n"
	"{\n"
	"	vec2 cell = floor (m / 32.0);\n"
	"	vec4 e = vec4 (0.0), k;\n"
	"	if (cell.x >= 0.0 && cell.y >= 0.0 && cell.x < 16.0 && cell.y < 16.0)\n"
	"		e = texture2D (marks, (table + cell + 0.5) / 2048.0);\n"
	"	if (e.a < 0.5)\n"
	"	{\n"
	"		shade += part;\n"
	"		return;\n"
	"	}\n"
	"	k = texture2D (marks, (floor (e.xy * 255.0 + 0.5) * 32.0 + m - cell * 32.0 + 0.5) / 2048.0);\n"
	"	float a = k.a * (255.0 / 127.0), g = max ((a - 128.0 / 127.0) * " MARK_GLOW ", 0.0) * e.b;\n"
	// what's marked is about a quarter as bright as white
	"	shade += part * mix (vec3 (1.0), k.rgb * 4.0, min (a, 1.0) * e.b) * (1.0 - min (g, 1.0));\n"
	"	light += part * k.rgb * g;\n"
	"}\n"
	"void main ()\n"
	"{\n"
	"	if (min (st.x, st.y) < 0.0 || max (st.x, st.y) >= 512.0)\n"
	"		discard;\n"
	"	vec2 m = floor (st - 0.5), f = st - 0.5 - m;\n"
	"	vec3 shade = vec3 (0.0), light = vec3 (0.0);\n"
	"	Add (m, (1.0 - f.x) * (1.0 - f.y), shade, light);\n"
	"	Add (m + vec2 (1.0, 0.0), f.x * (1.0 - f.y), shade, light);\n"
	"	Add (m + vec2 (0.0, 1.0), (1.0 - f.x) * f.y, shade, light);\n"
	"	Add (m + vec2 (1.0, 1.0), f.x * f.y, shade, light);\n"
	"	if (glowing > 0.5 ? light == vec3 (0.0) : shade == vec3 (1.0))\n"
	"		discard;\n"
	"	gl_FragColor = vec4 (glowing > 0.5 ? light : shade * 0.5, 1.0);\n"
	"}\n";

static GLuint	sheet_program;
static GLint	sheet_table, sheet_glowing;

qboolean GLSL_BeginSheets (GLuint marks)
{
	GLuint	vs, fs;
	GLint	ok, active, depthfunc;
	char	log[2048];

	if (!lamp_program.program || !mark_unit)
		return false;
	if (!sheet_program)
	{
		vs = GLSL_CompileShader (GL_VERTEX_SHADER, sheet_vertex_source, "marks");
		fs = GLSL_CompileShader (GL_FRAGMENT_SHADER, sheet_fragment_source, "marks");
		sheet_program = qglCreateProgram ();
		qglAttachShader (sheet_program, vs);
		qglAttachShader (sheet_program, fs);
		qglLinkProgram (sheet_program);
		qglGetProgramiv (sheet_program, GL_LINK_STATUS, &ok);
		if (!ok)
		{
			qglGetProgramInfoLog (sheet_program, sizeof(log), NULL, log);
			Sys_Error ("Couldn't link the marks shader:\n%s", log);
		}
		qglDeleteShader (vs);
		qglDeleteShader (fs);
		qglUseProgram (sheet_program);
		qglUniform1i (qglGetUniformLocation (sheet_program, "marks"), MARK_UNIT);
		sheet_table = qglGetUniformLocation (sheet_program, "table");
		sheet_glowing = qglGetUniformLocation (sheet_program, "glowing");
	}
	GL_DisableMultitexture ();
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_POLYGON_BIT | GL_CURRENT_BIT);
	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + MARK_UNIT);
	glBindTexture (GL_TEXTURE_2D, marks);
	qglActiveTexture (active);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	glEnable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_CULL_FACE);
	glDepthMask (GL_FALSE);
	glEnable (GL_POLYGON_OFFSET_FILL);
	glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
	qglUseProgram (sheet_program);
	current_program = sheet_program;
	return true;
}

void GLSL_SheetPass (int glowing)
{
	if (glowing)
		glBlendFunc (GL_ONE, GL_ONE);
	else
		glBlendFunc (GL_DST_COLOR, GL_SRC_COLOR);
	qglUniform1f (sheet_glowing, glowing);
}

void GLSL_Sheet (const float *at)
{
	qglUniform2f (sheet_table, at[0], at[1]);
}

void GLSL_EndSheets (void)
{
	GLSL_Disable ();
	glPopAttrib ();
}

static float	lamp_scale;

qboolean GLSL_BeginLamps (float scale)
{
	GLint	depthfunc;

	if (!lamps_on || r_fullbright.value || mirror || envmap)
		return false;
	lamp_scale = scale;
	GL_DisableMultitexture ();
	currenttexture = -1;
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_POLYGON_BIT | GL_CURRENT_BIT);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	glEnable (GL_BLEND);
	glBlendFunc (GL_ZERO, GL_SRC_COLOR);
	glDisable (GL_ALPHA_TEST);
	glDepthMask (GL_FALSE);
	glEnable (GL_POLYGON_OFFSET_FILL);
	glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
	glColor4f (1, 1, 1, 1);
	// Baked maps already have these cubes and sun maps bound by
	// GLSL_SetShadows. Leave them bound for draws after this mesh.
	if (!E_Active ())
		BindLamps (true);
	qglUseProgram (lamp_program.program);
	current_program = lamp_program.program;
	qglUniform4f (lamp_least, 0, 0, 0, 0);
	qglUniform4f (lamp_aroundper, 0, 0, 0, 0);
	return true;
}

void GLSL_LampGrid (GLuint tex, const float *from, const float *step, const int *size)
{
	GLint	active;

	glGetIntegerv (GL_ACTIVE_TEXTURE, &active);
	qglActiveTexture (GL_TEXTURE0 + LAMP_GRID_UNIT);
	glBindTexture (GL_TEXTURE_3D, tex);
	qglActiveTexture (active);
	qglUniform3f (lamp_aroundfrom, from[0] - step[0] / 2, from[1] - step[1] / 2, from[2] - step[2] / 2);		// its first place is the middle of a cell
	qglUniform4f (lamp_aroundper, 1 / (step[0] * size[0]), 1 / (step[1] * size[1]), 1 / (step[2] * size[2]), 1);
}

// what's drawn next is a model: how much of its light is from all round
void GLSL_LampModel (const float *ambient)
{
	qglUniform4f (lamp_least, ambient[0] * lamp_scale, ambient[1] * lamp_scale, ambient[2] * lamp_scale, 1);
}

// what's drawn next has its light written by another measure than GLSL_BeginLamps was told
void GLSL_LampShown (float scale)
{
	lamp_scale = scale;
}

void GLSL_LampSurface (int mask, qboolean grey)
{
	if (lamp_program.u_shmask >= 0)
		qglUniform1i (lamp_program.u_shmask, mask & ((1 << SHADOW_SLOTS) - 1));
	qglUniform1f (lamp_sunhere, (mask >> SHADOW_SLOTS) & 1);
	qglUniform2f (lamp_shown, lamp_scale, grey);
}

void GLSL_EndLamps (void)
{
	GLSL_Disable ();
	glPopAttrib ();
	currenttexture = -1;
}

// the lamps whose shadows can fall on a surface, a bit each
int GLSL_LampSurfaceMask (msurface_t *s, entity_t *e)
{
	vec3_t	c, forward, right, up;

	if (!s->lightreach && !SurfaceReach (s))
		return 0;
	VectorCopy (s->lightmid, c);
	if (e)
	{
		if (e->angles[0] || e->angles[1] || e->angles[2])
		{
			AngleVectors (e->angles, forward, right, up);
			TurnToWorld (s->lightmid, forward, right, up, c);
		}
		VectorAdd (c, e->origin, c);
	}
	return R_ShadowLampMask (c, s->lightreach);
}

static void GLSL_InitContacts (void)
{
	GLuint p;

	Cvar_RegisterVariable (&r_contactshadows);
	if (!GLSL_TryProgram (&contact_program, underwater_vertex_source, contact_fragment_source, "contact shadows", false))
		return;
	p = contact_program.program;
	qglUseProgram (p);
	qglUniform1i (qglGetUniformLocation (p, "scenedepth"), 0);
	contact_viewport = qglGetUniformLocation (p, "viewport");
	contact_range = qglGetUniformLocation (p, "depthrange");
	contact_settings = qglGetUniformLocation (p, "settings");
	contact_eye = qglGetUniformLocation (p, "eye");
	contact_axes = qglGetUniformLocation (p, "axes[0]");
	CoverUniforms (p, &contactcover);
	qglUseProgram (0);
	current_program = 0;
	contact_depth = texture_extension_number++;
}

void GLSL_DrawContacts (void)
{
	GLint vp[4];
	float focal, strength = fminf (2, fmaxf (0, r_contactshadows.value));
	vec3_t from, per, axes[3];
	GLuint cover = R_LavaCover (from, per);

	if (!contact_program.program || (!strength && !cover) || (!E_Active () && !R_ForeignLit ()) || r_fullbright.value || mirror || envmap)
		return;
	glGetIntegerv (GL_VIEWPORT, vp);
	if (vp[2] <= 0 || vp[3] <= 0)
		return;
	focal = vp[2] * 0.5f / tan (r_refdef.fov_x * M_PI / 360.0);
	glBindTexture (GL_TEXTURE_2D, contact_depth);
	currenttexture = -1;
	if (vp[2] != contact_width || vp[3] != contact_height)
	{
		contact_width = vp[2];
		contact_height = vp[3];
		glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, vp[2], vp[3], 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_ENABLE_BIT);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_CULL_FACE);
	glDisable (GL_DEPTH_TEST);
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglUseProgram (contact_program.program);
	current_program = contact_program.program;
	qglUniform4f (contact_viewport, vp[0], vp[1], vp[2], vp[3]);
	qglUniform4f (contact_range, gldepthmin, gldepthmax, R_NEAR_CLIP, r_farclip);
	qglUniform3f (contact_settings, focal, fmaxf (1, floorf (vp[2] / 400.0f + 0.5f)), strength);
	BindCover (&contactcover, cover, from, per);
	if (cover)
	{
		VectorCopy (vpn, axes[0]);
		VectorScale (vright, tan (r_refdef.fov_x * M_PI / 360.0), axes[1]);
		VectorScale (vup, tan (r_refdef.fov_y * M_PI / 360.0), axes[2]);
		qglUniform3fv (contact_axes, 3, axes[0]);
		qglUniform3fv (contact_eye, 1, r_origin);
	}
	glBegin (GL_QUADS);
	glVertex2f (-1, -1);
	glVertex2f (1, -1);
	glVertex2f (1, 1);
	glVertex2f (-1, 1);
	glEnd ();
	GLSL_Disable ();
	glPopAttrib ();
}

/*
=============================================================================

BRIGHTNESS

The software renderer sends its palette through the brightness (gamma),
so everything on the screen takes it; GLQuake only read -gamma as it
started.  Here the frame, all of it drawn, is copied and drawn again with
each colour to the power gamma, as the palette's were: brightness for the
enhanced look (gamma) and for the classic one (r_classicgamma) apart.

=============================================================================
*/

cvar_t	r_classicgamma = {"r_classicgamma", "1", true};	// the brightness of the classic look; gamma is the enhanced one's

static const char *gamma_fragment_source =
	"#version 120\n"
	"uniform sampler2D tex;\n"
	"uniform vec4 viewport;\n"
	"uniform float gamma;\n"
	"void main ()\n"
	"{\n"
	"	vec3 c = texture2D (tex, (gl_FragCoord.xy - viewport.xy) / viewport.zw).rgb;\n"
	"	gl_FragColor = vec4 (pow (c, vec3 (gamma)), 1.0);\n"
	"}\n";

static GLuint	gamma_program, gamma_tex;
static GLint	gamma_viewport, gamma_gamma;
static int		gamma_width, gamma_height;

static void GLSL_InitGamma (void)
{
	GLuint	vs, fs;
	GLint	ok;
	char	log[2048];

	Cvar_RegisterVariable (&r_classicgamma);
	vs = GLSL_CompileShader (GL_VERTEX_SHADER, underwater_vertex_source, "brightness");
	fs = GLSL_CompileShader (GL_FRAGMENT_SHADER, gamma_fragment_source, "brightness");
	gamma_program = qglCreateProgram ();
	qglAttachShader (gamma_program, vs);
	qglAttachShader (gamma_program, fs);
	qglLinkProgram (gamma_program);
	qglGetProgramiv (gamma_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		qglGetProgramInfoLog (gamma_program, sizeof(log), NULL, log);
		Sys_Error ("Couldn't link the brightness shader:\n%s", log);
	}
	qglDeleteShader (vs);
	qglDeleteShader (fs);
	qglUseProgram (gamma_program);
	qglUniform1i (qglGetUniformLocation (gamma_program, "tex"), 0);
	gamma_viewport = qglGetUniformLocation (gamma_program, "viewport");
	gamma_gamma = qglGetUniformLocation (gamma_program, "gamma");
	qglUseProgram (0);
	current_program = 0;
	gamma_tex = texture_extension_number++;
}

// the brightness of the look shown
float GL_Gamma (void)
{
	float	g = r_enhanced.value ? v_gamma.value : r_classicgamma.value;

	return g < 0.1f ? 0.1f : g;
}

/*
================
GLSL_DrawGamma

The frame, all of it drawn, again at its brightness, just before it's shown
================
*/
void GLSL_DrawGamma (void)
{
	GLint		vp[4];
	float		g;
	qboolean	blend, depth, cull, alpha;

	g = GL_Gamma ();
	if (!gamma_program || fabs (g - 1) < 0.001f)
		return;
	glGetIntegerv (GL_VIEWPORT, vp);
	if (vp[2] <= 0 || vp[3] <= 0)
		return;
	GL_DisableMultitexture ();
	glBindTexture (GL_TEXTURE_2D, gamma_tex);
	currenttexture = -1;		// unit 0's texture changed under GL_Bind
	if (vp[2] != gamma_width || vp[3] != gamma_height)
	{
		gamma_width = vp[2];
		gamma_height = vp[3];
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGB8, gamma_width, gamma_height, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);

	blend = glIsEnabled (GL_BLEND);
	depth = glIsEnabled (GL_DEPTH_TEST);
	cull = glIsEnabled (GL_CULL_FACE);
	alpha = glIsEnabled (GL_ALPHA_TEST);
	glDisable (GL_BLEND);
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_CULL_FACE);
	glDisable (GL_ALPHA_TEST);
	qglUseProgram (gamma_program);
	current_program = gamma_program;
	qglUniform4f (gamma_viewport, vp[0], vp[1], vp[2], vp[3]);
	qglUniform1f (gamma_gamma, g);
	glBegin (GL_QUADS);
	glVertex2f (-1, -1);
	glVertex2f (1, -1);
	glVertex2f (1, 1);
	glVertex2f (-1, 1);
	glEnd ();
	GLSL_Disable ();
	if (blend)
		glEnable (GL_BLEND);
	if (depth)
		glEnable (GL_DEPTH_TEST);
	if (cull)
		glEnable (GL_CULL_FACE);
	if (alpha)
		glEnable (GL_ALPHA_TEST);
}

// the sun's shafts, its maps already bound (GLSL_SetShadows), and the
// depths before the water and now (GLSL_BindLiquidScene); in water seen
// from the air (waterabove) or with the eye in it (waterunder), how much
// it scatters per unit, and the water as the shader has it
void GLSL_UseShafts (float *viewport, float *depthrange, float *tanhalf, float *viewinverse, float *lastview, glsunshadow_t *sun,
	float density, float frame, float waterabove, float waterunder, float *water, float *watermurk)
{
	glshaftsprogram_t	*p = &shafts_program;

	qglUseProgram (p->program);
	current_program = p->program;
	qglUniform4f (p->u_viewport, viewport[0], viewport[1], viewport[2], viewport[3]);
	qglUniform4f (p->u_depthrange, depthrange[0], depthrange[1], depthrange[2], depthrange[3]);
	qglUniform2f (p->u_tanhalf, tanhalf[0], tanhalf[1]);
	qglUniformMatrix4fv (p->u_lastview, 1, GL_FALSE, lastview);
	qglUniformMatrix4fv (p->u_viewinverse, 1, GL_FALSE, viewinverse);
	qglUniform4f (p->u_sunpos, sun->pos[0], sun->pos[1], sun->pos[2], sun->pos[3]);
	qglUniform4f (p->u_sunu, sun->u[0], sun->u[1], sun->u[2], sun->u[3]);
	qglUniform4f (p->u_sunv, sun->v[0], sun->v[1], sun->v[2], sun->v[3]);
	qglUniform3f (p->u_sundir, sun->dir[0], sun->dir[1], sun->dir[2]);
	qglUniform3f (p->u_suncol, sun->color[0], sun->color[1], sun->color[2]);
	// on maps that aren't baked they're there only while the lamps are drawn (gl_shadow.c)
	qglActiveTexture (GL_TEXTURE0 + SUN_UNIT);
	glBindTexture (GL_TEXTURE_2D, sun->statictex);
	qglActiveTexture (GL_TEXTURE0 + SUN_UNIT + 1);
	glBindTexture (GL_TEXTURE_2D, sun->dynamictex);
	qglActiveTexture (GL_TEXTURE0);
	float spheres[WATER_CASTERS][4];
	int count = waterabove > 0 || waterunder > 0 ? R_WaterCasters (spheres) : 0;
	qglUniform1i (p->u_castercount, count);
	if (count)
		qglUniform4fv (p->u_casters, count, spheres[0]);
	qglUniform1i (p->u_watersteps, R_WaterShaftSteps (waterunder > 0));
	qglUniform4f (p->u_shafts, density, frame, waterabove, waterunder);
	qglUniform4f (p->u_water, water[0], water[1], water[2], water[3]);
	qglUniform3f (p->u_watermurk, watermurk[0], watermurk[1], watermurk[2]);
}

// the air for the shafts in use (gl_atmosphere.c): its cells and how thick
// they are, where they lie, how strongly the shafts take the walls' hue,
// and the sky's light
void GLSL_SetAir (GLuint tex, GLuint thick, const float *from, const float *per, float color, const float *skyglow)
{
	glshaftsprogram_t	*p = &shafts_program;

	if (current_program != p->program)
		return;
	qglActiveTexture (GL_TEXTURE0 + AIR_UNIT);
	glBindTexture (GL_TEXTURE_3D, tex);
	qglActiveTexture (GL_TEXTURE0 + AIR_UNIT + 1);
	glBindTexture (GL_TEXTURE_3D, thick);
	qglActiveTexture (GL_TEXTURE0);
	qglUniform4f (p->u_airfrom, from[0], from[1], from[2], color);
	qglUniform4f (p->u_airper, per[0], per[1], per[2], 0);
	qglUniform3f (p->u_skyglow, skyglow[0], skyglow[1], skyglow[2]);
}

// binds the copies of the scene behind, leaving unit 0 active
void GLSL_BindLiquidScene (GLuint color, GLuint depth)
{
	qglActiveTexture (GL_TEXTURE0 + LIQUID_SCENE_UNIT);
	glBindTexture (GL_TEXTURE_2D, color);
	qglActiveTexture (GL_TEXTURE0 + LIQUID_SCENE_UNIT + 1);
	glBindTexture (GL_TEXTURE_2D, depth);
	qglActiveTexture (GL_TEXTURE0);
}

/*
Copyright (C) 2026 the upQuake developers
Modified 2027-01-01 to prepare water textures for the shared liquid shader.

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
gl_quake3.c -- what's drawn of a Quake III map

Its surfaces, from the scene map_quake3.c makes, each with the stages of its
shader laid one over the last.  What stays put is drawn from a buffer on the
card; what a shader bends, or lights by where it's seen from, is worked out
here each frame.  What covers what's behind it is drawn with the world, the
rest after the things in it.
*/

#include <SDL.h>
#include <stddef.h>
#include <stdint.h>
#include "quakedef.h"
#include "gameplay.h"
#include "q3_image.h"
#include "gl_q3model.h"

static PFNGLGENBUFFERSPROC		qglGenBuffers;
static PFNGLDELETEBUFFERSPROC	qglDeleteBuffers;
static PFNGLBINDBUFFERPROC		qglBindBuffer;
static PFNGLBUFFERDATAPROC		qglBufferData;
static PFNGLBUFFERSUBDATAPROC	qglBufferSubData;
static PFNGLCREATESHADERPROC	qglCreateShader;
static PFNGLSHADERSOURCEPROC	qglShaderSource;
static PFNGLCOMPILESHADERPROC	qglCompileShader;
static PFNGLCREATEPROGRAMPROC	qglCreateProgram;
static PFNGLATTACHSHADERPROC	qglAttachShader;
static PFNGLLINKPROGRAMPROC		qglLinkProgram;
static PFNGLGETPROGRAMIVPROC	qglGetProgramiv;
static PFNGLUSEPROGRAMPROC		qglUseProgram;
static PFNGLGETUNIFORMLOCATIONPROC	qglGetUniformLocation;
static PFNGLUNIFORM4FPROC		qglUniform4f;
static PFNGLUNIFORM1IPROC		qglUniform1i;
static PFNGLUNIFORM1FPROC		qglUniform1f;
static PFNGLMULTIDRAWELEMENTSPROC	qglMultiDrawElements;
static PFNGLACTIVETEXTUREPROC	qglActiveTexture;

typedef struct
{
	char	name[Q3_NAME];
	int		clamp, nomipmaps;
	GLuint	texture;
	vec3_t	mean;				// its color, as light adds up
	vec3_t	shown;				// and as it's shown
	float	vary;				// how far its brightness strays from that
} picture_t;

typedef struct
{
	GLuint	frames[Q3_FRAMES];
	int		moves;				// its place on the surface isn't a turn, a slide or a stretch of the whole
	int		lit;				// it's told by where it's seen from, or mixes the corners' light with something else
	int		how;				// it's drawn for light that goes past a wall's own color (PlanLight)
} drawstage_t;

typedef struct
{
	drawstage_t	stages[Q3_STAGES];
	GLuint		farbox[6];
	int			bends;			// its corners move
	int			ready;
	int			paint;			// the stage a passing light shows up: -1 for none
	int			twice;			// the stage after which what's there is doubled, for its light: -1 for none (PlanLight)
} drawshader_t;

// pictures already read: a map's go with it, and those of what's in any map stay
typedef struct
{
	picture_t	*list;
	int			num, max;
	void		*(*load) (void *context, const char *name, int *length);
} pictures_t;

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))

static model_t		*world;			// whose surfaces these are
static q3scene_t	*scene;
static drawshader_t	*shaders;
static GLuint		*lightpages, whitetexture, buffers[2];
static int			*seen;			// the frame each surface was last in sight
static int			frame;
static int			*drawn;			// those to draw now
static int			numdrawn;
static GLsizei		*counts;		// for as many surfaces as there are
static const void	**offsets;

// what's worked out for a run of surfaces
typedef struct
{
	float	xyz[3], st[2];
	byte	color[4];
} livevert_t;
static livevert_t	*live;
static q3vert_t		*bent;			// where the shader has put them
static q3vert_t		*litverts;		// the map's, in the light it's drawn with (R_Quake3SetLight)
static unsigned		*liveindexes;
static int			maxlive, maxliveindexes;

static GLuint		light_program;
static int			light_at, light_color, light_shadow, light_turn[3], light_tried;
static GLuint		bounce_program, *bouncepages;	// light that's bounced, laid out as the map's is
static int			bounce_paged;
static int			*bouncesent;	// the frame each surface's was last sent

/*
==============================================================================

PICTURES

==============================================================================
*/

static void *LoadFile (void *context, const char *name, int *length)
{
	(void)context;
	return MapSource_Load (name, length);
}

static void *LoadOwn (void *context, const char *name, int *length)
{
	(void)context;
	return Quake3_LoadFile (name, length);
}

static qboolean	undrawn;		// there's nothing to draw on: only what pictures look like is wanted (R_Quake3Undrawn)
static pictures_t	waterpics = {NULL, 0, 0, LoadFile};
static pictures_t	mapspics = {NULL, 0, 0, LoadFile}, ownpics = {NULL, 0, 0, LoadOwn};

static GLuint Upload (const byte *rgba, int width, int height, int clamp, int nomipmaps)
{
	GLuint	texture = texture_extension_number++;
	GLint	most;
	byte	*fits = NULL;
	int		w = width, h = height, x, y;

	glGetIntegerv (GL_MAX_TEXTURE_SIZE, &most);
	while (w > most || h > most)
	{
		w = w > 1 ? w / 2 : 1;
		h = h > 1 ? h / 2 : 1;
	}
	if (w != width || h != height)
	{
		fits = malloc ((size_t)w * h * 4);
		if (!fits)
			Sys_Error ("Quake III pictures: out of memory");
		for (y=0 ; y<h ; y++)
			for (x=0 ; x<w ; x++)
				memcpy (fits + ((size_t)y*w + x)*4, rgba + ((size_t)(y * height / h) * width + x * width / w)*4, 4);
	}
	GL_Bind (texture);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nomipmaps ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_GENERATE_MIPMAP, !nomipmaps);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, fits ? fits : rgba);
	glTexParameteri (GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
	free (fits);
	return texture;
}

static void PictureMean (picture_t *p, const byte *rgba, int num)
{
	unsigned	counts[3][256];
	double		sum = 0, squares = 0, level;
	int			i, k;

	memset (counts, 0, sizeof(counts));
	for (i=0 ; i<num ; i++)
		for (k=0 ; k<3 ; k++)
			counts[k][rgba[i*4+k]]++;
	for (i=0 ; i<256 ; i++)
		for (k=0 ; k<3 ; k++)
		{
			p->mean[k] += powf (i / 255.0f, 2.2f) * counts[k][i] / num;
			p->shown[k] += i / 255.0f * counts[k][i] / num;
		}
	for (i=0 ; i<num ; i++, rgba+=4)
	{
		level = (rgba[0] + rgba[1] + rgba[2]) / 765.0;
		sum += level;
		squares += level * level;
	}
	p->vary = num ? sqrt (max (squares / num - sum / num * (sum / num), 0)) : 0;
}

// 0 for one that can't be had
static GLuint FindPicture (pictures_t *from, const char *name, int clamp, int nomipmaps)
{
	q3files_t	files = {from->load, NULL, NULL};
	picture_t	*p;
	void		*file;
	byte		*rgba;
	int			i, length, width, height;

	for (i=0, p=from->list ; i<from->num ; i++, p++)
		if (!Q_strcasecmp (p->name, (char *)name) && p->clamp == clamp && p->nomipmaps == nomipmaps)
			return p->texture;
	if (from->num == from->max)
	{
		from->max = from->max * 2 + 64;
		from->list = realloc (from->list, from->max * sizeof(*from->list));
		if (!from->list)
			Sys_Error ("Quake III pictures: out of memory");
	}
	p = &from->list[from->num++];
	snprintf (p->name, sizeof(p->name), "%s", name);
	p->clamp = clamp;
	p->nomipmaps = nomipmaps;
	p->texture = 0;
	file = Quake3_LoadImage (&files, name, &length);
	rgba = Q3Image_Decode (file, length, &width, &height);
	VectorCopy (vec3_origin, p->mean);
	VectorCopy (vec3_origin, p->shown);
	p->vary = 0;
	if (rgba)
	{
		p->texture = undrawn && from == &mapspics ? (GLuint)from->num : Upload (rgba, width, height, clamp, nomipmaps);
		PictureMean (p, rgba, width * height);
	}
	else
		Con_DPrintf ("%s: %s\n", name, file ? "a picture that can't be read" : "no such picture");
	free (rgba);
	free (file);
	return p->texture;
}

/*
==============================================================================

A NEW MAP

==============================================================================
*/

// The map's light from all round by place, for how much of a wall's its lamps' shadows leave: none, and no alpha, in walls
static GLuint	gridtexture;

// How a glowing material's brightness goes up and down, by its stages: a lamp of it does the same (FindPulses)
typedef struct
{
	const q3shader_t	*shader;
	float		stages[Q3_STAGES][Q3_FRAMES];	// how bright each picture is as shown: 0 for one that isn't light
	float		average;
} pulse_t;
static pulse_t	pulses[MAX_PULSES];
static int		numpulses;

static void FreeAll (void)
{
	int		i;

	R_Quake3FreeWater ();
	numpulses = 0;
	for (i=0 ; i<mapspics.num ; i++)
		if (mapspics.list[i].texture)
			glDeleteTextures (1, &mapspics.list[i].texture);
	mapspics.num = 0;
	if (scene && lightpages)
		glDeleteTextures (scene->numlightmaps, lightpages);
	if (gridtexture)
		glDeleteTextures (1, &gridtexture);
	gridtexture = 0;
	if (buffers[0])
		qglDeleteBuffers (2, buffers);
	currenttexture = -1;
	buffers[0] = buffers[1] = 0;
	if (scene && bouncepages)
		for (i=0 ; i<scene->numlightmaps ; i++)
			if (bouncepages[i])
				glDeleteTextures (1, &bouncepages[i]);
	free (bouncepages);
	free (bouncesent);
	bouncepages = NULL;
	bouncesent = NULL;
	free (litverts);
	litverts = NULL;
	free (lightpages);
	free (shaders);
	free (seen);
	free (drawn);
	free (counts);
	free (offsets);
	lightpages = NULL;
	shaders = NULL;
	seen = drawn = NULL;
	counts = NULL;
	offsets = NULL;
	scene = NULL;
	world = NULL;
}

// The map's models are about to be forgotten, and the scene with them
void R_Quake3Forget (void)
{
	if (scene)
		FreeAll ();
}

static qboolean HaveBuffers (void)
{
	if (!qglGenBuffers)
	{
		qglGenBuffers = SDL_GL_GetProcAddress ("glGenBuffers");
		qglDeleteBuffers = SDL_GL_GetProcAddress ("glDeleteBuffers");
		qglBindBuffer = SDL_GL_GetProcAddress ("glBindBuffer");
		qglBufferData = SDL_GL_GetProcAddress ("glBufferData");
		qglBufferSubData = SDL_GL_GetProcAddress ("glBufferSubData");
		qglCreateShader = SDL_GL_GetProcAddress ("glCreateShader");
		qglShaderSource = SDL_GL_GetProcAddress ("glShaderSource");
		qglCompileShader = SDL_GL_GetProcAddress ("glCompileShader");
		qglCreateProgram = SDL_GL_GetProcAddress ("glCreateProgram");
		qglAttachShader = SDL_GL_GetProcAddress ("glAttachShader");
		qglLinkProgram = SDL_GL_GetProcAddress ("glLinkProgram");
		qglGetProgramiv = SDL_GL_GetProcAddress ("glGetProgramiv");
		qglUseProgram = SDL_GL_GetProcAddress ("glUseProgram");
		qglGetUniformLocation = SDL_GL_GetProcAddress ("glGetUniformLocation");
		qglUniform4f = SDL_GL_GetProcAddress ("glUniform4f");
		qglUniform1i = SDL_GL_GetProcAddress ("glUniform1i");
		qglUniform1f = SDL_GL_GetProcAddress ("glUniform1f");
		qglMultiDrawElements = SDL_GL_GetProcAddress ("glMultiDrawElements");
		qglActiveTexture = SDL_GL_GetProcAddress ("glActiveTexture");
	}
	return qglGenBuffers && qglDeleteBuffers && qglBindBuffer && qglBufferData && qglBufferSubData;
}

// A passing light on a surface, as bright as Quake's walls get it: what the surface is of is in its picture
static void MakeLightProgram (void)
{
	static const char	*vertex =
		"varying vec3 at, facing;\n"
		"void main ()\n"
		"{\n"
		"	at = gl_Vertex.xyz;\n"
		"	facing = gl_Normal;\n"
		"	gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;\n"
		"	gl_Position = ftransform ();\n"
		"}\n";
	static const char	*fragment =
		"uniform sampler2D tex;\n"
		"uniform vec4 light, color;\n"
		"uniform samplerCube cube;\n"
		"uniform vec4 shadow;\n"				// how strong its shadows are, and its cube's faces' size
		"uniform vec4 turnx, turny, turnz;\n"	// a mover's axes in the world, where the cube is
		"varying vec3 at, facing;\n"
		"#define flsize shadow.y\n"
		FLASH_SEEN
		FLASH_GIVES
		"void main ()\n"
		"{\n"
		"	vec3 d = light.xyz - at, n = normalize (facing);\n"
		"	float far = length (d), slope = max (dot (n, d / max (far, 0.001)), 0.0), s = 1.0;\n"
		"	if (shadow.x > 0.0)\n"
		"	{\n"
		"		vec3 q = n * (2.0 * far / flsize) - d;\n"
		"		q = turnx.xyz * q.x + turny.xyz * q.y + turnz.xyz * q.z;\n"
		"		s = slope > 0.0 ? mix (1.0, Seen (cube, q, length (q)), shadow.x) : 1.0 - shadow.x;\n"
		"	}\n"
		"	gl_FragColor = vec4 (texture2D (tex, gl_TexCoord[0].xy).rgb * color.rgb * (Gives (light.w, far, slope) * s), 1.0);\n"
		"}\n";
	const char	*sources[2];
	GLuint		part;
	GLint		ok = 0;
	int			i;

	if (light_tried)
		return;
	light_tried = true;
	if (!qglCreateShader || !qglShaderSource || !qglCompileShader || !qglCreateProgram || !qglAttachShader || !qglLinkProgram
		|| !qglGetProgramiv || !qglUseProgram || !qglGetUniformLocation || !qglUniform4f || !qglUniform1i || !qglActiveTexture)
		return;
	sources[0] = vertex;
	sources[1] = fragment;
	light_program = qglCreateProgram ();
	for (i=0 ; i<2 ; i++)
	{
		part = qglCreateShader (i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		qglShaderSource (part, 1, &sources[i], NULL);
		qglCompileShader (part);
		qglAttachShader (light_program, part);
	}
	qglLinkProgram (light_program);
	qglGetProgramiv (light_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		Con_Printf ("No passing lights on Quake III's walls: their shader won't link\n");
		light_program = 0;
		return;
	}
	light_at = qglGetUniformLocation (light_program, "light");
	light_color = qglGetUniformLocation (light_program, "color");
	light_shadow = qglGetUniformLocation (light_program, "shadow");
	light_turn[0] = qglGetUniformLocation (light_program, "turnx");
	light_turn[1] = qglGetUniformLocation (light_program, "turny");
	light_turn[2] = qglGetUniformLocation (light_program, "turnz");
	qglUseProgram (light_program);
	qglUniform1i (qglGetUniformLocation (light_program, "cube"), 1);	// tex is on 0
	qglUseProgram (0);
}

// Light that's bounced on a surface (gl_bounce.c), as much more as it makes
// what the map gives it: from a page of its own by the map's, or its corners'
static void MakeBounceProgram (void)
{
	static const char	*vertex =
		"uniform float paged;\n"
		"varying vec3 had, more;\n"			// paged: where in the pages it is
		"void main ()\n"
		"{\n"
		"	had = paged > 0.5 ? vec3 (0.0) : gl_Color.rgb;\n"
		"	more = paged > 0.5 ? vec3 (gl_Normal.xy, 0.0) : gl_Normal;\n"
		"	gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;\n"
		"	gl_Position = ftransform ();\n"
		"}\n";
	static const char	*fragment =
		"uniform sampler2D tex, bounced, light;\n"
		"uniform float paged;\n"
		"varying vec3 had, more;\n"
		"void main ()\n"
		"{\n"
		"	vec3 a = had, b = more;\n"
		"	if (paged > 0.5)\n"
		"	{\n"
		"		a = texture2D (light, more.xy).rgb * 2.0;\n"		// Q3_LIGHTMAP_SHOWS
		"		b = texture2D (bounced, more.xy).rgb;\n"
		"	}\n"
		"	b = pow (pow (a, vec3 (2.2)) + max (b, vec3 (0.0)), vec3 (1.0 / 2.2)) - a;\n"
		"	gl_FragColor = vec4 (texture2D (tex, gl_TexCoord[0].xy).rgb * max (b, vec3 (0.0)), 1.0);\n"
		"}\n";
	const char	*sources[2];
	GLuint		part;
	GLint		ok = 0;
	int			i;

	if (!light_program || bounce_program)
		return;			// it needs all that one does
	sources[0] = vertex;
	sources[1] = fragment;
	bounce_program = qglCreateProgram ();
	for (i=0 ; i<2 ; i++)
	{
		part = qglCreateShader (i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		qglShaderSource (part, 1, &sources[i], NULL);
		qglCompileShader (part);
		qglAttachShader (bounce_program, part);
	}
	qglLinkProgram (bounce_program);
	qglGetProgramiv (bounce_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		Con_Printf ("No bounced light on Quake III's walls: its shader won't link\n");
		bounce_program = 0;
		return;
	}
	bounce_paged = qglGetUniformLocation (bounce_program, "paged");
	qglUseProgram (bounce_program);
	qglUniform1i (qglGetUniformLocation (bounce_program, "bounced"), 1);
	qglUniform1i (qglGetUniformLocation (bounce_program, "light"), 2);
	qglUseProgram (0);
}

/*
Light goes to twice a wall's own color, and its pages hold half of it.  So
somewhere in its shader it's to be doubled, as late as can be: till then
what's drawn is at half, and nothing of it is lost at white.  Where the light
is multiplied by a picture, or a picture by it, blending can double as it
does that.  Where nothing does only that, what's there is doubled once it's
lit, by drawing over it.  Light that neither will do for is doubled as it's
read, and stops at a wall's own color.
*/
enum {LIGHT_PLAIN, LIGHT_HALF, LIGHT_DOUBLES, LIGHT_CLIPS};

static qboolean Multiplies (const q3stage_t *g)
{
	return g->blends && ((g->src == Q3B_DST_COLOR && g->dst == Q3B_ZERO) || (g->src == Q3B_ZERO && g->dst == Q3B_SRC_COLOR));
}

// of what's there at half, it makes half of what it would
static qboolean KeepsHalf (const q3stage_t *g)
{
	return g->blends && (g->src == Q3B_ZERO || g->src == Q3B_DST_COLOR) && g->dst != Q3B_ONE_MINUS_DST_COLOR;
}

// ...and would if its own color were at half too
static qboolean CanHalve (const q3stage_t *g)
{
	return g->blends && (g->src == Q3B_ONE || g->src == Q3B_SRC_ALPHA || g->src == Q3B_ONE_MINUS_SRC_ALPHA)
		&& (g->dst == Q3B_ONE || g->dst == Q3B_SRC_ALPHA || g->dst == Q3B_ONE_MINUS_SRC_ALPHA)
		&& (g->rgbgen == Q3RGB_IDENTITY || g->rgbgen == Q3RGB_WAVE || g->rgbgen == Q3RGB_CONST);
}

static void PlanLight (const q3shader_t *s, drawshader_t *d)
{
	const q3stage_t	*g = s->stages;
	qboolean	covered = false;
	GLint		alpha = 0;
	int			i, j, light = -1, last = -1, doubles = -1;

	d->twice = -1;
	for (i=0 ; i<s->numstages ; i++)
	{
		d->stages[i].how = g[i].map == Q3MAP_LIGHTMAP ? LIGHT_CLIPS : LIGHT_PLAIN;
		if (g[i].map == Q3MAP_LIGHTMAP)
			light = i;
	}
	if (light < 0 || undrawn)
		return;
	for (i=0 ; i<light ; i++)
		covered |= !g[i].blends;
	if (g[light].blends)
	{	// over pictures.  What's seen through isn't this surface's to brighten
		glGetIntegerv (GL_ALPHA_BITS, &alpha);
		if (covered && (Multiplies (&g[light]) || (g[light].src == Q3B_DST_COLOR && g[light].dst == Q3B_ONE_MINUS_DST_ALPHA && !alpha)))
			d->stages[light].how = LIGHT_DOUBLES;		// (with no alpha there that's nothing, as it was for Quake III)
		return;
	}
	for (i=light+1 ; i<s->numstages && doubles<0 ; i++)
	{
		if (!d->stages[i].frames[0] && g[i].map == Q3MAP_IMAGE)
			continue;			// it isn't drawn
		if (Multiplies (&g[i]))
			doubles = i;
		else if (KeepsHalf (&g[i]))
			last = i;
		else if (!CanHalve (&g[i]))
			break;
	}
	if (doubles < 0 && last < 0)
		return;
	d->stages[light].how = LIGHT_PLAIN;
	if (doubles >= 0)
		d->stages[doubles].how = LIGHT_DOUBLES;
	else
		d->twice = last;
	for (j=light+1 ; j<(doubles >= 0 ? doubles : last) ; j++)
		if (CanHalve (&g[j]))
			d->stages[j].how = LIGHT_HALF;
}

static void PrepareShader (const q3shader_t *s, drawshader_t *d, pictures_t *from)
{
	static const char	*sides[6] = {"_rt", "_lf", "_bk", "_ft", "_up", "_dn"};
	const q3stage_t	*g;
	int				i, j;

	d->bends = s->numdeforms > 0;
	d->ready = true;
	d->paint = -1;
	for (i=0, g=s->stages ; i<s->numstages ; i++, g++)
	{
		for (j=0 ; j<g->numframes ; j++)
			d->stages[i].frames[j] = FindPicture (from, g->frames[j], g->clamp, s->nomipmaps);
		d->stages[i].lit = g->tcgen == Q3TC_ENVIRONMENT || g->tcgen == Q3TC_VECTOR || g->alphagen == Q3A_SPECULAR
			|| g->rgbgen == Q3RGB_ONE_MINUS_VERTEX || g->alphagen == Q3A_ONE_MINUS_VERTEX
			|| g->rgbgen >= Q3RGB_LIGHTING || g->alphagen >= Q3A_ENTITY
			|| (g->alphagen == Q3A_VERTEX) != (g->rgbgen == Q3RGB_VERTEX);
		for (j=0 ; j<g->numtcmods ; j++)
			d->stages[i].moves |= g->tcmods[j].type == Q3TM_TURB;
		if (g->map == Q3MAP_IMAGE && g->tcgen == Q3TC_BASE && !d->stages[i].moves && !d->bends && d->paint < 0 && !s->sky
			&& s->sort <= Q3SORT_DECAL && (!g->blends || (g->src == Q3B_DST_COLOR && g->dst == Q3B_ZERO)))
			d->paint = i;
	}
	PlanLight (s, d);
	if (s->farbox[0])
		for (i=0 ; i<6 ; i++)
			d->farbox[i] = FindPicture (from, va ("%s%s", s->farbox, sides[i]), true, true);
}

// a color some of the way from one to another
static void Between (const byte *from, const byte *to, float much, byte *out)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		out[i] = from[i] + (to[i] - from[i]) * much + 0.5f;
}

// A shadow leaves the ambient light. Fade it with the walls and models.
static void SendGrid (const byte *g, float much)
{
	static PFNGLTEXIMAGE3DPROC	texImage3D;
	static PFNGLTEXSUBIMAGE3DPROC	texSubImage3D;
	const int	*size = scene->gridsize;
	const byte	*own = scene->grid;
	byte	*data;
	GLint	most = 0;
	size_t	i, count = (size_t)size[0] * size[1] * size[2];

	if (!gridtexture)
	{
		texImage3D = SDL_GL_GetProcAddress ("glTexImage3D");
		texSubImage3D = SDL_GL_GetProcAddress ("glTexSubImage3D");
		glGetIntegerv (GL_MAX_3D_TEXTURE_SIZE, &most);
		if (!count || !texImage3D || size[0] > most || size[1] > most || size[2] > most)
			return;
	}
	data = calloc (count, 4);
	if (!data)
		return;
	for (i=0 ; i<count ; i++, g+=8, own+=8)
		if (own[0] + own[1] + own[2])
		{
			Between (own, g, much, data + i*4);
			data[i*4+3] = 255;
		}
	if (gridtexture && texSubImage3D)
	{
		glBindTexture (GL_TEXTURE_3D, gridtexture);
		texSubImage3D (GL_TEXTURE_3D, 0, 0, 0, 0, size[0], size[1], size[2], GL_RGBA, GL_UNSIGNED_BYTE, data);
	}
	else
	{
		if (!gridtexture)
			gridtexture = texture_extension_number++;	// GLQuake names all its textures by counting
		glBindTexture (GL_TEXTURE_3D, gridtexture);
		texImage3D (GL_TEXTURE_3D, 0, GL_RGBA8, size[0], size[1], size[2], 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	}
	glBindTexture (GL_TEXTURE_3D, 0);
	free (data);
}

/*
==============================================================================

LAMPS THAT PULSE

A material that glows can blink, flicker or fade in and out: its stages say
how.  The light it casts was saved as if it never did.  Those that do it most
are told apart here, each with a light style of its own past Quake's, for its
lamps' light to follow (gl_quake3bake.c, gl_shadow.c, gl_waterlight.c).

==============================================================================
*/

#define	PULSE_SAMPLES	512
#define	PULSE_STEP		0.0401f		// seconds: 20 of them in all, the slowest being 10
#define	PULSE_LEAST		0.1f		// one that changes by less than this much of its light may as well be still
#define	PULSE_ALIKE		0.08f
#define	PULSE_MOST		4.0f
#define	PULSE_RATE		30			// a second: a flicker's no smoother for more, and it all has to be worked out

static float Unit (float f)
{
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

// in the measure the map's compiler added light up in, which gl_quake3bake.c takes to light as it is
static float Glow (const pulse_t *p, float time)
{
	const q3stage_t	*g;
	float	sum = 0, much;
	int		i, frame;

	for (i=0, g=p->shader->stages ; i<p->shader->numstages ; i++, g++)
	{
		frame = g->numframes > 1 ? (int)fmod (time * g->fps, g->numframes) : 0;
		much = p->stages[i][max (frame, 0)];
		if (g->rgbgen == Q3RGB_WAVE)
			much *= Unit (Q3Shader_Wave (&g->rgbwave, time));
		if (g->blends && g->src == Q3B_SRC_ALPHA && g->alphagen == Q3A_WAVE)
			much *= Unit (Q3Shader_Wave (&g->alphawave, time));
		sum += much;
	}
	return powf (sum, 2.2f / 1.6f);
}

// what of a material is light: what's added to what's there, and all of one that no light falls on
static qboolean PulseOf (const q3shader_t *s, pulse_t *out)
{
	const q3stage_t	*g;
	const picture_t	*p;
	qboolean	lit = false, waves = false;
	int			i, j, k;

	memset (out, 0, sizeof(*out));
	out->shader = s;
	for (i=0, g=s->stages ; i<s->numstages ; i++, g++)
		lit |= g->map == Q3MAP_LIGHTMAP || g->rgbgen == Q3RGB_VERTEX;
	for (i=0, g=s->stages ; i<s->numstages ; i++, g++)
	{
		if (g->map != Q3MAP_IMAGE || (g->blends ? g->dst != Q3B_ONE : lit || i))
			continue;
		for (j=0 ; j<g->numframes ; j++)
			for (k=0, p=mapspics.list ; k<mapspics.num ; k++, p++)
				if (!Q_strcasecmp ((char *)p->name, (char *)g->frames[j]))
				{
					out->stages[i][j] = powf (p->mean[0]*0.299f + p->mean[1]*0.587f + p->mean[2]*0.114f, 1 / 2.2f);
					break;
				}
		waves |= g->numframes > 1 || g->rgbgen == Q3RGB_WAVE || g->alphagen == Q3A_WAVE;
	}
	return waves;
}

typedef struct
{
	pulse_t	pulse;
	double	light;				// of all the lamps that have it, by how much of it comes and goes
	float	levels[PULSE_SAMPLES];
} foundpulse_t;

static int MostPulsing (const void *a, const void *b)
{
	const foundpulse_t	*x = a, *y = b;

	return x->light > y->light ? -1 : x->light < y->light;
}

static void FindPulses (void)
{
	foundpulse_t	*found = malloc ((scene->numshaders + 1) * sizeof(*found)), *f;
	double		*light = calloc (scene->numshaders + 1, sizeof(*light)), sum;
	int			*is = malloc ((scene->numshaders + 1) * sizeof(*is));
	const maplamp_t	*lamp;
	float		least, most;
	int			i, j, k, num = 0;

	numpulses = 0;
	if (!found || !light || !is)
		Sys_Error ("FindPulses: out of memory");
	for (i=0, lamp=scene->lamps ; i<scene->numlamps ; i++, lamp++)
		if (lamp->texture >= 0)
			light[lamp->texture] += max (lamp->color[0], max (lamp->color[1], lamp->color[2])) * lamp->area;
	for (i=0 ; i<scene->numshaders ; i++)
	{
		is[i] = -1;
		f = &found[num];
		if (!(light[i] > 0) || !PulseOf (&scene->shaders[i], &f->pulse))
			continue;
		for (j=0, sum=0 ; j<PULSE_SAMPLES ; j++)
			sum += f->levels[j] = Glow (&f->pulse, j * PULSE_STEP);
		if (!(sum > 0))
			continue;
		f->pulse.average = sum / PULSE_SAMPLES;
		least = most = f->levels[0] / f->pulse.average;
		for (j=0 ; j<PULSE_SAMPLES ; j++)
		{
			f->levels[j] /= f->pulse.average;
			least = min (least, f->levels[j]);
			most = max (most, f->levels[j]);
		}
		if (most - least < PULSE_LEAST)
			continue;
		f->light = light[i] * (most - least);
		for (k=0 ; k<num ; k++)
		{	// many are the same but for their pictures
			for (j=0 ; j<PULSE_SAMPLES && fabsf (found[k].levels[j] - f->levels[j]) < PULSE_ALIKE ; j++)
				;
			if (j == PULSE_SAMPLES)
				break;
		}
		if (k < num)
			found[k].light += f->light;
		else
			num++;
		is[i] = k;
	}
	// is goes by the order they were found in, which the sorting forgets: it's kept in the first of the levels, done with now
	for (i=0 ; i<num ; i++)
		found[i].levels[0] = i;
	qsort (found, num, sizeof(*found), MostPulsing);
	numpulses = min (num, MAX_PULSES);
	for (i=0 ; i<numpulses ; i++)
		pulses[i] = found[i].pulse;
	for (i=0 ; i<scene->numlamps ; i++)
	{
		if (scene->lamps[i].texture < 0 || is[scene->lamps[i].texture] < 0)
			continue;
		for (k=0 ; k<numpulses && (int)found[k].levels[0] != is[scene->lamps[i].texture] ; k++)
			;
		if (k < numpulses)
			scene->lamps[i].style = STYLE_PULSE + k;
	}
	for (i=0 ; i<numpulses ; i++)
		Con_DPrintf ("lamps that pulse as %s: style %i\n", pulses[i].shader->name, STYLE_PULSE + i);
	free (found);
	free (light);
	free (is);
}

int R_Quake3Pulses (void)
{
	return scene && world == cl.worldmodel ? numpulses : 0;
}

// how bright those lamps are now, 1 being what they are over time
float R_Quake3Pulse (int index)
{
	return min (Glow (&pulses[index], floor (cl.time * PULSE_RATE) / PULSE_RATE) / pulses[index].average, PULSE_MOST);
}

// which shader a texture of the world's liquid faces stands for (map_quake3.c's PutFaces), -1 for any other
static int LiquidShader (const texture_t *t)
{
	int		shader;

	if (!scene || (sscanf (t->name, "*water%i", &shader) != 1 && sscanf (t->name, "*slime%i", &shader) != 1
		&& sscanf (t->name, "*lava%i", &shader) != 1))
		return -1;
	return shader >= 0 && shader < scene->numshaders && shaders[shader].ready ? shader : -1;
}

/*
Fold the stages into the liquid's average colour. The most varied picture
supplies detail, preferring a painted stage when one exists. Tint that
picture to the material's average so the shared water shader can blend it
like any other surface, including when the source is a greyscale light map.
*/
#define	WATER_MURK	0.13f		// what clear water is where there's nothing to see through it, for the light it's in

static void LiquidLook (int shader, q3liquidlook_t *look, int *stage)
{
	const q3stage_t	*g = scene->shaders[shader].stages;
	const picture_t	*p, *best = NULL;
	vec3_t	through = {1, 1, 1}, over = {0, 0, 0};
	float	keep;
	int		i, j, k, paint, painted = 0;

	memset (look, 0, sizeof(*look));
	*stage = -1;
	for (i=0 ; i<scene->shaders[shader].numstages ; i++, g++)
	{
		for (j=0, p=mapspics.list ; j<mapspics.num ; j++, p++)
			if (p->texture && p->texture == shaders[shader].stages[i].frames[0])
				break;
		if (g->map != Q3MAP_IMAGE || j == mapspics.num)
			continue;
		paint = !g->blends || g->src == Q3B_ONE || g->src == Q3B_SRC_ALPHA;
		if (!g->blends || !best || paint > painted || (paint == painted && p->vary > best->vary))
		{	// (what covers all before it starts again)
			best = p;
			painted = paint;
			*stage = i;
		}
		for (k=0 ; k<3 ; k++)
		{
			keep = !g->blends ? 0 : (g->src == Q3B_DST_COLOR ? p->shown[k] : 0)
				+ (g->dst == Q3B_ONE ? 1 : g->dst == Q3B_SRC_COLOR ? p->shown[k] : 0);
			through[k] *= keep;
			over[k] = over[k] * keep + (paint ? p->shown[k] : 0);
		}
	}
	if (!best)
		return;
	VectorCopy (through, look->through);
	look->thick = through[0] + through[1] + through[2] < 0.03f;
	for (k=0 ; k<3 ; k++)
	{
		look->murk[k] = min (over[k] + (look->thick ? 0 : min (through[k], 1) * WATER_MURK), 1);
		look->film[k] = look->murk[k] / max (best->shown[k], 0.02f);
	}
}

#define	PICTURE_UNITS	64		// of a liquid face's s and t across its picture once, as Quake's liquids have it (map_quake3.c's FACE_TILE)

// Clear water uses destination-colour stages followed by a lightmap.
// Keep the tile moving with the waves, but project the lightmap onto the
// original plane so a lamp stays over the same place as the water moves.
static watermaterial_t *watermaterials;

static GLuint WaterPicture (int shader, int stage)
{
	GLuint texture = shaders[shader].stages[stage].frames[0];
	if (undrawn && texture)
	{
		// The bake uses picture indices. Upload on the GL thread.
		const picture_t *p = &mapspics.list[texture - 1];
		return FindPicture (&waterpics, p->name, p->clamp, p->nomipmaps);
	}
	return texture;
}

static void WaterMaterial (const q3surface_t *s, unsigned (*lightmap) (int, float *))
{
	const q3shader_t *shader = &scene->shaders[s->shader];
	const q3vert_t *v = scene->verts + s->firstvert;
	const q3stage_t *g;
	watermaterial_t *m = &watermaterials[s->face];
	q3liquidlook_t look;
	GLint w, h;
	int i, j, first, layers = shader->numstages - 1;

	if (s->lightmap < 0 || s->lightmap >= scene->numlightmaps || layers < 1 || layers > 3 ||
		strncmp (world->surfaces[s->face].texinfo->texture->name, "*water", 6))
		return;
	g = &shader->stages[layers];
	if (g->map != Q3MAP_LIGHTMAP || g->tcgen != Q3TC_LIGHTMAP || !Multiplies (g) || g->numtcmods || g->rgbgen != Q3RGB_IDENTITY)
		return;
	for (i=0 ; i<layers ; i++)
	{
		g = &shader->stages[i];
		if (g->map != Q3MAP_IMAGE || g->numframes != 1 || g->tcgen != Q3TC_BASE || g->clamp ||
			!g->blends || g->src != Q3B_DST_COLOR || g->dst != Q3B_ONE || g->rgbgen != Q3RGB_IDENTITY)
			return;
		for (j=0 ; j<g->numtcmods ; j++)
			if (g->tcmods[j].type == Q3TM_TURB)
				return;		// not an affine transform
	}
	LiquidLook (s->shader, &look, &first);
	if (first < 0)
		return;
	// These factors commute. Put the regular liquid texture on unit 0.
	for (i=0 ; i<layers ; i++)
	{
		m->order[i] = (first + i) % layers;
		m->images[i] = WaterPicture (s->shader, m->order[i]);
		if (!m->images[i])
			return;
		GL_Bind (m->images[i]);
		glGetTexLevelParameteriv (GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
		glGetTexLevelParameteriv (GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
		if (!w || !h)
			return;
		m->coords[i*2][3] = 1.0f / w;
		m->coords[i*2+1][3] = 1.0f / h;
	}
	VectorCopy (look.through, m->mean);
	m->shader = s->shader;
	m->layers = layers;
	Quake3_FaceAxes (v, s->numverts, world->surfaces[s->face].plane->normal, 1, m->axes);
	m->pageScale = Q3_LIGHTMAP_SHOWS;
	m->page = lightmap ? lightmap (s->lightmap, &m->pageScale) : lightpages[s->lightmap];
}

// Evaluate affine tcMods on a unit triangle. Keep the fourth component
// of each row for the size of a texel.
static void StageAxes (const q3stage_t *g, float time, float rows[2][4])
{
	float uv[3][2] = {{0,0}, {1,0}, {0,1}};
	int i;

	for (i=0 ; i<3 ; i++)
		Q3Shader_Move (g, time, vec3_origin, uv[i]);
	for (i=0 ; i<2 ; i++)
	{
		rows[i][0] = uv[1][i] - uv[0][i];
		rows[i][1] = uv[2][i] - uv[0][i];
		rows[i][2] = uv[0][i];
	}
}

const watermaterial_t *R_Quake3WaterMaterial (int face)
{
	watermaterial_t *m = &watermaterials[face];
	int i;

	if (!m->page)
		return NULL;
	for (i=0 ; i<m->layers ; i++)
		StageAxes (&scene->shaders[m->shader].stages[m->order[i]], cl.time, &m->coords[2*i]);
	return m;
}

// Other materials still use the most varied picture with its fixed
// scale and transform. Quake discards the offset when building polygons.
static void LiquidAxes (msurface_t *s, const q3stage_t *g)
{
	q3stage_t fixed = {0};
	float rows[2][4], v[2][4], f;
	int j, k;

	for (j=0 ; j<g->numtcmods ; j++)
		if (g->tcmods[j].type == Q3TM_SCALE || g->tcmods[j].type == Q3TM_TRANSFORM)
			fixed.tcmods[fixed.numtcmods++] = g->tcmods[j];
	StageAxes (&fixed, 0, rows);
	memcpy (v, s->texinfo->vecs, sizeof(v));		// each face has a texinfo of its own
	for (k=0 ; k<2 ; k++)
	{
		for (j=0 ; j<4 ; j++)
			s->texinfo->vecs[k][j] = rows[k][0] * v[0][j] + rows[k][1] * v[1][j];
		// whole pictures don't show, but the shader's ripples, which repeat otherwise, would part where two faces' differ
		f = (s->texinfo->vecs[k][3] / PICTURE_UNITS) + rows[k][2];
		s->texinfo->vecs[k][3] = (f - floorf (f + 0.001f)) * PICTURE_UNITS;
	}
}

void R_Quake3ShowLiquids (unsigned (*lightmap) (int, float *))
{
	msurface_t	*s;
	glpoly_t	*p;
	q3liquidlook_t	look;
	int			i, j, k, shader, stage;

	for (i=0 ; i<world->numtextures ; i++)
	{
		if (!world->textures[i] || (shader = LiquidShader (world->textures[i])) < 0)
			continue;
		LiquidLook (shader, &look, &stage);
		if (stage >= 0)
			world->textures[i]->gl_texturenum = WaterPicture (shader, stage);
	}
	watermaterials = calloc (world->numsurfaces + 1, sizeof(*watermaterials));
	if (!watermaterials)
		Sys_Error ("R_Quake3ShowLiquids: out of memory");
	for (i=0 ; i<scene->numsurfaces ; i++)
		if (scene->surfaces[i].face >= 0)
			WaterMaterial (&scene->surfaces[i], lightmap);
	for (i=0, s=world->surfaces ; i<world->numsurfaces ; i++, s++)
	{
		if ((shader = LiquidShader (s->texinfo->texture)) < 0)
			continue;
		LiquidLook (shader, &look, &stage);
		if (stage < 0)
			continue;
		if (!watermaterials[i].page)
			LiquidAxes (s, &scene->shaders[shader].stages[stage]);
		for (p=s->polys ; p ; p=p->next)
			for (j=0 ; j<p->numverts ; j++)
				for (k=0 ; k<2 ; k++)
					p->verts[j][3+k] = DotProduct (p->verts[j], s->texinfo->vecs[k]) + s->texinfo->vecs[k][3];
	}
}

void R_Quake3FreeWater (void)
{
	int i;

	for (i=0 ; i<waterpics.num ; i++)
		glDeleteTextures (1, &waterpics.list[i].texture);
	free (watermaterials);
	watermaterials = NULL;
	free (waterpics.list);
	waterpics.list = NULL;
	waterpics.num = waterpics.max = 0;
}

// how to draw a texture of theirs; false for any other
qboolean R_Quake3LiquidLook (const texture_t *t, q3liquidlook_t *look)
{
	int		stage, shader = R_Quake3World () ? LiquidShader (t) : -1;

	if (shader < 0)
		return false;
	LiquidLook (shader, look, &stage);
	return stage >= 0;
}

void R_Quake3NewMap (void)
{
	const q3surface_t	*s;
	unsigned	*indexes;
	byte		*page, white[4] = {255, 255, 255, 255};
	int			i, j;

	if (cl.worldmodel == world && scene == (world ? world->quake3 : NULL))
		return;
	FreeAll ();
	if (!cl.worldmodel->quake3)
		return;
	if (!HaveBuffers ())
		Host_Error ("Quake III's maps need vertex buffers, which this OpenGL hasn't");
	MakeLightProgram ();
	MakeBounceProgram ();
	world = cl.worldmodel;
	scene = world->quake3;
	GL_DisableMultitexture ();

	shaders = calloc (scene->numshaders + 1, sizeof(*shaders));
	lightpages = calloc (scene->numlightmaps + 1, sizeof(*lightpages));
	bouncepages = calloc (scene->numlightmaps + 1, sizeof(*bouncepages));
	bouncesent = calloc (scene->numsurfaces + 1, sizeof(*bouncesent));
	seen = calloc (scene->numsurfaces + 1, sizeof(*seen));
	drawn = calloc (scene->numsurfaces + 1, sizeof(*drawn));
	counts = calloc (scene->numsurfaces + 1, sizeof(*counts));
	offsets = calloc (scene->numsurfaces + 1, sizeof(*offsets));
	indexes = malloc ((scene->numindexes + 1) * sizeof(*indexes));
	page = malloc (Q3_LIGHTMAP * Q3_LIGHTMAP * 4);
	litverts = malloc ((scene->numverts + 1) * sizeof(*litverts));
	if (!litverts || !shaders || !lightpages || !bouncepages || !bouncesent || !seen || !drawn || !counts || !offsets || !indexes || !page)
		Sys_Error ("R_Quake3NewMap: out of memory");
	frame = 0;
	if (!whitetexture)
		whitetexture = Upload (white, 1, 1, false, true);
	for (i=0 ; i<scene->numlightmaps ; i++)
	{
		for (j=0 ; j<Q3_LIGHTMAP*Q3_LIGHTMAP ; j++)
		{
			memcpy (page + j*4, scene->lightmaps + ((size_t)i*Q3_LIGHTMAP*Q3_LIGHTMAP + j)*3, 3);
			page[j*4+3] = 255;
		}
		lightpages[i] = Upload (page, Q3_LIGHTMAP, Q3_LIGHTMAP, true, true);
	}
	free (page);
	memcpy (litverts, scene->verts, scene->numverts * sizeof(*litverts));
	SendGrid (scene->grid, 0);
	for (i=0, s=scene->surfaces ; i<scene->numsurfaces ; i++, s++)
		if (s->numindexes && !shaders[s->shader].ready)
			PrepareShader (&scene->shaders[s->shader], &shaders[s->shader], &mapspics);
	FindPulses ();
	R_Quake3ShowLiquids (NULL);

	// each surface's corners by their place in the whole
	for (i=0, s=scene->surfaces ; i<scene->numsurfaces ; i++, s++)
		for (j=0 ; j<s->numindexes ; j++)
			indexes[s->firstindex + j] = scene->indexes[s->firstindex + j] + s->firstvert;
	qglGenBuffers (2, buffers);
	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBufferData (GL_ARRAY_BUFFER, scene->numverts * sizeof(q3vert_t), scene->verts, GL_STATIC_DRAW);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
	qglBufferData (GL_ELEMENT_ARRAY_BUFFER, scene->numindexes * sizeof(*indexes), indexes, GL_STATIC_DRAW);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	free (indexes);
}

/*
================
R_Quake3Undrawn

A map that's not to be drawn here, only lit (gl_q3relight.c): what its
surfaces look like to light, without a picture sent anywhere.  For a program
that draws no other.  NULL once it's done with
================
*/
void R_Quake3Undrawn (model_t *m)
{
	const q3surface_t	*s;
	int		i;

	undrawn = true;
	free (shaders);
	shaders = NULL;
	free (mapspics.list);
	mapspics.list = NULL;
	mapspics.num = mapspics.max = 0;
	numpulses = 0;
	world = m;
	scene = m ? m->quake3 : NULL;
	if (!m)
		return;
	shaders = calloc (scene->numshaders + 1, sizeof(*shaders));
	if (!shaders)
		Sys_Error ("R_Quake3Undrawn: out of memory");
	for (i=0, s=scene->surfaces ; i<scene->numsurfaces ; i++, s++)
		if (s->numindexes && !shaders[s->shader].ready)
			PrepareShader (&scene->shaders[s->shader], &shaders[s->shader], &mapspics);
	FindPulses ();
}

// The light to draw the map with: gl_quake3bake.c's, or some of the way to it from the map's own
void R_Quake3SetLight (const byte *light, const byte *covered, const byte *grid, float much)
{
	byte	page[Q3_LIGHTMAP * Q3_LIGHTMAP * 4];
	const byte	*own = scene ? scene->lightmaps : NULL;
	int		i, j;

	if (!scene || world != cl.worldmodel)
		return;
	GL_DisableMultitexture ();
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	for (i=0 ; i<scene->numlightmaps ; i++)
	{
		for (j=0 ; j<Q3_LIGHTMAP*Q3_LIGHTMAP ; j++, own+=3, light+=3, covered++)
		{
			Between (own, *covered ? light : own, much, page + j*4);
			page[j*4+3] = 255;
		}
		GL_Bind (lightpages[i]);
		glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, Q3_LIGHTMAP, Q3_LIGHTMAP, GL_RGBA, GL_UNSIGNED_BYTE, page);
	}
	for (i=0 ; i<scene->numverts ; i++, light+=3, covered++)
		Between (scene->verts[i].color, *covered ? light : scene->verts[i].color, much, litverts[i].color);
	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBufferData (GL_ARRAY_BUFFER, scene->numverts * sizeof(q3vert_t), litverts, GL_STATIC_DRAW);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	SendGrid (grid, much);
}

// Where the next goes to, for a map that's not drawn here (R_Quake3Undrawn)
static void	(*patchto) (int surface, int page, int s, int t, int width, int height, const byte *light);

void R_Quake3PatchTo (void (*patch) (int surface, int page, int s, int t, int width, int height, const byte *light))
{
	patchto = patch;
}

// One surface's, three bytes for each of its texels, or of its corners where it has none
void R_Quake3PatchLight (int surface, int s, int t, int width, int height, const byte *light)
{
	const q3surface_t	*q = &scene->surfaces[surface];
	int		i;

	if (undrawn)
	{
		if (patchto)
			patchto (surface, q->lightmap, s, t, width, height, light);
		return;
	}
	if (q->lightmap >= 0)
	{
		GL_Bind (lightpages[q->lightmap]);
		glTexSubImage2D (GL_TEXTURE_2D, 0, s, t, width, height, GL_RGB, GL_UNSIGNED_BYTE, light);
		return;
	}
	for (i=0 ; i<q->numverts ; i++, light+=3)
		memcpy (litverts[q->firstvert + i].color, light, 3);
	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBufferSubData (GL_ARRAY_BUFFER, q->firstvert * sizeof(q3vert_t), q->numverts * sizeof(q3vert_t), litverts + q->firstvert);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
}

/*
==============================================================================

STAGES

==============================================================================
*/

static const GLenum	factors[] = {GL_ONE, GL_ZERO, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR,
	GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_SRC_ALPHA_SATURATE};

static float		shadertime;		// which what's drawn goes by: a model's starts when it did
static const byte	*entitycolor;	// a model's, NULL for a map's surfaces
static const q3fog_t	*stagefog;	// what fog the see-through thing being drawn is in, NULL for none

static GLuint StagePicture (const q3stage_t *g, const drawstage_t *d, int lightmap)
{
	int		i;

	if (g->map == Q3MAP_LIGHTMAP)
		return lightmap >= 0 ? lightpages[lightmap] : whitetexture;
	if (g->map == Q3MAP_WHITE)
		return whitetexture;
	i = g->numframes > 1 ? (int)fmod (shadertime * g->fps, g->numframes) : 0;
	return d->frames[i > 0 ? i : 0];
}

// What's the same all over the stage: how it goes over what's there, and what color it is
// how: LIGHT_PLAIN and the rest
static void StageState (const q3shader_t *s, const q3stage_t *g, int how, GLint depthfunc)
{
	float	rgb[3] = {1, 1, 1}, alpha = 1;
	int		i;

	if (g->blends)
	{
		glEnable (GL_BLEND);
		if (how == LIGHT_DOUBLES)
			glBlendFunc (GL_DST_COLOR, GL_SRC_COLOR);		// twice the one times the other
		else
			glBlendFunc (factors[g->src], factors[g->dst]);
	}
	else
		glDisable (GL_BLEND);
	if (g->alphatest == Q3ALPHA_ANY)
		glDisable (GL_ALPHA_TEST);
	else
	{
		glEnable (GL_ALPHA_TEST);
		glAlphaFunc (g->alphatest == Q3ALPHA_GT0 ? GL_GREATER : g->alphatest == Q3ALPHA_LT128 ? GL_LESS : GL_GEQUAL,
			g->alphatest == Q3ALPHA_GT0 ? 0 : 0.5f);
	}
	glDepthMask (g->depthwrite && s->sort < 16);
	glDepthFunc (g->depthequal ? GL_EQUAL : depthfunc);
	for (i=0 ; i<3 ; i++)
		if (g->rgbgen == Q3RGB_WAVE)
			rgb[i] = Unit (Q3Shader_Wave (&g->rgbwave, shadertime));
		else if (g->rgbgen == Q3RGB_CONST)
			rgb[i] = Unit (g->color[i]);
	if (how == LIGHT_HALF)
		VectorScale (rgb, 1.0f / Q3_LIGHTMAP_SHOWS, rgb);
	if (g->alphagen == Q3A_WAVE)
		alpha = Unit (Q3Shader_Wave (&g->alphawave, shadertime));
	else if (g->alphagen == Q3A_CONST)
		alpha = Unit (g->alpha);
	glColor4f (rgb[0], rgb[1], rgb[2], alpha);
}

// A stage's tcMods that are the same for all of it, as a matrix
static void StageMatrix (const q3stage_t *g)
{
	float rows[2][4], m[16] = {0};

	StageAxes (g, shadertime, rows);
	m[0] = rows[0][0];
	m[1] = rows[1][0];
	m[4] = rows[0][1];
	m[5] = rows[1][1];
	m[10] = m[15] = 1;
	m[12] = rows[0][2];
	m[13] = rows[1][2];
	glLoadMatrixf (m);
}

/*
==============================================================================

WHAT'S WORKED OUT HERE

==============================================================================
*/

static void Bend (const q3deforms_t *d, q3vert_t *v, int num)
{
	float	f;
	int		i;

	for (i=0 ; i<num ; i++, v++)
		switch (d->type)
		{
		case Q3D_WAVE:
			{
				q3wave_t	w = d->wave;

				w.phase += (v->xyz[0] + v->xyz[1] + v->xyz[2]) * d->spread;
				f = Q3Shader_Wave (&w, shadertime);
				VectorMA (v->xyz, f, v->normal, v->xyz);
			}
			break;
		case Q3D_BULGE:
			f = sinf ((float)M_PI * 0.25f * v->st[0] * d->bulge[0] + shadertime * d->bulge[2]) * d->bulge[1];
			VectorMA (v->xyz, f, v->normal, v->xyz);
			break;
		case Q3D_MOVE:
			f = Q3Shader_Wave (&d->wave, shadertime);
			VectorMA (v->xyz, f, (float *)d->move, v->xyz);
			break;
		default:
			break;
		}
}

// Turns each four corners to face the view: all the way, or round their longer side
static void Face (q3vert_t *v, int num, unsigned *indexes, int numindexes, const vec3_t forward, const vec3_t right, const vec3_t up, qboolean round)
{
	static const int	edges[6][2] = {{0,1}, {0,2}, {0,3}, {1,2}, {1,3}, {2,3}};
	vec3_t		mid, d, across, along, middles[2];
	float		length, radius, best[2];
	int			i, j, k, shortest[2];
	q3vert_t	*q;

	for (i=0 ; i+3<num && i/4*6+5<numindexes ; i+=4)
	{
		q = v + i;
		if (!round)
		{
			for (k=0 ; k<3 ; k++)
				mid[k] = (q[0].xyz[k] + q[1].xyz[k] + q[2].xyz[k] + q[3].xyz[k]) / 4;
			VectorSubtract (q[0].xyz, mid, d);
			radius = Length (d) * 0.7071f;
			for (j=0 ; j<4 ; j++)
			{	// from the top left, round by the right
				for (k=0 ; k<3 ; k++)
					q[j].xyz[k] = mid[k] + radius * ((j == 1 || j == 2 ? right[k] : -right[k]) + (j < 2 ? up[k] : -up[k]));
				q[j].st[0] = j == 1 || j == 2;
				q[j].st[1] = j >= 2;
			}
			for (j=0 ; j<6 ; j++)
				indexes[i/4*6 + j] = i + (int[6]){0, 1, 2, 0, 2, 3}[j];
			continue;
		}
		best[0] = best[1] = 1e18f;
		shortest[0] = shortest[1] = 0;
		for (j=0 ; j<6 ; j++)
		{
			VectorSubtract (q[edges[j][0]].xyz, q[edges[j][1]].xyz, d);
			length = DotProduct (d, d);
			if (length < best[0])
			{
				best[1] = best[0];
				shortest[1] = shortest[0];
				best[0] = length;
				shortest[0] = j;
			}
			else if (length < best[1])
			{
				best[1] = length;
				shortest[1] = j;
			}
		}
		for (j=0 ; j<2 ; j++)
			for (k=0 ; k<3 ; k++)
				middles[j][k] = (q[edges[shortest[j]][0]].xyz[k] + q[edges[shortest[j]][1]].xyz[k]) / 2;
		VectorSubtract (middles[1], middles[0], along);
		CrossProduct (along, (float *)forward, across);
		if (!VectorNormalize (across))
			continue;
		// each end keeps its corners on the sides they were, or its picture would twist
		for (j=0 ; j<2 ; j++)
		{
			VectorSubtract (q[edges[shortest[j]][1]].xyz, q[edges[shortest[j]][0]].xyz, d);
			best[j] = 0.5f * sqrtf (best[j]) * (DotProduct (d, across) < 0 ? -1 : 1);
		}
		for (j=0 ; j<2 ; j++)
			for (k=0 ; k<3 ; k++)
			{
				q[edges[shortest[j]][0]].xyz[k] = middles[j][k] - best[j] * across[k];
				q[edges[shortest[j]][1]].xyz[k] = middles[j][k] + best[j] * across[k];
			}
	}
}

// How strongly the one light Quake III has for this shines off a corner
static float Specular (const q3vert_t *v, const vec3_t eye)
{
	static const vec3_t	from = {-960, 1980, 96};
	vec3_t	d, away, view;
	float	f, length;
	int		i;

	VectorSubtract (from, v->xyz, d);
	VectorNormalize (d);
	f = 2 * DotProduct (v->normal, d);
	for (i=0 ; i<3 ; i++)
		away[i] = v->normal[i] * f - d[i];
	VectorSubtract (eye, v->xyz, view);
	length = VectorNormalize (view);
	f = length ? DotProduct (away, view) : 0;
	return f > 0 ? f*f*f*f : 0;
}

// Of a stage that goes over what's there, only as much as its fog lets through: for that it's as if it weren't drawn
static void FadeStage (const q3stage_t *g, int num)
{
	livevert_t	*out = live;
	qboolean	rgb = false, alpha = false;
	float		left;
	int			i, k;

	if (!g->blends)
		return;
	if ((g->src == Q3B_ONE && g->dst == Q3B_ONE) || (g->src == Q3B_ZERO && g->dst == Q3B_ONE_MINUS_SRC_COLOR))
		rgb = true;
	else if (g->src == Q3B_SRC_ALPHA && g->dst == Q3B_ONE_MINUS_SRC_ALPHA)
		alpha = true;
	else if (g->src == Q3B_ONE && g->dst == Q3B_ONE_MINUS_SRC_ALPHA)
		rgb = alpha = true;
	else
		return;
	for (i=0 ; i<num ; i++, out++)
	{
		left = R_FogVolumeLeft (stagefog, out->xyz);
		for (k=0 ; k<3 && rgb ; k++)
			out->color[k] *= left;
		if (alpha)
			out->color[3] *= left;
	}
}

static void LiveStage (const q3stage_t *g, int num, const vec3_t eye)
{
	const q3vert_t	*v = bent;
	livevert_t	*out = live;
	vec3_t		view;
	float		f, color[4];
	int			i, k;

	glGetFloatv (GL_CURRENT_COLOR, color);
	for (i=0 ; i<num ; i++, v++, out++)
	{
		VectorCopy (v->xyz, out->xyz);
		switch (g->tcgen)
		{
		case Q3TC_ENVIRONMENT:
			VectorSubtract (eye, v->xyz, view);
			VectorNormalize (view);
			f = 2 * DotProduct (v->normal, view);
			out->st[0] = 0.5f + (v->normal[1] * f - view[1]) * 0.5f;
			out->st[1] = 0.5f - (v->normal[2] * f - view[2]) * 0.5f;
			break;
		case Q3TC_VECTOR:
			out->st[0] = DotProduct (v->xyz, g->vectors[0]);
			out->st[1] = DotProduct (v->xyz, g->vectors[1]);
			break;
		default:
			memcpy (out->st, g->tcgen == Q3TC_LIGHTMAP ? v->light : v->st, sizeof(out->st));
			break;
		}
		Q3Shader_Move (g, shadertime, v->xyz, out->st);
		for (k=0 ; k<3 ; k++)
			out->color[k] = g->rgbgen == Q3RGB_VERTEX || g->rgbgen == Q3RGB_LIGHTING ? v->color[k]
				: g->rgbgen == Q3RGB_ONE_MINUS_VERTEX ? 255 - v->color[k]
				: g->rgbgen == Q3RGB_ENTITY ? (entitycolor ? entitycolor : v->color)[k]
				: g->rgbgen == Q3RGB_ONE_MINUS_ENTITY ? 255 - (entitycolor ? entitycolor : v->color)[k]
				: (byte)(color[k] * 255);
		out->color[3] = g->alphagen == Q3A_VERTEX ? v->color[3] : g->alphagen == Q3A_ONE_MINUS_VERTEX ? 255 - v->color[3]
			: g->alphagen == Q3A_ENTITY ? (entitycolor ? entitycolor : v->color)[3]
			: g->alphagen == Q3A_ONE_MINUS_ENTITY ? 255 - (entitycolor ? entitycolor : v->color)[3]
			: g->alphagen == Q3A_PORTAL ? (byte)(Unit (sqrtf (powf (v->xyz[0] - eye[0], 2) + powf (v->xyz[1] - eye[1], 2) + powf (v->xyz[2] - eye[2], 2)) / g->alpha) * 255)
			: g->alphagen == Q3A_SPECULAR ? (byte)(Specular (v, eye) * 255) : (byte)(color[3] * 255);
	}
	if (stagefog)
		FadeStage (g, num);
}

static void *Room (void *old, int *have, int want, size_t size)
{
	if (want <= *have)
		return old;
	*have = want + want / 2;
	free (old);
	old = malloc (*have * size);
	if (!old)
		Sys_Error ("Quake III surfaces: out of memory");
	return old;
}

/*
==============================================================================

DRAWING

==============================================================================
*/

typedef struct
{
	vec3_t	origin, forward, right, up;		// as the surfaces' own model has them
} view_t;

// where the vertexes are, or NULL for the buffer's
static void PointAt (const void *verts, int tcgen, qboolean colors)
{
	uintptr_t	at = (uintptr_t)verts;

	glVertexPointer (3, GL_FLOAT, sizeof(q3vert_t), (const void *)(at + offsetof(q3vert_t, xyz)));
	glTexCoordPointer (2, GL_FLOAT, sizeof(q3vert_t), (const void *)(at + (tcgen == Q3TC_LIGHTMAP ? offsetof(q3vert_t, light) : offsetof(q3vert_t, st))));
	if (colors)
		glColorPointer (4, GL_UNSIGNED_BYTE, sizeof(q3vert_t), (const void *)(at + offsetof(q3vert_t, color)));
}

// What every stage is drawn with, and the depth test to draw it by
static GLint BeginStages (void)
{
	GLint	depthfunc;

	GLSL_Disable ();
	GL_DisableMultitexture ();
	currenttexture = -1;
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_POLYGON_BIT | GL_CURRENT_BIT | GL_LIGHTING_BIT | GL_TEXTURE_BIT);
	glPushClientAttrib (GL_CLIENT_VERTEX_ARRAY_BIT);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	glEnable (GL_TEXTURE_2D);
	glShadeModel (GL_SMOOTH);
	glTexEnvi (GL_TEXTURE_ENV, GL_RGB_SCALE, Q3_LIGHTMAP_SHOWS);		// only where it's GL_COMBINE, which otherwise does the same
	glTexEnvi (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glEnableClientState (GL_VERTEX_ARRAY);
	glEnableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_NORMAL_ARRAY);
	glMatrixMode (GL_TEXTURE);
	glPushMatrix ();
	glLoadIdentity ();
	return depthfunc;
}

static void EndStages (void)
{
	glPopMatrix ();
	glMatrixMode (GL_MODELVIEW);
	glPopClientAttrib ();
	glPopAttrib ();
	currenttexture = -1;
}

// What's under a mirror's or portal's stages (gl_portal.c), black where it shows nothing
static void DrawPortal (const int *list, int num)
{
	const q3surface_t	*f;
	GLuint	texture;
	float	matrix[16];
	int		i;

	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
	glVertexPointer (3, GL_FLOAT, sizeof(q3vert_t), (const void *)offsetof(q3vert_t, xyz));
	glTexCoordPointer (3, GL_FLOAT, sizeof(q3vert_t), (const void *)offsetof(q3vert_t, xyz));
	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glDepthMask (0);			// the first of its stages has its depth
	for (i=0 ; i<num ; i++)
	{
		f = &scene->surfaces[list[i]];
		texture = R_PortalPicture (list[i], matrix);
		GL_Bind (texture ? texture : whitetexture);
		if (texture)
			glLoadMatrixf (matrix);
		glColor4f (texture != 0, texture != 0, texture != 0, 1);
		glDrawElements (GL_TRIANGLES, f->numindexes, GL_UNSIGNED_INT, (const void *)(f->firstindex * sizeof(unsigned)));
		glLoadIdentity ();
	}
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

// Surfaces of one shader and one page of light
static void DrawRun (const int *list, int num, const view_t *view, GLint depthfunc)
{
	const q3surface_t	*f = &scene->surfaces[list[0]];
	const q3shader_t	*s = &scene->shaders[f->shader];
	const drawshader_t	*d = &shaders[f->shader];
	static const q3stage_t	twice = {.map = Q3MAP_WHITE, .blends = 1, .src = Q3B_DST_COLOR, .dst = Q3B_ONE};
	static const drawstage_t	still;
	const q3stage_t		*g;
	const drawstage_t	*ds;
	const q3surface_t	*one;
	GLuint				texture;
	qboolean			gathered = false, onlive, colors;
	int					i, j, n, how, doubled, verts, indexes, vertroom, bentroom;

	if (s->cull == Q3CULL_NONE)
		glDisable (GL_CULL_FACE);
	else
	{
		glEnable (GL_CULL_FACE);
		glCullFace (s->cull == Q3CULL_FRONT ? GL_FRONT : GL_BACK);
	}
	if (s->offset)
	{
		glEnable (GL_POLYGON_OFFSET_FILL);
		glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
	}
	for (i=0 ; i<num ; i++)
	{
		one = &scene->surfaces[list[i]];
		counts[i] = one->numindexes;
		offsets[i] = (const void *)(one->firstindex * sizeof(unsigned));
		c_brush_polys += one->numindexes / 3;
	}
	for (i=verts=indexes=0 ; i<num ; i++)
	{
		verts += scene->surfaces[list[i]].numverts;
		indexes += scene->surfaces[list[i]].numindexes;
	}

	if (s->portal)
		DrawPortal (list, num);
	doubled = f->lightmap >= 0 ? d->twice : -1;
	for (n=0 ; n<s->numstages + (doubled >= 0) ; n++)
	{
		j = doubled >= 0 && n > doubled ? n - 1 : n;
		g = &s->stages[j];
		ds = &d->stages[j];
		if (doubled >= 0 && n == doubled + 1)
		{
			g = &twice;
			ds = &still;
		}
		texture = StagePicture (g, ds, f->lightmap);
		if (!texture)
			continue;			// its picture's missing
		GL_Bind (texture);
		how = f->lightmap >= 0 ? ds->how : LIGHT_PLAIN;
		StageState (s, g, how, depthfunc);
		glTexEnvi (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, how == LIGHT_CLIPS ? GL_COMBINE : GL_MODULATE);
		onlive = d->bends || ds->moves || ds->lit || (stagefog && g->blends);
		if (!onlive)
		{
			colors = g->rgbgen == Q3RGB_VERTEX;
			qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
			qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
			PointAt (NULL, g->tcgen, colors);
			if (colors)
				glEnableClientState (GL_COLOR_ARRAY);
			StageMatrix (g);
			for (i=0 ; i<num ; i++)
				glDrawElements (GL_TRIANGLES, counts[i], GL_UNSIGNED_INT, offsets[i]);
			glLoadIdentity ();
			glDisableClientState (GL_COLOR_ARRAY);
			qglBindBuffer (GL_ARRAY_BUFFER, 0);
			qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
			continue;
		}
		if (!gathered)
		{
			gathered = true;
			vertroom = bentroom = maxlive;
			live = Room (live, &vertroom, verts, sizeof(*live));
			bent = Room (bent, &bentroom, verts, sizeof(*bent));
			maxlive = vertroom;
			liveindexes = Room (liveindexes, &maxliveindexes, indexes, sizeof(*liveindexes));
			for (i=verts=indexes=0 ; i<num ; i++)
			{
				int		k, m, sprites = 0;

				one = &scene->surfaces[list[i]];
				memcpy (bent + verts, litverts + one->firstvert, one->numverts * sizeof(*bent));
				memcpy (liveindexes + indexes, scene->indexes + one->firstindex, one->numindexes * sizeof(*liveindexes));
				for (k=0 ; k<s->numdeforms ; k++)
				{
					sprites = s->deforms[k].type == Q3D_AUTOSPRITE || s->deforms[k].type == Q3D_AUTOSPRITE2;
					if (sprites)
						Face (bent + verts, one->numverts, liveindexes + indexes, one->numindexes, view->forward, view->right, view->up,
							s->deforms[k].type == Q3D_AUTOSPRITE2);
					else
						Bend (&s->deforms[k], bent + verts, one->numverts);
				}
				for (m=0 ; m<one->numindexes ; m++)
					liveindexes[indexes + m] += verts;
				verts += one->numverts;
				indexes += one->numindexes;
			}
		}
		for (i=0 ; i<s->numdeforms ; i++)
			if (s->deforms[i].type == Q3D_AUTOSPRITE || s->deforms[i].type == Q3D_AUTOSPRITE2)
				glDisable (GL_CULL_FACE);		// it's turned to be seen
		LiveStage (g, verts, view->origin);
		glVertexPointer (3, GL_FLOAT, sizeof(*live), live->xyz);
		glTexCoordPointer (2, GL_FLOAT, sizeof(*live), live->st);
		glColorPointer (4, GL_UNSIGNED_BYTE, sizeof(*live), live->color);
		glEnableClientState (GL_COLOR_ARRAY);
		glDrawElements (GL_TRIANGLES, indexes, GL_UNSIGNED_INT, liveindexes);
		glDisableClientState (GL_COLOR_ARRAY);
	}
	glTexEnvi (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	if (s->offset)
		glDisable (GL_POLYGON_OFFSET_FILL);
}

// The map's own light taken off what's just been drawn, where something's in its way
static void ShadeSurfaces (const entity_t *e)
{
	const q3surface_t	*f;
	const q3shader_t	*s;
	vec3_t		mid, half, at, forward, right, up;
	int			i, k, mask;

	if (!GLSL_BeginLamps (255))
		return;
	if (gridtexture)
		GLSL_LampGrid (gridtexture, scene->gridorigin, scene->gridstep, scene->gridsize);
	if (e)
		AngleVectors ((float *)e->angles, forward, right, up);
	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
	PointAt (NULL, Q3TC_LIGHTMAP, true);
	glNormalPointer (GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, normal));
	glEnableClientState (GL_NORMAL_ARRAY);
	for (i=0 ; i<numdrawn ; i++)
	{
		f = &scene->surfaces[drawn[i]];
		s = &scene->shaders[f->shader];
		if (shaders[f->shader].paint < 0 || s->light > 0)
			continue;		// seen through, or it glows
		for (k=0 ; k<3 ; k++)
		{
			mid[k] = (f->mins[k] + f->maxs[k]) / 2;
			half[k] = (f->maxs[k] - f->mins[k]) / 2;
		}
		if (e)
		{
			for (k=0 ; k<3 ; k++)
				at[k] = e->origin[k] + mid[0]*forward[k] - mid[1]*right[k] + mid[2]*up[k];
			VectorCopy (at, mid);
		}
		mask = R_ShadowLampMask (mid, Length (half));
		if (!mask)
			continue;
		if (s->cull == Q3CULL_NONE)
			glDisable (GL_CULL_FACE);
		else
		{
			glEnable (GL_CULL_FACE);
			glCullFace (s->cull == Q3CULL_FRONT ? GL_FRONT : GL_BACK);
		}
		GL_Bind (f->lightmap >= 0 ? lightpages[f->lightmap] : whitetexture);
		if (f->lightmap >= 0)
		{
			glDisableClientState (GL_COLOR_ARRAY);
			glColor4f (1, 1, 1, 1);
		}
		else
			glEnableClientState (GL_COLOR_ARRAY);
		GLSL_LampShown (f->lightmap >= 0 ? 255 * Q3_LIGHTMAP_SHOWS : 255);
		GLSL_LampSurface (mask, false);
		glDrawElements (GL_TRIANGLES, f->numindexes, GL_UNSIGNED_INT, (void *)(f->firstindex * sizeof(unsigned)));
	}
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_NORMAL_ARRAY);
	glColor4f (1, 1, 1, 1);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	GLSL_EndLamps ();
}

// Passing lights on what's just been drawn
static void DrawLights (const entity_t *e, GLint depthfunc)
{
	const q3surface_t	*f;
	const drawshader_t	*d;
	dlight_t	*l;
	vec3_t		at, off, forward = {1, 0, 0}, right = {0, -1, 0}, up = {0, 0, 1};
	float		bright, strength, size;
	int			i, j, k, used;
	GLuint		cube;

	if (!light_program || gl_flashblend.value)
		return;
	used = false;
	for (k=0, l=cl_dlights ; k<MAX_DLIGHTS ; k++, l++)
	{
		if (l->die < cl.time || l->radius <= 0)
			continue;
		VectorCopy (l->origin, at);
		cube = R_FlashCube (k, &strength, &size);
		if (e)
		{	// by its own place and turn
			VectorSubtract (at, e->origin, off);
			AngleVectors ((float *)e->angles, forward, right, up);
			at[0] = DotProduct (off, forward);
			at[1] = -DotProduct (off, right);
			at[2] = DotProduct (off, up);
		}
		if (cube)
		{
			qglActiveTexture (GL_TEXTURE1);
			glBindTexture (GL_TEXTURE_CUBE_MAP, cube);
			qglActiveTexture (GL_TEXTURE0);
		}
		for (i=0 ; i<numdrawn ; i++)
		{
			f = &scene->surfaces[drawn[i]];
			d = &shaders[f->shader];
			if (d->paint < 0)
				continue;
			for (j=0 ; j<3 && at[j] + l->radius > f->mins[j] && at[j] - l->radius < f->maxs[j] ; j++)
				;
			if (j < 3 || !StagePicture (&scene->shaders[f->shader].stages[d->paint], &d->stages[d->paint], -1))
				continue;
			if (!used)
			{
				used = true;
				qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
				qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
				glVertexPointer (3, GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, xyz));
				glNormalPointer (GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, normal));
				glTexCoordPointer (2, GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, st));
				glEnableClientState (GL_NORMAL_ARRAY);
				glEnable (GL_BLEND);
				glBlendFunc (GL_ONE, GL_ONE);
				glDisable (GL_ALPHA_TEST);
				glDepthMask (0);
				// a shader's depths needn't be to the last bit what they were drawn at
				glDepthFunc (depthfunc);
				glEnable (GL_POLYGON_OFFSET_FILL);
				glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
				glEnable (GL_CULL_FACE);
				glCullFace (GL_FRONT);
				qglUseProgram (light_program);
			}
			bright = R_ForeignScale ();
			qglUniform4f (light_at, at[0], at[1], at[2], l->radius);
			qglUniform4f (light_color, l->color[0] * bright, l->color[1] * bright, l->color[2] * bright, 0);
			qglUniform4f (light_shadow, strength, size, 0, 0);
			qglUniform4f (light_turn[0], forward[0], forward[1], forward[2], 0);
			qglUniform4f (light_turn[1], -right[0], -right[1], -right[2], 0);
			qglUniform4f (light_turn[2], up[0], up[1], up[2], 0);
			GL_Bind (StagePicture (&scene->shaders[f->shader].stages[d->paint], &d->stages[d->paint], -1));
			StageMatrix (&scene->shaders[f->shader].stages[d->paint]);
			glDrawElements (GL_TRIANGLES, f->numindexes, GL_UNSIGNED_INT, (void *)(f->firstindex * sizeof(unsigned)));
		}
	}
	if (!used)
		return;
	qglUseProgram (0);
	glLoadIdentity ();
	glDisableClientState (GL_NORMAL_ARRAY);
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

// A surface's bounced light in its page, sent once a frame
static void SendBounce (int surface, const bounceface_t *b)
{
	GLuint	*page = &bouncepages[scene->surfaces[surface].lightmap];

	if (!*page)
	{	// what isn't lit isn't drawn from it, so it may hold anything
		*page = texture_extension_number++;
		glBindTexture (GL_TEXTURE_2D, *page);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, Q3_LIGHTMAP, Q3_LIGHTMAP, 0, GL_RGB, GL_FLOAT, NULL);
	}
	else
		glBindTexture (GL_TEXTURE_2D, *page);
	if (bouncesent[surface] == r_framecount)
		return;
	bouncesent[surface] = r_framecount;
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D (GL_TEXTURE_2D, 0, b->s, b->t, b->width, b->height, GL_RGB, GL_FLOAT, b->bounce);
}

// The passing lights' light that's come off other walls, on what's just been drawn
static void DrawBounce (GLint depthfunc)
{
	const q3surface_t	*f;
	const q3shader_t	*s;
	const drawshader_t	*d;
	const bounceface_t	*b;
	const q3vert_t		*v;
	qboolean	used = false;
	int			i, j, n;

	if (!bounce_program)
		return;
	for (i=0 ; i<numdrawn ; i++)
	{
		b = R_BounceQuake3 (drawn[i]);
		if (!b)
			continue;
		f = &scene->surfaces[drawn[i]];
		s = &scene->shaders[f->shader];
		d = &shaders[f->shader];
		if (d->paint < 0 || !StagePicture (&s->stages[d->paint], &d->stages[d->paint], -1))
			continue;
		if (!used)
		{
			used = true;
			glEnable (GL_BLEND);
			glBlendFunc (GL_ONE, GL_ONE);
			glDisable (GL_ALPHA_TEST);
			glDepthMask (0);
			glDepthFunc (depthfunc);
			glEnable (GL_POLYGON_OFFSET_FILL);
			glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
			qglUseProgram (bounce_program);
		}
		if (s->cull == Q3CULL_NONE)
			glDisable (GL_CULL_FACE);
		else
		{
			glEnable (GL_CULL_FACE);
			glCullFace (s->cull == Q3CULL_FRONT ? GL_FRONT : GL_BACK);
		}
		GL_Bind (StagePicture (&s->stages[d->paint], &d->stages[d->paint], -1));
		StageMatrix (&s->stages[d->paint]);
		qglUniform1f (bounce_paged, f->lightmap >= 0);
		if (f->lightmap < 0)
		{
			glBegin (GL_TRIANGLES);
			for (j=0 ; j<f->numindexes ; j++)
			{
				n = scene->indexes[f->firstindex + j];
				v = litverts + f->firstvert + n;
				glColor4ubv (v->color);
				glNormal3fv (b->bounce + n*3);
				glTexCoord2fv (v->st);
				glVertex3fv (v->xyz);
			}
			glEnd ();
			continue;
		}
		qglActiveTexture (GL_TEXTURE2);
		glBindTexture (GL_TEXTURE_2D, lightpages[f->lightmap]);
		qglActiveTexture (GL_TEXTURE1);
		SendBounce (drawn[i], b);
		qglActiveTexture (GL_TEXTURE0);
		qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
		qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
		PointAt (NULL, Q3TC_BASE, false);
		// its place in the page, by the way of its normal: what's third there isn't used
		glNormalPointer (GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, light));
		glEnableClientState (GL_NORMAL_ARRAY);
		glDrawElements (GL_TRIANGLES, f->numindexes, GL_UNSIGNED_INT, (void *)(f->firstindex * sizeof(unsigned)));
		glDisableClientState (GL_NORMAL_ARRAY);
		qglBindBuffer (GL_ARRAY_BUFFER, 0);
		qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	}
	if (!used)
		return;
	qglUseProgram (0);
	glLoadIdentity ();
	glColor4f (1, 1, 1, 1);
}

static int InOrder (const void *a, const void *b)
{
	const q3surface_t	*x = &scene->surfaces[*(const int *)a], *y = &scene->surfaces[*(const int *)b];
	float	sort = scene->shaders[x->shader].sort - scene->shaders[y->shader].sort;

	if (sort)
		return sort < 0 ? -1 : 1;
	if (x->shader != y->shader)
		return x->shader - y->shader;
	if (x->lightmap != y->lightmap)
		return x->lightmap - y->lightmap;
	if (x->fog != y->fog && scene->shaders[x->shader].sort > Q3SORT_DECAL)
		return x->fog - y->fog;
	return *(const int *)a - *(const int *)b;
}

static qboolean Later (int surface)
{
	return scene->shaders[scene->surfaces[surface].shader].sort > Q3SORT_DECAL;
}

// Those in drawn.  e is the mover they're of, NULL for the map itself.
static void DrawSurfaces (const entity_t *e, qboolean lights)
{
	view_t	view;
	vec3_t	off, forward, right, up;
	GLint	depthfunc;
	int		i, j;

	if (!numdrawn)
		return;
	GL_DisableMultitexture ();
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	R_Quake3BakeShow (drawn, numdrawn);
	shadertime = cl.time;
	entitycolor = NULL;
	qsort (drawn, numdrawn, sizeof(*drawn), InOrder);
	VectorCopy (r_refdef.vieworg, view.origin);
	VectorCopy (vpn, view.forward);
	VectorCopy (vright, view.right);
	VectorCopy (vup, view.up);
	if (e)
	{
		VectorSubtract (r_refdef.vieworg, e->origin, off);
		AngleVectors ((float *)e->angles, forward, right, up);
#define	OWN(out, in)	(out[0] = DotProduct (in, forward), out[1] = -DotProduct (in, right), out[2] = DotProduct (in, up))
		OWN (view.origin, off);
		OWN (view.forward, vpn);
		OWN (view.right, vright);
		OWN (view.up, vup);
#undef OWN
	}

	depthfunc = BeginStages ();
	for (i=0 ; i<numdrawn ; i=j)
	{
		for (j=i+1 ; j<numdrawn && scene->surfaces[drawn[j]].shader == scene->surfaces[drawn[i]].shader
			&& scene->surfaces[drawn[j]].lightmap == scene->surfaces[drawn[i]].lightmap
			&& (!Later (drawn[i]) || scene->surfaces[drawn[j]].fog == scene->surfaces[drawn[i]].fog) ; j++)
			;
		stagefog = !e && Later (drawn[i]) && scene->shaders[scene->surfaces[drawn[i]].shader].stages[0].blends
			? R_FogVolume (scene->surfaces[drawn[i]].fog) : NULL;
		DrawRun (drawn + i, j - i, &view, depthfunc);
	}
	stagefog = NULL;
	if (lights)
	{
		ShadeSurfaces (e);
		DrawLights (e, depthfunc);
		DrawBounce (depthfunc);
	}
	EndStages ();
}

/*
==============================================================================

WHAT'S IN ANY MAP

Models and pictures for a player of Quake III's game, from its own files
whatever the map is of: gl_q3model.c and cl_quake3.c.

==============================================================================
*/

struct q3skin_s
{
	q3shader_t		shader;
	drawshader_t	draw;
	qboolean		flat;
	char			name[Q3_NAME];
	struct q3skin_s	*next;
};

static char	*scripts;
static int	scriptslength;

static void FoundScript (const char *name, void *to)
{
	int		length;
	char	*text = Quake3_LoadFile (name, &length), *more;

	(void)to;
	more = text ? realloc (scripts, scriptslength + length + 2) : NULL;
	if (more)
	{
		scripts = more;
		memcpy (scripts + scriptslength, text, length);
		scriptslength += length;
		scripts[scriptslength++] = '\n';
		scripts[scriptslength] = 0;
	}
	free (text);
}

static const char *Scripts (void)
{
	if (!scripts)
	{
		Quake3_ListFiles ("scripts/", ".shader", FoundScript, NULL);
		if (!scripts)
			scripts = calloc (1, 1);
		if (!scripts)
			Sys_Error ("R_Quake3Skin: out of memory");
	}
	return scripts;
}

qboolean R_Quake3HasShader (const char *name)
{
	q3shader_t	s;

	return Q3Shader_Find (Scripts (), name, &s);
}

// flat: it's drawn on the screen, where a picture with no script is seen through
q3skin_t *R_Quake3Skin (const char *name, qboolean flat)
{
	static q3skin_t	*skins;
	q3skin_t	*s;
	char		plain[Q3_NAME];
	int			i;

	for (s=skins ; s ; s=s->next)
		if (s->flat == flat && !strcmp (s->name, name))
			return s;
	if (!whitetexture)
	{
		byte	white[4] = {255, 255, 255, 255};

		whitetexture = Upload (white, 1, 1, false, true);
	}
	Scripts ();
	s = calloc (1, sizeof(*s));
	if (!s)
		Sys_Error ("R_Quake3Skin: out of memory");
	snprintf (s->name, sizeof(s->name), "%s", name);
	s->flat = flat;
	snprintf (plain, sizeof(plain), "%s", name);
	i = strlen (plain);
	if (i > 4 && plain[i-4] == '.')
		plain[i-4] = 0;
	if (!Q3Shader_Find (scripts, plain, &s->shader))
	{
		Q3Shader_Plain (plain, false, &s->shader);
		if (flat)
		{
			s->shader.nomipmaps = true;
			s->shader.stages[0].clamp = true;
			s->shader.stages[0].blends = true;
			s->shader.stages[0].src = Q3B_SRC_ALPHA;
			s->shader.stages[0].dst = Q3B_ONE_MINUS_SRC_ALPHA;
			s->shader.stages[0].rgbgen = Q3RGB_VERTEX;
			s->shader.stages[0].alphagen = Q3A_VERTEX;
		}
	}
	PrepareShader (&s->shader, &s->draw, &ownpics);
	s->next = skins;
	skins = s;
	return s;
}

qboolean R_Quake3SkinCovers (const q3skin_t *skin)
{
	return skin->shader.sort <= Q3SORT_DECAL;
}

// whether light stops at it
qboolean R_Quake3SkinCasts (const q3skin_t *skin)
{
	return R_Quake3SkinCovers (skin) && !skin->shader.nodraw && skin->shader.numstages > 0;
}

/*
A mesh as it is now, its corners' light in their colors.  look says where from
in the mesh's own space; entity is what its shader's rgbGen entity asks for;
began when its shader's time starts.
*/

// The shadows of the map's lamps and sun, on what's just been drawn of a mesh
static void ShadeMesh (const q3paint_t *lit, int num, int numindexes, GLint depthfunc)
{
	vec3_t	mins, maxs, mid, half;
	int		i, k, mask;

	VectorCopy (bent[0].xyz, mins);
	VectorCopy (mins, maxs);
	for (i=1 ; i<num ; i++)
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = min (mins[k], bent[i].xyz[k]);
			maxs[k] = max (maxs[k], bent[i].xyz[k]);
		}
	for (k=0 ; k<3 ; k++)
	{
		mid[k] = (mins[k] + maxs[k]) / 2;
		half[k] = (maxs[k] - mins[k]) / 2;
	}
	mask = R_ShadowLampMask (mid, Length (half));
	if (!mask)
		return;
	glDepthFunc (depthfunc);
	if (!GLSL_BeginLamps (1 / lit->lamp))
		return;
	GL_Bind (whitetexture);
	GLSL_LampModel (lit->ambient);
	GLSL_LampSurface (mask, false);
	glVertexPointer (3, GL_FLOAT, sizeof(*bent), bent->xyz);
	glNormalPointer (GL_FLOAT, sizeof(*bent), bent->normal);
	glTexCoordPointer (2, GL_FLOAT, sizeof(*bent), bent->st);
	glColorPointer (4, GL_UNSIGNED_BYTE, sizeof(*bent), bent->color);
	glEnableClientState (GL_COLOR_ARRAY);
	glEnableClientState (GL_NORMAL_ARRAY);
	glDrawElements (GL_TRIANGLES, numindexes, GL_UNSIGNED_INT, liveindexes);
	glDisableClientState (GL_NORMAL_ARRAY);
	GLSL_EndLamps ();
}

void R_Quake3DrawMesh (const q3skin_t *skin, const q3vert_t *verts, int num, const unsigned *indexes, int numindexes,
	const q3look_t *look, const byte *entity, double began, const q3paint_t *lit)
{
	const q3shader_t	*s = &skin->shader;
	const q3stage_t		*g;
	GLint		depthfunc;
	GLuint		texture;
	int			i, last = -1, vertroom, bentroom;
	qboolean	turned = skin->flat;

	if (num <= 0 || numindexes <= 0 || s->nodraw)
		return;
	depthfunc = BeginStages ();
	shadertime = cl.time - began;
	entitycolor = entity;
	stagefog = !skin->flat && !R_Quake3SkinCovers (skin) && s->stages[0].blends ? R_FogVolumeAt (verts[0].xyz) : NULL;
	vertroom = bentroom = maxlive;
	live = Room (live, &vertroom, num, sizeof(*live));
	bent = Room (bent, &bentroom, num, sizeof(*bent));
	maxlive = vertroom;
	liveindexes = Room (liveindexes, &maxliveindexes, numindexes, sizeof(*liveindexes));
	memcpy (bent, verts, num * sizeof(*bent));
	memcpy (liveindexes, indexes, numindexes * sizeof(*liveindexes));
	for (i=0 ; i<s->numdeforms ; i++)
		if (s->deforms[i].type == Q3D_AUTOSPRITE || s->deforms[i].type == Q3D_AUTOSPRITE2)
		{
			turned = true;
			Face (bent, num, liveindexes, numindexes, look->forward, look->right, look->up, s->deforms[i].type == Q3D_AUTOSPRITE2);
		}
		else
			Bend (&s->deforms[i], bent, num);
	if (turned || s->cull == Q3CULL_NONE)
		glDisable (GL_CULL_FACE);
	else
	{
		glEnable (GL_CULL_FACE);
		glCullFace (s->cull == Q3CULL_FRONT ? GL_FRONT : GL_BACK);
	}
	if (s->offset)
	{
		glEnable (GL_POLYGON_OFFSET_FILL);
		glPolygonOffset (depthfunc == GL_GEQUAL ? 1 : -1, depthfunc == GL_GEQUAL ? 2 : -2);
	}
	// after the last that takes the light, before any that glow over it
	if (lit && lit->lamp > 0 && !turned && R_Quake3SkinCovers (skin))
		for (i=0, g=s->stages ; i<s->numstages ; i++, g++)
			if (g->alphatest != Q3ALPHA_ANY)
				break;
			else if (g->rgbgen == Q3RGB_LIGHTING || g->rgbgen == Q3RGB_VERTEX)
				last = i;
	for (i=0, g=s->stages ; i<s->numstages ; i++, g++)
	{
		texture = StagePicture (g, &skin->draw.stages[i], -1);
		if (!texture)
			continue;
		GL_Bind (texture);
		StageState (s, g, LIGHT_PLAIN, depthfunc);
		if (skin->flat)
			glDisable (GL_ALPHA_TEST);
		LiveStage (g, num, look->origin);
		glVertexPointer (3, GL_FLOAT, sizeof(*live), live->xyz);
		glTexCoordPointer (2, GL_FLOAT, sizeof(*live), live->st);
		glColorPointer (4, GL_UNSIGNED_BYTE, sizeof(*live), live->color);
		glEnableClientState (GL_COLOR_ARRAY);
		glDrawElements (GL_TRIANGLES, numindexes, GL_UNSIGNED_INT, liveindexes);
		if (i == last)
			ShadeMesh (lit, num, numindexes, depthfunc);
	}
	if (s->offset)
		glDisable (GL_POLYGON_OFFSET_FILL);
	entitycolor = NULL;
	stagefog = NULL;
	EndStages ();
}

/*
==============================================================================

SKY

==============================================================================
*/

#define	CLOUD_ROUND		32
#define	CLOUD_UP		14
#define	CLOUD_RADIUS	4096.0f		// Quake III's own idea of how round the world is
#define	SKY_AWAY		256.0f		// any way off: it's drawn behind everything

// Where a way up from the eye meets the clouds: how far round from two axes that is
static void CloudPlace (const vec3_t dir, float height, float st[2])
{
	float	p, r = CLOUD_RADIUS, length = DotProduct (dir, dir);
	vec3_t	v;

	p = (-2 * dir[2] * r + 2 * sqrtf (dir[2]*dir[2]*r*r + length * (2*r*height + height*height))) / (2 * length);
	VectorScale ((float *)dir, p, v);
	v[2] += r;
	VectorNormalize (v);
	st[0] = acosf (v[0] > 1 ? 1 : v[0] < -1 ? -1 : v[0]);
	st[1] = acosf (v[1] > 1 ? 1 : v[1] < -1 ? -1 : v[1]);
}

static void DrawClouds (const q3shader_t *s, const drawshader_t *d, GLint depthfunc)
{
	const q3stage_t	*g;
	vec3_t	dir;
	float	st[2], up, round;
	GLuint	texture;
	int		i, j, k, m;

	for (k=0, g=s->stages ; k<s->numstages ; k++, g++)
	{
		texture = StagePicture (g, &d->stages[k], -1);
		if (!texture)
			continue;
		GL_Bind (texture);
		StageState (s, g, LIGHT_PLAIN, depthfunc);
		glDepthMask (0);
		for (i=0 ; i<CLOUD_UP ; i++)
		{
			glBegin (GL_TRIANGLE_STRIP);
			for (j=0 ; j<=CLOUD_ROUND ; j++)
				for (m=1 ; m>=0 ; m--)
				{	// from a little under the horizon, closer together near it
					up = (float)(i + m) / CLOUD_UP;
					up = (-10 + 100 * up * (0.4f + 0.6f * up)) * (float)M_PI / 180;
					round = j * 2 * (float)M_PI / CLOUD_ROUND;
					dir[0] = cosf (up) * cosf (round);
					dir[1] = cosf (up) * sinf (round);
					dir[2] = sinf (up);
					CloudPlace (dir, s->cloudheight, st);
					Q3Shader_Move (g, cl.time, dir, st);
					glTexCoord2fv (st);
					VectorMA (r_refdef.vieworg, SKY_AWAY, dir, dir);
					glVertex3fv (dir);
				}
			glEnd ();
		}
	}
}

static void DrawFarBox (const drawshader_t *d)
{
	static const int	turns[6][3] = {{3, -1, 2}, {-3, 1, 2}, {1, 3, 2}, {-1, -3, 2}, {-2, -1, 3}, {2, -1, -3}};
	static const float	corners[4][2] = {{-1, -1}, {-1, 1}, {1, 1}, {1, -1}};
	vec3_t	in, out;
	int		i, j, k;

	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glColor4f (1, 1, 1, 1);
	for (i=0 ; i<6 ; i++)
	{
		if (!d->farbox[i])
			continue;
		GL_Bind (d->farbox[i]);
		glBegin (GL_QUADS);
		for (j=0 ; j<4 ; j++)
		{
			in[0] = corners[j][0];
			in[1] = corners[j][1];
			in[2] = 1;
			for (k=0 ; k<3 ; k++)
				out[k] = turns[i][k] < 0 ? -in[-turns[i][k] - 1] : in[turns[i][k] - 1];
			VectorMA (r_refdef.vieworg, SKY_AWAY, out, out);
			glTexCoord2f ((corners[j][0] + 1) / 2, 1 - (corners[j][1] + 1) / 2);
			glVertex3fv (out);
		}
		glEnd ();
	}
}

/*
The sky behind everything, if any of it's in sight; then only how far off
the surfaces that show it are, so what's past them isn't drawn over it.
*/
static void DrawSky (void)
{
	const q3surface_t	*s;
	GLint	depthfunc;
	int		i, any = -1, leafs = scene->numsurfaces;

	for (i=0 ; i<leafs ; i++)
		if (seen[i] == frame && scene->shaders[scene->surfaces[i].shader].sky)
		{
			any = scene->surfaces[i].shader;
			break;
		}
	if (any < 0)
		return;
	GLSL_Disable ();
	GL_DisableMultitexture ();
	currenttexture = -1;
	glPushAttrib (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_CURRENT_BIT | GL_TEXTURE_BIT);
	glGetIntegerv (GL_DEPTH_FUNC, &depthfunc);
	glEnable (GL_TEXTURE_2D);
	glTexEnvi (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_CULL_FACE);
	glDepthMask (0);
	if (shaders[any].farbox[0] || shaders[any].farbox[4])
		DrawFarBox (&shaders[any]);
	else
	{	// what no cloud covers
		glDisable (GL_TEXTURE_2D);
		glColor4f (0, 0, 0, 1);
		glMatrixMode (GL_PROJECTION);
		glPushMatrix ();
		glLoadIdentity ();
		glMatrixMode (GL_MODELVIEW);
		glPushMatrix ();
		glLoadIdentity ();
		glRectf (-1, -1, 1, 1);
		glPopMatrix ();
		glMatrixMode (GL_PROJECTION);
		glPopMatrix ();
		glMatrixMode (GL_MODELVIEW);
		glEnable (GL_TEXTURE_2D);
	}
	DrawClouds (&scene->shaders[any], &shaders[any], depthfunc);

	glDisable (GL_TEXTURE_2D);
	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (depthfunc);
	glDepthMask (1);
	glColorMask (0, 0, 0, 0);
	glPushClientAttrib (GL_CLIENT_VERTEX_ARRAY_BIT);
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisableClientState (GL_NORMAL_ARRAY);
	glEnableClientState (GL_VERTEX_ARRAY);
	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
	glVertexPointer (3, GL_FLOAT, sizeof(q3vert_t), (void *)0);
	for (i=0, s=scene->surfaces ; i<scene->numsurfaces ; i++, s++)
		if (seen[i] == frame && scene->shaders[s->shader].sky)
			glDrawElements (GL_TRIANGLES, s->numindexes, GL_UNSIGNED_INT, (void *)(s->firstindex * sizeof(unsigned)));
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	glPopClientAttrib ();
	glColorMask (1, 1, 1, 1);
	glPopAttrib ();
	currenttexture = -1;
}

/*
==============================================================================

A FRAME

==============================================================================
*/

// The leafs in sight, as R_RecursiveWorldNode goes through them
static void Look (mnode_t *node)
{
	const q3surface_t	*s;
	mleaf_t	*leaf;
	int		i, k, *list;

	for ( ; ; )
	{
		if (node->contents == CONTENTS_SOLID || node->visframe != r_visframecount
			|| R_CullBox (node->minmaxs, node->minmaxs + 3))
			return;
		if (node->contents < 0)
			break;
		Look (node->children[0]);
		node = node->children[1];
	}
	leaf = (mleaf_t *)node;
	if (leaf->efrags)
		R_StoreEfrags (&leaf->efrags);
	i = leaf - world->leafs;
	if (i >= scene->numleafs + 1)
		return;
	list = scene->leafsurfaces + scene->leafs[i][0];
	for (i=scene->leafs[i][1] ; i>0 ; i--, list++)
	{
		k = *list;
		if (seen[k] == frame)
			continue;
		s = &scene->surfaces[k];
		if (!shaders[s->shader].bends && R_CullBox ((float *)s->mins, (float *)s->maxs))
			continue;
		seen[k] = frame;
	}
}

qboolean R_Quake3World (void)
{
	return scene && cl.worldmodel == world;
}

// Liquids that gl_liquid.c draws instead, after all else, as Quake's own
static qboolean Enhanced (int surface)
{
	extern cvar_t	r_liquids;

	return scene->surfaces[surface].face >= 0 && ENHANCED (r_liquids) && !r_portalview;
}

void R_Quake3DrawWorld (void)
{
	extern msurface_t	*waterchain;
	msurface_t	*face;
	int		i;

	frame++;
	Look (world->nodes);
	DrawSky ();
	for (i=numdrawn=0 ; i<scene->numsurfaces ; i++)
		if (seen[i] == frame && Enhanced (i))
		{
			if (watermaterials[scene->surfaces[i].face].page)
				R_Quake3BakeShow (&i, 1);
			face = world->surfaces + scene->surfaces[i].face;
			face->texturechain = waterchain;
			waterchain = face;
		}
		else if (seen[i] == frame && !scene->shaders[scene->surfaces[i].shader].sky && !Later (i))
			drawn[numdrawn++] = i;
	DrawSurfaces (NULL, true);
	R_DrawSheets (0);
}

// Which of the map's own models an entity is, 0 for none
static int Mover (const entity_t *e)
{
	int		n = e->model && e->model->name[0] == '*' ? atoi (e->model->name + 1) : 0;

	return e->model && e->model->quake3 == scene && n > 0 && n < scene->nummodels ? n : 0;
}

static void DrawMover (entity_t *e, qboolean later)
{
	int		i, n = Mover (e), first;

	if (!n)
		return;
	first = scene->models[n][0];
	for (i=numdrawn=0 ; i<scene->models[n][1] ; i++)
		if (scene->surfaces[first + i].numindexes && Later (first + i) == later)
			drawn[numdrawn++] = first + i;
	if (!numdrawn)
		return;
	glPushMatrix ();
	e->angles[0] = -e->angles[0];		// as R_DrawBrushModel turns them
	R_RotateForEntity (e);
	e->angles[0] = -e->angles[0];
	DrawSurfaces (e, !later);
	if (!later)
		R_DrawSheets (n);
	glPopMatrix ();
}

void R_Quake3DrawMover (entity_t *e)
{
	if (R_Quake3World ())
		DrawMover (e, false);
}

// What's seen through, the map's and the movers', once all that's solid is there
void R_Quake3DrawLater (void)
{
	int		i;

	if (!R_Quake3World ())
		return;
	for (i=numdrawn=0 ; i<scene->numsurfaces ; i++)
		if (seen[i] == frame && !scene->shaders[scene->surfaces[i].shader].sky && Later (i) && !Enhanced (i))
			drawn[numdrawn++] = i;
	DrawSurfaces (NULL, false);
	for (i=0 ; i<cl_numvisedicts && r_drawentities.value ; i++)
		if (cl_visedicts[i]->model->type == mod_brush)
			DrawMover (cl_visedicts[i], true);
}

/*
==============================================================================

SHADOWS

What light can't get through, into a light's cube (gl_shadow.c): the shader
that keeps the distances is in use, and only wants corners, and a picture
where that has holes.

==============================================================================
*/

// the stage whose picture has the holes, -1 for none
static int Holes (const q3shader_t *s, const drawshader_t *d)
{
	int		i;

	for (i=0 ; i<s->numstages ; i++)
		if (s->stages[i].alphatest != Q3ALPHA_ANY && s->stages[i].alphatest != Q3ALPHA_LT128
			&& s->stages[i].map == Q3MAP_IMAGE && s->stages[i].tcgen == Q3TC_BASE)
			return i;
	return -1;
}

// for light bouncing (gl_bouncemap.c)
qboolean R_Quake3Painted (int shader)
{
	return shaders[shader].paint >= 0;
}

int R_Quake3Stops (int shader, vec3_t color)
{
	const q3shader_t	*s = &scene->shaders[shader];
	const drawshader_t	*d = &shaders[shader];
	int		i;

	VectorCopy (vec3_origin, color);
	if (s->sky)
		return -1;
	if (s->nodraw || s->sort >= Q3SORT_DECAL || Holes (s, d) >= 0)
		return 0;
	for (i=0 ; i<mapspics.num && d->paint >= 0 ; i++)
		if (mapspics.list[i].texture && mapspics.list[i].texture == d->stages[d->paint].frames[0])
		{
			VectorCopy (mapspics.list[i].mean, color);
		}
	return 1;
}

#define	LAMP_GLASS		16

static void CastSurfaces (int first, int count, const float *origin, float radius)
{
	const q3surface_t	*f;
	const q3shader_t	*s;
	int			i, j, num = 0, stage;

	qglBindBuffer (GL_ARRAY_BUFFER, buffers[0]);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
	glPushClientAttrib (GL_CLIENT_VERTEX_ARRAY_BIT);
	glEnableClientState (GL_VERTEX_ARRAY);
	glVertexPointer (3, GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, xyz));
	glTexCoordPointer (2, GL_FLOAT, sizeof(q3vert_t), (void *)offsetof (q3vert_t, st));
	for (i=first ; i<first+count ; i++)
	{
		f = &scene->surfaces[i];
		s = &scene->shaders[f->shader];
		if (!f->numindexes || s->sky || s->nodraw || s->sort >= Q3SORT_DECAL)
			continue;
		if (origin)
		{
			for (j=0 ; j<3 && origin[j] + radius > f->mins[j] && origin[j] - radius < f->maxs[j] ; j++)
				;
			if (j < 3)
				continue;
			// a lamp's own glass doesn't shade it
			for (j=0 ; j<3 && s->light > 0 && origin[j] + LAMP_GLASS > f->mins[j] && origin[j] - LAMP_GLASS < f->maxs[j] ; j++)
				;
			if (j == 3)
				continue;
		}
		stage = Holes (s, &shaders[f->shader]);
		if (stage < 0)
		{	// all at once, after
			counts[num] = f->numindexes;
			offsets[num++] = (void *)(f->firstindex * sizeof(unsigned));
			continue;
		}
		glEnableClientState (GL_TEXTURE_COORD_ARRAY);
		GLSL_BindShadowMask (StagePicture (&s->stages[stage], &shaders[f->shader].stages[stage], -1));
		GLSL_SetShadowCutout (true, 1);
		glDrawElements (GL_TRIANGLES, f->numindexes, GL_UNSIGNED_INT, (void *)(f->firstindex * sizeof(unsigned)));
		GLSL_SetShadowCutout (false, 1);
		glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	}
	if (num && qglMultiDrawElements)
		qglMultiDrawElements (GL_TRIANGLES, counts, GL_UNSIGNED_INT, (const void *const *)offsets, num);
	else
		for (i=0 ; i<num ; i++)
			glDrawElements (GL_TRIANGLES, counts[i], GL_UNSIGNED_INT, offsets[i]);
	glPopClientAttrib ();
	qglBindBuffer (GL_ARRAY_BUFFER, 0);
	qglBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

void R_Quake3CastWorld (vec3_t origin, float radius)
{
	if (R_Quake3World () && scene->nummodels)
		CastSurfaces (scene->models[0][0], scene->models[0][1], origin, radius);
}

// The way to the map's sun, and its sky's color as light adds up; false if it has none
qboolean R_Quake3SkyAndSun (vec3_t sundir, vec3_t skycolor)
{
	const maplight_t	*light = &cl.worldmodel->light;
	const q3shader_t	*s;
	int			i, j, k;

	if (!R_Quake3World () || !(light->sun[0] > 0 || light->sun[1] > 0 || light->sun[2] > 0))
		return false;
	VectorCopy (light->sundir, sundir);
	VectorCopy (vec3_origin, skycolor);
	for (i=0 ; i<scene->numsurfaces ; i++)
	{
		s = &scene->shaders[scene->surfaces[i].shader];
		if (!s->sky || !scene->surfaces[i].numindexes)
			continue;
		for (j=0 ; j<mapspics.num ; j++)
			for (k=0 ; k<s->numstages ; k++)
				if (mapspics.list[j].texture && mapspics.list[j].texture == shaders[scene->surfaces[i].shader].stages[k].frames[0]
					&& mapspics.list[j].mean[0] + mapspics.list[j].mean[1] + mapspics.list[j].mean[2] > skycolor[0] + skycolor[1] + skycolor[2])
					VectorCopy (mapspics.list[j].mean, skycolor);
		break;
	}
	return true;
}

qboolean R_Quake3LiquidColor (const vec3_t p, vec3_t color)
{
	const q3liquid_t	*q;
	q3liquidlook_t	look;
	int			i, j;

	if (!R_Quake3World ())
		return false;
	for (i=0, q=scene->liquids ; i<scene->numliquids ; i++, q++)
	{
		for (j=0 ; j<q->numplanes && DotProduct (p, q->planes[j]) <= q->planes[j][3] ; j++)
			;
		if (j < q->numplanes || !shaders[q->shader].ready)
			continue;
		LiquidLook (q->shader, &look, &j);
		VectorCopy (look.murk, color);
		return j >= 0;
	}
	return false;
}

qboolean R_Quake3Solid (int surface)
{
	const q3surface_t	*s = &scene->surfaces[surface];

	return s->numindexes && !scene->shaders[s->shader].sky && scene->shaders[s->shader].numstages && !Later (surface);
}

void R_Quake3SkyLeafs (byte *leafs)
{
	int		i, j;

	if (!cl.worldmodel->quake3)
		return;
	for (i=1 ; i<=cl.worldmodel->numleafs && i<=cl.worldmodel->quake3->numleafs ; i++)
		for (j=0 ; j<cl.worldmodel->quake3->leafs[i][1] && !leafs[i] ; j++)
			leafs[i] = cl.worldmodel->quake3->shaders[cl.worldmodel->quake3->surfaces[
				cl.worldmodel->quake3->leafsurfaces[cl.worldmodel->quake3->leafs[i][0] + j]].shader].sky != 0;
}

void R_Quake3CastMover (entity_t *e)
{
	int		n = R_Quake3World () ? Mover (e) : 0;

	if (!n)
		return;
	glPushMatrix ();
	e->angles[0] = -e->angles[0];		// as R_DrawBrushModel turns them
	R_RotateForEntity (e);
	e->angles[0] = -e->angles[0];
	CastSurfaces (scene->models[n][0], scene->models[n][1], NULL, 0);
	glPopMatrix ();
}

/*
==============================================================================

MODELS' LIGHT

==============================================================================
*/

// The light at a point, 128 being all of a model's own color as Quake has it, and the light's color
int R_Quake3Light (vec3_t p, vec3_t tint)
{
	float	ambient[3], directed[3], dir[3], mean = 0;
	int		i;

	R_Quake3BakeLight (p, 0, ambient, directed, dir);
	for (i=0 ; i<3 ; i++)
	{
		tint[i] = ambient[i] + directed[i] * 0.5f;
		mean += tint[i] / 3;
	}
	for (i=0 ; i<3 ; i++)
		tint[i] = mean > 0 ? tint[i] / mean : 1;
	return (int)(mean / 2);
}

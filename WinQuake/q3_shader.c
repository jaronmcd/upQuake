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
// q3_shader.c -- Quake III's shader scripts

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "q3_shader.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct
{
	const char	*at;
	char		word[256];
} text_t;

/*
==============================================================================

WORDS

==============================================================================
*/

// The next word, "" at the end.  Within a line, "" at its end too.
static const char *Word (text_t *t, int inline_)
{
	const char	*p = t->at;
	int			n = 0;

	t->word[0] = 0;
	for ( ; ; )
	{
		while (*p && (unsigned char)*p <= ' ')
		{
			if (*p == '\n' && inline_)
			{
				t->at = p;
				return t->word;
			}
			p++;
		}
		if (p[0] == '/' && p[1] == '/')
		{
			while (*p && *p != '\n')
				p++;
			continue;
		}
		if (p[0] == '/' && p[1] == '*')
		{
			for (p+=2 ; *p && !(p[0] == '*' && p[1] == '/') ; p++)
				;
			if (*p)
				p += 2;
			continue;
		}
		break;
	}
	if (*p == '"')
	{
		for (p++ ; *p && *p != '"' ; p++)
			if (n < (int)sizeof(t->word) - 1)
				t->word[n++] = *p;
		if (*p)
			p++;
	}
	else
		for ( ; (unsigned char)*p > ' ' ; p++)
		{
			if (p[0] == '/' && (p[1] == '/' || p[1] == '*'))
				break;
			if (n < (int)sizeof(t->word) - 1)
				t->word[n++] = *p;
		}
	t->word[n] = 0;
	t->at = p;
	return t->word;
}

static int Same (const char *a, const char *b)
{
	while (*a && tolower ((unsigned char)*a) == tolower ((unsigned char)*b))
	{
		a++;
		b++;
	}
	return !*a && !*b;
}

static void RestOfLine (text_t *t)
{
	while (Word (t, 1)[0])
		;
}

// from after a { to after its }
static void SkipBraces (text_t *t)
{
	int		depth = 1;

	while (depth && Word (t, 0)[0])
		depth += Same (t->word, "{") ? 1 : Same (t->word, "}") ? -1 : 0;
}

static float Number (text_t *t)
{
	float	f = atof (Word (t, 1));

	return f > -1e6f && f < 1e6f ? f : 0;
}

// (0 1 0), whose brackets are words
static void Triple (text_t *t, float out[3])
{
	int		i;

	if (!Same (Word (t, 1), "("))
		return;
	for (i=0 ; i<3 ; i++)
		out[i] = Number (t);
	Word (t, 1);
}

// Names in scripts end in .tga or nothing, whichever kind of file there is
static void Name (char out[Q3_NAME], const char *in)
{
	const char	*dot = strrchr (in, '.'), *slash = strrchr (in, '/');
	int			i, n = dot && (!slash || dot > slash) ? (int)(dot - in) : (int)strlen (in);

	if (n > Q3_NAME - 1)
		n = Q3_NAME - 1;
	for (i=0 ; i<n ; i++)
		out[i] = in[i] == '\\' ? '/' : in[i];
	out[n] = 0;
}

static void Undone (q3shader_t *s, const char *what, const char *which)
{
	if (!s->undone[0])
		snprintf (s->undone, sizeof(s->undone), "%.24s%s%.32s", what, which[0] ? " " : "", which);
}

/*
==============================================================================

STAGES

==============================================================================
*/

static const struct {const char *name; int value;} funcs[] = {{"sin", Q3F_SIN}, {"square", Q3F_SQUARE},
	{"triangle", Q3F_TRIANGLE}, {"sawtooth", Q3F_SAWTOOTH}, {"inversesawtooth", Q3F_INVERSESAWTOOTH}, {"noise", Q3F_NOISE}, {NULL, 0}},
	blends[] = {{"GL_ONE", Q3B_ONE}, {"GL_ZERO", Q3B_ZERO}, {"GL_DST_COLOR", Q3B_DST_COLOR},
	{"GL_ONE_MINUS_DST_COLOR", Q3B_ONE_MINUS_DST_COLOR}, {"GL_SRC_COLOR", Q3B_SRC_COLOR},
	{"GL_ONE_MINUS_SRC_COLOR", Q3B_ONE_MINUS_SRC_COLOR}, {"GL_SRC_ALPHA", Q3B_SRC_ALPHA},
	{"GL_ONE_MINUS_SRC_ALPHA", Q3B_ONE_MINUS_SRC_ALPHA}, {"GL_DST_ALPHA", Q3B_DST_ALPHA},
	{"GL_ONE_MINUS_DST_ALPHA", Q3B_ONE_MINUS_DST_ALPHA}, {"GL_SRC_ALPHA_SATURATE", Q3B_SRC_ALPHA_SATURATE}, {NULL, 0}};

static int Blend (q3shader_t *s, const char *name)
{
	int		i;

	for (i=0 ; blends[i].name ; i++)
		if (Same (blends[i].name, name))
			return blends[i].value;
	Undone (s, "blendFunc", name);
	return Q3B_ONE;
}

static void Wave (q3shader_t *s, text_t *t, q3wave_t *w, int named)
{
	int		i;

	w->func = Q3F_SIN;
	if (named)
	{
		Word (t, 1);
		for (i=0 ; funcs[i].name && !Same (funcs[i].name, t->word) ; i++)
			;
		if (funcs[i].name)
			w->func = funcs[i].value;
		else
			Undone (s, "wave", t->word);
	}
	w->base = Number (t);
	w->amplitude = Number (t);
	w->phase = Number (t);
	w->frequency = Number (t);
}

static void TcMod (q3shader_t *s, q3stage_t *g, text_t *t)
{
	static const struct {const char *name; q3tcmod_t type; int numbers;} mods[] = {{"scroll", Q3TM_SCROLL, 2},
		{"scale", Q3TM_SCALE, 2}, {"rotate", Q3TM_ROTATE, 1}, {"stretch", Q3TM_STRETCH, 0}, {"turb", Q3TM_TURB, 0},
		{"transform", Q3TM_TRANSFORM, 6}, {NULL, 0, 0}};
	q3tcmods_t	*m = &g->tcmods[g->numtcmods];
	int			i, j;

	Word (t, 1);
	for (i=0 ; mods[i].name && !Same (mods[i].name, t->word) ; i++)
		;
	if (!mods[i].name || g->numtcmods == Q3_TCMODS)
	{
		Undone (s, "tcMod", t->word);
		return;
	}
	m->type = mods[i].type;
	for (j=0 ; j<mods[i].numbers ; j++)
		m->v[j] = Number (t);
	if (m->type == Q3TM_STRETCH)
		Wave (s, t, &m->wave, 1);
	else if (m->type == Q3TM_TURB)
	{	// its wave can be named: always a sine
		text_t	ahead = *t;
		char	c = Word (&ahead, 1)[0];

		if (isalpha ((unsigned char)c))
			*t = ahead;
		Wave (s, t, &m->wave, 0);
	}
	g->numtcmods++;
}

static void RgbGen (q3shader_t *s, q3stage_t *g, text_t *t)
{
	Word (t, 1);
	if (Same (t->word, "identity") || Same (t->word, "identityLighting"))
		g->rgbgen = Q3RGB_IDENTITY;
	else if (Same (t->word, "vertex") || Same (t->word, "exactVertex"))
	{
		g->rgbgen = Q3RGB_VERTEX;
		if (g->alphagen == Q3A_IDENTITY)
			g->alphagen = Q3A_VERTEX;
	}
	else if (Same (t->word, "oneMinusVertex"))
		g->rgbgen = Q3RGB_ONE_MINUS_VERTEX;
	else if (Same (t->word, "wave"))
	{
		g->rgbgen = Q3RGB_WAVE;
		Wave (s, t, &g->rgbwave, 1);
	}
	else if (Same (t->word, "const"))
	{
		g->rgbgen = Q3RGB_CONST;
		Triple (t, g->color);
	}
	else
	{	// for models, and done for those (gl_q3model.c): on a map it's the corners' own
		Undone (s, "rgbGen", t->word);
		g->rgbgen = Same (t->word, "lightingDiffuse") ? Q3RGB_LIGHTING : Same (t->word, "entity") ? Q3RGB_ENTITY
			: Same (t->word, "oneMinusEntity") ? Q3RGB_ONE_MINUS_ENTITY : Q3RGB_VERTEX;
	}
}

static void AlphaGen (q3shader_t *s, q3stage_t *g, text_t *t)
{
	Word (t, 1);
	if (Same (t->word, "identity"))
		g->alphagen = Q3A_IDENTITY;
	else if (Same (t->word, "vertex"))
		g->alphagen = Q3A_VERTEX;
	else if (Same (t->word, "oneMinusVertex"))
		g->alphagen = Q3A_ONE_MINUS_VERTEX;
	else if (Same (t->word, "lightingSpecular"))
		g->alphagen = Q3A_SPECULAR;
	else if (Same (t->word, "wave"))
	{
		g->alphagen = Q3A_WAVE;
		Wave (s, t, &g->alphawave, 1);
	}
	else if (Same (t->word, "const"))
	{
		g->alphagen = Q3A_CONST;
		g->alpha = Number (t);
	}
	else if (Same (t->word, "portal"))
	{
		g->alphagen = Q3A_PORTAL;
		g->alpha = Number (t);
		if (!(g->alpha > 0))
			g->alpha = Q3_PORTALRANGE;
	}
	else
	{
		Undone (s, "alphaGen", t->word);
		if (Same (t->word, "entity"))
			g->alphagen = Q3A_ENTITY;
		else if (Same (t->word, "oneMinusEntity"))
			g->alphagen = Q3A_ONE_MINUS_ENTITY;
	}
}

static void TcGen (q3shader_t *s, q3stage_t *g, text_t *t)
{
	Word (t, 1);
	if (Same (t->word, "environment"))
		g->tcgen = Q3TC_ENVIRONMENT;
	else if (Same (t->word, "lightmap"))
		g->tcgen = Q3TC_LIGHTMAP;
	else if (Same (t->word, "texture") || Same (t->word, "base"))
		g->tcgen = Q3TC_BASE;
	else if (Same (t->word, "vector"))
	{
		g->tcgen = Q3TC_VECTOR;
		Triple (t, g->vectors[0]);
		Triple (t, g->vectors[1]);
	}
	else
		Undone (s, "tcGen", t->word);
}

// from after its {
static void Stage (q3shader_t *s, q3stage_t *g, text_t *t)
{
	int		wrote = 0;

	memset (g, 0, sizeof(*g));
	g->alpha = 1;
	while (Word (t, 0)[0] && !Same (t->word, "}"))
	{
		if (Same (t->word, "map") || Same (t->word, "clampMap"))
		{
			g->clamp = tolower ((unsigned char)t->word[0]) == 'c';
			Word (t, 1);
			if (Same (t->word, "$lightmap"))
			{
				g->map = Q3MAP_LIGHTMAP;
				if (g->tcgen == Q3TC_BASE)
					g->tcgen = Q3TC_LIGHTMAP;
			}
			else if (Same (t->word, "$whiteimage") || Same (t->word, "*white"))
				g->map = Q3MAP_WHITE;
			else
			{
				g->map = Q3MAP_IMAGE;
				Name (g->frames[0], t->word);
				g->numframes = 1;
			}
		}
		else if (Same (t->word, "animMap"))
		{
			g->fps = Number (t);
			g->numframes = 0;
			while (Word (t, 1)[0])
				if (g->numframes < Q3_FRAMES)
					Name (g->frames[g->numframes++], t->word);
		}
		else if (Same (t->word, "blendFunc"))
		{
			g->blends = 1;
			Word (t, 1);
			if (Same (t->word, "add"))
				g->src = g->dst = Q3B_ONE;
			else if (Same (t->word, "filter"))
			{
				g->src = Q3B_DST_COLOR;
				g->dst = Q3B_ZERO;
			}
			else if (Same (t->word, "blend"))
			{
				g->src = Q3B_SRC_ALPHA;
				g->dst = Q3B_ONE_MINUS_SRC_ALPHA;
			}
			else
			{
				g->src = Blend (s, t->word);
				g->dst = Blend (s, Word (t, 1));
			}
			if (g->src == Q3B_ONE && g->dst == Q3B_ZERO)
				g->blends = 0;
		}
		else if (Same (t->word, "alphaFunc"))
		{
			Word (t, 1);
			if (Same (t->word, "GT0"))
				g->alphatest = Q3ALPHA_GT0;
			else if (Same (t->word, "LT128"))
				g->alphatest = Q3ALPHA_LT128;
			else if (Same (t->word, "GE128"))
				g->alphatest = Q3ALPHA_GE128;
			else
				Undone (s, "alphaFunc", t->word);
		}
		else if (Same (t->word, "depthFunc"))
			g->depthequal = Same (Word (t, 1), "equal");
		else if (Same (t->word, "depthWrite"))
			wrote = 1;
		else if (Same (t->word, "rgbGen"))
			RgbGen (s, g, t);
		else if (Same (t->word, "alphaGen"))
			AlphaGen (s, g, t);
		else if (Same (t->word, "tcGen") || Same (t->word, "texGen"))
			TcGen (s, g, t);
		else if (Same (t->word, "tcMod"))
			TcMod (s, g, t);
		else if (!Same (t->word, "detail"))
			Undone (s, "stage's", t->word);		// videoMap, and what other engines added
		RestOfLine (t);
	}
	g->depthwrite = wrote || !g->blends;
	if (g->map == Q3MAP_IMAGE && !g->numframes)
		g->map = Q3MAP_WHITE;		// and nothing to show: it's been said
}

/*
==============================================================================

SHADERS

==============================================================================
*/

static void Deform (q3shader_t *s, text_t *t)
{
	q3deforms_t	*d = &s->deforms[s->numdeforms];
	int			i;

	Word (t, 1);
	if (s->numdeforms == Q3_DEFORMS)
	{
		Undone (s, "deformVertexes", t->word);
		return;
	}
	if (Same (t->word, "autosprite"))
		d->type = Q3D_AUTOSPRITE;
	else if (Same (t->word, "autosprite2"))
		d->type = Q3D_AUTOSPRITE2;
	else if (Same (t->word, "wave"))
	{
		d->type = Q3D_WAVE;
		d->spread = Number (t);
		d->spread = d->spread ? 1 / d->spread : 0;
		Wave (s, t, &d->wave, 1);
	}
	else if (Same (t->word, "bulge"))
	{
		d->type = Q3D_BULGE;
		for (i=0 ; i<3 ; i++)
			d->bulge[i] = Number (t);
	}
	else if (Same (t->word, "move"))
	{
		d->type = Q3D_MOVE;
		for (i=0 ; i<3 ; i++)
			d->move[i] = Number (t);
		Wave (s, t, &d->wave, 1);
	}
	else
	{
		Undone (s, "deformVertexes", t->word);
		return;
	}
	s->numdeforms++;
}

static void Sort (q3shader_t *s, text_t *t)
{
	static const struct {const char *name; float sort;} sorts[] = {{"portal", Q3SORT_PORTAL}, {"sky", 2}, {"opaque", Q3SORT_OPAQUE},
		{"decal", Q3SORT_DECAL}, {"seeThrough", Q3SORT_SEETHROUGH}, {"banner", 6}, {"additive", 10}, {"nearest", 16},
		{"underwater", 8}, {NULL, 0}};
	int		i;

	Word (t, 1);
	for (i=0 ; sorts[i].name && !Same (sorts[i].name, t->word) ; i++)
		;
	s->sort = sorts[i].name ? sorts[i].sort : atof (t->word);
}

static void SurfaceParm (q3shader_t *s, text_t *t)
{
	Word (t, 1);
	if (Same (t->word, "nodraw"))
		s->nodraw = 1;
	else if (Same (t->word, "sky"))
		s->sky = 1;
}

// What's left once it's all been read
static void Finish (q3shader_t *s)
{
	int		i;

	if (!s->numstages && !s->sky)
		s->nodraw = 1;
	if (!s->sort)
	{
		s->sort = s->offset ? Q3SORT_DECAL : Q3SORT_OPAQUE;
		if (s->numstages && s->stages[0].blends)
			s->sort = s->stages[0].depthwrite ? Q3SORT_SEETHROUGH : Q3SORT_BLEND;
	}
	for (i=0 ; i<s->numstages ; i++)
		if (s->stages[i].map == Q3MAP_LIGHTMAP && s->stages[i].tcgen == Q3TC_BASE)
			s->stages[i].tcgen = Q3TC_LIGHTMAP;
}

// a sky's sun: its color, how strong, and where, in degrees round and up
static void Sun (q3shader_t *s, text_t *t)
{
	float	color[3], most = 0, strong, round, up;
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		color[i] = Number (t);
		most += color[i] * color[i];
	}
	most = sqrtf (most);
	strong = Number (t);
	round = Number (t) * (float)M_PI / 180;
	up = Number (t) * (float)M_PI / 180;
	if (!(most > 0) || !(strong > 0) || !isfinite (most * strong) || !isfinite (round) || !isfinite (up))
		return;
	for (i=0 ; i<3 ; i++)
		s->sun[i] = color[i] > 0 ? color[i] / most * strong : 0;
	s->sundir[0] = cosf (round) * cosf (up);
	s->sundir[1] = sinf (round) * cosf (up);
	s->sundir[2] = sinf (up);
}

static void Body (q3shader_t *s, text_t *t)
{
	q3stage_t	extra;

	while (Word (t, 0)[0] && !Same (t->word, "}"))
	{
		if (Same (t->word, "{"))
		{
			if (s->numstages < Q3_STAGES)
				Stage (s, &s->stages[s->numstages++], t);
			else
			{
				Undone (s, "more than eight stages", "");
				Stage (s, &extra, t);
			}
			continue;
		}
		if (Same (t->word, "surfaceparm"))
			SurfaceParm (s, t);
		else if (Same (t->word, "skyParms"))
		{
			s->sky = 1;
			Word (t, 1);
			if (!Same (t->word, "-") && !Same (t->word, "full") && !Same (t->word, "half"))		// words for what no longer is
				Name (s->farbox, t->word);
			s->cloudheight = Number (t);
			if (s->cloudheight <= 0)
				s->cloudheight = 512;
		}
		else if (Same (t->word, "cull"))
		{
			Word (t, 1);
			if (Same (t->word, "none") || Same (t->word, "disable") || Same (t->word, "twosided"))
				s->cull = Q3CULL_NONE;
			else if (Same (t->word, "back") || Same (t->word, "backside") || Same (t->word, "backsided"))
				s->cull = Q3CULL_BACK;
		}
		else if (Same (t->word, "sort"))
			Sort (s, t);
		else if (Same (t->word, "deformVertexes"))
			Deform (s, t);
		else if (Same (t->word, "polygonOffset"))
			s->offset = 1;
		else if (Same (t->word, "noMipMaps"))
			s->nomipmaps = 1;
		else if (Same (t->word, "fogParms"))
		{
			Triple (t, s->fogcolor);
			s->fogopaque = Number (t);
			if (!(s->fogopaque > 0))
				s->fogopaque = 0;
		}
		else if (Same (t->word, "portal"))
		{
			s->portal = 1;
			s->sort = Q3SORT_PORTAL;
		}
		else if (Same (t->word, "q3map_surfacelight"))
		{
			s->light = Number (t);
			if (!(s->light > 0) || !isfinite (s->light))
				s->light = 0;
		}
		else if (Same (t->word, "q3map_lightimage") || (Same (t->word, "qer_editorimage") && !s->lightimage[0]))
		{
			Word (t, 1);
			Name (s->lightimage, t->word);
		}
		else if (Same (t->word, "q3map_sun"))
			Sun (s, t);
		// the rest is the compiler's, the editor's or about how much detail to keep
		RestOfLine (t);
	}
	Finish (s);
}

int Q3Shader_Find (const char *text, const char *name, q3shader_t *out)
{
	text_t	t;
	char	want[Q3_NAME], have[Q3_NAME];

	t.at = text;
	Name (want, name);
	while (Word (&t, 0)[0])
	{
		Name (have, t.word);
		if (!Same (Word (&t, 0), "{"))
			continue;		// not one: go on from here
		if (!Same (want, have))
		{
			SkipBraces (&t);
			continue;
		}
		memset (out, 0, sizeof(*out));
		snprintf (out->name, sizeof(out->name), "%s", want);
		out->scripted = 1;
		Body (out, &t);
		return 1;
	}
	return 0;
}

void Q3Shader_Plain (const char *name, int lightmapped, q3shader_t *out)
{
	q3stage_t	*g = out->stages;

	memset (out, 0, sizeof(*out));
	Name (out->name, name);
	if (lightmapped)
	{
		g->map = Q3MAP_LIGHTMAP;
		g->tcgen = Q3TC_LIGHTMAP;
		g->depthwrite = 1;
		g->alpha = 1;
		g++;
		g->blends = 1;
		g->src = Q3B_DST_COLOR;
		g->dst = Q3B_ZERO;
	}
	else
	{
		g->rgbgen = Q3RGB_VERTEX;
		g->depthwrite = 1;
	}
	g->alpha = 1;
	strcpy (g->frames[0], out->name);
	g->numframes = 1;
	out->numstages = (int)(g - out->stages) + 1;
	out->sort = Q3SORT_OPAQUE;
}

/*
==============================================================================

TIME

==============================================================================
*/

float Q3Shader_Wave (const q3wave_t *w, float time)
{
	float	at = w->phase + time * w->frequency, f = 0;

	if (w->func == Q3F_NOISE)
	{	// steps, as unlike each other as can be
		at = sinf (floorf (at * 10) * 12.9898f) * 43758.547f;
		return w->base + w->amplitude * ((at - floorf (at)) * 2 - 1);
	}
	at -= floorf (at);
	switch (w->func)
	{
	case Q3F_SIN:
		f = sinf (at * 2 * (float)M_PI);
		break;
	case Q3F_SQUARE:
		f = at < 0.5f ? 1 : -1;
		break;
	case Q3F_TRIANGLE:
		f = at < 0.25f ? at * 4 : at < 0.75f ? 2 - at * 4 : at * 4 - 4;
		break;
	case Q3F_SAWTOOTH:
		f = at;
		break;
	case Q3F_INVERSESAWTOOTH:
		f = 1 - at;
		break;
	default:
		break;
	}
	return w->base + w->amplitude * f;
}

void Q3Shader_Move (const q3stage_t *stage, float time, const float point[3], float st[2])
{
	const q3tcmods_t	*m;
	float	s, t, f, c;
	int		i;

	for (i=0, m=stage->tcmods ; i<stage->numtcmods ; i++, m++)
	{
		s = st[0];
		t = st[1];
		switch (m->type)
		{
		case Q3TM_SCROLL:
			f = m->v[0] * time;
			c = m->v[1] * time;
			st[0] = s + f - floorf (f);
			st[1] = t + c - floorf (c);
			break;
		case Q3TM_SCALE:
			st[0] = s * m->v[0];
			st[1] = t * m->v[1];
			break;
		case Q3TM_ROTATE:
			f = -m->v[0] * time * (float)M_PI / 180;
			c = cosf (f);
			f = sinf (f);
			st[0] = s * c - t * f + 0.5f - 0.5f * c + 0.5f * f;
			st[1] = s * f + t * c + 0.5f - 0.5f * f - 0.5f * c;
			break;
		case Q3TM_STRETCH:
			f = Q3Shader_Wave (&m->wave, time);
			f = fabsf (f) > 0.0001f ? 1 / f : 0;
			st[0] = (s - 0.5f) * f + 0.5f;
			st[1] = (t - 0.5f) * f + 0.5f;
			break;
		case Q3TM_TURB:
			f = m->wave.phase + time * m->wave.frequency;
			st[0] = s + sinf (((point[0] + point[2]) / 1024 + f) * 2 * (float)M_PI) * m->wave.amplitude;
			st[1] = t + sinf ((point[1] / 1024 + f) * 2 * (float)M_PI) * m->wave.amplitude;
			break;
		case Q3TM_TRANSFORM:
			st[0] = s * m->v[0] + t * m->v[2] + m->v[4];
			st[1] = s * m->v[1] + t * m->v[3] + m->v[5];
			break;
		}
	}
}

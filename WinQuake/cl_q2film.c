/*
Copyright (C) 1997-2001 Id Software, Inc.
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
// cl_q2film.c -- Quake II's films, shown in place of the game
//
// A list of them, as its game asks for them ("eou1_.cin", "victory.pcx"), and
// a command for when they've been seen.  A picture stays until a key's
// pressed, and any key ends a film.  The server and the world stand still
// meanwhile (host.c).

#include "quakedef.h"
#include "gameplay.h"
#include "q2_film.h"
#include "q2native.h"

static q2film_t		*film;
static byte			*still;				// or a picture, and its size
static int			stillwidth, stillheight;
static qboolean		showing;
static char			coming[256];		// those after it
static char			then[128];
static double		started;			// when its first frame was due
static double		since;
static GLuint		texture;
static unsigned		*rgba;
static int			texwidth, texheight;

static void Close (void)
{
	if (film && film->rate)
		S_FilmStop ();
	Q2Film_Close (film);
	film = NULL;
	free (still);
	still = NULL;
}

static void Upload (const byte *pixels, const byte *colors, int width, int height)
{
	int		i, x, y;

	if (texwidth < width || texheight < height || !rgba)
	{
		for (texwidth=1 ; texwidth<width ; texwidth*=2)
			;
		for (texheight=1 ; texheight<height ; texheight*=2)
			;
		free (rgba);
		rgba = malloc (texwidth * texheight * sizeof(*rgba));
		if (!rgba)
			Sys_Error ("Out of memory for a film");
		memset (rgba, 0, texwidth * texheight * sizeof(*rgba));
		if (!texture)
			texture = texture_extension_number++;
		GL_DisableMultitexture ();
		GL_Bind (texture);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, texwidth, texheight, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
		glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
		glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
	}
	for (i=y=0 ; y<height ; y++)
		for (x=0 ; x<width ; x++, i++)
		{
			byte	*out = (byte *)&rgba[i];

			out[0] = colors[pixels[i]*3];
			out[1] = colors[pixels[i]*3 + 1];
			out[2] = colors[pixels[i]*3 + 2];
			out[3] = 255;
		}
	GL_DisableMultitexture ();
	GL_Bind (texture);
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

static qboolean Frame (void)
{
	if (!Q2Film_Next (film))
		return false;
	if (film->samples)
		S_FilmSamples (film->sound, film->samples);
	return true;
}

// The next of them there is.  False when there are no more
static qboolean Next (void)
{
	char	name[MAX_QPATH], *plus;
	FILE	*f;
	int		length;

	Close ();
	while (coming[0])
	{
		plus = strchr (coming, '+');
		if (plus)
			*plus++ = 0;
		snprintf (name, sizeof(name), "%s", coming);
		if (plus)
			memmove (coming, plus, strlen (plus) + 1);
		else
			coming[0] = 0;
		started = since = realtime;
		if (strstr (name, ".pcx"))
		{
			still = Quake2_LoadPicture (va ("q2:pics/%s", name), &stillwidth, &stillheight);
			if (!still || !Quake2_Colors () || stillwidth > Q2FILM_MAXSIDE || stillheight > Q2FILM_MAXSIDE)
			{
				Close ();
				continue;
			}
			Upload (still, Quake2_Colors (), stillwidth, stillheight);
			return true;
		}
		f = Quake2_OpenFile (va ("video/%s", name), &length);
		film = f ? Q2Film_Open (f, length) : NULL;
		if (!film)
		{
			Con_DPrintf ("%s can't be shown\n", name);
			continue;
		}
		if (film->rate)
			S_FilmStart (film->rate);
		if (Frame ())
		{
			Upload (film->pixels, film->palette, film->width, film->height);
			return true;
		}
		Close ();
	}
	return false;
}

static void Finish (void)
{
	char	command[sizeof(then)];

	strcpy (command, then);
	CL_FilmStop ();
	if (command[0])
		Cbuf_InsertText (va ("%s\n", command));	// ahead of what's left of a script that waits for it
}

void CL_FilmStart (const char *names, const char *command)
{
	CL_FilmStop ();
	snprintf (coming, sizeof(coming), "%s", names);
	snprintf (then, sizeof(then), "%s", command);
	if (cls.state == ca_dedicated || !Next ())
	{
		Finish ();
		return;
	}
	showing = true;
	S_StopAllSounds (true);
	CDAudio_Stop ();
	Key_ClearStates ();
	key_dest = key_game;
	SCR_EndLoadingPlaque ();
}

void CL_FilmStop (void)
{
	Close ();
	showing = false;
	coming[0] = then[0] = 0;
}

qboolean CL_FilmShowing (void)
{
	return showing;
}

// Keys are all its own, but one held down since before it doesn't end it
qboolean CL_FilmKey (void)
{
	if (!showing)
		return false;
	if (realtime - since > 0.5 && !Next ())
		Finish ();
	return true;
}

void CL_FilmFrame (void)
{
	int			due, read = 0;

	if (!film)
		return;
	if (realtime - started > (film->frame + Q2FILM_RATE/2) / (double)Q2FILM_RATE)
		started = realtime - film->frame / (double)Q2FILM_RATE;		// held up: it goes on from where it was
	due = (int)((realtime - started) * Q2FILM_RATE) + 1;
	for ( ; film->frame < due ; read++)
		if (!Frame ())
		{
			if (!Next ())
				Finish ();
			return;
		}
	if (read)
		Upload (film->pixels, film->palette, film->width, film->height);
}

void CL_FilmDraw (void)
{
	int		width = film ? film->width : stillwidth, height = film ? film->height : stillheight;
	float	wide, high, x, y;

	glDisable (GL_BLEND);
	glDisable (GL_ALPHA_TEST);
	glDisable (GL_TEXTURE_2D);
	glColor3f (0, 0, 0);
	glBegin (GL_QUADS);
	glVertex2f (0, 0);
	glVertex2f (vid.width, 0);
	glVertex2f (vid.width, vid.height);
	glVertex2f (0, vid.height);
	glEnd ();
	glEnable (GL_TEXTURE_2D);
	glColor4f (1, 1, 1, 1);
	if (film || still)
	{	// all of it, four by three, however the 2D's own pixels are stretched
		wide = vid.width;
		high = vid.height;
		if (glwidth * 3 > glheight * 4)
			wide *= glheight * 4.0f / (glwidth * 3.0f);
		else
			high *= glwidth * 3.0f / (glheight * 4.0f);
		x = (vid.width - wide) / 2;
		y = (vid.height - high) / 2;
		GL_Bind (texture);
		glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
		glBegin (GL_QUADS);
		glTexCoord2f (0, 0);
		glVertex2f (x, y);
		glTexCoord2f ((width - 0.5f) / texwidth, 0);
		glVertex2f (x + wide, y);
		glTexCoord2f ((width - 0.5f) / texwidth, (height - 0.5f) / texheight);
		glVertex2f (x + wide, y + high);
		glTexCoord2f (0, (height - 0.5f) / texheight);
		glVertex2f (x, y + high);
		glEnd ();
	}
	glEnable (GL_ALPHA_TEST);
}

// film <name>: one of Quake II's.  Alone, passes over the one that's on
static void Film_f (void)
{
	char	name[MAX_QPATH];

	if (Cmd_Argc () == 1 && showing)
	{
		if (!Next ())
			Finish ();
		return;
	}
	if (Cmd_Argc () != 2 || strpbrk (Cmd_Argv (1), "/\\:+") || strlen (Cmd_Argv (1)) > sizeof(name) - 5)
	{
		Con_Printf ("film <name>: shows one of Quake II's films, such as ntro. Alone, it passes over the one that's on\n");
		return;
	}
	Host_FindGames ();
	snprintf (name, sizeof(name), "%s%s", Cmd_Argv (1), strchr (Cmd_Argv (1), '.') ? "" : ".cin");
	CL_FilmStart (name, "");
	if (!showing)
		Con_Printf ("There's no film %s in Quake II's video folder that can be shown\n", name);
}

void CL_FilmInit (void)
{
	Cmd_AddCommand ("film", Film_f);
}

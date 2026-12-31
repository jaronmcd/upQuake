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
upfx.h -- upQuake's own weapon effects, the same for every game's weapons

They're shapes in the world, made here from nothing: no game's files, and
nothing of the renderer's or the engine's.  Whoever shows them says how to
trace a line and how light a place is, and draws the triangles it's given.
Only for show: no damage, sound or light comes from here, and the game's own
random numbers aren't touched.
*/

#ifndef UPFX_H
#define UPFX_H

typedef enum {UP_FIRE, UP_PLASMA, UP_GREEN, UP_BOLT, UP_BLASTER, UP_METAL, UP_LOOKS} uplook_t;

typedef struct upvert_s
{
	float			at[3];
	unsigned char	color[4];
} upvert_t;

typedef struct
{
	// how far from a to b it's clear, 0 to 1, and the way what stops it faces
	float	(*Trace) (const float *a, const float *b, float *normal);
	int		(*Wet) (const float *at);
	void	(*Light) (const float *at, float *rgb);		// 0 to 1 each
	float	gravity;
} upworld_t;

// A liquid's surface doesn't hide what's drawn before it, and shows over it: so
// what's the other side of one from the eye is drawn first, and the rest after
typedef enum {UP_BOTH, UP_BEYOND, UP_HERE} upside_t;

void	UpFx_Clear (void);
void	UpFx_Blast (const upworld_t *w, uplook_t look, const float *at, const float *away, float size);	// size: 1 is a rocket's
void	UpFx_Impact (const upworld_t *w, uplook_t look, const float *at, const float *away, float size);	// 1 is a pellet's
void	UpFx_Flash (uplook_t look, int key, const float *at, const float *way, float size);
void	UpFx_Trail (const upworld_t *w, uplook_t look, const float *from, const float *to, float size);
void	UpFx_Beam (uplook_t look, int key, const float *from, const float *to);	// till it's not been called for a tenth of a second
void	UpFx_Rail (uplook_t look, const float *from, const float *to);
void	UpFx_Run (const upworld_t *w, double time);		// once a frame
// Triangles, three corners each: those laid over what's behind them, furthest first, then those added to it
int		UpFx_Build (const upworld_t *w, const float *eye, upside_t side, const upvert_t **verts, int *laid);

// all of those, for Quake III Arena by itself (q3game.h), whose client game is a library of its own
typedef struct upfxcalls_s
{
	void	(*Clear) (void);
	void	(*Blast) (const upworld_t *w, uplook_t look, const float *at, const float *away, float size);
	void	(*Impact) (const upworld_t *w, uplook_t look, const float *at, const float *away, float size);
	void	(*Flash) (uplook_t look, int key, const float *at, const float *way, float size);
	void	(*Trail) (const upworld_t *w, uplook_t look, const float *from, const float *to, float size);
	void	(*Beam) (uplook_t look, int key, const float *from, const float *to);
	void	(*Rail) (uplook_t look, const float *from, const float *to);
	void	(*Run) (const upworld_t *w, double time);
	int		(*Build) (const upworld_t *w, const float *eye, upside_t side, const upvert_t **verts, int *laid);
} upfxcalls_t;
extern const upfxcalls_t	upfx_calls;

#endif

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
q3game.h -- between the program and Quake III Arena's own game

id's source (thirdparty/quake3) is a library of its own beside the program,
q3arena, with its server, client, renderer and bots; it loads three more,
q3qagame, q3cgame and q3ui, each time a level or a menu starts.  This is all
the program and the library know of each other: q3game.c and q3video.c are
the library's side, and q3native.c the program's.  Everything is plain C,
with nothing of either's headers.

Whose memory is whose: each side frees only what it allocated.  A string or
an array handed over is the giver's, and good until the call returns, but for
the host, its functions and the two folders, which must outlast the game.
The sound buffer is the program's until CloseSound.  Nothing longjmps across.
One game to a process, from one thread, which has the GL context.
*/

#ifndef Q3GAME_H
#define Q3GAME_H

#include "q3bodies.h"

#define	Q3GAME_VERSION		9		// goes up with any change below
#define	Q3GAME_ENTRY		"Q3Game_Open"

typedef enum
{
	Q3E_NONE,
	Q3E_KEY,			// value: id's keyNum_t; value2: whether it's down
	Q3E_CHAR,			// value: a Latin-1 character, or a control one
	Q3E_MOUSE,			// value, value2: how far it moved
	Q3E_AXIS,			// value: id's joystickAxis_t; value2: -127 to 127
	Q3E_COMMAND			// text: a line for the console
} q3eventtype_t;

typedef struct
{
	int			type, value, value2;
	const char	*text;
} q3event_t;

typedef struct
{
	int		width, height;			// asked for (0: as it is), then in pixels as it is
	int		fullscreen;
	int		colorbits, depthbits, stencilbits;
	int		refresh;				// 0 if it isn't known
} q3window_t;

typedef struct
{
	int				channels, samples, bits, speed;	// samples: of all channels, a power of two
	unsigned char	*buffer;		// played round and round
} q3sound_t;

// Player hulls sampled from the current snapshot, in world coordinates.
#define Q3_WATER_PLAYERS 64
typedef struct
{
	int		entity;
	float	feet[3], head, width, vz;
} q3waterplayer_t;

// Main world view, while Arena's projection and world matrices are current.
typedef struct q3waterview_s
{
	float	origin[3], axis[3][3], fovx, fovy, farclip, time, identityLight, lightFade;
	int		frame, numplayers;
	q3waterplayer_t players[Q3_WATER_PLAYERS];
} q3waterview_t;

typedef unsigned (*q3lightmap_t) (int page, float *scale);
typedef float (*q3setting_t) (const char *name, const char *initial, int archive);

// A map's light worked out anew, three bytes of color at a time, brightened as
// with r_mapOverBrightBits 2, but the pages as with 1: they can go twice as
// bright.  The host's, till the next Relight
typedef struct q3relit_s
{
	int					pages;				// of 128 by 128, as the map's own
	const unsigned char	*light;
	int					surfaces;			// the map's.  One that's lit by its corners
	const int			*first, *num;		// has num of them, from first in corners: -1 for any other
	const unsigned char	*corners;
	const float			*places;			// where each of those is
	int					gridbytes;			// of the light by place, laid out as the map's own
	const unsigned char	*grid;
} q3relit_t;

// why the game is over
typedef enum {Q3QUIT_EXIT, Q3QUIT_LAUNCHER} q3quit_t;

// what the program does for the game
typedef struct
{
	int			version, size;
	const char	*root;				// holds baseq3, in any case; only ever read
	const char	*user;				// where everything's written

	void		(*Print) (const char *text);
	void		(*Quit) (q3quit_t how);				// neither of these returns; the
	void		(*Error) (const char *text);		// game has shut down as far as it can
	int			(*Milliseconds) (void);
	void		(*Sleep) (int msec);

	// dir/name as it's spelled on the disk, whatever the case; 0 if it isn't there
	int			(*FindPath) (const char *dir, const char *name, char *path, int size);

	void		*(*LoadModule) (const char *name);	// from the program's own folder, or NULL
	void		*(*Symbol) (void *module, const char *name);
	void		(*FreeModule) (void *module);

	int			(*Event) (q3event_t *event);		// the next one; 0 when there are none
	void		(*GrabMouse) (int want);
	int			(*Clipboard) (char *text, int size);	// 0 if it's empty

	// NULL, or why there's no window.  Called again for another size: the
	// window and its context stay, and so do the context's objects
	const char	*(*OpenWindow) (q3window_t *window);
	void		*(*GLFunction) (const char *name);
	void		(*SwapInterval) (int interval);
	void		(*Swap) (void);

	int			(*OpenSound) (q3sound_t *sound);	// 0 if there's none
	int			(*SoundPosition) (void);			// of the sample playing now
	void		(*CloseSound) (void);

	// RGBA, top row first, for FreeImage; NULL if it isn't a sound JPEG or Targa
	unsigned char	*(*DecodeImage) (const void *file, int length, int *width, int *height);
	void		(*FreeImage) (unsigned char *image);

	// works out a map's enhanced light in the background, with mix of its own
	// left in; NULL when a map's over.  Relit is NULL till it's done
	// With mix below 0 there's no new light, only what the bodies need of the map
	void		(*Relight) (const void *bsp, int length, float mix);
	const q3relit_t	*(*Relit) (void);
	// Mask by BSP surface number. NULL leaves all surfaces with Arena.
	const unsigned char *(*WaterFaces) (int count, q3setting_t setting, q3lightmap_t lightmap);
	void		(*DrawWater) (const q3waterview_t *view, const int *faces, int count);

	// Once that's done, how lamps that blink or flicker are at a time (the
	// shaders'), swing being how far they're followed, 0 to 1.  Those of the
	// surfaces whose light has changed enough are handed to patch: a piece of
	// page's texels, or with page -1 all the surface's corners.  Too many for
	// one frame wait for the next.  FollowGrid does it for the light by place
	// round a point
	void		(*FollowLamps) (float time, float swing, const int *surfaces, int num,
					void (*patch) (int surface, int page, int s, int t, int width, int height, const unsigned char *light));
	void		(*FollowGrid) (const float *at, void (*patch) (int place, const unsigned char *light));

	// A player's shape, of three .md3 files as they're loaded: its number, or 0
	// if it can't fall.  first and num are id's animations' frames
	int			(*BodyShape) (const char *const names[3], const void *const files[3], const int lengths[3],
					const int *first, const int *num, int count);
	void		(*BodyEvent) (const q3bodyevent_t *event);
	void		(*Bodies) (const q3bodiesin_t *in, q3bodiesout_t *out);
	const q3bodymesh_t	*(*BodyMesh) (int body);	// good till the next Bodies; NULL for none

	const struct upfxcalls_s	*UpFx;			// upQuake's weapon effects (upfx.h)
} q3host_t;

// what the game does for the program
typedef struct
{
	int			version, size;
	void		(*Start) (const char *commands);	// "+map q3dm17 +set ...", as id's command line
	void		(*Frame) (void);
} q3game_t;

// NULL if the host is of another version
typedef const q3game_t *(*q3gopen_t) (const q3host_t *host);

#endif

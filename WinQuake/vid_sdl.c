/*
Copyright (C) 1996-1997 Id Software, Inc.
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
// vid_sdl.c -- SDL2 video and input driver for the software renderer
//
// The renderer draws 8-bit paletted pixels into vid.buffer.  Each frame is
// expanded through the palette into a streaming texture, which SDL scales
// to the window, so the window can be any size and the internal resolution
// stays fixed (-width / -height).  Input is in in_sdl.c.

#include <SDL.h>

#include "quakedef.h"
#include "d_local.h"

unsigned short	d_8to16table[256];
unsigned		d_8to24table[256];

SDL_Window		*sdl_window;		// shared with in_sdl.c
static SDL_Renderer	*sdl_renderer;
static SDL_Texture	*sdl_texture;

static byte		*vid_framebuffer;
static Uint32	vid_palette32[256];
static int		vid_highhunkmark;
static int		vid_surfcachesize;
static qboolean	vid_surfcachefixed;	// -surfcachesize, or the hunk is full

#define	SURFCACHE_MAX	(64*1024*1024)

#define	DEFAULT_WIDTH	640
#define	DEFAULT_HEIGHT	480
#define	MIN_WIDTH		320
#define	MIN_HEIGHT		200

/*
================
VID_SetPalette
================
*/
void VID_SetPalette (unsigned char *palette)
{
	int		i;

	for (i=0 ; i<256 ; i++, palette += 3)
	{
		vid_palette32[i] = 0xff000000u | (palette[0] << 16) | (palette[1] << 8) | palette[2];
		d_8to24table[i] = vid_palette32[i];
	}
}

void VID_ShiftPalette (unsigned char *palette)
{
	VID_SetPalette (palette);
}

/*
================
VID_AllocBuffers

z-buffer and surface cache come from the high hunk, as in the other drivers.
False if the hunk hasn't the room.
================
*/
static qboolean VID_AllocBuffers (int cachesize)
{
	int		zbuffersize;

	if (d_pzbuffer)
	{
		D_FlushCaches ();
		Hunk_FreeToHighMark (vid_highhunkmark);
		d_pzbuffer = NULL;
	}
	vid_highhunkmark = Hunk_HighMark ();

	zbuffersize = vid.width * vid.height * sizeof (*d_pzbuffer);
	d_pzbuffer = Hunk_HighAllocName (zbuffersize + cachesize, "video");
	if (!d_pzbuffer)
		return false;

	D_InitCaches ((byte *)d_pzbuffer + zbuffersize, cachesize);
	vid_surfcachesize = cachesize;
	vid.recalc_refdef = 1;		// D_ViewChanged finds the z-buffer again
	return true;
}

/*
================
VID_GrowSurfaceCache

id's surface cache is sized for its own maps. One frame that didn't fit it
(the RAM icon) doubles it, as far as SURFCACHE_MAX and while a quarter of the
hunk stays free for the next map. Given with -surfcachesize, it stays so.
================
*/
static void VID_GrowSurfaceCache (void)
{
	int		size, left;

	if (!r_cache_thrash || vid_surfcachefixed || vid_surfcachesize >= SURFCACHE_MAX)
		return;
	r_cache_thrash = false;		// once for the frame that overran it

	size = vid_surfcachesize * 2;
	if (size > SURFCACHE_MAX)
		size = SURFCACHE_MAX;
	left = host_parms.memsize - Hunk_LowMark () - Hunk_HighMark ()
		- (size - vid_surfcachesize);
	if (left < host_parms.memsize / 4)
	{
		vid_surfcachefixed = true;
		Con_DPrintf ("Surface cache stays %ik: the hunk has %ik left\n",
			vid_surfcachesize / 1024, (left + size - vid_surfcachesize) / 1024);
		return;
	}

	if (!VID_AllocBuffers (size) && !VID_AllocBuffers (vid_surfcachesize))
		Sys_Error ("Not enough memory for video mode\n");
	Con_DPrintf ("Surface cache %ik, %ik of the hunk left\n",
		vid_surfcachesize / 1024, left / 1024);
}

static int VID_ParmInt (char *parm, int defaultvalue)
{
	int		i;

	i = COM_CheckParm (parm);
	if (i && i < com_argc - 1)
		return Q_atoi (com_argv[i+1]);
	return defaultvalue;
}

/*
================
VID_Init
================
*/
void VID_Init (unsigned char *palette)
{
	SDL_DisplayMode	desktop;
	vidmode_t		mode;
	Uint32			flags;
	int				scale, flagscale;

	vid.width = VID_ParmInt ("-width", DEFAULT_WIDTH);
	vid.height = VID_ParmInt ("-height", DEFAULT_HEIGHT);
	vid.width = SDL_clamp ((int)vid.width, MIN_WIDTH, MAXWIDTH) & ~7;
	vid.height = SDL_clamp ((int)vid.height, MIN_HEIGHT, MAXHEIGHT);

	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.numpages = 1;
	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong (*((int *)vid.colormap + 2048));
	vid.aspect = 1.0;		// SDL keeps pixels square when it scales
	vid.direct = NULL;

	if (SDL_InitSubSystem (SDL_INIT_VIDEO) < 0)
		Sys_Error ("VID: Couldn't initialize SDL video: %s\n", SDL_GetError ());

	// unless one's given (-scale) or saved, the window is the picture at the
	// largest whole-number scale that fits on the desktop
	scale = 1;
	if (SDL_GetDesktopDisplayMode (0, &desktop) == 0)
		while (vid.width * (scale+1) <= desktop.w * 9 / 10
			&& vid.height * (scale+1) <= desktop.h * 9 / 10)
			scale++;
	flagscale = VID_ParmInt ("-scale", 0);
	if (flagscale > 0)
		VID_StartupMode (&mode, vid.width * scale, vid.height * scale,
			vid.width * flagscale, vid.height * flagscale);
	else
		VID_StartupMode (&mode, vid.width * scale, vid.height * scale, 0, 0);

	flags = SDL_WINDOW_RESIZABLE;
	if (mode.fullscreen)
		flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

	sdl_window = SDL_CreateWindow ("Quake", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		mode.width, mode.height, flags);
	if (!sdl_window)
		Sys_Error ("VID: Couldn't create window: %s\n", SDL_GetError ());
	SDL_SetWindowMinimumSize (sdl_window, MIN_WIDTH, MIN_HEIGHT);

	flags = 0;
	if (mode.vsync)
		flags |= SDL_RENDERER_PRESENTVSYNC;
	sdl_renderer = SDL_CreateRenderer (sdl_window, -1, flags);
	if (!sdl_renderer)
		Sys_Error ("VID: Couldn't create renderer: %s\n", SDL_GetError ());

	// crisp pixels, letterboxed to keep the aspect ratio
	SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "0");
	SDL_RenderSetLogicalSize (sdl_renderer, vid.width, vid.height);

	sdl_texture = SDL_CreateTexture (sdl_renderer, SDL_PIXELFORMAT_ARGB8888,
		SDL_TEXTUREACCESS_STREAMING, vid.width, vid.height);
	if (!sdl_texture)
		Sys_Error ("VID: Couldn't create texture: %s\n", SDL_GetError ());

	vid_surfcachefixed = COM_CheckParm ("-surfcachesize") != 0;
	if (!VID_AllocBuffers (D_SurfaceCacheForRes (vid.width, vid.height)))
		Sys_Error ("Not enough memory for video mode\n");
	free (vid_framebuffer);
	vid_framebuffer = calloc (vid.width, vid.height);
	if (!vid_framebuffer)
		Sys_Error ("Not enough memory for video mode\n");

	vid.buffer = vid.conbuffer = vid_framebuffer;
	vid.rowbytes = vid.conrowbytes = vid.width;
	vid.conwidth = vid.width;
	vid.conheight = vid.height;
	vid.recalc_refdef = 1;

	VID_SetPalette (palette);

	SDL_ShowCursor (SDL_DISABLE);

	Con_Printf ("Video mode %dx%d, window %dx%d\n", vid.width, vid.height, mode.width, mode.height);
	VID_ModeStarted ();
}

qboolean VID_SetVSync (qboolean on)
{
	if (!sdl_renderer)
		return false;
#if SDL_VERSION_ATLEAST(2, 0, 18)
	return SDL_RenderSetVSync (sdl_renderer, on) == 0;
#else
	SDL_SetError ("this SDL (before 2.0.18) can't change it once the renderer's made");
	return false;
#endif
}

int VID_GetVSync (void)
{
	SDL_RendererInfo	info;

	if (!sdl_renderer || SDL_GetRendererInfo (sdl_renderer, &info) < 0)
		return 0;
	return (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
}

void VID_Shutdown (void)
{
	if (sdl_texture)
		SDL_DestroyTexture (sdl_texture);
	if (sdl_renderer)
		SDL_DestroyRenderer (sdl_renderer);
	if (sdl_window)
		SDL_DestroyWindow (sdl_window);
	sdl_texture = NULL;
	sdl_renderer = NULL;
	sdl_window = NULL;
	SDL_QuitSubSystem (SDL_INIT_VIDEO);
}

/*
================
VID_Update

The 8-bit buffer persists between frames, so the whole thing is converted
each time; that also picks up palette shifts with no redraw.
================
*/
void VID_Update (vrect_t *rects)
{
	void	*pixels;
	int		pitch, x, y;
	Uint32	*dest;
	byte	*src;

	if (!sdl_texture)
		return;

	if (SDL_LockTexture (sdl_texture, NULL, &pixels, &pitch) == 0)
	{
		src = vid_framebuffer;
		for (y=0 ; y<vid.height ; y++)
		{
			dest = (Uint32 *)((byte *)pixels + y * pitch);
			for (x=0 ; x<vid.width ; x++)
				dest[x] = vid_palette32[src[x]];
			src += vid.rowbytes;
		}
		SDL_UnlockTexture (sdl_texture);
	}

	CPU_Begin (CPU_PRESENT);
	SDL_RenderClear (sdl_renderer);
	SDL_RenderCopy (sdl_renderer, sdl_texture, NULL, NULL);
	SDL_RenderPresent (sdl_renderer);
	CPU_End (CPU_PRESENT);

	VID_GrowSurfaceCache ();
}

void D_BeginDirectRect (int x, int y, byte *pbitmap, int width, int height)
{
// the "accessing disk" icon is not drawn
}

void D_EndDirectRect (int x, int y, int width, int height)
{
}

void VID_HandlePause (qboolean pause)
{
}

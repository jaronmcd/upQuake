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
// gl_vidsdl.c -- SDL2 OpenGL video driver
//
// The 3D view is drawn at the window's full pixel size.  The 2D layer
// (console, menus, status bar) is drawn on a virtual screen, vid.width x
// vid.height, that is 480 lines high by default and as wide as the window's
// aspect ratio; GL scales it up.  Input is in in_sdl.c.

#include <SDL.h>

#include "quakedef.h"

#define WARP_WIDTH		320
#define WARP_HEIGHT		200

#define DEFAULT_CONHEIGHT	480

unsigned short	d_8to16table[256];
unsigned		d_8to24table[256];
unsigned char	d_15to8table[65536];

SDL_Window		*sdl_window;		// shared with in_sdl.c
static SDL_GLContext	gl_context;

static int		scr_width, scr_height;	// drawable size in pixels
static int		con_width_parm, con_height_parm;

int		texture_mode = GL_LINEAR;
int		texture_extension_number = 1;

float	gldepthmin, gldepthmax;

// the depth range trick avoids depth clears, which was a win on 1997
// hardware; on current drivers it is slower and can flicker
cvar_t	gl_ztrick = {"gl_ztrick","0"};

const char *gl_vendor;
const char *gl_renderer;
const char *gl_version;
const char *gl_extensions;

void (*qglColorTableEXT) (int, int, int, int, int, const void*);
void (*qgl3DfxSetPaletteEXT) (GLuint *);

qboolean is8bit = false;
qboolean isPermedia = false;
qboolean gl_mtexable = false;

/*-----------------------------------------------------------------------*/

void D_BeginDirectRect (int x, int y, byte *pbitmap, int width, int height)
{
}

void D_EndDirectRect (int x, int y, int width, int height)
{
}

void VID_HandlePause (qboolean pause)
{
}

void VID_ShiftPalette (unsigned char *p)
{
// palette shifts are drawn as a blend over the view (gl_polyblend)
}

void VID_SetPalette (unsigned char *palette)
{
	byte		*pal;
	unsigned	r, g, b;
	int			i;

	pal = palette;
	for (i=0 ; i<256 ; i++, pal += 3)
	{
		r = pal[0];
		g = pal[1];
		b = pal[2];
		d_8to24table[i] = (255u<<24) + (r<<0) + (g<<8) + (b<<16);
	}
	d_8to24table[255] &= 0xffffff;	// 255 is transparent
}

qboolean VID_Is8bit (void)
{
	return false;	// paletted textures are a 3dfx-era extension
}

/*
================
Check_Gamma

-gamma brightens the palette.  Windows GLQuake defaulted to 0.7 to make up
for lightmaps that couldn't go above normal brightness; with overbright
lighting (gl_shader.c) the software renderer's 1.0 is right.
================
*/
static void Check_Gamma (unsigned char *pal)
{
	float	gamma, f, inf;
	int		i;

	gamma = 1.0;
	i = COM_CheckParm ("-gamma");
	if (i && i < com_argc-1)
		gamma = Q_atof (com_argv[i+1]);
	if (gamma <= 0 || gamma == 1.0)
		return;

	for (i=0 ; i<768 ; i++)
	{
		f = pow ((pal[i]+1)/256.0, gamma);
		inf = f*255 + 0.5;
		if (inf < 0)
			inf = 0;
		if (inf > 255)
			inf = 255;
		pal[i] = inf;
	}
}

static void CheckMultiTextureExtensions (void)
{
	// core since OpenGL 1.3; the lighting shaders need both units
	qglMTexCoord2fSGIS = (lpMTexFUNC) SDL_GL_GetProcAddress ("glMultiTexCoord2f");
	qglMTexCoord3f = (lpMTex3FUNC) SDL_GL_GetProcAddress ("glMultiTexCoord3f");
	qglSelectTextureSGIS = (lpSelTexFUNC) SDL_GL_GetProcAddress ("glActiveTexture");
	if (!qglMTexCoord2fSGIS || !qglMTexCoord3f || !qglSelectTextureSGIS)
		Sys_Error ("OpenGL multitexture is required");
	gl_mtexable = true;
}

static void GL_InitFrameFences (void);

/*
===============
GL_Init
===============
*/
void GL_Init (void)
{
	gl_vendor = (const char *)glGetString (GL_VENDOR);
	Con_Printf ("GL_VENDOR: %s\n", gl_vendor);
	gl_renderer = (const char *)glGetString (GL_RENDERER);
	Con_Printf ("GL_RENDERER: %s\n", gl_renderer);
	gl_version = (const char *)glGetString (GL_VERSION);
	Con_Printf ("GL_VERSION: %s\n", gl_version);
	// NVIDIA's Windows driver cuts this list short for a program named
	// glquake.exe, as old GLQuakes copied it into a fixed buffer; the newer
	// extensions are the ones cut.  Test the GL version for anything that's
	// core in it, and only older features by name.
	gl_extensions = (const char *)glGetString (GL_EXTENSIONS);
	if (!gl_extensions)
		gl_extensions = "";
	// the full extension list is many kilobytes now; don't print it

	CheckMultiTextureExtensions ();
	GL_InitFrameFences ();
	GLSL_Init ();

	glClearColor (1,0,0,0);
	glCullFace (GL_FRONT);
	glEnable (GL_TEXTURE_2D);

	glEnable (GL_ALPHA_TEST);
	glAlphaFunc (GL_GREATER, 0.666);

	glPolygonMode (GL_FRONT_AND_BACK, GL_FILL);
	glShadeModel (GL_FLAT);

	glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
}

/*
================
VID_UpdateSize

Track the window's pixel size and fit the 2D virtual screen to its aspect
ratio.  Called every frame so window resizes and fullscreen toggles apply.
================
*/
static void VID_UpdateSize (void)
{
	int		w, h, conwidth, conheight;

	SDL_GL_GetDrawableSize (sdl_window, &w, &h);
	if (w < 1 || h < 1 || (w == scr_width && h == scr_height))
		return;

	scr_width = w;
	scr_height = h;

	if (con_width_parm)
	{
		conwidth = con_width_parm;
		conheight = con_height_parm ? con_height_parm : conwidth * h / w;
	}
	else
	{
		conheight = con_height_parm ? con_height_parm : DEFAULT_CONHEIGHT;
		conwidth = conheight * w / h;
	}

	if (conwidth > w)
		conwidth = w;
	if (conheight > h)
		conheight = h;
	conwidth &= ~7;
	if (conwidth < 320)
		conwidth = 320;
	if (conheight < 200)
		conheight = 200;

	vid.width = vid.conwidth = conwidth;
	vid.height = vid.conheight = conheight;
	vid.aspect = ((float)vid.height / (float)vid.width) * (320.0 / 240.0);
	vid.recalc_refdef = 1;

	if (con_initialized)
		Con_CheckResize ();
}

/*
=================
GL_BeginRendering
=================
*/
void GL_BeginRendering (int *x, int *y, int *width, int *height)
{
	VID_UpdateSize ();

	*x = *y = 0;
	*width = scr_width;
	*height = scr_height;
}

/*
FRAMES IN FLIGHT

Without vsync only the driver keeps the CPU from running ahead of the GPU,
and not every driver does: offscreen (headless) none does, and frames queue
by the dozen until something waits on the GPU (a texture it is still
reading, say), which then waits for all of them at once, 100 ms and more.
So each frame ends waiting for the GPU to finish the one FRAMES_AHEAD before
it, as a window's swap does: no wait at all where the swap already held it
back.  The wait shows in host_cputime as present.
*/
#define	FRAMES_AHEAD	3

static GLsync (APIENTRY *qglFenceSync) (GLenum, GLbitfield);
static GLenum (APIENTRY *qglClientWaitSync) (GLsync, GLbitfield, GLuint64);
static void (APIENTRY *qglDeleteSync) (GLsync);
static GLsync	framefence[FRAMES_AHEAD];
static unsigned	framefences;

static void GL_InitFrameFences (void)
{
	qglFenceSync = SDL_GL_GetProcAddress ("glFenceSync");	// GL 3.2, or ARB_sync
	qglClientWaitSync = SDL_GL_GetProcAddress ("glClientWaitSync");
	qglDeleteSync = SDL_GL_GetProcAddress ("glDeleteSync");
	if (!qglFenceSync || !qglClientWaitSync || !qglDeleteSync)
		qglFenceSync = NULL;
}

static void GL_FrameFence (void)
{
	GLsync	*f;

	if (!qglFenceSync)
		return;
	f = &framefence[framefences++ % FRAMES_AHEAD];
	if (*f)
	{
		qglClientWaitSync (*f, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000);	// a second at most
		qglDeleteSync (*f);
	}
	*f = qglFenceSync (GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	glFlush ();		// the frame to the GPU now: offscreen, the swap doesn't send it
}

void GL_EndRendering (void)
{
	GLSL_DrawGamma ();		// the brightness, over all of it
	CPU_Begin (CPU_PRESENT);
	SDL_GL_SwapWindow (sdl_window);
	GL_FrameFence ();
	CPU_End (CPU_PRESENT);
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
	int				width, height;
	char			gldir[MAX_OSPATH];

	Cvar_RegisterVariable (&gl_ztrick);

	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong (*((int *)vid.colormap + 2048));
	vid.numpages = 2;

	con_width_parm = VID_ParmInt ("-conwidth", 0);
	con_height_parm = VID_ParmInt ("-conheight", 0);

	if (SDL_InitSubSystem (SDL_INIT_VIDEO) < 0)
		Sys_Error ("VID: Couldn't initialize SDL video: %s\n", SDL_GetError ());

	// unless one's given or saved, a 4:3 window that fits comfortably on the desktop
	width = 1280;
	height = 960;
	if (SDL_GetDesktopDisplayMode (0, &desktop) == 0)
	{
		if (height > desktop.h * 9 / 10)
		{
			height = desktop.h * 9 / 10;
			width = height * 4 / 3;
		}
		if (width > desktop.w * 9 / 10)
		{
			width = desktop.w * 9 / 10;
			height = width * 3 / 4;
		}
	}
	VID_StartupMode (&mode, width, height, VID_ParmInt ("-width", 0), VID_ParmInt ("-height", 0));

	SDL_GL_SetAttribute (SDL_GL_RED_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_GREEN_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_BLUE_SIZE, 8);
	SDL_GL_SetAttribute (SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute (SDL_GL_DOUBLEBUFFER, 1);

	flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
	if (mode.fullscreen)
		flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

	sdl_window = SDL_CreateWindow ("GLQuake", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		mode.width, mode.height, flags);
	if (!sdl_window)
		Sys_Error ("VID: Couldn't create window: %s\n", SDL_GetError ());
	SDL_SetWindowMinimumSize (sdl_window, 320, 200);

	gl_context = SDL_GL_CreateContext (sdl_window);
	if (!gl_context)
		Sys_Error ("VID: Couldn't create OpenGL context: %s\n", SDL_GetError ());
	SDL_GL_MakeCurrent (sdl_window, gl_context);

	if (!VID_SetVSync (mode.vsync))
		Con_Printf ("Couldn't set vsync: %s\n", SDL_GetError ());

	VID_UpdateSize ();

	GL_Init ();

	sprintf (gldir, "%s/glquake", com_writedir);
	Sys_mkdir (gldir);

	Check_Gamma (palette);
	VID_SetPalette (palette);

	SDL_ShowCursor (SDL_DISABLE);

	Con_SafePrintf ("Video mode %dx%d, 2D at %dx%d\n", scr_width, scr_height, vid.width, vid.height);
	VID_ModeStarted ();
}

qboolean VID_SetVSync (qboolean on)
{
	return SDL_GL_SetSwapInterval (on ? 1 : 0) == 0;
}

int VID_GetVSync (void)
{
	return SDL_GL_GetSwapInterval () != 0;		// -1, adaptive, is on too
}

void VID_Shutdown (void)
{
	R_ShutdownLightmapWorkers ();
	GL_FreeTextureCache ();
	if (gl_context)
		SDL_GL_DeleteContext (gl_context);
	if (sdl_window)
		SDL_DestroyWindow (sdl_window);
	gl_context = NULL;
	sdl_window = NULL;
	SDL_QuitSubSystem (SDL_INIT_VIDEO);
}

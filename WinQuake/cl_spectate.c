/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-30 for the walls of Quake III's maps.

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
cl_spectate.c -- watching a botmatch, the client's side

The server makes a spectator a ghost and says whom they watch
(sv_spectate.c, STAT_SPECTATE); this draws the camera that watches them,
and hands a dead player over to spectating once the kill cam has shown
their body a while.  Four cameras, cl_spectatecamera, which jump, F6 or
spectate_camera steps through: through the player's eyes, following
them, filming them from a few places about them, and flying free.  The
mouse wheel and F7 watch another player, whatever they're bound to; flying
free, they fly to that player's eyes.

The camera that follows eases after the player watched, from behind and
above, coming round behind them slowly however a fight spins them about.
Walls shorten it quickly and let it out again slowly, and with a wall right
behind the player it swings round to whichever side has room.  The one that
films them stands still, where it sees them clearly from the side, from a
place the level gives its intermission or from about them, and moves on
when it loses them or has held them a while.
*/

#include "quakedef.h"
#include "gameplay.h"
#include "sv_bots.h"

#define	DEG2RAD(a)		((a) * (M_PI / 180.0))
#define	RAD2DEG(a)		((a) * (180.0 / M_PI))
#define	bound(lo,x,hi)	((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))

cvar_t	cl_killcamtime = {"cl_killcamtime", "5", true};	// seconds after death before a botmatch hands over to spectating, 1 to 30

cvar_t	cl_spectatecamera = {"cl_spectatecamera", "1", true};	// 0 through the eyes, 1 following, 2 filming, 3 flying free
cvar_t	cl_trainingcamera = {"cl_trainingcamera", "2", true};	// the camera bot training is watched with, as cl_spectatecamera
static cvar_t	cl_spectatenames = {"cl_spectatenames", "1", true};
static cvar_t	cl_botpaths = {"cl_botpaths", "0"};

extern qboolean	sb_showscores;

#define	BANNER_TIME		5		// seconds the training banner shows after the controls it describes are touched
static double	bannersince = -BANNER_TIME;

spectatejoin_t	cl_spectatejoin;		// spectate once in the game (botmatch ... spectate)

enum {CAM_EYES, CAM_FOLLOW, CAM_CINEMATIC, CAM_FREE, NUM_CAMERAS};
static char	*cameras[NUM_CAMERAS] = {"eyes", "follow", "cinematic", "free"};
static char	*cameranames[NUM_CAMERAS] = {"through their eyes", "following", "cinematic", "flying free"};

#define	FOCUS_RISE			20
// players step about and hop, so it eases after them, in height more slowly;
// never further behind than this, and further than the second it must have
// been a teleporter
#define	FOLLOW_SPEED		6
#define	FOLLOW_HEIGHT_SPEED	3
#define	MOST_LAG			96
#define	TELEPORTED_LAG		256
#define	ARM_LENGTH			150
#define	ARM_RISE			56
#define	ORBIT_HOLD			2.0		// seconds after the last mouse motion
#define	ARM_SPEED			0.8
#define	MOST_ARM_TURN		50		// degrees a second
// walls shorten it quickly, more so once one really is between it and the
// player, and let it out slowly; it looks this far to each side, to start
// shortening before a corner comes between them
#define	REACH_SHORTEN		8
#define	REACH_BLOCKED		14
#define	REACH_LENGTHEN		1.5
#define	ARM_WHISKER			20
#define	WALL_GAP			12
// shorter than this it looks for another side to stand on, this often; a
// side has to be this much clearer to be worth going to
#define	CRAMPED_ARM			70
#define	ARM_CHECK_EVERY		0.5
#define	CLEARER_ARM			30
#define	AIM_SPEED			8
// filming: a place is tried at these distances, this far round from behind
// them; one too near, too far, or not seeing them clearly isn't used, and a
// shot moves on when it loses them, or after a while, looking again this
// often until it finds one; it turns after them more slowly
#define	SHOT_NEAREST		110
#define	SHOT_FARTHEST		1200
#define	SHOT_LOST			1400
#define	SHOT_LONGEST		8
#define	SHOT_RETRY			1
#define	SHOT_AIM_SPEED		3
#define	MAX_LEVEL_CAMERAS	16

static struct
{
	int			target;
	qboolean	hasview;
	double		lasttime;
	vec3_t		followed;		// where the camera takes the player to be
	float		armyaw;			// the way it stands from them
	float		tilt;			// degrees above the usual follow angle
	double		orbituntil;
	float		armturn;		// the turn from behind them it eases toward
	float		armreach;		// how much of its length the walls leave
	float		nextcheck;
	vec3_t		origin, angles;
	int			camera;			// the one it was last
	qboolean	hasshot;		// filming: from where
	vec3_t		shot;
	float		shotseconds, shotretry;
} cam;

// where the level puts its intermission cameras: places it means to be seen from
static struct
{
	char		map[MAX_QPATH];
	int			count;
	vec3_t		spot[MAX_LEVEL_CAMERAS];
} levelcams;

// a camera's name, as spectate_camera says it
char *CL_CameraName (int camera)
{
	return cameranames[bound (0, camera, NUM_CAMERAS - 1)];
}

// bot training is running here, on this machine's server (bottrain): fire
// changes camera, jump the player watched, and a banner says so
static qboolean CL_Training (void)
{
	return sv.active && Bot_TrainingActive ();
}

// straight to the server, not behind whatever waits in the command buffer
static void CL_SpectateAsk (char *how)
{
	MSG_WriteByte (&cls.message, clc_stringcmd);
	MSG_WriteString (&cls.message, how);
}

static int CL_CameraWanted (void)
{
	return bound (0, (int)cl_spectatecamera.value, NUM_CAMERAS - 1);
}

// the camera in use while spectating: the server's say for the eyes and
// flying free, the setting's for which of the two that watch from outside
static int CL_CameraInUse (void)
{
	if (cl.stats[STAT_SPECTATEEYES])
		return CAM_EYES;
	if (cl.stats[STAT_SPECTATE] < 0)
		return CAM_FREE;
	return CL_CameraWanted () == CAM_CINEMATIC ? CAM_CINEMATIC : CAM_FOLLOW;
}

// Orbit the player independently of where they turn. A stationary mouse
// must leave the automatic camera alone, including its choice of side.
qboolean CL_FollowMouse (float yaw, float pitch)
{
	if (cls.state != ca_connected || cls.signon != SIGNONS || cls.demoplayback ||
		key_dest != key_game || v_frozen || cl.intermission || cl.stats[STAT_SPECTATE] <= 0 ||
		CL_CameraInUse () != CAM_FOLLOW || !cam.hasview || cam.camera != CAM_FOLLOW ||
		cam.target != cl.stats[STAT_SPECTATE])
		return false;
	if (yaw || pitch)
	{
		cam.armyaw = fmodf (cam.armyaw + yaw, 360);
		cam.tilt = bound (-45, cam.tilt + pitch, 55);
		cam.armturn = 0;
		cam.nextcheck = 0;
		cam.orbituntil = cl.time + ORBIT_HOLD;
	}
	return true;
}

// the server's word for a camera: filming is following, to it
static char *CL_ServerCamera (int camera)
{
	return camera == CAM_EYES ? "eyes" : camera == CAM_FREE ? "free" : "follow";
}

/*
==================
CL_SpectateWith

Spectating with that camera.  Flying free from a camera that watched
someone starts where it was, looking the same way.
==================
*/
static void CL_SpectateWith (int camera, qboolean armed)
{
	int		now = cl.stats[STAT_SPECTATE] ? CL_CameraInUse () : -1;
	const char *mode = armed ? "armed" : CL_ServerCamera (camera);

	if ((now == CAM_FOLLOW || now == CAM_CINEMATIC) && (camera == CAM_FOLLOW || camera == CAM_CINEMATIC))
		return;		// following and filming are both this side's
	if (camera == CAM_FREE && cl.stats[STAT_SPECTATE] > 0 && !cl.intermission)
	{
		CL_SpectateAsk (va ("spectate %s %.1f %.1f %.1f", mode, r_refdef.vieworg[0], r_refdef.vieworg[1], r_refdef.vieworg[2]));
		cl.viewangles[PITCH] = bound (-70, anglemod (r_refdef.viewangles[PITCH] + 180) - 180, 80);
		cl.viewangles[YAW] = r_refdef.viewangles[YAW];
		cl.viewangles[ROLL] = 0;
	}
	else
		CL_SpectateAsk (va ("spectate %s", mode));
}

// the camera chosen: kept, said, and put in use when spectating, or in a
// botmatch, spectating with it.  Each choice goes from the last, not from
// what the server has said yet, so quick presses each move on.
static void CL_SpectateChoose (int camera)
{
	Cvar_Set ("cl_spectatecamera", va ("%i", camera));
	if (CL_Training ())
	{
		Cvar_Set ("cl_trainingcamera", va ("%i", camera));	// training's own, kept for the next
		Bot_TrainingNote ("camera", cameranames[camera]);
	}
	Con_Printf ("Spectator camera: %s\n", cameranames[camera]);
	if (cls.state == ca_connected && cls.signon == SIGNONS && !cls.demoplayback && !cl.intermission)
		CL_SpectateWith (camera, false);	// the server says no outside a botmatch
}

// a camera by name or number, or -1
static int CL_CameraNamed (char *arg)
{
	int		i;

	if (!Q_strcasecmp (arg, "fps"))
		return CAM_EYES;
	if (!Q_strcasecmp (arg, "fly"))
		return CAM_FREE;
	if (arg[0] >= '0' && arg[0] < '0' + NUM_CAMERAS && !arg[1])
		return arg[0] - '0';
	for (i=0 ; i<NUM_CAMERAS ; i++)
		if (!Q_strcasecmp (arg, cameras[i]))
			return i;
	return -1;
}

/*
==================
CL_SpectateTyped

spectate typed: alone, on with the camera wanted, or off; a camera named,
on with that one; the rest goes as typed.
==================
*/
void CL_SpectateTyped (void)
{
	char	*arg = Cmd_Argv (1);

	if (cls.state != ca_connected || cls.demoplayback)
	{
		Cmd_ForwardToServer ();		// which says why not
		return;
	}
	if (!Q_strcasecmp (arg, "armed"))
	{
		if (CL_Training ())
		{
			Con_Printf ("Armed camera unavailable during training.\n");
			return;
		}
		Cvar_Set ("cl_spectatecamera", va ("%i", CAM_FREE));
		CL_SpectateWith (CAM_FREE, true);
		return;
	}
	if (CL_Training ())
		Bot_TrainingStop ();		// spectating by hand ends training
	if (Cmd_Argc () == 1 && cl.stats[STAT_SPECTATE])
		CL_SpectateAsk ("spectate 0");
	else if (Cmd_Argc () == 1 || !strcmp (arg, "1") || !Q_strcasecmp (arg, "auto"))
		CL_SpectateWith (CL_CameraWanted (), false);
	else if ((arg[0] < '0' || arg[0] > '9') && CL_CameraNamed (arg) >= 0)
		CL_SpectateChoose (CL_CameraNamed (arg));
	else
		Cmd_ForwardToServer ();
}

/*
==================
CL_SpectateCamera_f

spectate_camera [eyes | follow | cinematic | free | next]: the camera a
botmatch is watched with; alone, the next.
==================
*/
static void CL_SpectateCamera_f (void)
{
	char	*arg = Cmd_Argc () > 1 ? Cmd_Argv (1) : "next";
	int		i;

	i = Q_strcasecmp (arg, "next") ? CL_CameraNamed (arg) : (CL_CameraWanted () + 1) % NUM_CAMERAS;
	if (i < 0)
		Con_Printf ("spectate_camera eyes, follow, cinematic, free or next\n");
	else
		CL_SpectateChoose (i);
}

qboolean CL_ArmedSpectating (void)
{
	return CL_FreeSpectating () && sv.active && svs.clients && svs.clients[0].specarmed && !cls.demoplayback;
}

/*
==================
CL_SpectateKey

A key pressed while spectating: F6 the next camera, F7 and the mouse wheel
another player. F8 arms free flight and hands the wheel to weapon selection.
The bindings stay as they are for playing.
==================
*/
qboolean CL_SpectateKey (int key)
{
	if (key == K_F8 && key_dest == key_game && CL_Training ())
	{	// training: an issue seen, marked in its trace
		bannersince = realtime;
		Cbuf_AddText ("training_mark\n");
		return true;
	}
	if (key_dest != key_game || cls.state != ca_connected || cls.signon != SIGNONS || cls.demoplayback
		|| cl.intermission)
		return false;
	if (key == K_F8 && CL_FreeSpectating () && sv.active)
	{
		CL_SpectateAsk (CL_ArmedSpectating () ? "spectate free" : "spectate armed");
		return true;
	}
	if (standard_quake && ((key >= '0' && key <= '9') || key == K_MWHEELUP || key == K_MWHEELDOWN)
		&& (CL_ArmedSpectating () || SV_LootKeys ()))
	{
		char *cmd = CL_ArmedSpectating () ? "camweapon" : "lootweapon";
		if (keybindings[key] && !Q_strncasecmp (keybindings[key], cmd, strlen (cmd)))
			return false;
		if (key >= '0' && key <= '9')
			Cbuf_AddText (va ("%s %c\n", cmd, key));
		else
			Cbuf_AddText (va ("%s %s%s\n", cmd, shift_down ? "variant" : "", key == K_MWHEELUP ? "next" : "prev"));
		return true;
	}
	if (!cl.stats[STAT_SPECTATE])
		return false;
	if (CL_ArmedSpectating () && (key == K_MWHEELUP || key == K_MWHEELDOWN))
	{
		Cbuf_AddText (key == K_MWHEELUP ? "impulse 10\n" : "impulse 12\n");
		return true;
	}
	if (key == K_F6 || key == K_F7 || key == K_MWHEELUP || key == K_MWHEELDOWN)
		bannersince = realtime;
	switch (key)
	{
	case K_F6:
		CL_SpectateChoose ((CL_CameraWanted () + 1) % NUM_CAMERAS);
		return true;
	case K_F7:
	case K_MWHEELUP:
		CL_SpectateAsk ("spectate_next 1");
		return true;
	case K_MWHEELDOWN:
		CL_SpectateAsk ("spectate_next -1");
		return true;
	}
	return false;
}

/*
==================
CL_ViewBody

The body the view is in: the player's own, or the one a spectator sees
through the eyes of.  Not drawn from inside, and its sounds are the
listener's own.
==================
*/
int CL_ViewBody (void)
{
	int		e = cl.stats[STAT_SPECTATE];

	if (cl.stats[STAT_SPECTATEEYES] && e > 0 && e < MAX_EDICTS && !cl.intermission)
		return e;
	return cl.viewentity;
}

qboolean CL_FreeSpectating (void)
{
	return cls.signon == SIGNONS && cl.stats[STAT_SPECTATE] < 0 && !cl.intermission;
}

static qboolean CL_LocalSpectating (void)
{
	return sv.active && cls.netcon && cls.netcon->driver == 0 && !cls.demoplayback
		&& cls.signon == SIGNONS && cl.stats[STAT_SPECTATE] && !cl.intermission;
}

#define SPEC_NEAR 8.0f

typedef struct
{
	const vrect_t *rect;
	vec3_t forward, right, up;
	float scale_x, scale_y, center_x, center_y;
} spectatorview_t;

static void CL_SpectatorView (spectatorview_t *view, const vrect_t *rect)
{
	view->rect = rect;
	AngleVectors (r_refdef.viewangles, view->forward, view->right, view->up);
	view->scale_x = rect->width * 0.5f / tanf (DEG2RAD (r_refdef.fov_x * 0.5f));
	view->scale_y = view->scale_x;
#ifndef GLQUAKE
	view->scale_y *= vid.aspect;
#endif
	view->center_x = rect->x + rect->width * 0.5f;
	view->center_y = rect->y + rect->height * 0.5f;
}

// Screen coordinates relative to the view center, before dividing by depth.
static void CL_SpectatorPoint (const spectatorview_t *view, const vec3_t world, vec3_t p)
{
	vec3_t delta;

	VectorSubtract (world, r_refdef.vieworg, delta);
	p[0] = DotProduct (delta, view->right) * view->scale_x;
	p[1] = -DotProduct (delta, view->up) * view->scale_y;
	p[2] = DotProduct (delta, view->forward);
}

static qboolean CL_SpectatorPixel (const spectatorview_t *view, const vec3_t world, int *x, int *y)
{
	const vrect_t *r = view->rect;
	vec3_t p;
	float px, py;

	CL_SpectatorPoint (view, world, p);
	if (!(p[2] >= SPEC_NEAR))
		return false;
	px = view->center_x + p[0] / p[2];
	py = view->center_y + p[1] / p[2];
	if (!(px >= r->x && px < r->x + r->width && py >= r->y && py < r->y + r->height))
		return false;
	*x = (int)px;
	*y = (int)py;
	return true;
}

/*
==================
CL_DrawSpectatorNames

Mark players at their interpolated positions, including through walls.
The free camera can be in solid space with no view of their models.
Local bot names follow the route overlay toggle.
==================
*/
void CL_DrawSpectatorNames (const vrect_t *view)
{
	spectatorview_t projection;
	int		i, x, y, width, maxchars;
	int		xend = view->x + view->width, yend = view->y + view->height;
	qboolean local;

	if (!CL_FreeSpectating () || sb_showscores || (key_dest != key_game && key_dest != key_message))
		return;
	local = CL_LocalSpectating ();
	if (!cl_spectatenames.value && !(local && cl_botpaths.value))
		return;
	maxchars = (view->width - 4) / 8;
	if (maxchars < 1 || view->height < 10)
		return;
	CL_SpectatorView (&projection, view);

	for (i=1 ; i<=cl.maxclients && i<cl.num_entities ; i++)
	{
		entity_t *ent = &cl_entities[i];
		char *name = cl.scores[i-1].name;
		char label[MAX_SCOREBOARDNAME];
		vec3_t head;

		if (i == cl.viewentity || !name[0] || !ent->model || ent->msgtime != cl.mtime[0])
			continue;
		if (!(local && BotSV_ClientIsBot (i) ? cl_botpaths.value : cl_spectatenames.value))
			continue;
		VectorCopy (ent->origin, head);
		head[2] += FOCUS_RISE;
		if (!CL_SpectatorPixel (&projection, head, &x, &y))
			continue;

		snprintf (label, sizeof(label), "%.*s", maxchars, name);
		width = strlen (label) * 8;
		x = bound (view->x + 2, x - width / 2, xend - width - 2);
		y = bound (view->y + 1, y - 10, yend - 9);
		Draw_Fill (x - 2, y - 1, width + 4, 10, 0);
		Draw_String (x, y, label);
	}
}

// Clip before perspective division, against the near plane and the view's four sides.
static qboolean CL_ClipBotRoute (const spectatorview_t *view, const vec3_t a, const vec3_t b,
								drawline_t *line)
{
	vec3_t p, q, delta, clipped;
	float first = 0, last = 1;
	float width = view->rect->width * 0.5f - 2, height = view->rect->height * 0.5f - 2;
	int pixels[2][2];
	int i;

	CL_SpectatorPoint (view, a, p);
	CL_SpectatorPoint (view, b, q);
	float start[] = {p[2] - SPEC_NEAR, width*p[2] + p[0], width*p[2] - p[0],
		height*p[2] + p[1], height*p[2] - p[1]};
	float end[] = {q[2] - SPEC_NEAR, width*q[2] + q[0], width*q[2] - q[0],
		height*q[2] + q[1], height*q[2] - q[1]};
	for (i=0 ; i<5 ; i++)
	{
		if (!isfinite (start[i]) || !isfinite (end[i]) || (start[i] < 0 && end[i] < 0))
			return false;
		if (start[i] < 0)
			first = fmaxf (first, start[i] / (start[i] - end[i]));
		else if (end[i] < 0)
			last = fminf (last, start[i] / (start[i] - end[i]));
	}
	if (first > last)
		return false;
	VectorSubtract (q, p, delta);
	for (i=0 ; i<2 ; i++)
	{
		float x, y;

		VectorMA (p, i ? last : first, delta, clipped);
		if (!(clipped[2] > 0))
			return false;
		x = clipped[0] / clipped[2];
		y = clipped[1] / clipped[2];
		if (!isfinite (x) || !isfinite (y))
			return false;
		pixels[i][0] = view->center_x + bound (-width, x, width);
		pixels[i][1] = view->center_y + bound (-height, y, height);
	}
	line->x1 = pixels[0][0];
	line->y1 = pixels[0][1];
	line->x2 = pixels[1][0];
	line->y2 = pixels[1][1];
	return true;
}

typedef struct
{
	const spectatorview_t *view;
	drawline_t lines[BOT_DEBUG_ROUTE_POINTS + 8];	// route, next, enemy, and two three-line arrows
	int count;
} botpathdraw_t;

static void CL_BotPathLine (botpathdraw_t *paths, const vec3_t a, const vec3_t b, int color, qboolean arrow)
{
	drawline_t line;
	float dx, dy, length;
	int side;
	const vrect_t *r = paths->view->rect;

	if (!CL_ClipBotRoute (paths->view, a, b, &line))
		return;
	line.color = color;
	paths->lines[paths->count++] = line;
	if (!arrow)
		return;
	dx = line.x2 - line.x1;
	dy = line.y2 - line.y1;
	length = sqrtf (dx*dx + dy*dy);
	if (length < 5)
		return;
	dx *= 7 / length;
	dy *= 7 / length;
	for (side=-1 ; side<=1 ; side+=2)
	{
		int x = line.x2 - dx + side * dy * 0.5f;
		int y = line.y2 - dy - side * dx * 0.5f;
		paths->lines[paths->count++] = (drawline_t){line.x2, line.y2,
			bound (r->x + 1, x, r->x + r->width - 2),
			bound (r->y + 1, y, r->y + r->height - 2), color};
	}
}

static qboolean CL_BotPathVector (botpathdraw_t *paths, vec3_t origin, vec3_t velocity,
								float height, int color, vec3_t end)
{
	vec3_t start;
	float speed = Length (velocity);

	if (!(speed > 1) || !isfinite (speed))
		return false;
	VectorCopy (origin, start);
	start[2] += height;
	VectorMA (start, fminf (0.25f, 100 / speed), velocity, end);
	CL_BotPathLine (paths, start, end, color, true);
	return true;
}

static void CL_BotPathText (const vrect_t *view, int x, int y, int color, const char *text)
{
	char label[192];
	int inset = color ? 10 : 2;
	int chars = (view->x + view->width - x - inset - 2) / 8;

	if (chars < 1 || y < view->y || y + 10 > view->y + view->height)
		return;
	snprintf (label, sizeof(label), "%.*s", chars, text);
	Draw_Fill (x, y, inset + strlen (label) * 8 + 2, 10, 0);
	if (color)
		Draw_Fill (x + 2, y + 2, 6, 6, color);
	Draw_String (x + inset, y + 1, label);
}

static void CL_BotPathMark (const spectatorview_t *view, const vec3_t point, int color,
							const char *label, int offset)
{
	int x, y;
	const vrect_t *r = view->rect;

	if (!CL_SpectatorPixel (view, point, &x, &y) || x < r->x + 2 || x + 2 >= r->x + r->width
		|| y < r->y + 2 || y + 2 >= r->y + r->height)
		return;
	Draw_Fill (x - 2, y - 2, 5, 5, 0);
	Draw_Fill (x - 1, y - 1, 3, 3, color);
	CL_BotPathText (r, bound (r->x, x + 4, r->x + r->width - (int)strlen (label)*8 - 4),
		y - 5 + offset, 0, label);
}

// Free fly shows the whole roster, with paths in their shirt colors.
// Other cameras give the watched bot's decisions and movement in detail.
void CL_DrawBotPaths (const vrect_t *view)
{
	static const int shirtcolors[16] = {12, 30, 45, 63, 79, 95, 111, 125, 128, 144, 160, 176, 192, 208, 236, 246};
	static const int colors[] = {246, 192, 144, 176, 209, 233};
	static const char *labels[] = {"Route", "Next", "Goal", "Wish", "Velocity", "Seen enemy"};
	spectatorview_t projection;
	botdebug_t bot;
	botpathdraw_t paths;
	char summary[MAX_SCOREBOARD][128];
	int summarycolor[MAX_SCOREBOARD], summaries = 0;
	int entity, start, end, i, x, y;
	qboolean all;

	if (!cl_botpaths.value || !CL_LocalSpectating ()
		|| key_dest != key_game || sb_showscores || view->width < 48 || view->height < 16)
		return;

	all = CL_FreeSpectating ();
	start = all ? 2 : cl.stats[STAT_SPECTATE];
	end = all ? cl.maxclients : start;
	CL_SpectatorView (&projection, view);
	paths.view = &projection;
	x = view->x + 4;
	y = view->y + 4 < 48 ? 48 : view->y + 4;
	for (entity=start ; entity<=end ; entity++)
	{
		vec3_t wish, velocity, sight;
		qboolean haswish, hasvelocity;
		int color[6];

		if (!Bot_GetDebugSnapshot (entity, !all, &bot))
			continue;
		for (i=0 ; i<6 ; i++)
			color[i] = all ? (bot.colors < 0 ? 12 : shirtcolors[(bot.colors >> 4) & 15]) : colors[i];

		if (bot.alive)
		{
			paths.count = 0;
			for (i=0 ; i<bot.numroute ; i++)
				CL_BotPathLine (&paths, i ? bot.route[i-1] : bot.origin, bot.route[i], color[0], false);
			if (bot.haswaypoint)
				CL_BotPathLine (&paths, bot.origin, bot.waypoint, color[1], false);
			haswish = CL_BotPathVector (&paths, bot.origin, bot.wishmove, 20, color[3], wish);
			hasvelocity = CL_BotPathVector (&paths, bot.origin, bot.velocity, 12, color[4], velocity);
			if (bot.hasenemy)
			{
				VectorCopy (bot.origin, sight);
				sight[2] += 20;
				CL_BotPathLine (&paths, sight, bot.enemy, color[5], false);
			}
			if (paths.count)
				Draw_Lines (paths.lines, paths.count);
			if (bot.haswaypoint && (!bot.hasgoal || !VectorCompare (bot.waypoint, bot.goal)))
				CL_BotPathMark (&projection, bot.waypoint, color[1], "Next", 0);
			if (bot.hasgoal)
				CL_BotPathMark (&projection, bot.goal, color[2], "Goal", 0);
			if (bot.hasenemy)
				CL_BotPathMark (&projection, bot.enemy, color[5], "Seen", 0);
			if (all && haswish)
				CL_BotPathMark (&projection, wish, color[3], "Wish", -6);
			if (all && hasvelocity)
				CL_BotPathMark (&projection, velocity, color[4], "Vel", 6);
		}

		if (all)
		{
			snprintf (summary[summaries], sizeof(summary[0]), "%s: %s | %.0f ups",
				bot.name, bot.activity, Length (bot.velocity));
			summarycolor[summaries++] = color[0];
			continue;
		}
		CL_BotPathText (view, x, y, 0, va ("%s: %s", bot.name, bot.activity));
		for (i=1 ; i<bot.numlines ; i++)
			CL_BotPathText (view, x, y += 10, 0, bot.lines[i]);
		if (!bot.alive)
			continue;
		y += 12;
		for (i=0 ; i<6 ; i++)
		{
			int width = strlen (labels[i])*8 + 12;
			if (x + width > view->x + view->width)
			{
				x = view->x + 4;
				y += 10;
			}
			CL_BotPathText (view, x, y, color[i], labels[i]);
			x += width + 2;
		}
	}
	for (i=0 ; i<summaries ; i++, y+=10)
		CL_BotPathText (view, x, y, summarycolor[i], summary[i]);
}

static void CL_BotPaths_f (void)
{
	Cvar_SetValue ("cl_botpaths", !cl_botpaths.value);
	Con_Printf ("Bot paths %s\n", cl_botpaths.value ? "on" : "off");
}

/*
==================
CL_SpectateFrame

Each frame: a botmatch started to be watched asks once its player is in,
and a dead player is handed over to spectating, after the kill cam's time
if it's showing their body.  Fire before then respawns, as ever.
==================
*/
void CL_SpectateFrame (void)
{
	static double	deadsince;
	static qboolean	handed;
	float			delay;

	if (cls.state != ca_connected || cls.signon != SIGNONS || cls.demoplayback)
	{
		deadsince = 0;
		return;
	}
	if (cl_spectatejoin)
	{
		qboolean armed = cl_spectatejoin == JOIN_ARMED;
		cl_spectatejoin = JOIN_PLAY;
		if (!cl.stats[STAT_SPECTATE])
		{
			if (armed)
				Cvar_Set ("cl_spectatecamera", va ("%i", CAM_FREE));
			CL_SpectateWith (CL_CameraWanted (), armed);
		}
	}

	// training: fire the next camera, jump the next player (flying free,
	// nothing); at the level's end they're QuakeC's, to go on
	if (cl.stats[STAT_SPECTATE] && !cl.intermission && CL_Training ())
	{
		if (in_attack.state & 2)
		{
			in_attack.state &= ~2;
			bannersince = realtime;
			CL_SpectateChoose ((CL_CameraWanted () + 1) % NUM_CAMERAS);
		}
		if (in_jump.state & 2)
		{
			in_jump.state &= ~2;
			bannersince = realtime;
			if (CL_CameraInUse () != CAM_FREE)
				CL_SpectateAsk ("spectate_next 1");
		}
	}
	// jump pressed while spectating: the next camera, as F6, and nothing to
	// the server; at the level's end it's QuakeC's, to go on
	else if (cl.stats[STAT_SPECTATE] && !cl.intermission && (in_jump.state & 2))
	{
		in_jump.state &= ~2;
		CL_SpectateChoose ((CL_CameraWanted () + 1) % NUM_CAMERAS);
	}

	if (cl.gametype != GAME_DEATHMATCH || cl.intermission || cl.stats[STAT_SPECTATE] || cl.stats[STAT_HEALTH] > 0)
	{
		deadsince = 0;
		handed = false;
		return;
	}
	if (!deadsince)
		deadsince = cl.time;
	delay = 1.5;
#ifdef GLQUAKE
	if (Rag_KillCamOn ())
		delay = bound (1, cl_killcamtime.value, 30);
#endif
	if (!handed && cl.time - deadsince >= delay)
	{
		CL_SpectateAsk (va ("spectate death %s", CL_ServerCamera (CL_CameraWanted ())));	// the server says no outside a botmatch
		handed = true;
	}
}

/*
==================
CL_CameraTrace

The nearest thing a camera meets on the line from "from" to "to": the world,
or a door or lift where it is now.  Fills in how much of the way is clear,
where it stops and the plane it meets there.
==================
*/
void CL_CameraTrace (vec3_t from, vec3_t to, trace_t *out)
{
	trace_t		trace;
	entity_t	*e;
	hull_t		*hull;
	vec3_t		a, b;
	int			i;

	memset (out, 0, sizeof(*out));
	out->fraction = 1;
	out->allsolid = true;
	VectorCopy (to, out->endpos);
	CL_TraceWorld (from, to, out);

	for (i=1 ; i<cl.num_entities ; i++)
	{
		e = &cl_entities[i];
		if (!e->model || e->model->type != mod_brush || e->model == cl.worldmodel || e->msgtime != cl.mtime[0])
			continue;
		VectorSubtract (from, e->origin, a);
		VectorSubtract (to, e->origin, b);
		hull = &e->model->hulls[0];
		memset (&trace, 0, sizeof(trace));
		trace.fraction = 1;
		trace.allsolid = true;
		VectorCopy (b, trace.endpos);
		SV_RecursiveHullCheck (hull, hull->firstclipnode, 0, 1, a, b, &trace);
		if (trace.fraction < out->fraction)
		{
			*out = trace;
			VectorAdd (trace.endpos, e->origin, out->endpos);
			out->plane.dist += DotProduct (e->origin, trace.plane.normal);
		}
	}
}

/*
==================
CL_SpectateTrace

How much of the way from "from" to "to" is clear of the world and of the
doors and lifts where they are now.
==================
*/
static float CL_SpectateTrace (vec3_t from, vec3_t to)
{
	trace_t		trace;

	CL_CameraTrace (from, to, &trace);
	return trace.fraction;
}

// how much of the line from the focus out to "end" the camera can have,
// keeping its gap from a wall: out past the end by the gap, so a wall coming
// up to the end pushes it back little by little
static float CL_ClearShare (vec3_t focus, vec3_t end)
{
	vec3_t	d, past;
	float	len, f;

	VectorSubtract (end, focus, d);
	len = Length (d);
	if (len <= 0)
		return 1;
	VectorMA (end, WALL_GAP / len, d, past);
	f = CL_SpectateTrace (focus, past);
	if (f >= 1)
		return 1;
	return bound (0, (f * (len + WALL_GAP) - WALL_GAP) / len, 1);
}

static void CL_ArmEnd (float yaw, vec3_t out)
{
	float	r = DEG2RAD (yaw), t = DEG2RAD (cam.tilt);
	float	length = ARM_LENGTH * cosf (t) - ARM_RISE * sinf (t);

	out[0] = cam.followed[0] - length * cosf (r);
	out[1] = cam.followed[1] - length * sinf (r);
	out[2] = cam.followed[2] + ARM_RISE * cosf (t) + ARM_LENGTH * sinf (t);
}

static float CL_Ease (float from, float to, float dt, float speed)
{
	return from + (to - from) * bound (0, dt * speed, 1);
}

static float CL_AngleDelta (float from, float to)
{
	float	d = anglemod (to - from);

	return d > 180 ? d - 360 : d;
}

static void CL_LevelCameras (void)
{
	char		*data, key[64];
	vec3_t		spot;
	qboolean	intermission, placed;

	if (!strcmp (levelcams.map, cl.worldmodel->name))
		return;
	snprintf (levelcams.map, sizeof(levelcams.map), "%s", cl.worldmodel->name);
	levelcams.count = 0;
	data = cl.worldmodel->entities;
	while (data && (data = COM_Parse (data)) && com_token[0] == '{')
	{
		intermission = placed = false;
		while ((data = COM_Parse (data)) && com_token[0] != '}')
		{
			snprintf (key, sizeof(key), "%s", com_token);
			if (!(data = COM_Parse (data)))
				break;
			if (!strcmp (key, "classname"))
				intermission = !strcmp (com_token, "info_intermission");
			else if (!strcmp (key, "origin"))
				placed = sscanf (com_token, "%f %f %f", &spot[0], &spot[1], &spot[2]) == 3;
		}
		if (intermission && placed && levelcams.count < MAX_LEVEL_CAMERAS)
		{
			VectorCopy (spot, levelcams.spot[levelcams.count]);
			levelcams.count++;
		}
	}
}

/*
==================
CL_Film

Filming the player watched: where the camera stands, kept while it sees them
clearly, near enough, and not for too long.  A new place looks at them from
the side if it can, and away from the last.  True when the shot cuts.
==================
*/
static qboolean CL_Film (vec3_t focus, float yaw, qboolean cut, float dt)
{
	static const float	distances[] = {260, 420};
	static const float	sides[] = {-70, 70, 150, -150, 0, 180};
	vec3_t		candidates[MAX_LEVEL_CAMERAS + 12], c, d, facing, best;
	float		score, bestscore, dist, r;
	int			i, j, n;
	qboolean	visible;

	cam.shotseconds += dt;
	cam.shotretry -= dt;
	VectorSubtract (focus, cam.shot, d);
	visible = cam.hasshot && SV_HullPointContents (cl.worldmodel->hulls, 0, cam.shot) == CONTENTS_EMPTY
		&& Length (d) < SHOT_LOST && CL_ClearShare (focus, cam.shot) > 0.98;
	if (!cut && visible && cam.shotseconds < SHOT_LONGEST)
		return false;
	cam.hasshot = false;
	if (!cut && cam.shotretry > 0)
		return false;		// following meanwhile
	cam.shotretry = SHOT_RETRY;

	CL_LevelCameras ();
	n = 0;
	for (i=0 ; i<levelcams.count ; i++, n++)
		VectorCopy (levelcams.spot[i], candidates[n]);	// a macro: n once a copy
	for (i=0 ; i<2 ; i++)
		for (j=0 ; j<6 ; j++)
		{
			r = DEG2RAD (yaw + sides[j]);
			candidates[n][0] = focus[0] - distances[i] * cosf (r);
			candidates[n][1] = focus[1] - distances[i] * sinf (r);
			candidates[n][2] = focus[2] + distances[i] * 0.3;
			n++;
		}

	facing[0] = cosf (DEG2RAD (yaw));
	facing[1] = sinf (DEG2RAD (yaw));
	facing[2] = 0;
	bestscore = -1e9;
	for (i=0 ; i<n ; i++)
	{
		VectorSubtract (candidates[i], focus, d);
		VectorMA (focus, CL_ClearShare (focus, candidates[i]), d, c);
		VectorSubtract (c, focus, d);
		dist = VectorNormalize (d);
		if (dist < SHOT_NEAREST || dist > SHOT_FARTHEST
			|| SV_HullPointContents (cl.worldmodel->hulls, 0, c) != CONTENTS_EMPTY || CL_ClearShare (focus, c) < 0.98)
			continue;
		score = fmin (dist, 450) + (1 - fabs (DotProduct (d, facing))) * 120;
		VectorSubtract (c, cam.shot, d);
		score += fmin (Length (d), 300) * 0.3;		// somewhere else
		if (score > bestscore)
		{
			bestscore = score;
			VectorCopy (c, best);
		}
	}
	if (bestscore <= -1e9)
		return false;
	VectorCopy (best, cam.shot);
	cam.shotseconds = 0;
	cam.hasshot = true;
	return true;
}

/*
==================
V_SpectateCam

The camera behind the player watched, or filming them, in place of the view
the ghost has.
==================
*/
void V_SpectateCam (void)
{
	static const float	sides[] = {0, -45, 45, -90, 90, -135, 135, 180};
	int			target = cl.stats[STAT_SPECTATE], i, camera;
	entity_t	*e;
	float		dt, yaw, turn, clear, wanted, speed, room, best, len, aimspeed;
	vec3_t		focus, d, end, a, b, aim;
	qboolean	cut, orbit;

	if (target <= 0 || target >= cl.num_entities || cl.intermission || !cl.worldmodel || cl.stats[STAT_SPECTATEEYES])
	{
		cam.hasview = false;
		return;
	}
	e = &cl_entities[target];
	if (!e->model || e->msgtime != cl.mtime[0])
	{	// out of sight for a moment: the camera holds
		if (cam.hasview)
		{
			VectorCopy (cam.origin, r_refdef.vieworg);
			VectorCopy (cam.angles, r_refdef.viewangles);
		}
		return;
	}

	dt = cl.time - cam.lasttime;
	if (dt < 0 || dt > 0.25)
		cam.hasview = false;		// a new level, or a long stall
	dt = bound (0, dt, 0.1);
	cam.lasttime = cl.time;

	VectorCopy (e->origin, focus);
	focus[2] += FOCUS_RISE;
	yaw = e->angles[YAW];
	VectorSubtract (cam.followed, focus, d);
	camera = CL_CameraInUse ();
	cut = target != cam.target || !cam.hasview || Length (d) > TELEPORTED_LAG || camera != cam.camera;
	cam.target = target;
	cam.camera = camera;
	orbit = !cut && cl.time < cam.orbituntil;
	if (cut)
	{
		VectorCopy (focus, cam.followed);
		cam.armyaw = yaw;
		cam.tilt = 0;
		cam.orbituntil = 0;
		cam.armturn = 0;
		cam.nextcheck = 0;
	}
	else
	{
		cam.followed[0] = CL_Ease (cam.followed[0], focus[0], dt, FOLLOW_SPEED);
		cam.followed[1] = CL_Ease (cam.followed[1], focus[1], dt, FOLLOW_SPEED);
		cam.followed[2] = CL_Ease (cam.followed[2], focus[2], dt, FOLLOW_HEIGHT_SPEED);
		VectorSubtract (cam.followed, focus, d);
		len = Length (d);
		if (len > MOST_LAG)
			VectorMA (focus, MOST_LAG / len, d, cam.followed);
		if (!orbit)
		{
			qboolean returning = cam.orbituntil > 0 && cl.time < cam.orbituntil + 1.5;
			float limit = (returning ? 180 : MOST_ARM_TURN) * dt;

			turn = CL_AngleDelta (cam.armyaw, yaw + cam.armturn) * fmin (dt * (returning ? 4 : ARM_SPEED), 1);
			cam.armyaw += bound (-limit, turn, limit);
			cam.tilt = CL_Ease (cam.tilt, 0, dt, 4);
			if (fabsf (cam.tilt) < 0.01f)
				cam.tilt = 0;
		}
	}

	CL_ArmEnd (cam.armyaw, end);
	clear = CL_ClearShare (focus, end);

	// with a wall right behind them, ease round to whichever side has room,
	// rather than sit inside their model
	cam.nextcheck -= dt;
	if (!orbit && cam.nextcheck <= 0 && (cam.armturn != 0 || clear * ARM_LENGTH < CRAMPED_ARM))
	{
		cam.nextcheck = ARM_CHECK_EVERY;
		CL_ArmEnd (yaw + cam.armturn, a);
		best = CL_ClearShare (focus, a) * ARM_LENGTH + CLEARER_ARM;
		for (i=0 ; i<sizeof(sides)/sizeof(sides[0]) ; i++)
		{
			CL_ArmEnd (yaw + sides[i], a);
			room = CL_ClearShare (focus, a) * ARM_LENGTH;
			if (room > best)
			{
				best = room + CLEARER_ARM;
				cam.armturn = sides[i];
			}
		}
	}
	CL_ArmEnd (cam.armyaw - ARM_WHISKER, a);
	CL_ArmEnd (cam.armyaw + ARM_WHISKER, b);
	wanted = fmin (clear, fmin (CL_ClearShare (focus, a), CL_ClearShare (focus, b)));
	speed = wanted >= cam.armreach ? REACH_LENGTHEN : clear < cam.armreach ? REACH_BLOCKED : REACH_SHORTEN;
	cam.armreach = cut ? clear : CL_Ease (cam.armreach, wanted, dt, speed);
	if (orbit && cam.armreach > clear)
		cam.armreach = clear;	// a fast mouse sweep can cross a thin wall in one frame

	VectorSubtract (end, cam.followed, d);
	VectorMA (cam.followed, cam.armreach, d, cam.origin);
	// a corner may hide them for a moment while that eases in, but the
	// camera is never left inside a wall
	i = SV_HullPointContents (cl.worldmodel->hulls, 0, cam.origin);
	if (i == CONTENTS_SOLID || i == CONTENTS_SKY)
	{
		VectorSubtract (cam.origin, focus, d);
		VectorMA (focus, CL_ClearShare (focus, cam.origin), d, cam.origin);
	}

	// filming: from where it stands, turning after them, not after where
	// the camera that follows takes them to be
	aimspeed = AIM_SPEED;
	if (camera == CAM_CINEMATIC)
	{
		if (CL_Film (focus, yaw, cut, dt))
			cut = true;
		if (cam.hasshot)
			VectorCopy (cam.shot, cam.origin);
		aimspeed = SHOT_AIM_SPEED;
		VectorSubtract (focus, cam.origin, d);
	}
	else
		VectorSubtract (cam.followed, cam.origin, d);
	aim[YAW] = RAD2DEG (atan2 (d[1], d[0]));
	aim[PITCH] = -RAD2DEG (atan2 (d[2], sqrtf (d[0]*d[0] + d[1]*d[1])));
	if (orbit)
	{	// Keep the player centered even on a quick sweep past a wall.
		cam.angles[YAW] = cam.armyaw;
		cam.angles[PITCH] = RAD2DEG (atan2f (ARM_RISE, ARM_LENGTH)) + cam.tilt;
	}
	else if (cut)
	{
		cam.angles[YAW] = aim[YAW];
		cam.angles[PITCH] = aim[PITCH];
	}
	else
	{
		cam.angles[YAW] += CL_AngleDelta (cam.angles[YAW], aim[YAW]) * fmin (dt * aimspeed, 1);
		cam.angles[PITCH] += CL_AngleDelta (cam.angles[PITCH], aim[PITCH]) * fmin (dt * aimspeed, 1);
	}
	cam.angles[ROLL] = 0;
	cam.hasview = true;

	VectorCopy (cam.origin, r_refdef.vieworg);
	VectorCopy (cam.angles, r_refdef.viewangles);
}

/*
==================
V_SpectateEyes

Through the eyes of the player watched: the view's angles are theirs,
eased between the server's frames as the entities are.  Before
V_CalcRefdef, which does the rest as for the player's own view, from what
the server sends of theirs.
==================
*/
void V_SpectateEyes (void)
{
	static double	mtime;
	static int		target;
	static float	from[2], to[2];
	float			now[2], f, span;
	int				j;

	if (!cl.stats[STAT_SPECTATEEYES] || cl.stats[STAT_SPECTATE] <= 0 || cl.intermission)
	{
		mtime = 0;
		return;
	}
	now[0] = cl.stats[STAT_SPECTATEPITCH] / 100.0;
	now[1] = cl.stats[STAT_SPECTATEYAW] / 100.0;
	if (mtime != cl.mtime[0])
	{
		for (j=0 ; j<2 ; j++)
			from[j] = mtime && target == cl.stats[STAT_SPECTATE] ? to[j] : now[j];
		to[0] = now[0];
		to[1] = now[1];
		mtime = cl.mtime[0];
		target = cl.stats[STAT_SPECTATE];
	}
	span = cl.mtime[0] - cl.mtime[1];
	f = span > 0 ? bound (0, (cl.time - cl.mtime[1]) / span, 1) : 1;
	for (j=0 ; j<2 ; j++)
		cl.viewangles[j] = from[j] + f * CL_AngleDelta (from[j], to[j]);
	cl.viewangles[ROLL] = 0;

	// theirs, not drifting to where the server would have this one look
	cl.nodrift = true;
	cl.driftmove = 0;
	cl.pitchvel = 0;
}

/*
==================
CL_TrainingBanner

While bot training runs it takes the place of the notify lines: for a few
seconds after it starts and after its controls are touched, what's played
to, how it goes on, the camera and the player watched, and the keys.
Whether training is running, so the notify lines give way.
==================
*/
qboolean CL_TrainingBanner (void)
{
	static qboolean	was;
	const char		*mode;
	char			watched[40];
	int				limit, camera, e, trace;
	float			sincemark;

	if (!CL_Training ())
	{
		was = false;
		return false;
	}
	if (!was)
		bannersince = realtime;
	was = true;
	if (realtime - bannersince >= BANNER_TIME || sb_showscores || cls.signon != SIGNONS)
		return true;

	mode = Bot_TrainingMode (&limit);
	Draw_String (8, 8, va ("Training: %.12s | %i frags | %s", sv.name, limit, mode));
	camera = cl.stats[STAT_SPECTATE] ? CL_CameraInUse () : CL_CameraWanted ();
	e = cl.stats[STAT_SPECTATE];
	if (e > 0 && e <= cl.maxclients && cl.scores[e-1].name[0])
		Q_strncpy (watched, cl.scores[e-1].name, sizeof(watched) - 1);
	else
		sprintf (watched, "Bot %i", e > 1 ? e - 1 : 0);
	watched[sizeof(watched) - 1] = 0;
	Draw_String (8, 16, va ("%s | %s", cameranames[camera], watched));
	Draw_String (8, 24, "F6/Fire: view  F7/Wheel: bot");
	Draw_String (8, 32, camera == CAM_FREE ? "Fly: move keys+mouse, swim up/down" : "Views: eyes/follow/cinematic/free");
	trace = Bot_TrainingTraceState (&sincemark);
	Draw_String (8, 40, sincemark < 3 ? "Issue marked in session trace" : trace == 1 ? "Trace: recording  F8: mark issue"
		: trace == 2 ? "Trace ERROR: see training_trace" : "Trace: off (sv_trainingtrace 1)");
	return true;
}

void CL_SpectateInit (void)
{
	Cvar_RegisterVariable (&cl_killcamtime);
	Cvar_RegisterVariable (&cl_spectatecamera);
	Cvar_RegisterVariable (&cl_trainingcamera);
	Cvar_RegisterVariable (&cl_spectatenames);
	Cvar_RegisterVariable (&cl_botpaths);
	Cmd_AddCommand ("spectate_camera", CL_SpectateCamera_f);
	Cmd_AddCommand ("botpaths", CL_BotPaths_f);
}

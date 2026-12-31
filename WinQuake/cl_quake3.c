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
cl_quake3.c -- what a player of Quake III's game sees: its status bar, its view and its shots

After id's cgame/cg_draw.c, cg_view.c, cg_weapons.c, cg_localents.c and
cg_playerstate.c, from https://github.com/id-Software/Quake-III-Arena at
revision dbe4ddb10315479fc00086f08e25d968b4b43c49.
*/

#include "quakedef.h"
#include "q2native.h"
#include "upfx.h"
#include "gameplay.h"
#include "gl_q3model.h"

extern cvar_t	crosshair;

qboolean CL_Q3Active (void)
{
	return cls.state == ca_connected && (!q2n_active || q2n_quake3) && cl.stats[STAT_Q3MODE] && !cl.stats[STAT_SPECTATE];
}

// What happened when, on this side
static struct
{
	qboolean	known;					// the rest is of this map, and of now
	int			pickup, reward, land, hits, weapon, health, armor;
	int			ammo[NUM_Q3WEAPONS];
	double		pickuptime, rewardtime, landtime, selecttime, hurttime, ducktime;
	int			warned;
	float		bob, viewheight, duck;
	int			landed;
} seen;

static const byte	white[4] = {255, 255, 255, 255};

static void Local (const char *name)
{
	S_LocalSound ((char *)name);
}

static int Low (void)
{	// id's: not five seconds' worth in all of them
	int		i, total = 0;

	for (i=Q3W_MACHINEGUN ; i<NUM_Q3WEAPONS ; i++)
	{
		if (!(cl.stats[STAT_Q3WEAPONS] & 1<<i))
			continue;
		if (cl.stats[STAT_Q3AMMO + i] < 0)
			return 0;
		total += cl.stats[STAT_Q3AMMO + i] * (i == Q3W_ROCKETLAUNCHER || i == Q3W_GRENADELAUNCHER || i == Q3W_RAILGUN || i == Q3W_SHOTGUN ? 1000 : 200);
		if (total >= 5000)
			return 0;
	}
	return total ? 1 : 2;
}

/*
What the server's numbers say has just happened, once a frame
*/
static void Notice (void)
{
	static const char	*const cheers[] = {"", "q3:feedback/impressive.wav", "q3:feedback/excellent.wav", "q3:feedback/humiliation.wav"};
	int		low;

	if (cl.stats[STAT_HEALTH] <= 0)
	{
		seen.known = false;
		return;
	}
	if (seen.known)
	{
		if (cl.stats[STAT_Q3PICKUP] != seen.pickup)
			seen.pickuptime = cl.time;
		if (cl.stats[STAT_Q3WEAPON] != seen.weapon)
		{
			seen.selecttime = cl.time;
			seen.pickuptime = 0;
		}
		if (cl.stats[STAT_Q3HITS] > seen.hits)
			Local ("q3:feedback/hit.wav");
		if (cl.stats[STAT_Q3REWARD] != seen.reward && (cl.stats[STAT_Q3REWARD] & 255) < 4 && cl.stats[STAT_Q3REWARD] & 255)
		{
			seen.rewardtime = cl.time;
			Local (cheers[cl.stats[STAT_Q3REWARD] & 255]);
		}
		if (cl.stats[STAT_Q3LAND] != seen.land)
		{
			seen.landed = cl.stats[STAT_Q3LAND] & 255;
			seen.landtime = cl.time;
		}
		if (cl.stats[STAT_HEALTH] < seen.health && cl.stats[STAT_Q3HURTBY])
			seen.hurttime = cl.time;
		if (cl.viewheight != seen.viewheight)
		{
			seen.duck = cl.viewheight - seen.viewheight;
			seen.ducktime = cl.time;
		}
		low = Low ();
		if (low > seen.warned)
			Local ("q3:weapons/noammo.wav");
		seen.warned = low;
	}
	else
	{
		seen.pickuptime = seen.rewardtime = seen.landtime = seen.selecttime = seen.hurttime = seen.ducktime = 0;
		seen.warned = Low ();
	}
	seen.known = true;
	seen.pickup = cl.stats[STAT_Q3PICKUP];
	seen.weapon = cl.stats[STAT_Q3WEAPON];
	seen.hits = cl.stats[STAT_Q3HITS];
	seen.reward = cl.stats[STAT_Q3REWARD];
	seen.land = cl.stats[STAT_Q3LAND];
	seen.health = cl.stats[STAT_HEALTH];
	seen.viewheight = cl.viewheight;
}

/*
==============================================================================

THE STATUS BAR

It's laid out for a screen of 640 by 480, and kept in that shape: what's at a
side of id's is at that side of a wider one.

==============================================================================
*/

#define	DIGIT		32
#define	ICON		48
#define	LETTER		16

typedef enum {LEFT, MIDDLE, RIGHT} side_t;

static float	scale, shift;

static void Side (side_t side)
{
	scale = vid.height / 480.0;
	shift = side == LEFT ? 0 : (vid.width - 640 * scale) * (side == RIGHT ? 1 : 0.5);
	if (shift < 0)
	{	// a narrow one: all of it is made smaller
		scale = vid.width / 640.0;
		shift = 0;
	}
}

static void Part (const char *name, float x, float y, float w, float h, float s, float t, float size, const byte *color)
{
	static const unsigned	square[6] = {0, 1, 2, 0, 2, 3};
	static const q3look_t	look;
	q3vert_t	v[4];
	int			i;

	memset (v, 0, sizeof(v));
	for (i=0 ; i<4 ; i++)
	{
		qboolean	right = i == 1 || i == 2, down = i >= 2;

		v[i].xyz[0] = shift + (x + (right ? w : 0)) * scale;
		v[i].xyz[1] = vid.height - (480 - y - (down ? h : 0)) * scale;
		v[i].normal[2] = 1;
		v[i].st[0] = s + (right ? size : 0);
		v[i].st[1] = t + (down ? size : 0);
		memcpy (v[i].color, color, 4);
	}
	R_Quake3DrawMesh (R_Quake3Skin (name, true), v, 4, square, 6, &look, color, 0, NULL);
}

static void Pic (const char *name, float x, float y, float w, float h, const byte *color)
{
	if (name && name[0])
		Part (name, x, y, w, h, 0, 0, 1, color);
}

static void Text (float x, float y, const char *text, const byte *color, float size)
{
	int		c;

	for ( ; *text ; text++, x+=size)
	{
		c = *text & 127;			// a name's may be of Quake's other colors
		if (c != ' ')
			Part ("gfx/2d/bigchars", x, y, size, size, (c & 15) / 16.0, (c >> 4) / 16.0, 1 / 16.0, color);
	}
}

static void Field (float x, float y, int width, int value, const byte *color)
{
	static const char	*const digits[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"};
	static const int	most[] = {0, 9, 99, 999}, least[] = {0, 0, -9, -99};
	char	text[16];
	int		i, length;

	value = bound (least[width], value, most[width]);
	length = snprintf (text, sizeof(text), "%i", value);
	x += 2 + DIGIT * (width - length);
	for (i=0 ; i<length ; i++, x+=DIGIT)
		Pic (va ("gfx/2d/numbers/%s_32b", text[i] == '-' ? "minus" : digits[text[i] - '0']), x, y, DIGIT, 48, color);
}

// How much of it's left to see: the last fifth of a second it goes
static qboolean Fading (double start, float lasts, byte *color)
{
	float	left = start ? lasts - (cl.time - start) : 0;

	memset (color, 255, 4);
	if (left <= 0 || left > lasts)
		return false;
	if (left < 0.2)
		color[3] = left * 5 * 255;
	return true;
}

static const char *Icon (int item)
{
	const q3pitem_t	*i = Quake3_Item (item);

	return i && i->icon ? i->icon : "";
}

static const q3pitem_t *ItemFor (q3itemkind_t kind, int which, int *num)
{
	const q3pitem_t	*item;
	int		i;

	for (i=1 ; (item = Quake3_Item (i)) != NULL ; i++)
		if (item->kind == kind && item->which == which)
		{
			*num = i;
			return item;
		}
	*num = 0;
	return NULL;
}

static void Powerups (void)
{
	static const byte	red[4] = {255, 51, 51, 255};
	const q3pitem_t	*item;
	qboolean	drawn[NUM_Q3POWERUPS];
	int			i, best, y = 480 - ICON, num;		// id's has them above its scores
	byte		color[4];

	memset (drawn, 0, sizeof(drawn));
	Side (RIGHT);
	y -= ICON;
	for ( ; ; )
	{
		for (i=1, best=0 ; i<NUM_Q3POWERUPS ; i++)
			if (!drawn[i] && cl.stats[STAT_Q3POWERUP + i - 1] > 0
				&& (!best || cl.stats[STAT_Q3POWERUP + i - 1] < cl.stats[STAT_Q3POWERUP + best - 1]))
				best = i;
		if (!best)
			return;
		drawn[best] = true;
		item = ItemFor (Q3I_POWERUP, best, &num);
		if (!item)
			continue;
		y -= ICON;
		Field (640 - ICON - DIGIT*2, y, 2, cl.stats[STAT_Q3POWERUP + best - 1], red);
		memset (color, 255, sizeof(color));
		if (cl.stats[STAT_Q3POWERUP + best - 1] <= 5)
			color[3] = 255 - (int)(fmod (cl.time, 1) * 255);
		Pic (item->icon, 640 - ICON, y, ICON, ICON, color);
	}
}

static void Weapons (void)
{
	const q3pitem_t	*item;
	byte	color[4];
	int		i, x, count = 0, num;

	if (!Fading (seen.selecttime, 1.4, color))
		return;
	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
		count += (cl.stats[STAT_Q3WEAPONS] >> i) & 1;
	Side (MIDDLE);
	for (i=1, x=320-count*20 ; i<NUM_Q3WEAPONS ; i++)
	{
		if (!(cl.stats[STAT_Q3WEAPONS] & 1<<i) || !(item = ItemFor (Q3I_WEAPON, i, &num)))
			continue;
		Pic (item->icon, x, 380, 32, 32, color);
		if (i == cl.stats[STAT_Q3WEAPON])
		{
			Pic ("gfx/2d/select", x - 4, 376, 40, 40, color);
			Text (320 - strlen (item->name) * LETTER / 2, 358, item->name, color, LETTER);
		}
		if (!cl.stats[STAT_Q3AMMO + i])
			Pic ("icons/noammo", x, 380, 32, 32, color);
		x += 40;
	}
}

static void HealthColor (byte *out)
{	// what they could take, with their armor's part: id's two thirds
	int		health = cl.stats[STAT_HEALTH], armor = cl.stats[STAT_ARMOR], most = health * 2;

	health += min (armor, most);
	out[0] = out[3] = 255;
	out[2] = health >= 100 ? 255 : health < 66 ? 0 : (health - 66) * 255 / 33;
	out[1] = health > 60 ? 255 : health < 30 ? 0 : (health - 30) * 255 / 30;
}

void CL_Q3DrawHud (void)
{
	static const byte	gold[4] = {255, 176, 0, 255}, red[4] = {255, 51, 51, 255}, grey[4] = {128, 128, 128, 255};
	static const char	*const medals[] = {"", "medal_impressive", "medal_excellent", "medal_gauntlet"};
	const q3pitem_t	*item;
	int			health = cl.stats[STAT_HEALTH], armor = cl.stats[STAT_ARMOR], weapon = cl.stats[STAT_Q3WEAPON], num, ammo, size;
	const char	*name;
	byte		color[4];

	// the bar: all of it at the middle, as id's own fills a narrow screen
	Side (MIDDLE);
	item = ItemFor (Q3I_WEAPON, weapon, &num);
	if (item && weapon > 0 && weapon < NUM_Q3WEAPONS)
	{
		ammo = cl.stats[STAT_Q3AMMO + weapon];
		if (ammo >= 0)
		{
			Field (0, 432, 3, ammo, cl.stats[STAT_Q3FIRING] && ammo ? grey : ammo ? gold : red);
			Pic (item->icon, DIGIT*3 + 4, 432, ICON, ICON, white);
		}
	}
	Field (185, 432, 3, health, health > 100 ? white : health > 25 ? gold : (int)(cl.time * 4) & 1 ? red : gold);
	Pic ("models/players/sarge/icon_default", 185 + DIGIT*3 + 4, 432, ICON, ICON, white);
	if (armor > 0)
	{
		Field (370, 432, 3, armor, gold);
		Pic ("icons/iconr_yellow", 370 + DIGIT*3 + 4, 432, ICON, ICON, white);
	}

	if (crosshair.value)
	{
		HealthColor (color);
		size = 24;
		if (seen.pickuptime && cl.time - seen.pickuptime < 0.2 && cl.time >= seen.pickuptime)
			size *= 1 + (cl.time - seen.pickuptime) / 0.2;
		Pic ("gfx/2d/crosshaire", 320 - size/2, 240 - size/2, size, size, color);
	}
	Weapons ();
	if (seen.warned)
	{
		name = seen.warned == 2 ? "OUT OF AMMO" : "LOW AMMO WARNING";
		Side (MIDDLE);
		Text (320 - strlen (name) * LETTER / 2, 64, name, white, LETTER);
	}
	if (Fading (seen.rewardtime, 3, color))
	{
		Side (MIDDLE);
		Pic (medals[cl.stats[STAT_Q3REWARD] & 3], 320 - ICON/2, 88, ICON - 4, ICON - 4, color);
	}

	Side (LEFT);
	if (Fading (seen.pickuptime, 3, color) && (item = Quake3_Item (cl.stats[STAT_Q3PICKUP] & 255)) != NULL)
	{
		Pic (item->icon, 8, 432 - ICON, ICON, ICON, color);
		Text (ICON + 16, 432 - ICON + (ICON - LETTER)/2, item->name, color, LETTER);
	}

	Side (RIGHT);
	if (cl.stats[STAT_Q3HOLDABLE] > 0)
		Pic (Icon (cl.stats[STAT_Q3HOLDABLE]), 640 - ICON, (480 - ICON) / 2, ICON, ICON, white);
	num = cl.stats[STAT_Q3HURTBY];
	if (Fading (seen.hurttime, 10, color) && num > 0 && num <= cl.maxclients && num != cl.viewentity && cl.scores[num - 1].name[0])
	{
		name = cl.scores[num - 1].name;
		Pic ("models/players/sarge/icon_default", 640 - 60, 0, 60, 60, color);
		color[3] = color[3] / 2;
		Text (640 - (int)strlen (name) * LETTER, 60, name, color, LETTER);
	}
	if (cl.gametype == GAME_DEATHMATCH && cl.viewentity > 0 && cl.viewentity <= cl.maxclients)
	{
		snprintf (com_token, 16, "%i", cl.scores[cl.viewentity - 1].frags);
		Text (640 - (int)strlen (com_token) * LETTER - 8, 432 - LETTER - 8, com_token, white, LETTER);
	}
	Powerups ();
	glColor4f (1, 1, 1, 1);
	// what the level's own game has them carry, which id's has no place for: over the health
	if (q2n_active)
		CL_Q2QDrawHud (vid.height - 128 * scale, vid.width / 2 + 60);
	else
		Sbar_DrawCarried ((int)vid.width / 2 - 41, vid.height - 48 * scale - 22, cl.items & ~IT_INVISIBILITY);
}

/*
==============================================================================

THE VIEW

==============================================================================
*/

typedef enum {FX_SPRITE, FX_MODEL, FX_PUFF, FX_RAIL} fxkind_t;

typedef struct
{
	fxkind_t	kind;
	double		start, die;
	q3skin_t	*skin;
	q3md3_t		*model;
	q3place_t	place;				// a rail's end is its axis[0]
	float		radius, turn, light, rise;
	vec3_t		color;
} fx_t;

#define	MAX_FX	512

static fx_t		fx[MAX_FX];
static int		nextfx;

static struct {double time; vec3_t end;}	beams[MAX_SCOREBOARD + 1];
static struct {int ent; float times;}	fired = {0, 1};

static fx_t *NewFx (fxkind_t kind, const vec3_t at, float lasts)
{
	fx_t	*f = &fx[nextfx++ % MAX_FX];		// the oldest goes for it

	memset (f, 0, sizeof(*f));
	f->kind = kind;
	f->start = cl.time;
	f->die = cl.time + lasts;
	VectorCopy (at, f->place.origin);
	return f;
}

void CL_Q3NewMap (void)
{
	memset (&seen, 0, sizeof(seen));
	memset (fx, 0, sizeof(fx));
	memset (beams, 0, sizeof(beams));
	fired.ent = 0;
	fired.times = 1;
	R_Q3NewMap ();
}

void CL_Q3View (entity_t *gun)
{
	vec3_t	forward, right, up;
	float	speed = sqrt (cl.velocity[0]*cl.velocity[0] + cl.velocity[1]*cl.velocity[1]), least, wave, delta, landed = 0, since;
	int		side, i;

	Notice ();
	if (cl.stats[STAT_HEALTH] <= 0)
	{
		r_refdef.viewangles[ROLL] = 40;
		r_refdef.viewangles[PITCH] = -15;
		return;
	}
	// two steps for each turn of it, as id's bobcycle has: 0.4, 0.3 and 0.5 of 128 each thousandth of a second
	if (!cl.onground)
		;
	else if (speed < 5)
		seen.bob = 0;
	else
		seen.bob += host_frametime * 1000 / 128 * (cl.viewheight < 20 ? 0.5 : speed > 200 ? 0.4 : 0.3);
	side = (int)seen.bob & 1 ? -1 : 1;
	wave = fabs (sin (seen.bob * M_PI));
	least = speed > 200 ? speed : 200;

	AngleVectors (cl.viewangles, forward, right, up);
	delta = wave * 0.002 * least * (cl.viewheight < 20 ? 3 : 1);
	r_refdef.viewangles[PITCH] += DotProduct (cl.velocity, forward) * 0.002 + delta;
	r_refdef.viewangles[ROLL] += DotProduct (cl.velocity, right) * 0.005 + delta * side;

	delta = wave * speed * 0.005;
	r_refdef.vieworg[2] += delta > 6 ? 6 : delta;
	since = cl.time - seen.ducktime;
	if (seen.ducktime && since >= 0 && since < 0.1)
		r_refdef.vieworg[2] -= seen.duck * (0.1 - since) / 0.1;
	since = cl.time - seen.landtime;
	if (seen.landtime && since >= 0 && since < 0.45)
		landed = -seen.landed * (since < 0.15 ? since / 0.15 : (0.45 - since) / 0.3);
	r_refdef.vieworg[2] += landed;

	VectorCopy (r_refdef.vieworg, gun->origin);
	VectorCopy (r_refdef.viewangles, gun->angles);
	gun->origin[2] += landed * 0.25;
	gun->angles[ROLL] += side * speed * wave * 0.005;
	gun->angles[YAW] += side * speed * wave * 0.01;
	gun->angles[PITCH] += speed * wave * 0.005;
	delta = (speed + 40) * sin (cl.time) * 0.01;
	for (i=0 ; i<3 ; i++)
		gun->angles[i] += delta;
	gun->angles[PITCH] = -gun->angles[PITCH];		// entities' go the other way
}

void CL_Q3DrawGun (entity_t *gun)
{
	R_Q3DrawGun (gun);
}

/*
==============================================================================

SHOTS

==============================================================================
*/

static void Read3 (vec3_t v)
{
	int		i;

	for (i=0 ; i<3 ; i++)
		v[i] = MSG_ReadCoord (cl.protocolflags);
}

static void Upon (q3place_t *place, const vec3_t dir)
{	// facing dir, turned any way about it
	vec3_t	angles;

	angles[YAW] = atan2 (dir[1], dir[0]) * 180 / M_PI;
	angles[PITCH] = -atan2 (dir[2], sqrt (dir[0]*dir[0] + dir[1]*dir[1])) * 180 / M_PI;
	angles[ROLL] = 0;
	R_Q3Place (place->origin, angles, place);
	R_Q3Turn (place, rand () % 360);
}

static void Heard (vec3_t at, char *name)
{
	S_StartSound (-1, 0, S_PrecacheSound (name), at, 1, 1);
}

// Direct and splash damage before the Quad
static const float	does[NUM_Q3WEAPONS] = {0, 50, 7, 10, 100, 100, 8, 100, 20, 100};
static const float	blasts[NUM_Q3WEAPONS] = {[Q3W_GRENADELAUNCHER] = 100, [Q3W_ROCKETLAUNCHER] = 100, [Q3W_PLASMAGUN] = 15, [Q3W_BFG] = 100};
#define	QUADFACTOR		3

static qboolean Muzzle (int ent, vec3_t from)
{
	if (ent < 1 || ent >= cl.num_entities || ent >= MAX_EDICTS || !cl_entities[ent].model)
		return false;
	VectorCopy (cl_entities[ent].msg_origins[0], from);
	from[2] += 26;
	return true;
}

// What it does to water, and how much of a mark it leaves, against Quake's own that does the same
static float Reaches (int weapon, qboolean quad, vec3_t at)
{
	vec3_t		from, blast;
	float		energy;
	qboolean	submerged;

	if (blasts[weapon])
	{
		energy = blasts[weapon] / DAMAGE_BLAST * (quad ? QUADFACTOR : 1);
		submerged = R_WaterBlastAt (at, blast);
		R_LiquidExplosion (at, energy, submerged);
		if (submerged && R_UpWeapons ())
			R_WaterBlastParticles (blast, energy);
		return weapon == Q3W_PLASMAGUN ? does[weapon] / DAMAGE_SPIKE * (quad ? QUADFACTOR : 1) : energy;
	}
	if (weapon != Q3W_MACHINEGUN && weapon != Q3W_SHOTGUN)
		return does[weapon] / DAMAGE_SPIKE * fired.times;
	if (Muzzle (fired.ent, from))
		R_LiquidShot (from, at, does[weapon], fired.times);
	return does[weapon] / DAMAGE_PELLET * fired.times;
}

static void Impact (int weapon, int what, vec3_t at, vec3_t dir)
{
	static char	*const ricochets[4] = {"q3:weapons/machinegun/ric1.wav", "q3:weapons/machinegun/ric2.wav", "q3:weapons/machinegun/ric3.wav",
		"q3:weapons/machinegun/ric3.wav"};
	static char	*const crackles[4] = {"q3:weapons/lightning/lg_hit2.wav", "q3:weapons/lightning/lg_hit2.wav", "q3:weapons/lightning/lg_hit.wav",
		"q3:weapons/lightning/lg_hit3.wav"};
	const char	*skin = NULL, *model = NULL;
	qboolean	sprite = false;
	float		lasts = 0.6, light = 0;
	int			mark = -1;
	float		power;
	vec3_t		push;
	fx_t		*f;

	if (weapon <= 0 || weapon >= NUM_Q3WEAPONS)
		return;
	power = Reaches (weapon, what & Q3SHOT_QUAD, at);
	what &= ~Q3SHOT_QUAD;
	if (what == 1 && weapon != Q3W_ROCKETLAUNCHER && weapon != Q3W_GRENADELAUNCHER && weapon != Q3W_BFG && weapon != Q3W_PLASMAGUN)
	{	// blood, and no more
		R_RunParticleEffect (at, dir, 73, 20);
		if (weapon == Q3W_LIGHTNING)
			Heard (at, crackles[rand () & 3]);
		return;
	}
	switch (weapon)
	{
	case Q3W_MACHINEGUN:
		Heard (at, ricochets[rand () & 3]);
		// fall through
	case Q3W_SHOTGUN:
		skin = "bulletExplosion";
		model = "models/weaphits/bullet.md3";
		mark = MARK_HOLE;
		break;
	case Q3W_LIGHTNING:
		Heard (at, crackles[rand () & 3]);
		mark = MARK_BURN;
		break;
	case Q3W_GRENADELAUNCHER:
		skin = "grenadeExplosion";
		break;
	case Q3W_ROCKETLAUNCHER:
		skin = "rocketExplosion";
		lasts = 1;
		break;
	case Q3W_BFG:
		skin = "bfgExplosion";
		break;
	case Q3W_RAILGUN:
		skin = "railExplosion";
		model = "models/weaphits/ring02.md3";
		Heard (at, "q3:weapons/plasma/plasmx1a.wav");
		mark = MARK_BURN;
		break;
	case Q3W_PLASMAGUN:
		skin = "plasmaExplosion";
		model = "models/weaphits/ring02.md3";
		Heard (at, "q3:weapons/plasma/plasmx1a.wav");
		mark = MARK_BURN;
		break;
	}
	VectorMA (at, 1, dir, push);		// off the wall, which it's right on
	if (weapon == Q3W_GRENADELAUNCHER || weapon == Q3W_ROCKETLAUNCHER || weapon == Q3W_BFG)
	{
		sprite = true;
		light = weapon == Q3W_BFG ? 0 : 300;
		Heard (at, "q3:weapons/rocket/rocklx1a.wav");
		R_MarkBlast (push, MARK_SCORCH, power);
		R_LitterBlast (push, power > 2);
	}
	if (mark >= 0 && what != 1)
		R_MarkShot (push, mark, power);
	if (weapon == Q3W_LIGHTNING && R_UpWeapons ())
		R_UpImpact (UP_BOLT, push, dir, 2);
	if (!skin)
		return;
	if (R_UpWeapons ())
	{
		if (sprite)
			R_UpBlast (weapon == Q3W_BFG ? UP_GREEN : UP_FIRE, push, cbrtf (power));
		else
			R_UpImpact (weapon == Q3W_PLASMAGUN || weapon == Q3W_RAILGUN ? UP_PLASMA : UP_METAL, push, dir, weapon == Q3W_MACHINEGUN ? 2 : weapon == Q3W_SHOTGUN ? 2.5f : 4);
		if (!light)
			return;
	}
	f = NewFx (sprite ? FX_SPRITE : FX_MODEL, at, lasts);
	f->skin = R_UpWeapons () ? NULL : R_Quake3Skin (skin, false);
	f->turn = rand () % 360;
	f->light = light;
	f->color[0] = 1;
	f->color[1] = weapon == Q3W_ROCKETLAUNCHER ? 0.75 : 1;
	f->start -= (rand () & 63) / 1000.0;		// not all of them in step
	if (sprite)
		VectorMA (at, 16, dir, f->place.origin);
	else
	{
		f->model = R_Q3Md3 (model);
		Upon (&f->place, dir);
	}
}

qboolean CL_Q3TempEntity (int type)
{
	vec3_t	at, end;
	int		ent, weapon, what, i;
	fx_t	*f;

	switch (type)
	{
	case TE_Q3FIRE:
		ent = MSG_ReadShort ();
		weapon = MSG_ReadByte ();
		fired.ent = ent;
		fired.times = weapon & Q3SHOT_QUAD ? QUADFACTOR : 1;
		weapon &= ~Q3SHOT_QUAD;
		R_Q3Flash (ent, weapon);
		if (weapon == Q3W_MACHINEGUN || weapon == Q3W_SHOTGUN)
			R_LitterShells (ent, NULL, NULL, weapon == Q3W_MACHINEGUN, weapon == Q3W_MACHINEGUN ? 1 : 2);
		if (ent > 0 && ent < cl.num_entities && ent < MAX_EDICTS)
		{
			VectorCopy (cl_entities[ent].origin, at);
			at[2] += 16;
			R_Q3FlashLight (weapon, at, ent);
		}
		return true;
	case TE_Q3IMPACT:
		weapon = MSG_ReadByte ();
		what = MSG_ReadByte ();
		Read3 (at);
		for (i=0 ; i<3 ; i++)
			end[i] = MSG_ReadChar () / 127.0;
		VectorNormalize (end);
		Impact (weapon, what, at, end);
		return true;
	case TE_Q3RAIL:
		Read3 (at);
		Read3 (end);
		R_LiquidShot (at, end, does[Q3W_RAILGUN], fired.times);
		at[2] -= 4;
		if (R_UpWeapons ())
		{
			R_UpRail (UP_PLASMA, at, end);
			return true;
		}
		at[2] -= 8;							// id's cg_oldRail, which is how it comes
		end[2] -= 8;
		f = NewFx (FX_RAIL, at, 0.4);
		f->skin = R_Quake3Skin ("railCore", false);
		VectorCopy (end, f->place.axis[0]);
		return true;
	case TE_Q3BEAM:
		ent = MSG_ReadShort ();
		Read3 (end);
		if (Muzzle (ent, at))
			R_LiquidBeam (ent, at, end, true, does[Q3W_LIGHTNING], ent == fired.ent ? fired.times : 1);
		if (ent > 0 && ent <= MAX_SCOREBOARD)
		{
			beams[ent].time = cl.time;
			VectorCopy (end, beams[ent].end);
		}
		return true;
	}
	return false;
}

/*
Smoke for each twentieth of a second of a rocket's or a grenade's way, and a rocket's light
*/
void CL_Q3Trail (entity_t *ent, int key, vec3_t from)
{
	const char	*name = ent->model->name;
	int			weapon, i, num, step, last;
	double		then = cl.oldtime;
	dlight_t	*dl;
	vec3_t		at;
	fx_t		*f;
	qboolean	water;

	if (strncmp (name, Q3_MISSILES, strlen (Q3_MISSILES)))
		return;
	weapon = atoi (name + strlen (Q3_MISSILES));
	if (weapon == Q3W_ROCKETLAUNCHER)
	{
		dl = CL_AllocDlight (key);
		VectorCopy (ent->origin, dl->origin);
		dl->radius = 200;
		dl->die = cl.time + 0.01;
		dl->color[0] = 1;
		dl->color[1] = 0.75;
	}
	if (R_UpWeapons () && !ent->forcelink)
	{
		R_UpTrail (weapon == Q3W_PLASMAGUN ? UP_PLASMA : weapon == Q3W_BFG ? UP_GREEN : UP_FIRE, from, ent->origin, weapon == Q3W_GRENADELAUNCHER ? 0.6f : 1);
		return;
	}
	if ((weapon != Q3W_ROCKETLAUNCHER && weapon != Q3W_GRENADELAUNCHER) || ent->forcelink || cl.time <= then)
		return;
	step = (int)floor (then * 20);
	last = (int)floor (cl.time * 20);
	num = min (last - step, 8);
	for (i=1 ; i<=num ; i++)
	{
		float	part = bound (0, ((step + i) / 20.0 - then) / (cl.time - then), 1);

		at[0] = from[0] + (ent->origin[0] - from[0]) * part;
		at[1] = from[1] + (ent->origin[1] - from[1]) * part;
		at[2] = from[2] + (ent->origin[2] - from[2]) * part;
		water = Mod_PointInLeaf (at, cl.worldmodel)->contents <= CONTENTS_WATER;
		f = NewFx (FX_PUFF, at, water ? 1 : weapon == Q3W_ROCKETLAUNCHER ? 2 : 0.7);
		f->radius = water ? 3 : weapon == Q3W_ROCKETLAUNCHER ? 64 : 32;
		f->rise = water ? 10 : 0;
		f->turn = rand () % 360;
		f->skin = R_Quake3Skin (water ? "waterBubble" : "smokePuff", false);
	}
}

static void Rail (const fx_t *f, float left)
{
	vec3_t	along, off, side;
	float	length;
	byte	color[4];

	VectorSubtract (f->place.axis[0], f->place.origin, along);
	length = VectorNormalize (along);
	VectorSubtract (f->place.origin, r_origin, off);
	CrossProduct (along, off, side);
	if (!length || !VectorNormalize (side))
		return;
	color[0] = color[1] = 0;
	color[2] = 191 * left;				// id's first color for a player, blue
	color[3] = 255;
	R_Q3Ribbon (f->skin, f->place.origin, f->place.axis[0], side, 6, length / 256, color);
}

static qboolean BoltFired (int ent)
{
	return beams[ent].time && cl.time >= beams[ent].time && cl.time - beams[ent].time < 0.1;
}

static qboolean BoltFrom (int ent, vec3_t start)
{
	if (R_Q3Muzzle (ent, start))
		return true;
	if (ent >= cl.num_entities || !cl_entities[ent].model)
		return false;
	VectorCopy (cl_entities[ent].origin, start);
	start[2] += ent == cl.viewentity ? cl.viewheight - 8 : 16;
	return true;
}

// The room lit along each bolt, as along Quake's: before the frame, as its lights cast shadows
void CL_Q3BeamLights (void)
{
	beam_t	beam;
	int		i;

	memset (&beam, 0, sizeof(beam));
	for (i=1 ; i<=MAX_SCOREBOARD ; i++)
	{
		if (!BoltFired (i) || !BoltFrom (i, beam.start))
			continue;
		beam.entity = i;
		VectorCopy (beams[i].end, beam.end);
		R_BeamLights (&beam, MAX_BEAMS + i);
	}
}

static void Bolt (int ent)
{
	const char	*names[2] = {"lightningBoltNew", "lightningBolt"};
	static q3skin_t	*skin;
	vec3_t		start, along, off, side, up, turned;
	float		length;
	q3place_t	place;
	q3paint_t	paint;
	int			i, j;

	if (!skin)
		skin = R_Quake3Skin (R_Quake3HasShader (names[0]) ? names[0] : names[1], false);
	if (!BoltFrom (ent, start))
		return;
	if (R_UpWeapons ())
	{
		R_UpBeam (UP_BOLT, ent, start, beams[ent].end);
		return;
	}
	VectorSubtract (beams[ent].end, start, along);
	length = VectorNormalize (along);
	VectorSubtract (start, r_origin, off);
	CrossProduct (along, off, side);
	if (!length)
		return;
	if (!VectorNormalize (side))
		VectorCopy (vright, side);
	CrossProduct (side, along, up);
	for (i=0 ; i<4 ; i++)
	{	// four of them, an eighth of a turn apart
		for (j=0 ; j<3 ; j++)
			turned[j] = side[j] * cos (i * M_PI / 4) + up[j] * sin (i * M_PI / 4);
		R_Q3Ribbon (skin, start, beams[ent].end, turned, 8, length / 256, white);
	}
	if (length < 760)
	{	// it has struck something: id's reaches 768
		VectorMA (beams[ent].end, -16, along, place.origin);
		off[0] = rand () % 360;
		off[1] = rand () % 360;
		off[2] = rand () % 360;
		R_Q3Place (place.origin, off, &place);
		memset (&paint, 0, sizeof(paint));
		memset (paint.entity, 255, sizeof(paint.entity));
		R_Q3DrawMd3 (R_Q3Md3 ("models/weaphits/crackle.md3"), 0, 0, 0, &place, &paint);
	}
}

void CL_Q3DrawEffects (int side)
{
	fx_t		*f;
	float		gone, light;
	byte		color[4];
	q3paint_t	paint;
	dlight_t	*dl;
	vec3_t		at;
	int			i;

	for (i=1 ; i<=MAX_SCOREBOARD && side != UP_HERE ; i++)
		if (BoltFired (i))
			Bolt (i);
	for (i=0, f=fx ; i<MAX_FX ; i++, f++)
	{
		if (!f->die || cl.time >= f->die || cl.time < f->start)
			continue;
		gone = (cl.time - f->start) / (f->die - f->start);
		memset (color, 255, sizeof(color));
		if (f->kind == FX_RAIL ? side != UP_HERE : R_UpSide (side, f->place.origin))
		switch (f->kind)
		{
		case FX_SPRITE:
			if (!f->skin)
				break;			// only its light: upQuake's stands in for it
			color[0] = color[1] = color[2] = 255 * (1 - gone);
			color[3] = 84 * (1 - gone);
			R_Q3Sprite (f->skin, f->place.origin, 30 + 42 * gone, f->turn, color, f->start);
			break;
		case FX_MODEL:
			memset (&paint, 0, sizeof(paint));
			memset (paint.entity, 255, sizeof(paint.entity));
			if (f->skin == R_Quake3Skin ("railExplosion", false))
				paint.entity[0] = paint.entity[1] = 0;
			paint.ambient[0] = paint.ambient[1] = paint.ambient[2] = 1;
			paint.skin = f->skin;
			paint.began = f->start;
			R_Q3DrawMd3 (f->model, 0, 0, 0, &f->place, &paint);
			break;
		case FX_PUFF:
			VectorSubtract (f->place.origin, r_origin, at);
			if (Length (at) < f->radius * gone + 8)
				break;			// not in one's own eyes
			VectorCopy (f->place.origin, at);
			at[2] += f->rise * (cl.time - f->start);
			color[3] = f->rise ? 255 : 84 * (1 - gone);
			R_Q3Sprite (f->skin, at, f->rise ? f->radius : f->radius * gone + 8, f->turn, color, 0);
			break;
		case FX_RAIL:
			Rail (f, 1 - gone);
			break;
		default:
			break;
		}
		if (f->light && cl.time > cl.oldtime && side != UP_HERE)
		{
			light = gone < 0.5 ? 1 : 1 - (gone - 0.5) * 2;
			dl = CL_AllocDlight (-(i + 1));
			VectorCopy (f->place.origin, dl->origin);
			dl->radius = f->light * light;
			dl->die = cl.time + 0.01;
			VectorCopy (f->color, dl->color);
		}
	}
}

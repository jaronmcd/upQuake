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
/*
sv_q2native.c -- Quake II's own game, run in Quake's server

The engine's side of q2game.h: finds the library, answers what it asks of
the map, keeps its clock, takes the player's keys to it, and carries out the
level changes it asks for.  cl_q2native.c shows it all.
*/

#include "quakedef.h"
#include "gamedata.h"
#include "mapinspect.h"
#include "gameplay.h"
#include "q2native.h"
#include <SDL.h>

#ifdef _WIN32
#define	LIBRARY		"q2game.dll"
#elif defined(__APPLE__)
#define	LIBRARY		"q2game.dylib"
#else
#define	LIBRARY		"q2game.so"
#endif

#define	TICK			0.1
#define	MAX_PORTALS		1024
#define	MAX_VISITED		32				// levels in a unit

qboolean		q2n_active, q2n_quake, q2n_quake3;

static const q2game_t	*game;
static qboolean		started;			// the library has a game going
static qboolean		begun;				// and the player's in the level
static double		owed;				// time played since its last tenth
static double		msecs;				// and not yet given to the player's moves
static float		lastframe;			// how long the server's last one was
static int			ticks;

static char			*maptext;			// the level's entities, as Quake II has them
static char			world[1024];
static csnapshot_t	*areas;				// which of the map's area portals stand open
static byte			portals[MAX_PORTALS];
static qboolean		portalschanged;

// how the next level is come to
typedef enum {COME_NEW, COME_ON, COME_AGAIN, COME_SAVED} come_t;
static come_t		come;
static struct {char map[MAX_QPATH], spot[MAX_QPATH]; qboolean unit;}	going;
static char			spot[MAX_QPATH];	// where the player came into this one

// what a restart begins with, and the levels of this unit as they were left
static char			*entry;
static struct {char map[MAX_QPATH], *text;}	visited[MAX_VISITED];
static int			numvisited;
static char			*loading, *carrying;	// a save's level to begin in, and its game
static int			loadingplayer;		// and whose its player is
static int			told[NUM_Q3STATS];	// what the client has been told of Quake III's player

/*
==============================================================================

THE LIBRARY

==============================================================================
*/

static char *Keep (const char *text)
{
	char	*copy;

	if (!text)
		return NULL;
	copy = malloc (strlen (text) + 1);
	if (!copy)
		Sys_Error ("Quake II's game: out of memory for a level");
	return strcpy (copy, text);
}

static void Forget (void)
{
	while (numvisited)
		free (visited[--numvisited].text);
}

static const char *Visited (const char *map)
{
	int		i;

	for (i=0 ; i<numvisited ; i++)
		if (!strcmp (visited[i].map, map))
			return visited[i].text;
	return NULL;
}

static void Give_Up (void)
{
	char	why[512];

	snprintf (why, sizeof(why), "%s", game->Error ());
	Q2N_Stop ();
	Host_Error ("Quake II's game: %s", why);
}

static void HostPrint (int level, const char *text)
{
	if (level < 0)
		Con_DPrintf ("%s", text);
	else
		Con_Printf ("%s", text);
}

static void HostCenterPrint (const char *text)
{
	char	copy[1024];

	snprintf (copy, sizeof(copy), "%s", text);
	SCR_CenterPrint (copy);
	Con_Printf ("%s\n", copy);
}

/*
The game asks for commands as if it typed them.  It has two:
gamemap "[<film>+...][*]<level>[$<where>]", and menu_loadgame once the player's
dead.  A star begins a unit, which forgets the levels of the last.
*/
static void HostCommand (const char *text)
{
	char	arg[256], films[256] = "", then[MAX_QPATH + 32], *at, *to;

	if (!strncmp (text, "menu_loadgame", 13))
	{
		Cbuf_InsertText ("restart\n");		// ahead of whatever a script has left to do
		return;
	}
	if (sscanf (text, "gamemap \"%255[^\"]\"", arg) != 1)
	{
		Con_DPrintf ("Quake II's game asked for %s", text);
		return;
	}
	at = arg;
	memset (&going, 0, sizeof(going));
	for (;;)
	{
		to = strchr (at, '+');
		if (to)
			*to++ = 0;
		if (!strstr (at, ".cin") && !strstr (at, ".pcx"))
			break;
		snprintf (films + strlen (films), sizeof(films) - strlen (films), "%s%s", films[0] ? "+" : "", at + (*at == '*'));
		if (!to)
		{	// there's nothing after: it's over
			Con_Printf ("You've finished Quake II's campaign.\n");
			CL_FilmStart (films, "disconnect\ntogglemenu");
			return;
		}
		at = to;
	}
	if (*at == '*')
	{
		going.unit = true;
		at++;
	}
	to = strchr (at, '$');
	if (to)
	{
		*to++ = 0;
		snprintf (going.spot, sizeof(going.spot), "%s", to);
	}
	snprintf (going.map, sizeof(going.map), "%s", at);
	if (!going.map[0] || strpbrk (going.map, "/\\\";\n"))
	{
		Con_Printf ("Quake II's game asked for a level named \"%s\"\n", at);
		return;
	}
	snprintf (then, sizeof(then), "changelevel \"q2:%s\"", going.map);
	CL_FilmStart (films, then);
}

// The few that are the same in both games
static cvar_t *Shared (const char *name)
{
	static const char	*const names[] = {"skill", "sv_gravity", "sv_maxvelocity"};
	int		i;

	for (i=0 ; i<(int)(sizeof(names)/sizeof(names[0])) ; i++)
		if (!strcmp (names[i], name))
			return Cvar_FindVar ((char *)name);
	return NULL;
}

static int HostCvar (const char *name, char *value, int size)
{
	cvar_t	*v = Shared (name);

	if (!v)
		return 0;
	snprintf (value, size, "%s", v->string);
	return 1;
}

static void HostSetCvar (const char *name, const char *value)
{
	if (Shared (name))
		Cvar_Set ((char *)name, (char *)value);
}

/*
==============================================================================

THE MAP

==============================================================================
*/

static int HostNumModels (void)
{
	return Collide_NumModels (sv.worldmodel->brushes);
}

static void HostModelBounds (int model, float mins[3], float maxs[3])
{
	Collide_ModelBounds (sv.worldmodel->brushes, model, mins, maxs);
}

static void HostTrace (int model, const float *origin, const float *angles, const float start[3], const float mins[3],
	const float maxs[3], const float end[3], int mask, q2gtrace_t *out)
{
	cquery_t	query;
	ctrace_t	c;
	int			ok;

	memset (&c, 0, sizeof(c));
	VectorCopy (start, query.start);
	VectorCopy (end, query.end);
	VectorCopy (mins, query.mins);
	VectorCopy (maxs, query.maxs);
	query.mask = mask;
	if (model)
		ok = Collide_TraceModel (sv.worldmodel->brushes, model, origin, angles, &query, &c);
	else
		ok = Collide_TraceWorld (sv.worldmodel->brushes, &query, &c);
	if (!ok)
	{	// a broken map stops everything there
		memset (&c, 0, sizeof(c));
		c.allsolid = c.startsolid = true;
		c.contents = 1;
		VectorCopy (start, c.endpos);
	}
	out->allsolid = c.allsolid;
	out->startsolid = c.startsolid;
	out->fraction = c.fraction;
	VectorCopy (c.endpos, out->endpos);
	VectorCopy (c.normal, out->normal);
	out->contents = c.contents;
	out->surfaceflags = c.surfaceflags;
}

static int HostContents (int model, const float *origin, const float *angles, const float p[3])
{
	int		contents = 0;

	if (model)
		Collide_ModelContents (sv.worldmodel->brushes, model, origin, angles, p, &contents);
	else
		Collide_WorldContents (sv.worldmodel->brushes, p, &contents);
	return contents;
}

static void HostSetPortal (int portal, int open)
{
	if (portal < 0 || portal >= MAX_PORTALS || portals[portal] == (open != 0))
		return;
	portals[portal] = open != 0;
	portalschanged = true;
}

static int HostAreasConnected (int a, int b)
{
	static int		open[MAX_PORTALS][2];
	csnapshot_t		*now;
	int				i, num;

	if (portalschanged || !areas)
	{
		for (i=num=0 ; i<MAX_PORTALS ; i++)
			if (portals[i])
			{
				open[num][0] = i;
				open[num++][1] = 0;
			}
		now = Collide_Snapshot (sv.worldmodel->brushes, NULL, 0, (const int (*)[2])open, num);
		if (now)
		{
			Collide_ReleaseSnapshot (areas);
			areas = now;
		}
		portalschanged = false;
	}
	return !areas || a == b || Collide_AreasConnected (areas, a, b);
}

static void HostBoxAreas (const float mins[3], const float maxs[3], int out[2])
{
	vec3_t	p;
	int		i, k, area;

	// what's in a doorway is in two; its middle, its corners and the middles of its sides find both
	out[0] = out[1] = 0;
	for (i=0 ; i<15 && !out[1] ; i++)
	{
		for (k=0 ; k<3 ; k++)
			p[k] = i == 0 || (i > 8 && (i - 9) >> 1 != k) ? (mins[k] + maxs[k]) * 0.5f
				: (i > 8 ? (i - 9) & 1 : (i - 1) & 1<<k) ? maxs[k] : mins[k];
		area = Collide_PointArea (sv.worldmodel->brushes, p);
		if (area <= 0 || area == out[0])
			continue;
		if (!out[0])
			out[0] = area;
		else
			out[1] = area;
	}
}

// The leafs that can be heard from one: all that can be seen from any it sees
static const byte *Heard (mleaf_t *leaf)
{
	static byte		heard[MAX_MAP_LEAFS/8 + 8];
	static unsigned	serial;
	static mleaf_t	*from;
	static byte		seen[MAX_MAP_LEAFS/8 + 8];
	const byte		*more;
	int				i, k, bytes = (sv.worldmodel->numleafs + 7) >> 3;

	if (from == leaf && serial == Collide_Serial (sv.worldmodel->brushes))
		return heard;
	from = leaf;
	serial = Collide_Serial (sv.worldmodel->brushes);
	memcpy (seen, Mod_LeafPVS (leaf, sv.worldmodel), bytes);
	memcpy (heard, seen, bytes);
	for (i=0 ; i<sv.worldmodel->numleafs ; i++)
		if (seen[i >> 3] & 1<<(i & 7))
		{
			more = Mod_LeafPVS (&sv.worldmodel->leafs[i + 1], sv.worldmodel);
			for (k=0 ; k<bytes ; k++)
				heard[k] |= more[k];
		}
	return heard;
}

static int HostVisible (const float from[3], const float to[3], int hearing)
{
	vec3_t		a, b;
	mleaf_t		*leaf, *other;
	const byte	*pvs;
	int			num, area1, area2;

	VectorCopy (from, a);
	VectorCopy (to, b);
	leaf = Mod_PointInLeaf (a, sv.worldmodel);
	other = Mod_PointInLeaf (b, sv.worldmodel);
	area1 = Collide_PointArea (sv.worldmodel->brushes, a);
	area2 = Collide_PointArea (sv.worldmodel->brushes, b);
	if (area1 > 0 && area2 > 0 && !HostAreasConnected (area1, area2))
		return 0;
	num = (int)(other - sv.worldmodel->leafs) - 1;
	if (leaf == other || leaf == sv.worldmodel->leafs || num < 0)
		return 1;				// in a wall: it can't be told
	pvs = hearing ? Heard (leaf) : Mod_LeafPVS (leaf, sv.worldmodel);
	return (pvs[num >> 3] & 1<<(num & 7)) != 0;
}

static qboolean BoxSeen (mnode_t *node, const float mins[3], const float maxs[3], const byte *pvs)
{
	int		num, side;
	vec3_t	lo, hi;

	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	while (node->contents >= 0)
	{
		side = BOX_ON_PLANE_SIDE (lo, hi, node->plane);
		if (side == 1)
			node = node->children[0];
		else if (side == 2)
			node = node->children[1];
		else
		{
			if (BoxSeen (node->children[0], mins, maxs, pvs))
				return true;
			node = node->children[1];
		}
	}
	num = (int)((mleaf_t *)node - sv.worldmodel->leafs) - 1;
	return node->contents != CONTENTS_SOLID && num >= 0 && pvs[num >> 3] & 1<<(num & 7);
}

qboolean Q2N_Seen (const float mins[3], const float maxs[3], const int in[2])
{
	vec3_t	eyes;
	mleaf_t	*leaf;
	int		area;

	VectorCopy (r_refdef.vieworg, eyes);
	leaf = Mod_PointInLeaf (eyes, sv.worldmodel);
	area = Collide_PointArea (sv.worldmodel->brushes, eyes);
	if (area > 0 && in[0] > 0 && !HostAreasConnected (area, in[0]) && !(in[1] > 0 && HostAreasConnected (area, in[1])))
		return false;
	return leaf == sv.worldmodel->leafs || leaf->contents == CONTENTS_SOLID
		|| BoxSeen (sv.worldmodel->nodes, mins, maxs, Mod_LeafPVS (leaf, sv.worldmodel));
}

static void HostConfigString (int index, const char *text)
{
	static char	styles[MAX_LIGHTSTYLES][MAX_QPATH];
	client_t	*client = &svs.clients[0];
	int			style = index - Q2G_CS_LIGHTS;

	if (style < 0 || style >= MAX_LIGHTSTYLES)
		return;
	snprintf (styles[style], sizeof(styles[0]), "%s", text);
	sv.lightstyles[style] = styles[style];
	if (!client->active || !client->spawned)
		return;					// it's told them all as it comes in
	MSG_WriteByte (&client->message, svc_lightstyle);
	MSG_WriteByte (&client->message, style);
	MSG_WriteString (&client->message, styles[style]);
}

/*
One of Quake's own goes to the client the way Quake's server sends them.
*/
static void HostEffect (const q2geffect_t *e)
{
	int		i, k, type = e->type - Q2G_QUAKE;

	if (e->type < Q2G_QUAKE)
	{
		CL_Q2NEffect (e);
		return;
	}
	if (sv.datagram.cursize > MAX_DATAGRAM - 64)
		return;
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, type);
	if (type == TE_Q3IMPACT)
	{
		MSG_WriteByte (&sv.datagram, e->num[0]);
		MSG_WriteByte (&sv.datagram, e->num[1]);
	}
	else if (e->numnum)
		MSG_WriteShort (&sv.datagram, e->num[0]);
	if (type == TE_Q3FIRE)
		MSG_WriteByte (&sv.datagram, e->num[1]);
	for (i=0 ; i<e->numpos ; i++)
		for (k=0 ; k<3 ; k++)
			MSG_WriteCoord (&sv.datagram, e->pos[i][k], sv.protocolflags);
	for (k=0 ; k<3 && type == TE_Q3IMPACT ; k++)
		MSG_WriteChar (&sv.datagram, (int)(e->dir[k] * 127));
}

static const q2ghost_t	host = {
	Q2GAME_VERSION, sizeof(q2ghost_t),
	HostPrint, HostCenterPrint, HostCommand, HostCvar, HostSetCvar,
	HostNumModels, HostModelBounds, HostTrace, HostContents, HostVisible, HostBoxAreas, HostAreasConnected, HostSetPortal,
	HostConfigString, CL_Q2NSound, HostEffect, CL_Q2NFlash, Rag_Q2Death, Rag_Q2Hit,
	Quake3_Rules, Gameplay_Pair3
};

// Only the one that came with this program, from beside it
static qboolean Load (void)
{
	static qboolean	tried;
	char		name[MAX_OSPATH], *folder;
	void		*library;
	q2gopen_t	entry;

	if (tried)
		return game != NULL;
	tried = true;
	folder = SDL_GetBasePath ();
	if (!folder)
	{
		Con_Printf ("Quake II's campaign needs %s, and the program's own folder can't be found\n", LIBRARY);
		return false;
	}
	if (snprintf (name, sizeof(name), "%s%s", folder, LIBRARY) >= (int)sizeof(name))
		name[0] = 0;
	SDL_free (folder);
	library = name[0] ? SDL_LoadObject (name) : NULL;
	if (!library)
	{
		Con_Printf ("Quake II's campaign needs %s beside the program: %s\n", LIBRARY, SDL_GetError ());
		return false;
	}
	entry = (q2gopen_t)SDL_LoadFunction (library, Q2GAME_ENTRY);
	game = entry ? entry (&host) : NULL;
	if (game && (game->version != Q2GAME_VERSION || game->size != (int)sizeof(*game)))
		game = NULL;
	if (!game)
	{
		Con_Printf ("%s is from another version of this program\n", name);
		SDL_UnloadObject (library);
	}
	return game != NULL;
}

/*
==============================================================================

LEVELS

==============================================================================
*/

// What the map has for entities if it's one of the campaign's, and how many models: free() it
static char *CampaignMap (const char *name, int *nummodels)
{
	mapinfo_t	info;
	char		*bsp, *text = NULL;
	int			length;

	bsp = MapSource_LoadMap (name, &length);
	Map_InspectMemory (bsp, bsp ? length : 0, &info);
	if (bsp && info.format == MAPFORMAT_QUAKE2 && length >= 160 && (size_t)info.entityofs + info.entitylen <= (size_t)length)
		text = calloc (1, (size_t)info.entitylen + 1);
	if (text)
	{
		memcpy (text, bsp + info.entityofs, info.entitylen);
		memcpy (nummodels, bsp + 8 + 13*8 + 4, 4);		// the 14th lump's length, 48 to a model
		*nummodels = LittleLong (*nummodels) / 48;
		if (!strstr (text, "\"monster_") && !strstr (text, "\"target_changelevel\""))
		{	// an arena
			free (text);
			text = NULL;
		}
	}
	free (bsp);
	return text;
}

qboolean Q2N_IsCampaign (const char *name)
{
	int		nummodels;
	char	*text = Q2_NAME (name) ? CampaignMap (name, &nummodels) : NULL;

	free (text);
	return text != NULL;
}

qboolean Q2N_Alone (const char *name)
{
	if (!Q2_NAME (name))
		Con_Printf ("There's no Quake here to find %s in. Quake II's levels are named q2:base1\n", name);
	else if (svs.maxclients != 1 || deathmatch.value || coop.value)
		Con_Printf ("Playing with others needs Quake's own files beside Quake II's\n");
	else if (!Q2N_IsCampaign (name))
		Con_Printf ("%s isn't a level of the campaign that can be found. Arenas need Quake's own files beside Quake II's\n", name);
	else
		return Load ();
	return false;
}

/*
campaign [skill]: from its beginning, with the film it opens with
*/
static void Campaign_f (void)
{
	int		was = skill.value;

	if (cmd_source != src_command || cls.state == ca_dedicated)
		return;
	Host_FindGames ();
	if (!Q2N_IsCampaign ("q2:base1"))
	{
		Con_Printf ("Quake II's campaign isn't found: name its folder with -quake2dir\n");
		return;
	}
	if (!Load ())
		return;
	CL_Disconnect ();
	Host_ShutdownServer (false);
	Cvar_SetValue ("deathmatch", 0);
	Cvar_SetValue ("coop", 0);
	Cvar_SetValue ("skill", Cmd_Argc () > 1 ? Q_atoi (Cmd_Argv (1)) : was);
	Cbuf_InsertText ("maxplayers 1\n");
	CL_FilmStart ("ntro.cin", "map q2:base1");
}

qboolean Q2N_Wanted (void)
{
	int			nummodels;

	q2n_active = false;
	free (maptext);
	maptext = NULL;
	if (svs.maxclients != 1 || deathmatch.value || coop.value || !sv.worldmodel || !sv.worldmodel->brushes)
		return false;
	maptext = CampaignMap (sv.name, &nummodels);
	if (!maptext)
		return false;
	q2n_active = Load ();
	// whose player it is stays the same till the next level, and is what it was in a saved game
	if (come == COME_SAVED)
	{
		q2n_quake = loadingplayer == Q2G_PLAYER_QUAKE;
		q2n_quake3 = loadingplayer == Q2G_PLAYER_QUAKE3;
	}
	else if (come != COME_AGAIN || !started)
	{
		q2n_quake = !Q_strcasecmp (gameplay.string, "quake") && Q2N_HaveQuake ();
		q2n_quake3 = q2n_active && !Q_strcasecmp (gameplay.string, "quake3") && Q2N_HaveQuake () && Gameplay_HaveQuake3 ();
		if (q2n_active && !Q_strcasecmp (gameplay.string, "quake3") && !q2n_quake3)
			Con_Printf ("Playing Quake II's.\n");
	}
	if (!q2n_active)
		q2n_quake = q2n_quake3 = false;
	return q2n_active;
}

// Its player's own files, which this program's Quake III player needs too.  Any of Quake's games has them.
qboolean Q2N_HaveQuake (void)
{
	if (!com_quake2alone)
		return true;
	Con_Printf ("%s gameplay needs Quake's own files beside Quake II's\n", Q_strcasecmp (gameplay.string, "quake3") ? "Quake's" : "Quake III's");
	return false;
}

char *Q2N_MapEntities (void)
{
	const char	*end = strchr (sv.worldmodel->entities, '}');
	const char	*name;
	int			i, k;

	// Quake's models, or Quake III's, are made ready to draw as a level's begun, if it's named them
	for (i=0 ; (name = q2n_quake ? CL_Q2QModel (i) : q2n_quake3 ? CL_Q2Q3Model (i) : NULL) != NULL ; i++)
	{
		for (k=1 ; k<MAX_MODELS-1 && sv.model_precache[k] && strcmp (sv.model_precache[k], name) ; k++)
			;
		if (sv.model_precache[k] || k == MAX_MODELS-1)
			continue;
		sv.model_precache[k] = (char *)name;
		sv.models[k] = Mod_ForName ((char *)name, false);
		if (!sv.models[k])
			sv.model_precache[k] = NULL;
	}

	// the first is the world, with its name and its sky
	snprintf (world, sizeof(world), "%.*s}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 0\"\n}\n",
		end ? (int)(end - sv.worldmodel->entities) : 0, sv.worldmodel->entities);
	return world;
}

void Q2N_Leaving (void)
{
	const char	*map = sv.name + 3, *text;
	int			i;

	if (!q2n_active || !started)
		return;
	come = COME_ON;
	if (going.unit)
	{
		Forget ();
		return;
	}
	if (!begun)
		return;					// they were never in it
	for (i=0 ; i<numvisited && strcmp (visited[i].map, map) ; i++)
		;
	if (i == MAX_VISITED)
	{
		Con_Printf ("Too many levels in this unit: %s will start over\n", sv.name);
		return;
	}
	text = game->WriteLevel (false);
	if (!text)
		Give_Up ();
	if (i == numvisited)
		snprintf (visited[numvisited++].map, MAX_QPATH, "%s", map);
	else
		free (visited[i].text);
	visited[i].text = Keep (text);
}

void Q2N_Restarting (void)
{
	if (q2n_active && started)
		come = COME_AGAIN;
}

void Q2N_NewGame (void)
{
	come = COME_NEW;
}

void Q2N_Stop (void)
{
	if (game)
		game->Stop ();
	started = begun = q2n_active = q2n_quake = q2n_quake3 = false;
	if (come != COME_SAVED)
	{
		come = COME_NEW;
		Forget ();
		free (entry);
		free (loading);
		free (carrying);
		entry = loading = carrying = NULL;
	}
	Collide_ReleaseSnapshot (areas);
	areas = NULL;
}

void Q2N_Spawn (void)
{
	const char	*map = sv.name + 3, *was;
	come_t		how = come == COME_SAVED || started ? come : COME_NEW;

	Collide_ReleaseSnapshot (areas);
	areas = NULL;
	memset (portals, 0, sizeof(portals));
	portalschanged = begun = false;
	owed = msecs = 0;
	ticks = 0;
	memset (told, 0, sizeof(told));
	CL_Q2NNewMap ();

	come = COME_NEW;			// whatever comes of this
	if (how == COME_NEW || how == COME_SAVED)
	{
		if (!game->Start ())
			Give_Up ();
		started = true;
	}
	if (!game->Player (q2n_quake ? Q2G_PLAYER_QUAKE : q2n_quake3 ? Q2G_PLAYER_QUAKE3 : Q2G_PLAYER_QUAKE2))
		Give_Up ();
	if (how == COME_NEW)
	{
		Forget ();
		spot[0] = 0;
	}
	else if (how == COME_ON)
		snprintf (spot, sizeof(spot), "%s", !strcmp (going.map, map) ? going.spot : "");
	else if (!game->ReadGame (how == COME_AGAIN ? entry : carrying))
		Give_Up ();
	memset (&going, 0, sizeof(going));

	if (how == COME_NEW || how == COME_ON)
	{
		free (entry);
		entry = Keep (game->WriteGame ());
		if (!entry)
			Give_Up ();
	}
	was = how == COME_SAVED ? loading : Visited (map);
	if (!game->Spawn (map, maptext, spot, was, how != COME_SAVED))
		Give_Up ();
	free (loading);
	free (carrying);
	loading = carrying = NULL;
	CL_Q2NPrecache ();
}

/*
==============================================================================

SAVES

After the version and the comment that all saves begin with, lines of a word
and what it says.  A part's is its size, and its text follows: the game, the
level, the game as a restart has it, and each level left in this unit.  Last
is a sum of it all, so that damage no reader could tell is known for that.
==============================================================================
*/

static unsigned	sum;

static void Sum (const char *text, size_t length)
{
	while (length--)
		sum = (sum ^ (byte)*text++) * 16777619u;
}

static void Put (FILE *f, const char *text)
{
	Sum (text, strlen (text));
	fputs (text, f);
}

static void PutPart (FILE *f, const char *kind, const char *text, const char *map)
{
	Put (f, va ("%s %i%s%s\n", kind, (int)strlen (text), map ? " " : "", map ? map : ""));
	Put (f, text);
}

const char *Q2N_Save (FILE *f)
{
	static char	*ready[2];
	int			i;

	if (!f)
	{	// made before there's a file, so that one there already is only lost to one that's whole
		if (!begun)
			return "the game hasn't begun";
		for (i=0 ; i<2 ; i++)
		{
			free (ready[i]);
			ready[i] = Keep (i ? game->WriteLevel (true) : game->WriteGame ());
			if (!ready[i])
				return game->Error ();
		}
		return NULL;
	}
	sum = 2166136261u;
	Put (f, va ("map %s\n", sv.name + 3));
	if (q2n_quake)
		Put (f, "gameplay quake\n");
	if (q2n_quake3)
		Put (f, "gameplay quake3\n");
	if (spot[0])
		Put (f, va ("spot %s\n", spot));
	for (i=0 ; i<2 ; i++)
	{
		PutPart (f, i ? "level" : "game", ready[i], NULL);
		free (ready[i]);
		ready[i] = NULL;
	}
	PutPart (f, "entry", entry, NULL);
	for (i=0 ; i<numvisited ; i++)
		PutPart (f, "left", visited[i].text, visited[i].map);
	fprintf (f, "sum %08x\n", sum);
	fprintf (f, "end\n");
	return NULL;
}

// Nothing's changed till all of it is known to be good
static char			coming[MAX_QPATH], comingspot[MAX_QPATH];
static char			*parts[3];			// the game, the level and the entry
static struct {char map[MAX_QPATH], *text;}	levels[MAX_VISITED];
static int			numlevels;
static int			comingplayer;

static void DropLoad (void)
{
	int		i;

	for (i=0 ; i<3 ; i++)
	{
		free (parts[i]);
		parts[i] = NULL;
	}
	while (numlevels)
		free (levels[--numlevels].text);
	coming[0] = comingspot[0] = 0;
	comingplayer = Q2G_PLAYER_QUAKE2;
}

static qboolean ReadPart (FILE *f, int length, char **part, char *problem, int size)
{
	if (length < 1 || length > 64*1024*1024 || *part)
	{
		snprintf (problem, size, "it's damaged");
		return false;
	}
	*part = malloc ((size_t)length + 1);
	if (!*part || fread (*part, 1, length, f) != (size_t)length)
	{
		snprintf (problem, size, "it stops short");
		return false;
	}
	(*part)[length] = 0;
	Sum (*part, length);
	return true;
}

/*
What's wrong with what's been read, or NULL.  A save is taken only once the
game being played is over, so all that can be asked of it is asked first:
that each part can be read, and is of the map it says, as that map is here.
*/
static const char *Unfit (void)
{
	static char	problem[300];
	const char	*wrong;
	char		*text, *at, name[MAX_QPATH + 4];
	int			i, nummodels;

	for (i=0 ; i<3 ; i+=2)
	{
		wrong = game->Check (parts[i], NULL, 0, false);
		if (wrong)
			return wrong;
	}
	for (i=-1 ; i<numlevels ; i++)
	{
		const char	*map = i < 0 ? coming : levels[i].map;

		snprintf (name, sizeof(name), "q2:%s", map);
		text = CampaignMap (name, &nummodels);
		if (!text)
		{
			snprintf (problem, sizeof(problem), "%s isn't a level of the campaign here", map);
			return problem;
		}
		wrong = game->Check (i < 0 ? parts[1] : levels[i].text, map, nummodels, i < 0);
		if (!wrong && i < 0 && comingspot[0])
		{	// where a restart begins
			snprintf (problem, sizeof(problem), "\"%s\"", comingspot);
			for (at=text ; *at && Q_strncasecmp (at, problem, strlen (problem)) ; at++)
				;
			if (!*at)
			{
				snprintf (problem, sizeof(problem), "%s has no place called %s", map, comingspot);
				wrong = problem;
			}
		}
		free (text);
		if (wrong)
			return wrong;
	}
	return NULL;
}

const char *Q2N_ReadSave (FILE *f, char *problem, int size)
{
	static const char	*const names[3] = {"game", "level", "entry"};
	char	line[256], kind[16], text[MAX_QPATH], map[MAX_QPATH], name[MAX_QPATH + 4];
	const char	*wrong;
	unsigned	before, given;
	int		i, length;

	DropLoad ();
	sum = 2166136261u;
	snprintf (problem, size, "it's damaged");
	if (!Load ())
	{
		snprintf (problem, size, "%s isn't here", LIBRARY);
		return NULL;
	}
	while (fgets (line, sizeof(line), f))
	{
		text[0] = map[0] = 0;
		before = sum;
		Sum (line, strlen (line));
		if (sscanf (line, "%15s %63s %63s", kind, text, map) < 1)
			break;
		length = atoi (text);
		if (!strcmp (kind, "end"))
		{
			if (!coming[0] || !parts[0] || !parts[1] || !parts[2])
				break;
			// looking for the map is what finds Quake II's files, so it's first
			snprintf (name, sizeof(name), "q2:%s", coming);
			if (!Host_MapReady (name))
			{
				snprintf (problem, size, "%s can't be played", coming);
				break;
			}
			wrong = Unfit ();
			if (wrong)
			{
				snprintf (problem, size, "%s", wrong);
				break;
			}
			return va ("q2:%s", coming);
		}
		if (!strcmp (kind, "sum"))
		{
			if (sscanf (text, "%8x", &given) != 1 || given != before)
				break;
			continue;
		}
		if (!strcmp (kind, "map") && !strpbrk (text, "/\\\";:"))
			strcpy (coming, text);
		else if (!strcmp (kind, "gameplay"))
		{
			if (strcmp (text, "quake") && strcmp (text, "quake3"))
			{
				snprintf (problem, size, "this version doesn't know %s's gameplay", text);
				break;
			}
			if (com_quake2alone)
			{
				snprintf (problem, size, "its player needs Quake's own files, which aren't here");
				break;
			}
			if (!strcmp (text, "quake3") && Gameplay_Lacks ("quake3"))
			{
				snprintf (problem, size, "its player is Quake III's, who needs %s", Gameplay_Lacks ("quake3"));
				break;
			}
			comingplayer = !strcmp (text, "quake3") ? Q2G_PLAYER_QUAKE3 : Q2G_PLAYER_QUAKE;
		}
		else if (!strcmp (kind, "spot"))
			strcpy (comingspot, text);
		else if (!strcmp (kind, "left"))
		{
			if (numlevels == MAX_VISITED || !map[0] || strpbrk (map, "/\\\";:"))
				break;
			strcpy (levels[numlevels].map, map);
			levels[numlevels].text = NULL;
			if (!ReadPart (f, length, &levels[numlevels++].text, problem, size))
				break;
		}
		else
		{
			for (i=0 ; i<3 && strcmp (names[i], kind) ; i++)
				;
			if (i == 3)
			{
				snprintf (problem, size, "this version doesn't know its %s", kind);
				break;
			}
			if (!ReadPart (f, length, &parts[i], problem, size))
				break;
		}
	}
	DropLoad ();
	return NULL;
}

void Q2N_DropSave (void)
{
	DropLoad ();
	if (come == COME_SAVED)
	{
		come = COME_NEW;
		Q2N_Stop ();
	}
}

// It's good, and the server's stopped: the next level spawned is the save's
void Q2N_TakeSave (void)
{
	int		i;

	come = COME_NEW;
	Q2N_Stop ();
	come = COME_SAVED;
	carrying = parts[0];
	loading = parts[1];
	entry = parts[2];
	loadingplayer = comingplayer;
	memset (parts, 0, sizeof(parts));
	for (i=0 ; i<numlevels ; i++)
	{
		strcpy (visited[i].map, levels[i].map);
		visited[i].text = levels[i].text;
	}
	numvisited = numlevels;
	numlevels = 0;
	strcpy (spot, comingspot);
}

/*
==============================================================================

THE FRAME

==============================================================================
*/

typedef struct {q2gentity_t e; int tick;} kept_t;

static kept_t		kept[3][Q2G_MAXENTITIES];	// by number: the last three tenths of a second
static q2nentity_t	pairs[2][Q2G_MAXENTITIES];	// from those, the last two pairs of them
static int			numpairs[2];
static q2gview_t	views[3];
static vec3_t		places[2];			// the player's, over the server's last two frames
static float		carried[3];			// how far the game itself last moved them, and when
static int			carriedtick;
static float		step;
static double		steptime;

static void Remember (void)
{
	const q2gentity_t	*list;
	int		i, k, num, old;

	num = game->Entities (&list);
	ticks++;
	views[2] = views[1];
	views[1] = views[0];
	game->View (&views[0]);
	if (ticks == 1)
		views[1] = views[2] = views[0];
	memcpy (pairs[1], pairs[0], numpairs[0] * sizeof(pairs[0][0]));
	numpairs[1] = numpairs[0];
	numpairs[0] = 0;
	old = (ticks + 2) % 3;
	for (i=0 ; i<num && i<Q2G_MAXENTITIES ; i++)
	{
		const q2gentity_t	*e = &list[i];
		q2nentity_t			*p = &pairs[0][numpairs[0]];
		kept_t				*was;

		if (e->number < 1 || e->number >= Q2G_MAXENTITIES)
			continue;
		numpairs[0]++;
		was = &kept[old][e->number];
		p->now = *e;
		p->before = was->e;
		p->fresh = was->tick != ticks - 1 || was->e.model[0] != e->model[0] || was->e.model[1] != e->model[1]
			|| e->event == 6 || e->event == 7;		// id's EV_PLAYER_TELEPORT and EV_OTHER_TELEPORT
		for (k=0 ; k<3 ; k++)
			if (fabs (was->e.origin[k] - e->origin[k]) > 512)
				p->fresh = true;
		if (p->fresh)
		{
			p->before = *e;
			if (e->event != 6 && e->event != 7)
				VectorCopy (e->oldorigin, p->before.origin);	// what's just been thrown comes from the hand
		}
		kept[ticks % 3][e->number].e = *e;
		kept[ticks % 3][e->number].tick = ticks;
	}
}

static void Turn (const float turned[3])
{
	int		i;

	for (i=0 ; i<3 ; i++)
		cl.viewangles[i] = i == PITCH ? cl.viewangles[i] + turned[i] : anglemod (cl.viewangles[i] + turned[i]);
	while (cl.viewangles[PITCH] > 180)
		cl.viewangles[PITCH] -= 360;
	while (cl.viewangles[PITCH] < -180)
		cl.viewangles[PITCH] += 360;
	cl.viewangles[ROLL] = 0;
}

static void Use (const char *name)
{
	const char	*argv[4] = {"use"};
	char		copy[64], *word;
	int			argc = 1;

	snprintf (copy, sizeof(copy), "%s", name);
	for (word=strtok (copy, " ") ; word && argc<4 ; word=strtok (NULL, " "))
		argv[argc++] = word;
	if (!game->Command (argc, argv, name))
		Give_Up ();
}

static void Impulse (int impulse)
{
	static const char	*const weapons[] = {"", "Blaster", "Shotgun", "Super Shotgun", "Machinegun", "Chaingun",
		"Grenade Launcher", "Rocket Launcher", "HyperBlaster", "Railgun"};
	const char	*one[1] = {NULL};

	if (q2n_quake3 && ((impulse >= 1 && impulse <= 9) || impulse == Q2IMP_BFG))
	{
		const char	*choice[2] = {"q3weapon", impulse == Q2IMP_BFG ? "9" : va ("%i", impulse)};

		if (!game->Command (2, choice, choice[1]))
			Give_Up ();
	}
	else if (q2n_quake3 && impulse > Q2IMP_BFG && impulse < Q2IMP_USEITEM)
		;							// they've nothing of the kind
	else if (impulse >= 1 && impulse <= 9)
		Use (weapons[impulse]);
	else switch (impulse)
	{
	case 10:	one[0] = "weapnext"; break;
	case Q2IMP_HELP:	one[0] = "help"; break;
	case Q2IMP_INVENTORY:	one[0] = "inven"; break;
	case 12:	one[0] = "weapprev"; break;
	case Q2IMP_GRENADES:	Use ("Grenades"); break;
	case Q2IMP_BFG:		Use ("BFG10K"); break;
	case Q2IMP_QUAD:	Use ("Quad Damage"); break;
	case Q2IMP_QUAD + 1:	Use ("Invulnerability"); break;
	case Q2IMP_QUAD + 2:	Use ("Environment Suit"); break;
	case Q2IMP_QUAD + 3:	Use ("Rebreather"); break;
	case Q2IMP_QUAD + 4:	Use ("Silencer"); break;
	case Q2IMP_POWERARMOR:	Use ("Power Shield"); break;
	case Q2IMP_NEXTITEM:	one[0] = "invnext"; break;
	case Q2IMP_PREVITEM:	one[0] = "invprev"; break;
	case Q2IMP_USEITEM:	one[0] = "invuse"; break;
	}
	if (one[0] && !game->Command (1, one, ""))
		Give_Up ();
}

qboolean Q2N_Command (void)
{
	static const char	*const names[] = {"use", "drop", "give", "god", "notarget", "noclip", "help", "inven", "invnext",
		"invprev", "invnextw", "invprevw", "invnextp", "invprevp", "invuse", "invdrop", "weapprev", "weapnext", "weaplast",
		"kill", "putaway", "wave"};
	const char	*argv[80];
	int			i, argc = Cmd_Argc ();

	if (!q2n_active || !begun || !argc)
		return false;
	if (!Q_strcasecmp (Cmd_Argv (0), "sv_setpos") && (argc == 4 || argc == 6))
	{
		vec3_t	to;

		for (i=0 ; i<3 ; i++)
			to[i] = Q_atof (Cmd_Argv (i + 1));
		if (!game->Place (to))
			Give_Up ();
		for (i=0 ; i<2 && argc==6 ; i++)
			cl.viewangles[i] = Q_atof (Cmd_Argv (i + 4));
		return true;
	}
	for (i=0 ; i<(int)(sizeof(names)/sizeof(names[0])) && Q_strcasecmp (Cmd_Argv (0), (char *)names[i]) ; i++)
		;
	if (i == sizeof(names)/sizeof(names[0]))
		return false;
	if (argc > 80)
		argc = 80;
	for (i=0 ; i<argc ; i++)
		argv[i] = Cmd_Argv (i);
	if (!game->Command (argc, argv, argc > 1 ? Cmd_Args () : ""))
		Give_Up ();
	return true;
}

/*
What a player of Quake's has, where its status bar and its view look for it
*/
static void MirrorQuake (edict_t *ent, const q2gview_t *v)
{
	static const struct {int bit; char *model; int ammo; float kick;} guns[] =
	{
		{IT_AXE, "progs/v_axe.mdl", -1, 0}, {IT_SHOTGUN, "progs/v_shot.mdl", 0, -2}, {IT_SUPER_SHOTGUN, "progs/v_shot2.mdl", 0, -4},
		{IT_NAILGUN, "progs/v_nail.mdl", 1, -2}, {IT_SUPER_NAILGUN, "progs/v_nail2.mdl", 1, -2}, {IT_GRENADE_LAUNCHER, "progs/v_rock.mdl", 2, -2},
		{IT_ROCKET_LAUNCHER, "progs/v_rock2.mdl", 2, -2}, {IT_LIGHTNING, "progs/v_light.mdl", 3, -2},
	};
	static int		flashes;
	float			kick = ent->v.punchangle[0];
	int				i;

	ent->v.items = v->items;
	ent->v.ammo_shells = v->ammo[0];
	ent->v.ammo_nails = v->ammo[1];
	ent->v.ammo_rockets = v->ammo[2];
	ent->v.ammo_cells = v->ammo[3];
	ent->v.weapon = v->weapon;
	ent->v.currentammo = 0;
	kick = kick < -10 * host_frametime ? kick + 10 * host_frametime : 0;
	for (i=0 ; i<(int)(sizeof(guns)/sizeof(guns[0])) && guns[i].bit!=v->weapon ; i++)
		;
	if (i < (int)(sizeof(guns)/sizeof(guns[0])))
	{
		if (guns[i].ammo >= 0)
			ent->v.currentammo = v->ammo[guns[i].ammo];
		if (!v->dead && !v->intermission)
			ent->v.weaponmodel = PR_SetEngineString (guns[i].model);
		ent->v.weaponframe = v->gunframe;
		if (v->flashes != flashes && !v->dead)
		{
			ent->v.effects = EF_MUZZLEFLASH;
			kick = guns[i].kick;
		}
	}
	flashes = v->flashes;
	ent->v.punchangle[0] = kick;
	ent->v.punchangle[1] = ent->v.punchangle[2] = 0;
}

/*
And one of Quake III's, whose status bar goes by its own numbers
*/
static void MirrorQuake3 (edict_t *ent, const q2gview_t *v)
{
	static char	*const bodies[NUM_Q3WEAPONS] = {"", Q3_BODIES "1", Q3_BODIES "2", Q3_BODIES "3", Q3_BODIES "4", Q3_BODIES "5",
		Q3_BODIES "6", Q3_BODIES "7", Q3_BODIES "8", Q3_BODIES "9"};
	const q2g3view_t	*q = &v->quake3;
	client_t	*client = &svs.clients[0];
	int			i, now[NUM_Q3STATS];

	VectorCopy (vec3_origin, ent->v.punchangle);
	ent->v.weaponframe = 0;
	if (!v->dead && !v->intermission && q->weapon > 0 && q->weapon < NUM_Q3WEAPONS)
		ent->v.weaponmodel = PR_SetEngineString (bodies[q->weapon]);	// the client knows how it's held
	memset (now, 0, sizeof(now));
#define	STAT(which)	now[(which) - STAT_Q3FIRST]
	STAT (STAT_Q3MODE) = 1;
	STAT (STAT_Q3WEAPON) = q->weapon;
	STAT (STAT_Q3WEAPONS) = q->weapons;
	for (i=1 ; i<NUM_Q3WEAPONS ; i++)
		STAT (STAT_Q3AMMO + i) = q->ammo[i];
	STAT (STAT_Q3TORSO) = q->torso;
	STAT (STAT_Q3HOLDABLE) = q->holdable;
	STAT (STAT_Q3PICKUP) = q->pickup | (q->pickups & 255) << 8;
	for (i=1 ; i<NUM_Q3POWERUPS ; i++)
		STAT (STAT_Q3POWERUP + i - 1) = q->powerups[i];
	STAT (STAT_Q3HITS) = q->hits;
	STAT (STAT_Q3FIRING) = q->firing;
	STAT (STAT_Q3LAND) = q->land | (q->lands & 255) << 8;
	STAT (STAT_Q3REWARD) = q->reward | (q->rewards & 255) << 8;
#undef STAT
	for (i=0 ; i<NUM_Q3STATS ; i++)
		if (now[i] != told[i])
		{
			MSG_WriteByte (&client->message, svc_updatestat);
			MSG_WriteByte (&client->message, STAT_Q3FIRST + i);
			MSG_WriteLong (&client->message, now[i]);
			told[i] = now[i];
		}
}

// What either feels, by what's changed
static void MirrorHurt (edict_t *ent, const q2gview_t *v)
{
	static int		health, armor;
	static float	picked;
	client_t		*client = &svs.clients[0];
	int				i, taken;

	ent->v.armorvalue = v->armor;
	taken = armor - v->armor;
	if (v->health < health && health > 0 && (health <= 100 || health - v->health > 1 || taken > 0))
	{	// but not a megahealth wearing off
		MSG_WriteByte (&client->message, svc_damage);
		MSG_WriteByte (&client->message, taken > 0 && taken < 256 ? taken : 0);
		MSG_WriteByte (&client->message, health - v->health < 256 ? health - v->health : 255);
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (&client->message, v->hurtfrom[i], sv.protocolflags);
	}
	health = v->health;
	armor = v->armor;
	if (v->picked > picked && !q2n_quake3)
	{
		MSG_WriteByte (&client->message, svc_stufftext);
		MSG_WriteString (&client->message, "bf\n");
	}
	picked = v->picked;
}

/*
Quake's own player, for what of the engine asks after them.  They have no
body there, and nothing QuakeC does to them is run.
*/
static void Mirror (edict_t *ent, const q2gview_t *v)
{
	VectorCopy (v->origin, ent->v.origin);
	VectorCopy (v->velocity, ent->v.velocity);
	VectorCopy (v->mins, ent->v.mins);
	VectorCopy (v->maxs, ent->v.maxs);
	VectorSubtract (v->maxs, v->mins, ent->v.size);
	ent->v.view_ofs[0] = ent->v.view_ofs[1] = 0;
	ent->v.view_ofs[2] = v->viewheight;
	ent->v.health = v->health;
	ent->v.movetype = MOVETYPE_NONE;
	ent->v.solid = SOLID_NOT;
	ent->v.model = ent->v.weaponmodel = PR_SetEngineString ("");
	ent->v.modelindex = 0;
	ent->v.items = 0;
	ent->v.effects = 0;
	ent->v.takedamage = 0;
	ent->v.deadflag = v->dead ? 2 : 0;
	ent->v.waterlevel = v->waterlevel;
	ent->v.nextthink = 0;
	ent->v.flags = FL_CLIENT | (v->onground ? FL_ONGROUND : 0);
	if (v->player == Q2G_PLAYER_QUAKE)
		MirrorQuake (ent, v);
	else if (v->player == Q2G_PLAYER_QUAKE3)
		MirrorQuake3 (ent, v);
	else
		VectorCopy (vec3_origin, ent->v.punchangle);
	if (v->player != Q2G_PLAYER_QUAKE2)
		MirrorHurt (ent, v);
	SV_LinkEdict (ent, false);
}

void Q2N_Physics (edict_t *ent)
{
	client_t	*client = &svs.clients[0];
	q2gcmd_t	cmd;
	q2gview_t	v;
	vec3_t		turned, eyes, was;
	int			i;

	if (!client->spawned || cls.signon != SIGNONS)
		return;					// nobody's there yet to see it
	if (!begun)
	{
		VectorCopy (vec3_origin, cl.viewangles);	// the game turns them from there
		if (!game->Begin (client->name))
			Give_Up ();
		begun = true;
		memset (kept, 0, sizeof(kept));
		numpairs[0] = numpairs[1] = 0;
		step = 0;
		carriedtick = -1;
		Remember ();
		VectorCopy (views[0].origin, places[0]);
		VectorCopy (views[0].origin, places[1]);
	}

	i = (int)ent->v.impulse;
	ent->v.impulse = 0;
	if (i)
		Impulse (i);

	lastframe = host_frametime;
	msecs += host_frametime * 1000;
	game->View (&v);
	VectorCopy (v.origin, was);
	memset (&cmd, 0, sizeof(cmd));
	cmd.msec = msecs > 250 ? 250 : (int)msecs;
	msecs = msecs > 250 ? 0 : msecs - cmd.msec;
	cmd.attack = ent->v.button0 != 0;
	cmd.any = ent->v.button0 || ent->v.button2;
	VectorCopy (cl.viewangles, cmd.angles);
	cmd.forwardmove = client->cmd.forwardmove;
	cmd.sidemove = client->cmd.sidemove;
	cmd.upmove = ent->v.button2 ? 200 : client->cmd.upmove;
	VectorCopy (v.origin, eyes);
	eyes[2] += v.viewheight;
	cmd.lightlevel = CL_Q2NLightLevel (eyes);
	if (cmd.msec)
	{
		if (!game->Think (&cmd, turned))
			Give_Up ();
		Turn (turned);
	}
	VectorCopy (places[0], places[1]);
	game->View (&v);
	if (v.onground && v.origin[2] - was[2] > 7.8 && v.origin[2] - was[2] < 20 && fabs (v.velocity[2]) < 1)
	{	// up a stair: the eyes take a tenth of a second over it
		step = v.origin[2] - was[2];
		steptime = sv.time;
	}

	owed += host_frametime;
	while (owed >= TICK - 0.0001)
	{
		owed = owed > TICK ? owed - TICK : 0;
		VectorCopy (v.origin, was);
		if (!game->Frame (turned))
			Give_Up ();
		Turn (turned);
		Remember ();
		game->View (&v);
		VectorSubtract (v.origin, was, carried);		// a lift, or a push
		carriedtick = ticks;
		if (Length (carried) > 80)
			VectorCopy (vec3_origin, carried);
		VectorAdd (places[1], carried, places[1]);
	}
	VectorCopy (v.origin, places[0]);
	for (i=0 ; i<3 ; i++)
		if (fabs (places[0][i] - places[1][i]) > 64)
		{
			VectorCopy (places[0], places[1]);
			break;
		}
	Mirror (ent, &v);
}

/*
==============================================================================

WHAT'S SHOWN

==============================================================================
*/

const q2game_t *Q2N_Game (void)
{
	return game;
}

// How far through its last frame the server's time is shown to be, when there are more pictures than frames of its
static float Through (void)
{
	float	f;

	if (!host_tween || cls.timedemo || lastframe <= 0)
		return 1;
	f = host_serverowed / lastframe;
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

// And so of the tenth of a second: below 0 is in the one before
static float Blend (void)
{
	float	b = (owed - (1 - Through ()) * lastframe) / TICK;

	return b > 1 ? 1 : b;
}

int Q2N_Bring (const char *classname)
{
	return begun && q2n_active ? game->Bring (classname) : 0;
}

int Q2N_Hurt (int damage, qboolean bodies)
{
	return begun && q2n_active ? game->Hurt (damage, bodies) : 0;
}

qboolean Q2N_Dead (int number)
{
	return begun && q2n_active && game->Dead (number);
}

qboolean Q2N_Stands (int number)
{
	return begun && q2n_active && game->Stands (number);
}

qboolean Q2N_Lives (int number)
{
	return begun && q2n_active && game->Lives (number);
}

int Q2N_Entities (const q2nentity_t **out, float *blend)
{
	float	b = Blend ();
	int		which = b < 0 && ticks > 2;

	*blend = b < 0 ? (which ? (b + 1 < 0 ? 0 : b + 1) : 0) : b;
	*out = pairs[which];
	return begun && q2n_active ? numpairs[which] : 0;
}

qboolean Q2N_Intermission (void)
{
	return begun && q2n_active && views[0].intermission;
}

qboolean Q2N_View (q2nview_t *out)
{
	float	b = Blend (), t = Through (), left;
	int		i, which = b < 0 && ticks > 2;

	if (!begun || !q2n_active)
		return false;
	out->now = views[which];
	out->before = views[which + 1];
	out->blend = b < 0 ? (which ? (b + 1 < 0 ? 0 : b + 1) : 0) : b;
	out->ticks = ticks;
	for (i=0 ; i<3 ; i++)
	{
		out->origin[i] = places[1][i] + (places[0][i] - places[1][i]) * t;
		if (carriedtick == ticks)		// what carries them is drawn on its way still, so they are
			out->origin[i] -= carried[i] * (1 - b);
	}
	left = 1 - (sv.time - steptime) * 10;
	out->stepped = left > 0 && left <= 1 ? step * left : 0;
	return true;
}

void Q2N_Describe (void)
{
	Con_Printf ("Quake II's own game%s, in %s%s%s\n", q2n_quake ? " with Quake's player" : q2n_quake3 ? " with Quake III's player" : "", sv.name, spot[0] ? ", from " : "", spot);
	if (begun)
		Con_Printf ("health %i, at %i %i %i, %i entities, %i tenths of a second\n", views[0].health, (int)views[0].origin[0],
			(int)views[0].origin[1], (int)views[0].origin[2], numpairs[0], ticks);
}

void Q2N_Init (void)
{
	static char	*const names[] = {"use", "drop", "inven", "invnext", "invprev", "invnextw", "invprevw", "invnextp",
		"invprevp", "invuse", "invdrop", "weapprev", "weapnext", "weaplast", "putaway", "wave"};
	int		i;

	CL_FilmInit ();
	Cmd_AddCommand ("campaign", Campaign_f);
	for (i=0 ; i<(int)(sizeof(names)/sizeof(names[0])) ; i++)
		Cmd_AddCommand (names[i], Cmd_ForwardToServer);
}

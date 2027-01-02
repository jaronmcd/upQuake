/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-03,
2026-12-09, 2026-12-13, 2026-12-16, 2026-12-27, 2026-12-28, 2026-12-29,
2026-12-31.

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

#include "quakedef.h"
#include "q2native.h"
#include "q3native.h"
#include "gameplay.h"
#include "launcher.h"

extern cvar_t	pausable;

int	current_skill;

void Mod_Print (void);

/*
==================
Host_Quit_f
==================
*/

extern void M_Menu_Quit_f (void);

void Host_Quit_f (void)
{
	if (key_dest != key_console && cls.state != ca_dedicated)
	{
		M_Menu_Quit_f ();
		return;
	}
	CL_Disconnect ();
	Host_ShutdownServer(false);

	Sys_Quit ();
}

/*
==================
Host_Relaunch

Starts the program again as it was started, but for the game: its base
folder (NULL for the same one), its folder there, and a command to begin
with (NULL for none) in place of those it was given.  Doesn't return.
==================
*/
static void Host_Relaunch (game_t rules, const char *root, const char *folder, const char *then, qboolean launcher)
{
	static char	*argv[MAX_NUM_ARGVS + 12];
	static char	base[MAX_OSPATH], name[MAX_OSPATH], command[MAX_QPATH + 32], rootswitch[16];
	int			i, n = 0;
	qboolean	skipping = false;

	snprintf (rootswitch, sizeof(rootswitch), rules == GAME_QUAKE ? "-basedir" : "-%sdir", Game_Key (rules));
	Q_strncpy (name, (char *)folder, sizeof(name) - 1);
	argv[n++] = com_argv[0];
	for (i=1 ; i<com_argc && n < MAX_NUM_ARGVS ; i++)
	{
		if (!com_argv[i])
			continue;
		if (com_argv[i][0] == '+')
			skipping = true;		// it runs to the next switch
		else if (com_argv[i][0] == '-')
			skipping = root && !Q_strcasecmp (com_argv[i], "-path");	// so does this, of another base folder
		if (skipping || !Q_strcasecmp (com_argv[i], "-hipnotic") || !Q_strcasecmp (com_argv[i], "-rogue")
			|| !Q_strcasecmp (com_argv[i], "-launcher"))
			continue;
		if (!Q_strcasecmp (com_argv[i], "-game") || !Q_strcasecmp (com_argv[i], "-rules")
			|| (root && !Q_strcasecmp (com_argv[i], rootswitch)))
		{
			i++;
			continue;
		}
		argv[n++] = com_argv[i];
	}
	if (root)
	{
		Q_strncpy (base, (char *)root, sizeof(base) - 1);
		argv[n++] = rootswitch;
		argv[n++] = base;
	}
	if (rules != GAME_QUAKE)
	{
		argv[n++] = "-rules";
		argv[n++] = (char *)Game_Key (rules);
	}
	else if (!Q_strcasecmp (name, "hipnotic"))
		argv[n++] = "-hipnotic";
	else if (!Q_strcasecmp (name, "rogue"))
		argv[n++] = "-rogue";
	else if (Q_strcasecmp (name, GAMENAME))
	{
		argv[n++] = "-game";
		argv[n++] = name;
	}
	if (launcher)
		argv[n++] = "-launcher";
	if (then)
	{
		snprintf (command, sizeof(command), "+%s", then);
		argv[n++] = command;
	}
	argv[n] = NULL;

	if (host_initialized)
	{
		CL_Disconnect ();
		Host_ShutdownServer (false);
	}
	Sys_Restart (argv);
}

/*
==================
Host_RestartIn

Starts the game again in another game folder, with a command to begin with
(NULL for none).  The rest of the command line it was started with goes along
==================
*/
void Host_RestartIn (const char *folder, const char *then)
{
	Host_Relaunch (GAME_QUAKE, NULL, folder, then, false);
}

// Quake II's campaign and Quake III can be played by themselves, in glquake
static qboolean Host_PlaysAlone (void)
{
#ifdef GLQUAKE
	return true;
#else
	return false;
#endif
}

#define	CANT_PLAY	"%s by itself needs glquake"

qboolean	com_quake3alone;

/*
==================
Host_RestartGame

Everything asked for is looked at first, so a wrong choice leaves what's
running as it is
==================
*/
const char *Host_RestartGame (game_t rules, const char *root, const char *folder, const char *map, const char *then)
{
	static char	why[MAX_OSPATH + 80];
	char		command[MAX_QPATH + 8], file[MAX_QPATH + 16];
	gamedata_t	*data;
	mapinfo_t	info;
	mapstatus_t	status = MAP_MISSING;
	void		*bsp;
	int			length;

	if (rules != GAME_QUAKE && Host_PlaysAlone ())
	{
		if (!GameData_Find (rules, root ? root : MapSource_Root (rules), NULL, NULL, 0))
		{
			snprintf (why, sizeof(why), "%s isn't in %s", Game_Title (rules), root ? root : "any folder looked in");
			return why;
		}
		if (root)
			MapSource_SetRoot (rules, root);
		if (map && rules == GAME_QUAKE3)
		{
			if (strlen (map) >= MAX_QPATH - 12)
				return "That map has too long a name";
			snprintf (command, sizeof(command), "map \"%s\"", map);
			then = command;
		}
		else if (map)
		{
			snprintf (command, sizeof(command), "q2:%s", map);
			if (strlen (map) >= MAX_QPATH - 12 || !Q2N_IsCampaign (command))
			{
				snprintf (why, sizeof(why), "%.64s isn't a level of the campaign. Arenas need Quake: start it, then map q2:%.64s", map, map);
				return why;
			}
			snprintf (command, sizeof(command), "map \"q2:%s\"", map);
			then = command;
		}
		Host_Relaunch (rules, root, Game_Folder (rules), then, false);
		return NULL;
	}
	if (rules != GAME_QUAKE)
	{
		snprintf (why, sizeof(why), CANT_PLAY, Game_Title (rules));
		return why;
	}
	if (!GameData_Find (rules, root ? root : com_basedir, folder, NULL, 0))
	{
		snprintf (why, sizeof(why), "%s/%s holds no game", root ? root : com_basedir, folder);
		return why;
	}
	if (map)
	{
		if (strlen (map) < MAX_QPATH - 10 && (data = GameData_Mount (rules, root ? root : com_basedir, folder)) != NULL)
		{
			snprintf (file, sizeof(file), "maps/%s.bsp", map);
			bsp = GameData_Load (data, file, &length);
			if (bsp)
				status = Map_InspectMemory (bsp, length, &info);
			free (bsp);
			GameData_Unmount (data);
		}
		if (status != MAP_PLAYABLE || !info.entitylen)
		{
			snprintf (why, sizeof(why), "%.64s can't be played there", map);
			return why;
		}
		snprintf (command, sizeof(command), "map \"%s\"", map);
		then = command;
	}
	Host_Relaunch (GAME_QUAKE, root, folder, then, false);
	return NULL;
}

/*
==================
Host_FindGames

Where Quake II and III are: -quake2dir and -quake3dir, the folders added in
the launcher, or else beside Quake
==================
*/
static const char *Host_LauncherList (void)
{
	return va("%s/launcher.cfg", COM_UserRoot ());
}

void Host_FindGames (void)
{
	static qboolean	found;
	char			root[GAMEDATA_PATH];
	int				game, i;

	if (found)
		return;
	found = true;
	for (game=GAME_QUAKE2 ; game<NUM_GAMES ; game++)
	{
		i = COM_CheckParm (va("-%sdir", Game_Key (game)));
		if (i && i < com_argc-1)
		{
			MapSource_SetRoot (game, com_argv[i+1]);
			continue;
		}
		Launcher_ListedRoot (Host_LauncherList (), game, root, sizeof(root));
		if (root[0] || GameData_Search (game, com_basedir, root, sizeof(root)))
			MapSource_SetRoot (game, root);
	}
}

// the game by itself, if it's found
static qboolean Host_PlayAlone (game_t rules)
{
	Host_FindGames ();
	if (!GameData_Find (rules, MapSource_Root (rules), NULL, NULL, 0))
		return false;
	com_quake2alone = rules == GAME_QUAKE2;
	com_quake3alone = rules == GAME_QUAKE3;
	return true;
}

/*
==================
Host_ChooseGame

Opens the launcher when -launcher asks for it, when the rules asked for
can't be played, or when there's no Quake where it's looked for.  Nothing
of any game's is needed or loaded yet.
==================
*/
void Host_ChooseGame (void)
{
	char			message[160];
	const char		*error, *why = NULL;
	launchchoice_t	choice;
	int				i, rules = GAME_QUAKE;

	COM_FindBaseDir ();
	i = COM_CheckParm ("-rules");
	if (i)
		rules = i < com_argc-1 ? Game_Named (com_argv[i+1]) : -1;
	message[0] = 0;
	if (rules < 0)
		snprintf (message, sizeof(message), "-rules takes quake, quake2 or quake3");
	else if (rules != GAME_QUAKE && !Host_PlaysAlone ())
		snprintf (message, sizeof(message), CANT_PLAY, Game_Title (rules));
	if (COM_CheckParm ("-dedicated"))
	{
		if (message[0])
			Sys_Error ("%s", message);
		if (rules != GAME_QUAKE)
			Sys_Error ("A dedicated server can't host %s", rules == GAME_QUAKE2 ? "Quake II's campaign" : "Quake III by itself");
		return;
	}
	if (!message[0] && !COM_CheckParm ("-launcher") && rules != GAME_QUAKE)
	{
		if (Host_PlayAlone (rules))
			return;
		snprintf (message, sizeof(message), "%s isn't found: add its folder here", Game_Title (rules));
	}
	else if (!message[0] && !COM_CheckParm ("-launcher"))
	{
		i = COM_CheckParm ("-game");		// one that's complete by itself needs no id1
		if (COM_CheckParm ("-path") || COM_CheckParm ("-playback") || GameData_Find (GAME_QUAKE, com_basedir, NULL, NULL, 0)
			|| (i && i < com_argc-1 && GameData_Find (GAME_QUAKE, com_basedir, com_argv[i+1], NULL, 0)))
			return;
		for (rules=GAME_QUAKE2 ; Host_PlaysAlone () && rules<NUM_GAMES ; rules++)
		{	// nor is one wanted beside Quake II or III
			i = COM_CheckParm (va("-%sdir", Game_Key (rules)));
			if (!i && !GameData_Find (rules, com_basedir, NULL, NULL, 0))
				continue;
			Host_FindGames ();
			if (!i)
				MapSource_SetRoot (rules, com_basedir);
			if (Host_PlayAlone (rules))
				return;
		}
		if (COM_CheckParm ("-basedir"))
			snprintf (message, sizeof(message), "There's no Quake in %s", com_basedir);
	}

	COM_CreatePath (va("%s/", COM_UserRoot ()));
	for ( ; ; )
	{
		Launcher_Open (com_basedir, Host_LauncherList (), why ? why : message[0] ? message : NULL);
		for (i=GAME_QUAKE2 ; i<NUM_GAMES ; i++)
		{
			int		at = COM_CheckParm (va("-%sdir", Game_Key (i)));

			if (at && at < com_argc-1)
				Launcher_AddRoot (i, com_argv[at+1]);
		}
		i = Launcher_Run (&choice, &error);
		Launcher_Close ();
		if (error)
			Sys_Error ("%s%sThe launcher couldn't open: %s", message, message[0] ? "\n" : "", error);
		if (!i)
			Sys_Quit ();
		why = Host_RestartGame (choice.game, choice.root, choice.folder, choice.map[0] ? choice.map : NULL, NULL);
	}
}

void Host_Launcher_f (void)
{
	if (com_quake3alone)
		Host_Relaunch (GAME_QUAKE3, NULL, Game_Folder (GAME_QUAKE3), NULL, true);
	if (cls.state == ca_dedicated)
	{
		Con_Printf ("A dedicated server has no launcher\n");
		return;
	}
	Host_Relaunch (com_quake2alone ? GAME_QUAKE2 : GAME_QUAKE, NULL, COM_GameFolder (), NULL, true);
}

/*
==================
Host_Game_f

game [folder]: the game's folder, and the others the base folder holds;
named, the game starts again in it.  Everything loaded comes from the
game's folder, and what's written goes to the user's for it, so it changes only so
==================
*/
static void ListGameFolder (const char *name, void *context)
{
	Con_Printf ("%s%s\n", name, Q_strcasecmp ((char *)name, (char *)COM_GameFolder ()) ? "" : " (this one)");
}

void Host_Game_f (void)
{
	if (Cmd_Argc () < 2)
	{
		Con_Printf ("game <folder>: start again in another game folder.  In %s:\n", com_basedir);
		COM_ListGameFolders (ListGameFolder, NULL);
		return;
	}
	if (!Q_strcasecmp (Cmd_Argv (1), (char *)COM_GameFolder ()))
	{
		Con_Printf ("The game is in %s already\n", COM_GameFolder ());
		return;
	}
	if (!COM_IsGameFolder (Cmd_Argv (1)))
	{
		Con_Printf ("%s/%s holds no game (a pak, progs.dat or maps)\n", com_basedir, Cmd_Argv (1));
		return;
	}
	if (cls.state == ca_dedicated)
	{
		Con_Printf ("A dedicated server changes its game folder with -game\n");
		return;
	}
	Host_RestartIn (Cmd_Argv (1), NULL);
}


/*
==================
Host_Status_f
==================
*/
void Host_Status_f (void)
{
	client_t	*client;
	int			seconds;
	int			minutes;
	int			hours = 0;
	int			j;
	void		(*print) (char *fmt, ...);
	
	if (cmd_source == src_command)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
		print = Con_Printf;
	}
	else
		print = SV_ClientPrintf;

	print ("host:    %s\n", Cvar_VariableString ("hostname"));
	print ("version: %4.2f\n", VERSION);
	if (tcpipAvailable)
		print ("tcp/ip:  %s\n", my_tcpip_address);
	if (ipxAvailable)
		print ("ipx:     %s\n", my_ipx_address);
	print ("map:     %s\n", sv.name);
	print ("players: %i active (%i max)\n\n", net_activeconnections, svs.maxclients);
	for (j=0, client = svs.clients ; j<svs.maxclients ; j++, client++)
	{
		if (!client->active)
			continue;
		seconds = client->netconnection ? (int)(net_time - client->netconnection->connecttime) : 0;
		minutes = seconds / 60;
		if (minutes)
		{
			seconds -= (minutes * 60);
			hours = minutes / 60;
			if (hours)
				minutes -= (hours * 60);
		}
		else
			hours = 0;
		print ("#%-2u %-16.16s  %3i  %2i:%02i:%02i\n", j+1, client->name, (int)client->edict->v.frags, hours, minutes, seconds);
		print ("   %s\n", client->netconnection ? client->netconnection->address : client->bot ? "bot" : "");
	}
}


/*
==================
Host_God_f

Sets client to godmode
==================
*/
void Host_God_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_GODMODE;
	if (!((int)sv_player->v.flags & FL_GODMODE) )
		SV_ClientPrintf ("godmode OFF\n");
	else
		SV_ClientPrintf ("godmode ON\n");
}

void Host_Notarget_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_NOTARGET;
	if (!((int)sv_player->v.flags & FL_NOTARGET) )
		SV_ClientPrintf ("notarget OFF\n");
	else
		SV_ClientPrintf ("notarget ON\n");
}

qboolean noclip_anglehack;

void Host_Noclip_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	if (sv_player->v.movetype != MOVETYPE_NOCLIP)
	{
		noclip_anglehack = true;
		sv_player->v.movetype = MOVETYPE_NOCLIP;
		SV_ClientPrintf ("noclip ON\n");
	}
	else
	{
		noclip_anglehack = false;
		sv_player->v.movetype = MOVETYPE_WALK;
		SV_ClientPrintf ("noclip OFF\n");
	}
}

/*
==================
Host_SetPos_f

Developer test: "sv_setpos x y z [pitch yaw]" puts the player there, still
and looking that way; "sv_setpos" alone says where the player is.  Like
the other cheats it does nothing in deathmatch.
==================
*/
void Host_SetPos_f (void)
{
	int		i;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	if (Cmd_Argc () < 4)
	{
		SV_ClientPrintf ("sv_setpos %.0f %.0f %.0f %.0f %.0f\n", sv_player->v.origin[0],
			sv_player->v.origin[1], sv_player->v.origin[2], sv_player->v.v_angle[0], sv_player->v.v_angle[1]);
		return;
	}

	for (i=0 ; i<3 ; i++)
		sv_player->v.origin[i] = Q_atof (Cmd_Argv (i+1));
	VectorCopy (vec3_origin, sv_player->v.velocity);
	if (Cmd_Argc () >= 6)
	{
		sv_player->v.angles[0] = Q_atof (Cmd_Argv (4));
		sv_player->v.angles[1] = Q_atof (Cmd_Argv (5));
		sv_player->v.angles[2] = 0;
		sv_player->v.fixangle = true;
	}
	SV_LinkEdict (sv_player, false);
}

/*
==================
Host_Fly_f

Sets client to flymode
==================
*/
void Host_Fly_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	if (sv_player->v.movetype != MOVETYPE_FLY)
	{
		sv_player->v.movetype = MOVETYPE_FLY;
		SV_ClientPrintf ("flymode ON\n");
	}
	else
	{
		sv_player->v.movetype = MOVETYPE_WALK;
		SV_ClientPrintf ("flymode OFF\n");
	}
}


/*
==================
Host_Ping_f

==================
*/
void Host_Ping_f (void)
{
	int		i, j;
	float	total;
	client_t	*client;
	
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	SV_ClientPrintf ("Client ping times:\n");
	for (i=0, client = svs.clients ; i<svs.maxclients ; i++, client++)
	{
		if (!client->active)
			continue;
		total = 0;
		for (j=0 ; j<NUM_PING_TIMES ; j++)
			total+=client->ping_times[j];
		total /= NUM_PING_TIMES;
		SV_ClientPrintf ("%4i %s\n", (int)(total*1000), client->name);
	}
}

/*
===============================================================================

SERVER TRANSITIONS

===============================================================================
*/


/*
======================
Host_InspectMap

What the map of that name is, from its header alone
======================
*/
mapstatus_t Host_InspectMap (const char *name, mapinfo_t *info)
{
	char		path[MAX_QPATH];
	FILE		*file;
	int			length;
	mapstatus_t	status;
	game_t		game;
	void		*bsp;

	memset (info, 0, sizeof(*info));
	MapSource_Split (name, &game);
	if (game != GAME_QUAKE)
	{
		if (strlen (name) + sizeof("maps/.bsp") > sizeof(path))
			return MAP_MISSING;
		Host_FindGames ();
		bsp = MapSource_LoadMap (name, &length);
		if (!bsp)
			return MAP_MISSING;
		status = Map_InspectMemory (bsp, length, info);
		free (bsp);
		if (info->format != (game == GAME_QUAKE2 ? MAPFORMAT_QUAKE2 : MAPFORMAT_QUAKE3) && status != MAP_MALFORMED)
			return MAP_UNRECOGNIZED;	// not a map that game could have played
		return status;
	}
	if (!*name || snprintf (path, sizeof(path), "maps/%s.bsp", name) >= (int)sizeof(path))
		return MAP_MISSING;
	length = COM_FOpenFile (path, &file);
	if (!file)
		return MAP_MISSING;
	status = Map_InspectStream (file, length < 0 ? 0 : length, info);
	fclose (file);
	if (status == MAP_PLAYABLE && !info->entitylen)
		return MAP_MALFORMED;		// a brush model can do without entities, a level can't
	return status;
}

/*
======================
Host_CheckArena

Whether glquake can draw another game's map, by doing all but drawing it:
its textures and all, before anything's given up for it.  Why not, if not,
and the report.  Its entities, as Quake's code will have them, are the
caller's to free: asked for them, Quake III's isn't drawn even that far, as
no picture it lacks keeps it from being played.
======================
*/
typedef struct
{
	game_t		game;
	q2report_t	quake2;
	q3report_t	quake3;
} arenareport_t;

static void *LoadFrom (void *context, const char *name, int *length)
{
	return GameData_Load (context, name, length);
}

static void ListFrom (void *context, const char *prefix, const char *suffix, void (*found) (const char *name, void *to), void *to)
{
	GameData_List (context, prefix, suffix, found, to);
}

static qboolean Host_CheckArena (const char *name, arenareport_t *report, char *why, int size, char **entities)
{
	gamedata_t	*data;
	q2map_t		map2;
	q3map_t		map3;
	q3files_t	files = {LoadFrom, ListFrom, NULL};
	const char	*base = MapSource_Split (name, &report->game);
	void		*bsp;
	int			length;
	qboolean	ok;

	Host_FindGames ();
	memset (&report->quake2, 0, sizeof(report->quake2));
	memset (&report->quake3, 0, sizeof(report->quake3));
	if (report->game == GAME_QUAKE || !Quake2_ArenaName (base, strlen (base)) || strlen (name) + sizeof("maps/.bsp") > MAX_QPATH)
	{
		snprintf (why, size, "no name for another game's map");
		return false;
	}
	snprintf (why, size, "its files can't be read");
	data = GameData_Mount (report->game, MapSource_Root (report->game), NULL);
	bsp = MapSource_LoadMap (name, &length);
	ok = data && bsp;
	if (ok && report->game == GAME_QUAKE2)
	{
		ok = Quake2_Convert (bsp, length, LoadFrom, data, &map2, why, size);
		report->quake2 = map2.report;
		if (ok && entities)
			*entities = Quake2_Entities (&map2);
		Quake2_Free (&map2);
		if (ok)
		{
			ok = GameData_Quake2Palette (data, NULL);
			if (!ok)
				snprintf (why, size, "Quake II's palette is missing or damaged");
		}
	}
	else if (ok)
	{
		files.context = data;
		ok = Quake3_Convert (bsp, length, entities ? NULL : &files, &map3, why, size);
		report->quake3 = map3.report;
		if (ok && entities)
			*entities = Quake3_Entities (&map3);
		Quake3_Free (&map3);
	}
	free (bsp);
	GameData_Unmount (data);
#ifndef GLQUAKE
	if (ok)
		snprintf (why, size, "only glquake can draw it");
	return false;
#else
	if (ok && cls.state == ca_dedicated)
	{
		snprintf (why, size, "a dedicated server can't host it");
		return false;
	}
	return ok;
#endif
}

static void PrintClasses (const mapclasses_t *seen, mapuse_t use, const char *says)
{
	int		i, n = 0;

	for (i=0 ; i<seen->num ; i++)
		if (seen->kinds[i].use == use)
			Con_Printf ("%s%i %s", n++ ? ", " : says, seen->kinds[i].count, seen->kinds[i].name);
	if (n)
		Con_Printf ("\n");
}

static void PrintQuake2 (const q2report_t *r)
{
	Con_Printf ("%i faces (%i lit, %i sky, %i liquid), %i textures, %i leafs in %i clusters, %i models\n",
		r->faces, r->lit, r->sky, r->liquid, r->textures, r->leafs, r->clusters, r->models);
	Con_Printf ("sky %s, %i ladders past Quake's jump\n", r->skybox, r->ladders);
	if (r->animated)
		Con_Printf ("%i textures animate\n", r->animated);
	if (r->glass)
		Con_Printf ("%i faces of glass\n", r->glass);
	if (r->flowing)
		Con_Printf ("%i faces flow: drawn still\n", r->flowing);
	if (r->switched)
		Con_Printf ("%i faces lit by lights that switch: drawn with them on\n", r->switched);
	if (r->portals)
		Con_Printf ("%i sides of area portals: taken as open\n", r->portals);
	if (r->missing)
		Con_Printf ("%i textures missing, the first %s\n", r->missing, r->firstmissing);
	PrintClasses (&r->entities, MAPENT_USED, "used: ");
	PrintClasses (&r->entities, MAPENT_STILL, "stand still: ");
	PrintClasses (&r->entities, MAPENT_LEFT, "left out: ");
}

static void PrintQuake3 (const q3report_t *r)
{
	Con_Printf ("%i surfaces (%i curves, %i meshes, %i sky), %i triangles, %i shaders, %i lightmaps\n",
		r->surfaces, r->patches, r->meshes, r->sky, r->triangles, r->shaders, r->lightmaps);
	Con_Printf ("%i leafs in %i clusters, %i models, %i jump pads\n", r->leafs, r->clusters, r->models, r->pads);
	if (r->flares)
		Con_Printf ("%i flares: not drawn\n", r->flares);
	if (r->fogs)
		Con_Printf ("%i bodies of fog\n", r->fogs);
	if (r->badlight)
		Con_Printf ("no light for models that fits it: they're lit evenly\n");
	if (r->undone)
		Con_Printf ("%i shaders not drawn in full, the first %s\n", r->undone, r->firstundone);
	if (r->missing)
		Con_Printf ("%i pictures missing, the first %s\n", r->missing, r->firstmissing);
	PrintClasses (&r->entities, MAPENT_USED, "used: ");
	PrintClasses (&r->entities, MAPENT_STILL, "stand still: ");
	PrintClasses (&r->entities, MAPENT_LEFT, "left out: ");
}

static qboolean IsArena (const char *name, const mapinfo_t *info)
{
	game_t	game;

	MapSource_Split (name, &game);
	return (game == GAME_QUAKE2 && info->format == MAPFORMAT_QUAKE2) || (game == GAME_QUAKE3 && info->format == MAPFORMAT_QUAKE3);
}

/*
======================
Host_MapReady

Whether a map can be played, saying why if not.  Asked before anything of
the game that's running is given up for it.
======================
*/
qboolean Host_MapReady (const char *name)
{
	mapinfo_t	info;
	game_t		game;
	arenareport_t	report;
	char		why[160];

	if (com_quake2alone && !Q2N_Alone (name))
	{
		SCR_EndLoadingPlaque ();
		return false;
	}
	switch (Host_InspectMap (name, &info))
	{
	case MAP_PLAYABLE:
		return true;
	case MAP_UNSUPPORTED:
		if (IsArena (name, &info))
		{
			if (Host_CheckArena (name, &report, why, sizeof(why), NULL))
				return true;
			Con_Printf ("%s can't be played: %s\n", name, why);
			break;
		}
		Con_Printf ("%s is a %s map, which upQuake can't play yet\n", name, Map_FormatName (info.format));
		break;
	case MAP_UNRECOGNIZED:
		Con_Printf ("%s isn't in a map format upQuake knows\n", name);
		break;
	case MAP_MALFORMED:
		Con_Printf ("%s is damaged or incomplete\n", name);
		break;
	case MAP_MISSING:
		MapSource_Split (name, &game);
		if (game != GAME_QUAKE && !GameData_Find (game, MapSource_Root (game), NULL, NULL, 0))
			Con_Printf ("%s isn't found: name its folder with -%sdir\n", Game_Title (game), Game_Key (game));
		else
			Con_Printf ("Couldn't find a map named \"%s\"\n", name);
		break;
	}
	SCR_EndLoadingPlaque ();	// the menu puts it up before it asks
	return false;
}

/*
======================
Host_MapEntities

The entities of another game's map, as Quake's code will have them, or NULL
if it can't be played
======================
*/
char *Host_MapEntities (const char *name)
{
	arenareport_t	report;
	game_t		game;
	char		why[160], *entities = NULL;

	MapSource_Split (name, &game);
	if (game == GAME_QUAKE || !Host_CheckArena (name, &report, why, sizeof(why), &entities))
	{
		free (entities);
		return NULL;
	}
	return entities;
}

/*
======================
Host_ListArenas

Quake II's maps that are made to fight over, not through, and that can be
played.  Every map of its campaign has places for a deathmatch too.  Quake
III's are all made for that, so all are here.
======================
*/
#define	MAX_ARENAS	512

typedef struct
{
	game_t	game;
	char	names[MAX_ARENAS][MAX_QPATH];
	int		num;
} arenas_t;

static void FoundArena (const char *path, void *context)
{
	arenas_t	*found = context;
	int			length = (int)strlen (path) - 9;	// maps/ and .bsp

	if (length > 0 && Quake2_ArenaName (path + 5, length) && found->num < MAX_ARENAS)
		snprintf (found->names[found->num++], MAX_QPATH, "%s:%.*s", found->game == GAME_QUAKE2 ? "q2" : "q3", length, path + 5);
}

static int CompareArenas (const void *a, const void *b)
{
	return Q_strcasecmp ((char *)a, (char *)b);
}

static void FindArenas (game_t game, arenas_t *arenas)
{
	arenas_t	*all = calloc (1, sizeof(*all));
	gamedata_t	*data = GameData_Mount (game, MapSource_Root (game), NULL);
	mapinfo_t	info;
	char		*bsp, *text, *entities;
	int			i, length;

	if (all && data)
	{
		all->game = game;
		GameData_List (data, "maps/", ".bsp", FoundArena, all);
		qsort (all->names, all->num, sizeof(all->names[0]), CompareArenas);
	}
	for (i=0 ; all && i<all->num && arenas->num < MAX_ARENAS ; i++)
	{
		if (game == GAME_QUAKE3)
		{	// packed, they'd take a second or two to read.  One that can't be played says so when it's asked for
			strcpy (arenas->names[arenas->num++], all->names[i]);
			continue;
		}
		bsp = GameData_Load (data, va ("maps/%s.bsp", all->names[i] + 3), &length);
		text = NULL;
		if (bsp && Map_InspectMemory (bsp, length, &info) == MAP_UNSUPPORTED && IsArena (all->names[i], &info))
			text = calloc (1, (size_t)info.entitylen + 1);
		if (text)
			memcpy (text, bsp + info.entityofs, info.entitylen);
		if (text && strstr (text, "\"info_player_deathmatch\"") && !strstr (text, "\"monster_"))
		{
			entities = Host_MapEntities (all->names[i]);
			if (entities)
				strcpy (arenas->names[arenas->num++], all->names[i]);
			free (entities);
		}
		free (text);
		free (bsp);
	}
	GameData_Unmount (data);
	free (all);
}

static const arenas_t *Arenas (void)
{
	static arenas_t	*arenas;

	if (!arenas)
	{	// what's installed doesn't change while it runs
		arenas = calloc (1, sizeof(*arenas));
		if (!arenas)
			return NULL;
		Host_FindGames ();
		FindArenas (GAME_QUAKE2, arenas);
		FindArenas (GAME_QUAKE3, arenas);
	}
	return arenas;
}

void Host_ListArenas (void (*found) (const char *name, void *context), void *context)
{
#ifdef GLQUAKE
	// nor by Quake II with no Quake beside it, which has only its campaign
	const arenas_t	*arenas = cls.state == ca_dedicated || com_quake2alone ? NULL : Arenas ();
	int				i;

	for (i=0 ; arenas && i<arenas->num ; i++)
		found (arenas->names[i], context);
#endif
}

/*
======================
Host_NextLevel

Where QuakeC goes from another game's map.  Quake's own code looks for its
way out of the level, and starts again from its start map without one; here
it's the next the map names that can be played, or the same again.  Quake
III's name none: its next is the one after it by name, round and round.
======================
*/
const char *Host_NextLevel (const char *asked)
{
	static char	level[MAX_QPATH];
	arenareport_t	report;
	char		why[160];
	game_t		game;
	int			i, at = -1;
	const arenas_t	*arenas;

	if (!sv.worldmodel || !sv.worldmodel->brushes)
		return asked;
	snprintf (level, sizeof(level), "%s", sv.name);
	if (Cvar_VariableValue ("samelevel"))
		return level;
	MapSource_Split (sv.name, &game);
	if (game == GAME_QUAKE3)
	{
		arenas = Arenas ();
		for (i=0 ; arenas && i<arenas->num ; i++)
			if (!Q_strcasecmp ((char *)arenas->names[i], sv.name))
				at = i;
		for (i=1 ; at >= 0 && i<arenas->num ; i++)
		{
			const char	*next = arenas->names[(at + i) % arenas->num];

			if (!strncmp (next, "q3:", 3) && Host_CheckArena (next, &report, why, sizeof(why), NULL))
			{
				snprintf (level, sizeof(level), "%s", next);
				break;
			}
		}
		return level;
	}
	Host_CheckArena (level, &report, why, sizeof(why), NULL);
	for (i=0 ; i<32 && report.quake2.nextmap[0] ; i++)
	{
		snprintf (level, sizeof(level), "q2:%s", report.quake2.nextmap);
		if (!Q_strcasecmp (level, sv.name) || Host_CheckArena (level, &report, why, sizeof(why), NULL))
			return level;
	}
	snprintf (level, sizeof(level), "%s", sv.name);
	return level;
}

/*
======================
Host_MapArgument

The map a command names, at that argument, and which comes after it.  A colon
is a word by itself to the parser, so q2:q2dm1 comes as three
======================
*/
const char *Host_MapArgument (int at, int *after)
{
	static char	name[MAX_QPATH];

	*after = at + 1;
	if (Cmd_Argc () >= at + 3 && !strcmp (Cmd_Argv (at + 1), ":") && Game_Named (Cmd_Argv (at)) >= 0)
	{
		*after = at + 3;
		snprintf (name, sizeof(name), "%s:%s", Cmd_Argv (at), Cmd_Argv (at + 2));
	}
	else
		snprintf (name, sizeof(name), "%s", Cmd_Argv (at));
	return name;
}

/*
======================
Host_MapInfo_f

mapinfo <map>: its format, and whether it can be played.  q2:<map> and
q3:<map> are the other games' own
======================
*/
void Host_MapInfo_f (void)
{
	static const char	*says[] = {"playable", "unsupported", "unrecognized", "malformed", "missing"};
	mapinfo_t			info;
	mapstatus_t			status;
	const char			*name;
	int					after;
	arenareport_t		report;
	char				why[160];

	name = Host_MapArgument (1, &after);
	if (Cmd_Argc () != after)
	{
		Con_Printf ("mapinfo <map> : what format a map is in\n");
		return;
	}
	status = Host_InspectMap (name, &info);
	if (status == MAP_UNSUPPORTED && IsArena (name, &info))
	{
		if (Host_CheckArena (name, &report, why, sizeof(why), NULL))
			Con_Printf ("%s: %s, playable\n", name, Map_FormatName (info.format));
		else
			Con_Printf ("%s: %s, unsupported: %s\n", name, Map_FormatName (info.format), why);
		if (report.game == GAME_QUAKE2)
			PrintQuake2 (&report.quake2);
		else
			PrintQuake3 (&report.quake3);
		return;
	}
	Con_Printf ("%s: %s, %s\n", name, Map_FormatName (info.format), says[status]);
}

/*
======================
Host_Map_f

handle a 
map <servername>
command from the console.  Active clients are kicked off.
======================
*/
void Host_Map_f (void)
{
	int		i, after;
	char	name[MAX_QPATH];

	if (cmd_source != src_command)
		return;
	strcpy (name, Host_MapArgument (1, &after));
	if (!Host_MapReady (name))
	{
		Bot_MapRejected ();
		return;
	}

	cls.demonum = -1;		// stop demo loop in case this fails

	CL_Disconnect ();
	Host_ShutdownServer(false);
	Bot_MapCommand ();		// a botmatch ends here, unless it asked for this map, which it sets up now the last server's gone

	key_dest = key_game;			// remove console or menu
	SCR_BeginLoadingPlaque ();

	cls.mapstring[0] = 0;
	for (i=0 ; i<Cmd_Argc() ; i++)
	{
		strcat (cls.mapstring, Cmd_Argv(i));
		strcat (cls.mapstring, " ");
	}
	strcat (cls.mapstring, "\n");

	svs.serverflags = 0;			// haven't completed an episode yet
#ifdef QUAKE2
	SV_SpawnServer (name, NULL);
#else
	SV_SpawnServer (name);
#endif
	if (!sv.active)
		return;
	
	if (cls.state != ca_dedicated)
	{
		strcpy (cls.spawnparms, "");

		for (i=after ; i<Cmd_Argc() ; i++)
		{
			strcat (cls.spawnparms, Cmd_Argv(i));
			strcat (cls.spawnparms, " ");
		}
		
		Cmd_ExecuteString ("connect local", src_command);
	}	
}

/*
==================
Host_Changelevel_f

Goes to a new map, taking all clients along
==================
*/
void Host_Changelevel_f (void)
{
#ifdef QUAKE2
	char	level[MAX_QPATH];
	char	_startspot[MAX_QPATH];
	char	*startspot;

	if (Cmd_Argc() < 2)
	{
		Con_Printf ("changelevel <levelname> : continue game on a new level\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}

	strcpy (level, Cmd_Argv(1));
	if (Cmd_Argc() == 2)
		startspot = NULL;
	else
	{
		strcpy (_startspot, Cmd_Argv(2));
		startspot = _startspot;
	}

	SV_SaveSpawnparms ();
	SV_SpawnServer (level, startspot);
#else
	char	level[MAX_QPATH];
	int		after;

	strcpy (level, Host_MapArgument (1, &after));
	if (Cmd_Argc() != after)
	{
		Con_Printf ("changelevel <levelname> : continue game on a new level\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}
	if (!Host_MapReady (level))
	{
		svs.changelevel_issued = false;		// QuakeC may ask again, or for another
		Bot_LevelRejected (level);
		return;
	}
	SV_SaveSpawnparms ();
	SV_SpawnServer (level);
	while (!sv.active)
	{	// each that fails goes from the rotation, so this ends
		snprintf (level, sizeof(level), "%s", Bot_LevelFailed (level));
		if (!level[0])
		{	// nowhere to go, and nowhere to go back to: everyone leaves
			sv.active = true;
			Host_ShutdownServer (true);
			return;
		}
		SV_SpawnServer (level);
	}
#endif
}

/*
==================
Host_Restart_f

Restarts the current server for a dead player
==================
*/
void Host_Restart_f (void)
{
	char	mapname[MAX_QPATH];
#ifdef QUAKE2
	char	startspot[MAX_QPATH];
#endif

	if (cls.demoplayback || !sv.active)
		return;

	if (cmd_source != src_command)
		return;
	strcpy (mapname, sv.name);	// must copy out, because it gets cleared
								// in sv_spawnserver
	if (!Host_MapReady (mapname))
		return;
	Q2N_Restarting ();
#ifdef QUAKE2
	strcpy(startspot, sv.startspot);
	SV_SpawnServer (mapname, startspot);
#else
	SV_SpawnServer (mapname);
#endif
}

/*
==================
Host_Reconnect_f

This command causes the client to wait for the signon messages again.
This is sent just before a server changes levels
==================
*/
void Host_Reconnect_f (void)
{
	SCR_BeginLoadingPlaque ();
	cls.signon = 0;		// need new connection messages
}

/*
=====================
Host_Connect_f

User command to connect to server
=====================
*/
void Host_Connect_f (void)
{
	char	name[MAX_QPATH];
	const char *address = Cmd_Argv (1), *args = Cmd_Args ();
	size_t length;

	// The tokenizer treats ':' as a separate token. Keep it inside an
	// unquoted server address, as it does for a quoted address.
	if (Cmd_Argc () > 1 && args && *args != '"')
	{
		address = args;
		length = strcspn (address, " \t\r\n");
	}
	else
		length = strlen (address);
	if (length >= sizeof(name))
	{
		Con_Printf ("Server address is too long\n");
		return;
	}
	memcpy (name, address, length);
	name[length] = 0;
	
	cls.demonum = -1;		// stop demo loop in case this fails
	if (cls.demoplayback)
	{
		CL_StopPlayback ();
		CL_Disconnect ();
	}
	CL_EstablishConnection (name);
	Host_Reconnect_f ();
}


/*
===============================================================================

LOAD / SAVE GAME

===============================================================================
*/

#define	SAVEGAME_VERSION	5
#define	SAVEGAME_QUAKE2		6		// that, with a part on Quake II's gameplay
#define	SAVEGAME_QUAKE3		8		// or on Quake III's
#define	SAVEGAME_NATIVE		7		// Quake II's own game (sv_q2native.c)

/*
===============
Host_SavegameComment

Writes a SAVEGAME_COMMENT_LENGTH character comment describing the current 
===============
*/
void Host_SavegameComment (char *text)
{
	enum {KILLS_COLUMN = 22};
	int		i;
	char	kills[32];

	memset (text, ' ', SAVEGAME_COMMENT_LENGTH);
	for (i = 0; i < KILLS_COLUMN && cl.levelname[i]; i++)
		text[i] = cl.levelname[i];
	snprintf (kills, sizeof(kills), "kills:%3i/%3i", cl.stats[STAT_MONSTERS], cl.stats[STAT_TOTALMONSTERS]);
	for (i = 0; i < SAVEGAME_COMMENT_LENGTH - KILLS_COLUMN && kills[i]; i++)
		text[KILLS_COLUMN + i] = kills[i];
// convert space to _ to make stdio happy
	for (i=0 ; i<SAVEGAME_COMMENT_LENGTH ; i++)
		if (text[i] == ' ')
			text[i] = '_';
	text[SAVEGAME_COMMENT_LENGTH] = '\0';
}


/*
===============
Host_Savegame_f
===============
*/
void Host_Savegame_f (void)
{
	char	name[MAX_OSPATH+8];
	FILE	*f;
	int		i;
	char	comment[SAVEGAME_COMMENT_LENGTH+1];

	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Not playing a local game.\n");
		return;
	}

	if (cl.intermission)
	{
		Con_Printf ("Can't save in intermission.\n");
		return;
	}

	if (svs.maxclients != 1)
	{
		Con_Printf ("Can't save multiplayer games.\n");
		return;
	}

	if (!svs.clients[0].spawned && !sv.loadgame)
	{	// there's no player to save, unless a saved game has just put them back
		Con_Printf ("Can't save before the game has begun.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	if (strstr(Cmd_Argv(1), ".."))
	{
		Con_Printf ("Relative pathnames are not allowed.\n");
		return;
	}
		
	for (i=0 ; i<svs.maxclients ; i++)
	{
		if (svs.clients[i].active && (svs.clients[i].edict->v.health <= 0) )
		{
			Con_Printf ("Can't savegame with a dead player\n");
			return;
		}
	}

	if (q2n_active && Q2N_Save (NULL))
	{
		Con_Printf ("Can't save: %s.\n", Q2N_Save (NULL));
		return;
	}

	snprintf (name, MAX_OSPATH, "%s/%s", com_writedir, Cmd_Argv(1));
	COM_DefaultExtension (name, ".sav");
	
	Con_Printf ("Saving game to %s...\n", name);
	f = fopen (name, q2n_active ? "wb" : "w");
	if (!f)
	{
		Con_Printf ("ERROR: couldn't open.\n");
		return;
	}
	if (q2n_active)
	{
		Host_SavegameComment (comment);
		fprintf (f, "%i\n%s\n", SAVEGAME_NATIVE, comment);
		Q2N_Save (f);
		i = ferror (f);
		Con_Printf (fclose (f) || i ? "ERROR: couldn't write it.\n" : "done.\n");
		return;
	}
	
	fprintf (f, "%i\n", sv_gameplay == GAMEPLAY_QUAKE2 ? SAVEGAME_QUAKE2 : sv_gameplay == GAMEPLAY_QUAKE3 ? SAVEGAME_QUAKE3 : SAVEGAME_VERSION);
	Host_SavegameComment (comment);
	fprintf (f, "%s\n", comment);
	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
		fprintf (f, "%f\n", svs.clients->spawn_parms[i]);
	fprintf (f, "%d\n", current_skill);
	fprintf (f, "%s\n", sv.name);
	fprintf (f, "%f\n",sv.time);
	if (sv_gameplay == GAMEPLAY_QUAKE2)
		SV_Q2WriteSave (f);
	if (sv_gameplay == GAMEPLAY_QUAKE3)
		SV_Q3WriteSave (f);

// write the light styles

	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		if (sv.lightstyles[i])
			fprintf (f, "%s\n", sv.lightstyles[i]);
		else
			fprintf (f,"m\n");
	}


	ED_WriteGlobals (f);
	for (i=0 ; i<sv.num_edicts ; i++)
	{
		ED_Write (f, EDICT_NUM(i));
		fflush (f);
	}
	fclose (f);
	Con_Printf ("done.\n");
}


/*
===============
Host_LoadNative

A save of Quake II's own game, past its version
===============
*/
static void Host_LoadNative (const char *name)
{
	char		problem[300], mapname[MAX_QPATH], line[256];
	const char	*map;
	FILE		*f = fopen (name, "rb");

	if (!f)
		return;
	fgets (line, sizeof(line), f);		// the version and the comment
	fgets (line, sizeof(line), f);
	map = Q2N_ReadSave (f, problem, sizeof(problem));
	fclose (f);
	if (!map)
	{
		SCR_EndLoadingPlaque ();
		Con_Printf ("Can't load it: %s.\n", problem);
		return;
	}
	snprintf (mapname, sizeof(mapname), "%s", map);
	if (svs.maxclients != 1)
	{
		SCR_EndLoadingPlaque ();
		Con_Printf ("Can't load it: it's for maxplayers 1.\n");
		Q2N_DropSave ();
		return;
	}
	cls.demonum = -1;
	Cvar_SetValue ("deathmatch", 0);
	Cvar_SetValue ("coop", 0);
	CL_Disconnect_f ();
	Bot_MapCommand ();
	Q2N_TakeSave ();
	Gameplay_Force (GAMEPLAY_NATIVE);
	SV_SpawnServer (mapname);
	Gameplay_Force (GAMEPLAY_ASKED);
	Q2N_DropSave ();			// what's left of it, if it wasn't to be
	if (!sv.active || !q2n_active)
	{
		Con_Printf ("Couldn't load map\n");
		Host_ShutdownServer (false);
		return;
	}
	if (cls.state != ca_dedicated)
	{
		CL_EstablishConnection ("local");
		Host_Reconnect_f ();
	}
}

/*
===============
Host_Loadgame_f
===============
*/
void Host_Loadgame_f (void)
{
	char	name[MAX_OSPATH+8];
	FILE	*f;
	char	mapname[MAX_QPATH];
	float	time, tfloat;
	char	str[32768], *start;
	int		i, r;
	edict_t	*ent;
	int		entnum;
	int		version;
	float			spawn_parms[NUM_SPAWN_PARMS];

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("load <savename> : load a game\n");
		return;
	}

	snprintf (name, MAX_OSPATH, "%s/%s", com_writedir, Cmd_Argv(1));
	COM_DefaultExtension (name, ".sav");
	
// we can't call SCR_BeginLoadingPlaque, because too much stack space has
// been used.  The menu calls it before stuffing loadgame command
//	SCR_BeginLoadingPlaque ();

	Con_Printf ("Loading game from %s...\n", name);
	f = fopen (name, "r");
	if (!f)
	{
		Con_Printf ("ERROR: couldn't open.\n");
		return;
	}

	fscanf (f, "%i\n", &version);
	if (version == SAVEGAME_NATIVE)
	{
		fclose (f);
		Host_LoadNative (name);
		return;
	}
	if (version != SAVEGAME_VERSION && version != SAVEGAME_QUAKE2 && version != SAVEGAME_QUAKE3)
	{
		fclose (f);
		Con_Printf ("Savegame is version %i, not %i\n", version, SAVEGAME_VERSION);
		return;
	}
	fscanf (f, "%s\n", str);
	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
		fscanf (f, "%f\n", &spawn_parms[i]);
// this silliness is so we can load 1.06 save files, which have float skill values
	fscanf (f, "%f\n", &tfloat);
	mapname[0] = 0;
	fscanf (f, "%63s\n",mapname);
	fscanf (f, "%f\n",&time);
	if ((version == SAVEGAME_QUAKE2 && !SV_Q2ReadSave (f, str, sizeof(str)))
		|| (version == SAVEGAME_QUAKE3 && !SV_Q3ReadSave (f, str, sizeof(str))))
	{
		fclose (f);
		SCR_EndLoadingPlaque ();	// the menu puts it up before it asks
		Con_Printf ("Can't load it: %s.\n", str);
		return;
	}
	// looking for the map is what finds Quake II's files, so it's first
	if (!Host_MapReady (mapname) || (version == SAVEGAME_QUAKE2 && !Gameplay_HaveQuake2 ())
		|| (version == SAVEGAME_QUAKE3 && !Gameplay_HaveQuake3 ()))
	{
		fclose (f);
		SCR_EndLoadingPlaque ();
		SV_Q2DropSave ();
		SV_Q3DropSave ();
		return;
	}
	cls.demonum = -1;		// stop demo loop in case this fails
	current_skill = (int)(tfloat + 0.1);
	Cvar_SetValue ("skill", (float)current_skill);

#ifdef QUAKE2
	Cvar_SetValue ("deathmatch", 0);
	Cvar_SetValue ("coop", 0);
	Cvar_SetValue ("teamplay", 0);
#endif

	CL_Disconnect_f ();
	Bot_MapCommand ();		// a saved game ends a botmatch, as a map started by command does

#ifdef QUAKE2
	SV_SpawnServer (mapname, NULL);
#else
	Gameplay_Force (version == SAVEGAME_QUAKE2 ? GAMEPLAY_QUAKE2 : version == SAVEGAME_QUAKE3 ? GAMEPLAY_QUAKE3 : GAMEPLAY_QUAKE);		// it's what was saved
	SV_SpawnServer (mapname);
	Gameplay_Force (GAMEPLAY_ASKED);
#endif
	if (!sv.active)
	{
		fclose (f);
		SV_Q2DropSave ();
		SV_Q3DropSave ();
		Con_Printf ("Couldn't load map\n");
		return;
	}
	sv.paused = true;		// pause until all clients connect
	sv.loadgame = true;

// load the light styles

	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		fscanf (f, "%s\n", str);
		sv.lightstyles[i] = Hunk_Alloc (strlen(str)+1);
		strcpy (sv.lightstyles[i], str);
	}

// load the edicts out of the savegame file
	entnum = -1;		// -1 is the globals
	while (!feof(f))
	{
		for (i=0 ; i<sizeof(str)-1 ; i++)
		{
			r = fgetc (f);
			if (r == EOF || !r)
				break;
			str[i] = r;
			if (r == '}')
			{
				i++;
				break;
			}
		}
		if (i == sizeof(str)-1)
			Sys_Error ("Loadgame buffer overflow");
		str[i] = 0;
		start = str;
		start = COM_Parse(str);
		if (!com_token[0])
			break;		// end of file
		if (strcmp(com_token,"{"))
			Sys_Error ("First token isn't a brace");
			
		if (entnum == -1)
		{	// parse the global vars
			ED_ParseGlobals (start);
		}
		else
		{	// parse an edict

			ent = EDICT_NUM(entnum);
			memset (&ent->v, 0, progs->entityfields * 4);
			ent->free = false;
			ED_ParseEdict (start, ent);
	
		// link it into the bsp tree
			if (!ent->free)
				SV_LinkEdict (ent, false);
		}

		entnum++;
	}
	
	sv.num_edicts = entnum;
	sv.time = time;
	SV_Q2RestoreSave ();
	SV_Q3RestoreSave ();

	fclose (f);

	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
		svs.clients->spawn_parms[i] = spawn_parms[i];

	if (cls.state != ca_dedicated)
	{
		CL_EstablishConnection ("local");
		Host_Reconnect_f ();
	}
}

#ifdef QUAKE2
void SaveGamestate()
{
	char	name[256];
	FILE	*f;
	int		i;
	char	comment[SAVEGAME_COMMENT_LENGTH+1];
	edict_t	*ent;

	sprintf (name, "%s/%s.gip", com_writedir, sv.name);
	
	Con_Printf ("Saving game to %s...\n", name);
	f = fopen (name, "w");
	if (!f)
	{
		Con_Printf ("ERROR: couldn't open.\n");
		return;
	}
	
	fprintf (f, "%i\n", SAVEGAME_VERSION);
	Host_SavegameComment (comment);
	fprintf (f, "%s\n", comment);
//	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
//		fprintf (f, "%f\n", svs.clients->spawn_parms[i]);
	fprintf (f, "%f\n", skill.value);
	fprintf (f, "%s\n", sv.name);
	fprintf (f, "%f\n", sv.time);

// write the light styles

	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		if (sv.lightstyles[i])
			fprintf (f, "%s\n", sv.lightstyles[i]);
		else
			fprintf (f,"m\n");
	}


	for (i=svs.maxclients+1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM(i);
		if ((int)ent->v.flags & FL_ARCHIVE_OVERRIDE)
			continue;
		fprintf (f, "%i\n",i);
		ED_Write (f, ent);
		fflush (f);
	}
	fclose (f);
	Con_Printf ("done.\n");
}

int LoadGamestate(char *level, char *startspot)
{
	char	name[MAX_OSPATH];
	FILE	*f;
	char	mapname[MAX_QPATH];
	float	time, sk;
	char	str[32768], *start;
	int		i, r;
	edict_t	*ent;
	int		entnum;
	int		version;
//	float	spawn_parms[NUM_SPAWN_PARMS];

	sprintf (name, "%s/%s.gip", com_writedir, level);
	
	Con_Printf ("Loading game from %s...\n", name);
	f = fopen (name, "r");
	if (!f)
	{
		Con_Printf ("ERROR: couldn't open.\n");
		return -1;
	}

	fscanf (f, "%i\n", &version);
	if (version != SAVEGAME_VERSION)
	{
		fclose (f);
		Con_Printf ("Savegame is version %i, not %i\n", version, SAVEGAME_VERSION);
		return -1;
	}
	fscanf (f, "%s\n", str);
//	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
//		fscanf (f, "%f\n", &spawn_parms[i]);
	fscanf (f, "%f\n", &sk);
	Cvar_SetValue ("skill", sk);

	fscanf (f, "%s\n",mapname);
	fscanf (f, "%f\n",&time);

	SV_SpawnServer (mapname, startspot);

	if (!sv.active)
	{
		Con_Printf ("Couldn't load map\n");
		return -1;
	}

// load the light styles
	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		fscanf (f, "%s\n", str);
		sv.lightstyles[i] = Hunk_Alloc (strlen(str)+1);
		strcpy (sv.lightstyles[i], str);
	}

// load the edicts out of the savegame file
	while (!feof(f))
	{
		fscanf (f, "%i\n",&entnum);
		for (i=0 ; i<sizeof(str)-1 ; i++)
		{
			r = fgetc (f);
			if (r == EOF || !r)
				break;
			str[i] = r;
			if (r == '}')
			{
				i++;
				break;
			}
		}
		if (i == sizeof(str)-1)
			Sys_Error ("Loadgame buffer overflow");
		str[i] = 0;
		start = str;
		start = COM_Parse(str);
		if (!com_token[0])
			break;		// end of file
		if (strcmp(com_token,"{"))
			Sys_Error ("First token isn't a brace");
			
		// parse an edict

		ent = EDICT_NUM(entnum);
		memset (&ent->v, 0, progs->entityfields * 4);
		ent->free = false;
		ED_ParseEdict (start, ent);
	
		// link it into the bsp tree
		if (!ent->free)
			SV_LinkEdict (ent, false);
	}
	
//	sv.num_edicts = entnum;
	sv.time = time;
	fclose (f);

//	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
//		svs.clients->spawn_parms[i] = spawn_parms[i];

	return 0;
}

// changing levels within a unit
void Host_Changelevel2_f (void)
{
	char	level[MAX_QPATH];
	char	_startspot[MAX_QPATH];
	char	*startspot;

	if (Cmd_Argc() < 2)
	{
		Con_Printf ("changelevel2 <levelname> : continue game on a new level in the unit\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}

	strcpy (level, Cmd_Argv(1));
	if (Cmd_Argc() == 2)
		startspot = NULL;
	else
	{
		strcpy (_startspot, Cmd_Argv(2));
		startspot = _startspot;
	}

	SV_SaveSpawnparms ();

	// save the current level's state
	SaveGamestate ();

	// try to restore the new level
	if (LoadGamestate (level, startspot))
		SV_SpawnServer (level, startspot);
}
#endif


//============================================================================

/*
======================
Host_Name_f
======================
*/
void Host_Name_f (void)
{
	char	*newName;

	if (Cmd_Argc () == 1)
	{
		Con_Printf ("\"name\" is \"%s\"\n", cl_name.string);
		return;
	}
	if (Cmd_Argc () == 2)
		newName = Cmd_Argv(1);	
	else
		newName = Cmd_Args();
	newName[15] = 0;

	if (cmd_source == src_command)
	{
		if (Q_strcmp(cl_name.string, newName) == 0)
			return;
		Cvar_Set ("_cl_name", newName);
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	if (host_client->name[0] && strcmp(host_client->name, "unconnected") )
		if (Q_strcmp(host_client->name, newName) != 0)
			Con_Printf ("%s renamed to %s\n", host_client->name, newName);
	Q_strcpy (host_client->name, newName);
	host_client->edict->v.netname = PR_SetEngineString (host_client->name);
	
// send notification to all clients
	
	MSG_WriteByte (&sv.reliable_datagram, svc_updatename);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteString (&sv.reliable_datagram, host_client->name);
}

	
void Host_Version_f (void)
{
	Con_Printf ("Version %4.2f\n", VERSION);
	Con_Printf ("Exe: "__TIME__" "__DATE__"\n");
}

#ifdef IDGODS
void Host_Please_f (void)
{
	client_t *cl;
	int			j;
	
	if (cmd_source != src_command)
		return;

	if ((Cmd_Argc () == 3) && Q_strcmp(Cmd_Argv(1), "#") == 0)
	{
		j = Q_atof(Cmd_Argv(2)) - 1;
		if (j < 0 || j >= svs.maxclients)
			return;
		if (!svs.clients[j].active)
			return;
		cl = &svs.clients[j];
		if (cl->privileged)
		{
			cl->privileged = false;
			cl->edict->v.flags = (int)cl->edict->v.flags & ~(FL_GODMODE|FL_NOTARGET);
			cl->edict->v.movetype = MOVETYPE_WALK;
			noclip_anglehack = false;
		}
		else
			cl->privileged = true;
	}

	if (Cmd_Argc () != 2)
		return;

	for (j=0, cl = svs.clients ; j<svs.maxclients ; j++, cl++)
	{
		if (!cl->active)
			continue;
		if (Q_strcasecmp(cl->name, Cmd_Argv(1)) == 0)
		{
			if (cl->privileged)
			{
				cl->privileged = false;
				cl->edict->v.flags = (int)cl->edict->v.flags & ~(FL_GODMODE|FL_NOTARGET);
				cl->edict->v.movetype = MOVETYPE_WALK;
				noclip_anglehack = false;
			}
			else
				cl->privileged = true;
			break;
		}
	}
}
#endif


void Host_Say(qboolean teamonly)
{
	client_t *client;
	client_t *save;
	int		j;
	char	*p;
	unsigned char	text[64];
	qboolean	fromServer = false;

	if (cmd_source == src_command)
	{
		if (cls.state == ca_dedicated)
		{
			fromServer = true;
			teamonly = false;
		}
		else
		{
			Cmd_ForwardToServer ();
			return;
		}
	}

	if (Cmd_Argc () < 2)
		return;

	save = host_client;

	p = Cmd_Args();
// remove quotes if present
	if (*p == '"')
	{
		p++;
		p[Q_strlen(p)-1] = 0;
	}

// turn on color set 1
	if (!fromServer)
		sprintf (text, "%c%s: ", 1, save->name);
	else
		sprintf (text, "%c<%s> ", 1, hostname.string);

	j = sizeof(text) - 2 - Q_strlen(text);  // -2 for /n and null terminator
	if (Q_strlen(p) > j)
		p[j] = 0;

	strcat (text, p);
	strcat (text, "\n");

	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client || !client->active || !client->spawned)
			continue;
		if (teamplay.value && teamonly && client->edict->v.team != save->edict->v.team)
			continue;
		host_client = client;
		SV_ClientPrintf("%s", text);
	}
	host_client = save;

	Sys_Printf("%s", &text[1]);
}


void Host_Say_f(void)
{
	Host_Say(false);
}


void Host_Say_Team_f(void)
{
	Host_Say(true);
}


void Host_Tell_f(void)
{
	client_t *client;
	client_t *save;
	int		j;
	char	*p;
	char	text[64];

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (Cmd_Argc () < 3)
		return;

	Q_strcpy(text, host_client->name);
	Q_strcat(text, ": ");

	p = Cmd_Args();

// remove quotes if present
	if (*p == '"')
	{
		p++;
		p[Q_strlen(p)-1] = 0;
	}

// check length & truncate if necessary
	j = sizeof(text) - 2 - Q_strlen(text);  // -2 for /n and null terminator
	if (Q_strlen(p) > j)
		p[j] = 0;

	strcat (text, p);
	strcat (text, "\n");

	save = host_client;
	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client->active || !client->spawned)
			continue;
		if (Q_strcasecmp(client->name, Cmd_Argv(1)))
			continue;
		host_client = client;
		SV_ClientPrintf("%s", text);
		break;
	}
	host_client = save;
}


/*
==================
Host_Color_f
==================
*/
void Host_Color_f(void)
{
	int		top, bottom;
	int		playercolor;
	
	if (Cmd_Argc() == 1)
	{
		Con_Printf ("\"color\" is \"%i %i\"\n", ((int)cl_color.value) >> 4, ((int)cl_color.value) & 0x0f);
		Con_Printf ("color <0-13> [0-13]\n");
		return;
	}

	if (Cmd_Argc() == 2)
		top = bottom = atoi(Cmd_Argv(1));
	else
	{
		top = atoi(Cmd_Argv(1));
		bottom = atoi(Cmd_Argv(2));
	}
	
	top &= 15;
	if (top > 13)
		top = 13;
	bottom &= 15;
	if (bottom > 13)
		bottom = 13;
	
	playercolor = top*16 + bottom;

	if (cmd_source == src_command)
	{
		Cvar_SetValue ("_cl_color", playercolor);
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	host_client->colors = playercolor;
	host_client->edict->v.team = bottom + 1;

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updatecolors);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteByte (&sv.reliable_datagram, host_client->colors);
}

/*
==================
Host_Kill_f
==================
*/
void Host_Kill_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (sv_player->v.health <= 0)
	{
		SV_ClientPrintf ("Can't suicide -- allready dead!\n");
		return;
	}
	
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG(sv_player);
	PR_ExecuteProgram (pr_global_struct->ClientKill);
}


/*
==================
Host_Pause_f
==================
*/
void Host_Pause_f (void)
{
	
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}
	if (!pausable.value)
		SV_ClientPrintf ("Pause not allowed.\n");
	else
	{
		sv.paused ^= 1;

		if (sv.paused)
		{
			SV_BroadcastPrintf ("%s paused the game\n", PR_GetString(sv_player->v.netname));
		}
		else
		{
			SV_BroadcastPrintf ("%s unpaused the game\n",PR_GetString(sv_player->v.netname));
		}

	// send notification to all clients
		MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
		MSG_WriteByte (&sv.reliable_datagram, sv.paused);
	}
}

//===========================================================================


/*
==================
Host_PreSpawn_f
==================
*/
void Host_PreSpawn_f (void)
{
	if (cmd_source == src_command)
	{
		Con_Printf ("prespawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("prespawn not valid -- allready spawned\n");
		return;
	}
	
	// the signon's parts follow, a message each (SV_SendClientMessages)
	host_client->signonidx = 0;
	host_client->sendsignon = SENDSIGNON_PARTS;
}

/*
==================
Host_Spawn_f
==================
*/
void Host_Spawn_f (void)
{
	int		i;
	client_t	*client;
	edict_t	*ent;

	if (cmd_source == src_command)
	{
		Con_Printf ("spawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("Spawn not valid -- allready spawned\n");
		return;
	}

// run the entrance script
	if (sv.loadgame)
	{	// loaded games are fully inited allready
		// if this is the last client to be connected, unpause
		sv.paused = false;
	}
	else
	{
		// set up the edict
		ent = host_client->edict;

		memset (&ent->v, 0, progs->entityfields * 4);
		ent->v.colormap = NUM_FOR_EDICT(ent);
		ent->v.team = (host_client->colors & 15) + 1;
		ent->v.netname = PR_SetEngineString (host_client->name);

		// copy spawn parms out of the client_t

		for (i=0 ; i< NUM_SPAWN_PARMS ; i++)
			(&pr_global_struct->parm1)[i] = host_client->spawn_parms[i];

		// call the spawn function

		pr_global_struct->time = sv.time;
		pr_global_struct->self = EDICT_TO_PROG(sv_player);
		PR_ExecuteProgram (pr_global_struct->ClientConnect);

		if ((Sys_FloatTime() - host_client->netconnection->connecttime) <= sv.time)
			Sys_Printf ("%s entered the game\n", host_client->name);

		PR_ExecuteProgram (pr_global_struct->PutClientInServer);	
	}


// send all current names, colors, and frag counts
	SZ_Clear (&host_client->message);

// send time of update
	MSG_WriteByte (&host_client->message, svc_time);
	MSG_WriteFloat (&host_client->message, sv.time);

	for (i=0, client = svs.clients ; i<svs.maxclients ; i++, client++)
	{
		MSG_WriteByte (&host_client->message, svc_updatename);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteString (&host_client->message, client->name);
		MSG_WriteByte (&host_client->message, svc_updatefrags);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteShort (&host_client->message, client->old_frags);
		MSG_WriteByte (&host_client->message, svc_updatecolors);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteByte (&host_client->message, client->colors);
	}
	
// send all current light styles
	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		MSG_WriteByte (&host_client->message, svc_lightstyle);
		MSG_WriteByte (&host_client->message, (char)i);
		MSG_WriteString (&host_client->message, sv.lightstyles[i]);
	}

//
// send some stats
//
	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_TOTALSECRETS);
	MSG_WriteLong (&host_client->message, pr_global_struct->total_secrets);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_TOTALMONSTERS);
	MSG_WriteLong (&host_client->message, pr_global_struct->total_monsters);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_SECRETS);
	MSG_WriteLong (&host_client->message, pr_global_struct->found_secrets);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_MONSTERS);
	MSG_WriteLong (&host_client->message, pr_global_struct->killed_monsters);

	
//
// send a fixangle
// Never send a roll angle, because savegames can catch the server
// in a state where it is expecting the client to correct the angle
// and it won't happen if the game was just loaded, so you wind up
// with a permanent head tilt
	ent = EDICT_NUM( 1 + (host_client - svs.clients) );
	MSG_WriteByte (&host_client->message, svc_setangle);
	for (i=0 ; i < 2 ; i++)
		MSG_WriteAngle (&host_client->message, ent->v.angles[i], sv.protocolflags);
	MSG_WriteAngle (&host_client->message, 0, sv.protocolflags);

	SV_Q2SendStats (host_client, true);
	SV_Q3SendStats (host_client, true);
	SV_WriteClientdataToMessage (sv_player, &host_client->message);

	MSG_WriteByte (&host_client->message, svc_signonnum);
	MSG_WriteByte (&host_client->message, 3);
	host_client->sendsignon = true;
}

/*
==================
Host_Begin_f
==================
*/
void Host_Begin_f (void)
{
	if (cmd_source == src_command)
	{
		Con_Printf ("begin is not valid from the console\n");
		return;
	}

	host_client->spawned = true;
	SV_SpectateBegin (host_client);
}

//===========================================================================


/*
==================
Host_Kick_f

Kicks a user off of the server
==================
*/
void Host_Kick_f (void)
{
	char		*who;
	char		*message = NULL;
	client_t	*save;
	int			i;
	qboolean	byNumber = false;

	if (cmd_source == src_command)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
	}
	else if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	save = host_client;

	if (Cmd_Argc() > 2 && Q_strcmp(Cmd_Argv(1), "#") == 0)
	{
		i = Q_atof(Cmd_Argv(2)) - 1;
		if (i < 0 || i >= svs.maxclients)
			return;
		if (!svs.clients[i].active)
			return;
		host_client = &svs.clients[i];
		byNumber = true;
	}
	else
	{
		for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
		{
			if (!host_client->active)
				continue;
			if (Q_strcasecmp(host_client->name, Cmd_Argv(1)) == 0)
				break;
		}
	}

	if (i < svs.maxclients)
	{
		if (cmd_source == src_command)
			if (cls.state == ca_dedicated)
				who = "Console";
			else
				who = cl_name.string;
		else
			who = save->name;

		// can't kick yourself!
		if (host_client == save)
			return;

		if (Cmd_Argc() > 2)
		{
			message = COM_Parse(Cmd_Args());
			if (byNumber)
			{
				message++;							// skip the #
				while (*message == ' ')				// skip white space
					message++;
				message += Q_strlen(Cmd_Argv(2));	// skip the number
			}
			while (*message && *message == ' ')
				message++;
		}
		if (message)
			SV_ClientPrintf ("Kicked by %s: %s\n", who, message);
		else
			SV_ClientPrintf ("Kicked by %s\n", who);
		SV_DropClient (false);
	}

	host_client = save;
}

/*
===============================================================================

DEBUGGING TOOLS

===============================================================================
*/

/*
==================
Host_Give_f
==================
*/
void Host_Give_f (void)
{
	char	*t;
	int		v, w;
	eval_t	*val;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch && !host_client->privileged)
		return;

	t = Cmd_Argv(1);
	v = atoi (Cmd_Argv(2));
	if (SV_Q2Give (sv_player, t, v) || SV_Q3Give (sv_player, t, v))
		return;
	
	switch (t[0])
	{
   case '0':
   case '1':
   case '2':
   case '3':
   case '4':
   case '5':
   case '6':
   case '7':
   case '8':
   case '9':
      // MED 01/04/97 added hipnotic give stuff
      if (hipnotic)
      {
         if (t[0] == '6')
         {
            if (t[1] == 'a')
               sv_player->v.items = (int)sv_player->v.items | HIT_PROXIMITY_GUN;
            else
               sv_player->v.items = (int)sv_player->v.items | IT_GRENADE_LAUNCHER;
         }
         else if (t[0] == '9')
            sv_player->v.items = (int)sv_player->v.items | HIT_LASER_CANNON;
         else if (t[0] == '0')
            sv_player->v.items = (int)sv_player->v.items | HIT_MJOLNIR;
         else if (t[0] >= '2')
            sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (t[0] - '2'));
      }
      else
      {
         if (t[0] >= '2')
            sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (t[0] - '2'));
      }
		break;
	
    case 's':
		if (rogue)
		{
	        val = GetEdictFieldValue(sv_player, "ammo_shells1");
		    if (val)
			    val->_float = v;
		}

        sv_player->v.ammo_shells = v;
        break;		
    case 'n':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_nails1");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon <= IT_LIGHTNING)
					sv_player->v.ammo_nails = v;
			}
		}
		else
		{
			sv_player->v.ammo_nails = v;
		}
        break;		
    case 'l':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_lava_nails");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon > IT_LIGHTNING)
					sv_player->v.ammo_nails = v;
			}
		}
        break;
    case 'r':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_rockets1");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon <= IT_LIGHTNING)
					sv_player->v.ammo_rockets = v;
			}
		}
		else
		{
			sv_player->v.ammo_rockets = v;
		}
        break;		
    case 'm':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_multi_rockets");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon > IT_LIGHTNING)
					sv_player->v.ammo_rockets = v;
			}
		}
        break;		
    case 'h':
        sv_player->v.health = v;
        break;		
    case 'c':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_cells1");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon <= IT_LIGHTNING)
					sv_player->v.ammo_cells = v;
			}
		}
		else
		{
			sv_player->v.ammo_cells = v;
		}
        break;		
    case 'p':
		if (rogue)
		{
			val = GetEdictFieldValue(sv_player, "ammo_plasma");
			if (val)
			{
				val->_float = v;
				if (sv_player->v.weapon > IT_LIGHTNING)
					sv_player->v.ammo_cells = v;
			}
		}
        break;		
    }
}

edict_t	*FindViewthing (void)
{
	int		i;
	edict_t	*e;
	
	for (i=0 ; i<sv.num_edicts ; i++)
	{
		e = EDICT_NUM(i);
		if ( !strcmp (PR_GetString(e->v.classname), "viewthing") )
			return e;
	}
	Con_Printf ("No viewthing on map\n");
	return NULL;
}

/*
==================
Host_Viewmodel_f
==================
*/
void Host_Viewmodel_f (void)
{
	edict_t	*e;
	model_t	*m;

	e = FindViewthing ();
	if (!e)
		return;

	m = Mod_ForName (Cmd_Argv(1), false);
	if (!m)
	{
		Con_Printf ("Can't load %s\n", Cmd_Argv(1));
		return;
	}
	
	e->v.frame = 0;
	cl.model_precache[(int)e->v.modelindex] = m;
}

/*
==================
Host_Viewframe_f
==================
*/
void Host_Viewframe_f (void)
{
	edict_t	*e;
	int		f;
	model_t	*m;

	e = FindViewthing ();
	if (!e)
		return;
	m = cl.model_precache[(int)e->v.modelindex];

	f = atoi(Cmd_Argv(1));
	if (f >= m->numframes)
		f = m->numframes-1;

	e->v.frame = f;		
}


void PrintFrameName (model_t *m, int frame)
{
	aliashdr_t 			*hdr;
	maliasframedesc_t	*pframedesc;

	hdr = (aliashdr_t *)Mod_Extradata (m);
	if (!hdr)
		return;
	pframedesc = &hdr->frames[frame];
	
	Con_Printf ("frame %i: %s\n", frame, pframedesc->name);
}

/*
==================
Host_Viewnext_f
==================
*/
void Host_Viewnext_f (void)
{
	edict_t	*e;
	model_t	*m;
	
	e = FindViewthing ();
	if (!e)
		return;
	m = cl.model_precache[(int)e->v.modelindex];

	e->v.frame = e->v.frame + 1;
	if (e->v.frame >= m->numframes)
		e->v.frame = m->numframes - 1;

	PrintFrameName (m, e->v.frame);		
}

/*
==================
Host_Viewprev_f
==================
*/
void Host_Viewprev_f (void)
{
	edict_t	*e;
	model_t	*m;

	e = FindViewthing ();
	if (!e)
		return;

	m = cl.model_precache[(int)e->v.modelindex];

	e->v.frame = e->v.frame - 1;
	if (e->v.frame < 0)
		e->v.frame = 0;

	PrintFrameName (m, e->v.frame);		
}

/*
===============================================================================

DEMO LOOP CONTROL

===============================================================================
*/


/*
==================
Host_Startdemos_f
==================
*/
void Host_Startdemos_f (void)
{
	int		i, c;

	if (cls.state == ca_dedicated)
	{
		if (!sv.active)
			Cbuf_AddText ("map start\n");
		return;
	}

	c = Cmd_Argc() - 1;
	if (c > MAX_DEMOS)
	{
		Con_Printf ("Max %i demos in demoloop\n", MAX_DEMOS);
		c = MAX_DEMOS;
	}
	Con_Printf ("%i demo(s) in loop\n", c);

	for (i=1 ; i<c+1 ; i++)
		strncpy (cls.demos[i-1], Cmd_Argv(i), sizeof(cls.demos[0])-1);

	if (!sv.active && cls.demonum != -1 && !cls.demoplayback)
	{
		cls.demonum = 0;
		CL_NextDemo ();
	}
	else
		cls.demonum = -1;
}


/*
==================
Host_Demos_f

Return to looping demos
==================
*/
void Host_Demos_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (cls.demonum == -1)
		cls.demonum = 1;
	CL_Disconnect_f ();
	CL_NextDemo ();
}

/*
==================
Host_Stopdemo_f

Return to looping demos
==================
*/
void Host_Stopdemo_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (!cls.demoplayback)
		return;
	CL_StopPlayback ();
	CL_Disconnect ();
}

//=============================================================================

/*
==================
Host_InitCommands
==================
*/
/*
==================
Host_DebugLoadout

Debug mode: "debugmode 1" keeps every player in god mode with every
weapon and full ammo, and turns the skill up to Nightmare.  It's saved
with the config, so it stays on until turned off.  Weapons come
once per life from QuakeC's own cheat (impulse 9), so mission packs hand
out their own, and the weapon in hand is given back afterwards; ammo is
then kept full directly.  Like Quake's cheats it does nothing in deathmatch
or co-op.
==================
*/
cvar_t	debugmode = {"debugmode", "0", true};

#define	DEBUG_WEAPONS	(IT_SHOTGUN | IT_SUPER_SHOTGUN | IT_NAILGUN | IT_SUPER_NAILGUN \
						| IT_GRENADE_LAUNCHER | IT_ROCKET_LAUNCHER | IT_LIGHTNING)

static void Host_DebugCurrentAmmo (edict_t *e)
{
	dfunction_t	*f = ED_FindFunction ("W_SetCurrentAmmo");
	int			oldself = pr_global_struct->self;

	if (!f)
		return;
	pr_global_struct->self = EDICT_TO_PROG (e);
	PR_ExecuteProgram (f - pr_functions);
	pr_global_struct->self = oldself;
}

void Host_DebugLoadout (void)
{
	static float	wason;
	static float	savedweapon[MAX_SCOREBOARD];
	static qboolean	restore[MAX_SCOREBOARD];
	client_t	*c;
	edict_t		*e;
	int			i;
	qboolean	cheats, topped;

	cheats = sv.active && !deathmatch.value && !coop.value;

	if (debugmode.value != wason)
	{
		if (debugmode.value)
		{
			Cvar_Set ("skill", "3");
			Con_Printf ("Debug mode: god mode, every weapon, unlimited ammo; Nightmare from the next map or restart\n");
		}
		else if (cheats)
		{
			for (i=0, c=svs.clients ; i<svs.maxclients ; i++, c++)
				if (c->active && c->spawned)
					c->edict->v.flags = (int)c->edict->v.flags & ~FL_GODMODE;
		}
		wason = debugmode.value;
	}
	if (!debugmode.value || !cheats)
		return;

	for (i=0, c=svs.clients ; i<svs.maxclients && i<MAX_SCOREBOARD ; i++, c++)
	{
		if (!c->active || !c->spawned)
			continue;
		e = c->edict;
		e->v.flags = (int)e->v.flags | FL_GODMODE;
		if (e->v.health <= 0 || SV_Q2Loadout (e) || SV_Q3Loadout (e))
			continue;

		// the weapon in hand comes back once the cheat has run
		if (restore[i] && !e->v.impulse)
		{
			if (savedweapon[i])
				e->v.weapon = savedweapon[i];
			Host_DebugCurrentAmmo (e);
			restore[i] = false;
		}

		// every weapon: once per life, or after a new game
		if (((int)e->v.items & DEBUG_WEAPONS) != DEBUG_WEAPONS)
		{
			if (!e->v.impulse && !restore[i])
			{
				savedweapon[i] = e->v.weapon;
				e->v.impulse = 9;
				restore[i] = true;
			}
			continue;
		}

		// full ammo, without touching the weapon
		topped = false;
		if (e->v.ammo_shells < 100) { e->v.ammo_shells = 100; topped = true; }
		if (e->v.ammo_nails < 200) { e->v.ammo_nails = 200; topped = true; }
		if (e->v.ammo_rockets < 100) { e->v.ammo_rockets = 100; topped = true; }
		if (e->v.ammo_cells < 200) { e->v.ammo_cells = 200; topped = true; }
		if (topped)
			Host_DebugCurrentAmmo (e);
	}
}

void Host_InitCommands (void)
{
	Cvar_RegisterVariable (&debugmode);
	Cmd_AddCommand ("status", Host_Status_f);
	Cmd_AddCommand ("quit", Host_Quit_f);
	Cmd_AddCommand ("game", Host_Game_f);
	Cmd_AddCommand ("launcher", Host_Launcher_f);
	Cmd_AddCommand ("god", Host_God_f);
	Cmd_AddCommand ("notarget", Host_Notarget_f);
	Cmd_AddCommand ("fly", Host_Fly_f);
	Cmd_AddCommand ("map", Host_Map_f);
	Cmd_AddCommand ("mapinfo", Host_MapInfo_f);
	Cmd_AddCommand ("restart", Host_Restart_f);
	Cmd_AddCommand ("changelevel", Host_Changelevel_f);
#ifdef QUAKE2
	Cmd_AddCommand ("changelevel2", Host_Changelevel2_f);
#endif
	Cmd_AddCommand ("connect", Host_Connect_f);
	Cmd_AddCommand ("reconnect", Host_Reconnect_f);
	Cmd_AddCommand ("name", Host_Name_f);
	Cmd_AddCommand ("noclip", Host_Noclip_f);
	Cmd_AddCommand ("sv_setpos", Host_SetPos_f);
	Cmd_AddCommand ("version", Host_Version_f);
#ifdef IDGODS
	Cmd_AddCommand ("please", Host_Please_f);
#endif
	Cmd_AddCommand ("say", Host_Say_f);
	Cmd_AddCommand ("say_team", Host_Say_Team_f);
	Cmd_AddCommand ("tell", Host_Tell_f);
	Cmd_AddCommand ("color", Host_Color_f);
	Cmd_AddCommand ("kill", Host_Kill_f);
	Cmd_AddCommand ("pause", Host_Pause_f);
	Cmd_AddCommand ("spawn", Host_Spawn_f);
	Cmd_AddCommand ("begin", Host_Begin_f);
	Cmd_AddCommand ("prespawn", Host_PreSpawn_f);
	Cmd_AddCommand ("kick", Host_Kick_f);
	Cmd_AddCommand ("ping", Host_Ping_f);
	Cmd_AddCommand ("load", Host_Loadgame_f);
	Cmd_AddCommand ("save", Host_Savegame_f);
	Cmd_AddCommand ("give", Host_Give_f);

	Cmd_AddCommand ("startdemos", Host_Startdemos_f);
	Cmd_AddCommand ("demos", Host_Demos_f);
	Cmd_AddCommand ("stopdemo", Host_Stopdemo_f);

	Cmd_AddCommand ("viewmodel", Host_Viewmodel_f);
	Cmd_AddCommand ("viewframe", Host_Viewframe_f);
	Cmd_AddCommand ("viewnext", Host_Viewnext_f);
	Cmd_AddCommand ("viewprev", Host_Viewprev_f);

	Cmd_AddCommand ("mcache", Mod_Print);
	Cmd_AddCommand ("cvarlist", Cvar_List_f);
}

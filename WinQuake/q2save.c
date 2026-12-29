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
q2save.c -- Quake II's own game, saved by name (inside its library)

id's g_save.c writes its structures as they lie in memory, with functions as
their distance from another.  Any other build has those elsewhere.  Here a
save is text, and each thing in it has its field's name: numbers as such,
functions and monsters' moves by their own names (q2names.c), items by
theirs, and entities by number.  What isn't there is zero.

It's read twice.  The first time nothing's changed, but anything this build
doesn't know is found out while there's still a game to go on with.
*/

#include <stddef.h>
#include "thirdparty/quake2/game/g_local.h"
#include "q2game.h"
#include "q2save.h"
#include "q2gamelocal.h"
#include "q2quake.h"

#define	SAVE_VERSION	1

/*
i int, f float, h short, b byte: count of them
1, 2, 3 a model, a sound and a picture: their number in the save's own strings
s char array: count long
L string of its own, E entity, I item, X item's number, N inventory
M monster's move, and the rest are functions, by q2names.c's letters
*/
typedef struct {const char *name; int ofs, count; char type;} savefield_t;

#define	F(type, count, name)	{#name, (int)offsetof (THING, name), count, type}

#define	THING	edict_t
static const savefield_t	edictfields[] = {
	F('i',1,s.number), F('f',3,s.origin), F('f',3,s.angles), F('f',3,s.old_origin), F('1',1,s.modelindex), F('1',1,s.modelindex2),
	F('1',1,s.modelindex3), F('1',1,s.modelindex4), F('i',1,s.frame), F('i',1,s.skinnum), F('i',1,s.effects), F('i',1,s.renderfx),
	F('i',1,s.solid), F('2',1,s.sound), F('i',1,s.event), F('i',1,linkcount), F('i',1,svflags),
	F('f',3,mins), F('f',3,maxs), F('f',3,absmin), F('f',3,absmax), F('f',3,size), F('i',1,solid), F('i',1,clipmask), F('E',1,owner),
	F('i',1,movetype), F('i',1,flags), F('L',1,model), F('f',1,freetime), F('L',1,message), F('L',1,classname), F('i',1,spawnflags),
	F('f',1,timestamp), F('f',1,angle), F('L',1,target), F('L',1,targetname), F('L',1,killtarget), F('L',1,team), F('L',1,pathtarget),
	F('L',1,deathtarget), F('L',1,combattarget), F('E',1,target_ent), F('f',1,speed), F('f',1,accel), F('f',1,decel), F('f',3,movedir),
	F('f',3,pos1), F('f',3,pos2), F('f',3,velocity), F('f',3,avelocity), F('i',1,mass), F('f',1,air_finished), F('f',1,gravity),
	F('E',1,goalentity), F('E',1,movetarget), F('f',1,yaw_speed), F('f',1,ideal_yaw), F('f',1,nextthink), F('t',1,prethink),
	F('t',1,think), F('o',1,blocked), F('c',1,touch), F('u',1,use), F('p',1,pain), F('d',1,die), F('f',1,touch_debounce_time),
	F('f',1,pain_debounce_time), F('f',1,damage_debounce_time), F('f',1,fly_sound_debounce_time), F('f',1,last_move_time),
	F('i',1,health), F('i',1,max_health), F('i',1,gib_health), F('i',1,deadflag), F('i',1,show_hostile), F('f',1,powerarmor_time),
	F('L',1,map), F('i',1,viewheight), F('i',1,takedamage), F('i',1,dmg), F('i',1,radius_dmg), F('f',1,dmg_radius), F('i',1,sounds),
	F('i',1,count), F('E',1,chain), F('E',1,enemy), F('E',1,oldenemy), F('E',1,activator), F('E',1,groundentity),
	F('i',1,groundentity_linkcount), F('E',1,teamchain), F('E',1,teammaster), F('E',1,mynoise), F('E',1,mynoise2), F('2',1,noise_index),
	F('2',1,noise_index2), F('f',1,volume), F('f',1,attenuation), F('f',1,wait), F('f',1,delay), F('f',1,random), F('f',1,teleport_time),
	F('i',1,watertype), F('i',1,waterlevel), F('f',3,move_origin), F('f',3,move_angles), F('i',1,light_level), F('i',1,style), F('I',1,item),
	F('f',3,moveinfo.start_origin), F('f',3,moveinfo.start_angles), F('f',3,moveinfo.end_origin), F('f',3,moveinfo.end_angles),
	F('2',1,moveinfo.sound_start), F('2',1,moveinfo.sound_middle), F('2',1,moveinfo.sound_end), F('f',1,moveinfo.accel),
	F('f',1,moveinfo.speed), F('f',1,moveinfo.decel), F('f',1,moveinfo.distance), F('f',1,moveinfo.wait), F('i',1,moveinfo.state),
	F('f',3,moveinfo.dir), F('f',1,moveinfo.current_speed), F('f',1,moveinfo.move_speed), F('f',1,moveinfo.next_speed),
	F('f',1,moveinfo.remaining_distance), F('f',1,moveinfo.decel_distance), F('t',1,moveinfo.endfunc),
	F('M',1,monsterinfo.currentmove), F('i',1,monsterinfo.aiflags), F('i',1,monsterinfo.nextframe), F('f',1,monsterinfo.scale),
	F('t',1,monsterinfo.stand), F('t',1,monsterinfo.idle), F('t',1,monsterinfo.search), F('t',1,monsterinfo.walk), F('t',1,monsterinfo.run),
	F('g',1,monsterinfo.dodge), F('t',1,monsterinfo.attack), F('t',1,monsterinfo.melee), F('o',1,monsterinfo.sight),
	F('q',1,monsterinfo.checkattack), F('f',1,monsterinfo.pausetime), F('f',1,monsterinfo.attack_finished), F('f',3,monsterinfo.saved_goal),
	F('f',1,monsterinfo.search_time), F('f',1,monsterinfo.trail_time), F('f',3,monsterinfo.last_sighting), F('i',1,monsterinfo.attack_state),
	F('i',1,monsterinfo.lefty), F('f',1,monsterinfo.idle_time), F('i',1,monsterinfo.linkcount), F('i',1,monsterinfo.power_armor_type),
	F('i',1,monsterinfo.power_armor_power),
	{0}
};
#undef THING

#define	THING	gclient_t
#define	PMOVE(p)	F('i',1,p.pm_type), F('h',3,p.origin), F('h',3,p.velocity), F('b',1,p.pm_flags), F('b',1,p.pm_time), F('h',1,p.gravity), \
	F('h',3,p.delta_angles)
static const savefield_t	clientfields2[] = {
	PMOVE(ps.pmove), F('f',3,ps.viewangles), F('f',3,ps.viewoffset), F('f',3,ps.kick_angles), F('f',3,ps.gunangles), F('f',3,ps.gunoffset),
	F('1',1,ps.gunindex), F('i',1,ps.gunframe), F('f',4,ps.blend), F('f',1,ps.fov), F('i',1,ps.rdflags), F('h',MAX_STATS,ps.stats),
	F('s',MAX_INFO_STRING,pers.userinfo), F('s',16,pers.netname), F('i',1,pers.hand), F('i',1,pers.health), F('i',1,pers.max_health),
	F('i',1,pers.savedFlags), F('X',1,pers.selected_item), F('N',MAX_ITEMS,pers.inventory), F('i',1,pers.max_bullets), F('i',1,pers.max_shells),
	F('i',1,pers.max_rockets), F('i',1,pers.max_grenades), F('i',1,pers.max_cells), F('i',1,pers.max_slugs), F('I',1,pers.weapon),
	F('I',1,pers.lastweapon), F('i',1,pers.power_cubes), F('i',1,pers.score), F('i',1,pers.game_helpchanged), F('i',1,pers.helpchanged),
	F('i',1,pers.spectator), F('i',1,pers.q3weapons),
	F('i',1,pers.q3weapon), F('i',1,pers.q3holdable), F('i',NUM_Q3WEAPONS,pers.q3ammo), F('i',1,resp.enterframe), F('i',1,resp.score), F('f',3,resp.cmd_angles), F('i',1,resp.spectator),
	PMOVE(old_pmove), F('i',1,showscores), F('i',1,showinventory), F('i',1,showhelp), F('i',1,showhelpicon), F('X',1,ammo_index),
	F('i',1,buttons), F('i',1,oldbuttons), F('i',1,latched_buttons), F('i',1,weapon_thunk), F('I',1,newweapon), F('i',1,damage_armor),
	F('i',1,damage_parmor), F('i',1,damage_blood), F('i',1,damage_knockback), F('f',3,damage_from), F('f',1,killer_yaw), F('i',1,weaponstate),
	F('f',3,kick_angles), F('f',3,kick_origin), F('f',1,v_dmg_roll), F('f',1,v_dmg_pitch), F('f',1,v_dmg_time), F('f',1,fall_time),
	F('f',1,fall_value), F('f',1,damage_alpha), F('f',1,bonus_alpha), F('f',3,damage_blend), F('f',3,v_angle), F('f',1,bobtime),
	F('f',3,oldviewangles), F('f',3,oldvelocity), F('f',1,next_drown_time), F('i',1,old_waterlevel), F('i',1,breather_sound),
	F('i',1,machinegun_shots), F('i',1,anim_end), F('i',1,anim_priority), F('i',1,anim_duck), F('i',1,anim_run), F('f',1,quad_framenum),
	F('f',1,invincible_framenum), F('f',1,breather_framenum), F('f',1,enviro_framenum), F('i',1,grenade_blew_up), F('f',1,grenade_time),
	F('i',1,silencer_shots), F('2',1,weapon_sound), F('f',1,pickup_msg_time), F('f',1,respawn_time), F('f',1,quake_attack), F('f',1,quake_hum),
	F('i',1,quake3.s.time), F('i',1,quake3.s.bobcycle), F('i',1,quake3.s.flags), F('i',1,quake3.s.flagtime), F('i',1,quake3.s.weapontime),
	F('i',1,quake3.s.ground), F('i',1,quake3.s.legstimer), F('i',1,quake3.s.legsanim), F('i',1,quake3.s.torsotimer), F('i',1,quake3.s.torsoanim),
	F('i',1,quake3.s.movementdir), F('i',1,quake3.s.eflags), F('i',1,quake3.s.eventsequence), F('i',2,quake3.s.events),
	F('i',2,quake3.s.eventparms), F('i',1,quake3.s.weapon), F('i',1,quake3.s.weaponstate), F('i',1,quake3.s.viewheight),
	F('i',1,quake3.s.holdable), F('i',1,quake3.s.weapons), F('i',16,quake3.s.powerups), F('i',16,quake3.s.ammo), F('i',1,quake3.want),
	F('i',1,quake3.second), F('i',1,quake3.use), F('i',1,quake3.railhits),
	{0}
};
#undef THING

#define	THING	level_locals_t
static const savefield_t	levelfields2[] = {
	F('i',1,framenum), F('f',1,time), F('s',MAX_QPATH,level_name), F('s',MAX_QPATH,mapname), F('s',MAX_QPATH,nextmap), F('f',1,intermissiontime),
	F('L',1,changemap), F('i',1,exitintermission), F('f',3,intermission_origin), F('f',3,intermission_angle), F('E',1,sight_client),
	F('E',1,sight_entity), F('i',1,sight_entity_framenum), F('E',1,sound_entity), F('i',1,sound_entity_framenum), F('E',1,sound2_entity),
	F('i',1,sound2_entity_framenum), F('3',1,pic_health), F('i',1,total_secrets), F('i',1,found_secrets), F('i',1,total_goals),
	F('i',1,found_goals), F('i',1,total_monsters), F('i',1,killed_monsters), F('i',1,body_que), F('i',1,power_cubes),
	{0}
};
#undef THING

#define	THING	game_locals_t
static const savefield_t	gamefields[] = {
	F('s',512,helpmessage1), F('s',512,helpmessage2), F('i',1,helpchanged), F('s',512,spawnpoint), F('i',1,serverflags),
	{0}
};
#undef THING

/*
==============================================================================

WRITING

==============================================================================
*/

static char		*out;
static size_t	outused, outsize;

static void Add (const char *text, size_t length)
{
	char	*more;

	if (outused + length + 1 > outsize)
	{
		more = realloc (out, (outused + length + 1) * 2);
		if (!more)
			Fail ("out of memory to save in");
		out = more;
		outsize = (outused + length + 1) * 2;
	}
	memcpy (out + outused, text, length);
	outused += length;
	out[outused] = 0;
}

static void Say (const char *fmt, ...)
{
	va_list	args;
	char	text[1024];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	Add (text, strlen (text));
}

static void Quote (const char *text)
{
	Add ("\"", 1);
	for ( ; *text ; text++)
	{
		if (*text == '\n')
			Add ("\\n", 2);
		else
		{
			if (*text == '"' || *text == '\\')
				Add ("\\", 1);
			Add (text, 1);
		}
	}
	Add ("\"", 1);
}

static void WriteField (const savefield_t *f, const void *thing)
{
	const byte	*p = (const byte *)thing + f->ofs;
	int			i, bytes;

	bytes = f->type == 'i' || strchr ("123", f->type) || f->type == 'f' || f->type == 'N' ? 4 * f->count : f->type == 'h' ? 2 * f->count : f->type == 'b' ? f->count
		: f->type == 's' ? 1 : f->type == 'X' ? 4 : (int)sizeof(void *);
	for (i=0 ; i<bytes && !p[i] ; i++)
		;
	if (i == bytes)
		return;
	if (f->type != 'N')
		Say ("%s", f->name);
	switch (f->type)
	{
	case 'i':
	case '1':
	case '2':
	case '3':
		for (i=0 ; i<f->count ; i++)
			Say (" %i", ((const int *)p)[i]);
		break;
	case 'f':
		for (i=0 ; i<f->count ; i++)
			Say (" %.9g", ((const float *)p)[i]);
		break;
	case 'h':
		for (i=0 ; i<f->count ; i++)
			Say (" %i", ((const short *)p)[i]);
		break;
	case 'b':
		for (i=0 ; i<f->count ; i++)
			Say (" %i", p[i]);
		break;
	case 's':
	case 'L':
		Say (" ");
		Quote (f->type == 's' ? (const char *)p : *(char *const *)p);
		break;
	case 'E':
		i = (int)(*(edict_t *const *)p - g_edicts);
		if (i < 0 || i >= game.maxentities)
			Fail ("%s isn't an entity", f->name);
		Say (" %i", i);
		break;
	case 'I':
	case 'X':
		i = f->type == 'X' ? *(const int *)p : (int)(*(gitem_t *const *)p - itemlist);
		if (i <= 0 || i >= game.num_items)
			Fail ("%s isn't an item", f->name);
		Say (" ");
		Quote (itemlist[i].pickup_name);
		break;
	case 'N':
		for (i=1 ; i<game.num_items ; i++)
			if (((const int *)p)[i])
			{
				Say ("%s %i ", f->name, ((const int *)p)[i]);
				Quote (itemlist[i].pickup_name);
				Say ("\n");
			}
		return;
	case 'M':
		for (i=0 ; q2moves[i].name && q2moves[i].move != *(void *const *)p ; i++)
			;
		if (!q2moves[i].name)
			Fail ("%s has a move with no name", f->name);
		Say (" %s", q2moves[i].name);
		break;
	default:
		for (i=0 ; q2functions[i].name && (q2functions[i].kind != f->type
				|| memcmp (&q2functions[i].function, p, sizeof(q2functions[i].function))) ; i++)
			;
		if (!q2functions[i].name)
			Fail ("%s has a function with no name", f->name);
		Say (" %s", q2functions[i].name);
	}
	Say ("\n");
}

static void WriteThing (const savefield_t *f, const void *thing)
{
	for ( ; f->name ; f++)
		WriteField (f, thing);
	Say ("end\n");
}

const char *Save_WriteGame (void)
{
	outused = 0;
	SaveClientData ();
	Say ("quake2game %i\nskill %i\ngame\n", SAVE_VERSION, (int)skill->value);
	WriteThing (gamefields, &game);
	Say ("client\n");
	WriteThing (clientfields2, &game.clients[0]);
	Say ("done\n");
	return out;
}

const char *Save_WriteLevel (qboolean player)
{
	int		i;

	outused = 0;
	Say ("quake2level %i\n", SAVE_VERSION);
	for (i=0 ; i<MAX_CONFIGSTRINGS ; i++)
		if (strings[i][0])
		{
			Say ("string %i ", i);
			Quote (strings[i]);
			Say ("\n");
		}
	Say ("statusbar ");
	Quote (statusbar);
	Say ("\n");
	for (i=0 ; i<MAX_PORTALS ; i++)
		if (portals[i])
			Say ("portal %i\n", i);
	Say ("level\n");
	WriteThing (levelfields2, &level);
	for (i=0 ; i<globals.num_edicts ; i++)
	{
		if (!g_edicts[i].inuse || (i == 1 && !player))
			continue;
		Say ("edict %i\n", i);
		WriteThing (edictfields, &g_edicts[i]);
	}
	Say ("done\n");
	return out;
}

/*
==============================================================================

READING

==============================================================================
*/

static const char	*in;
static int			line;
static qboolean		apply;			// else only looked over, in things kept for that
static edict_t			anedict;
static gclient_t		aclient;
static level_locals_t	alevel;
static game_locals_t	agame;
static qboolean			present[2];		// the world and the player
static char				said[MAX_CONFIGSTRINGS][MAX_QPATH];		// the save's strings
static char			wrong[256];
static char			word[4096];		// no string of the game's is longer

static qboolean Wrong (const char *fmt, ...)
{
	va_list	args;
	int		n;

	if (!wrong[0])
	{
		n = snprintf (wrong, sizeof(wrong), "line %i: ", line);
		va_start (args, fmt);
		vsnprintf (wrong + n, sizeof(wrong) - n, fmt, args);
		va_end (args);
	}
	return false;
}

// The next on this line, false if there's no more
static qboolean Next (void)
{
	int		n = 0;

	while (*in == ' ')
		in++;
	word[0] = 0;
	if (!*in || *in == '\n')
		return false;
	if (*in == '"')
	{
		for (in++ ; *in && *in != '"' && *in != '\n' && n < (int)sizeof(word) - 1 ; in++)
		{
			if (*in == '\\' && in[1] && in[1] != '\n')
				word[n++] = *++in == 'n' ? '\n' : *in;
			else
				word[n++] = *in;
		}
		word[n] = 0;
		if (*in != '"')
			return Wrong ("a string has no end");
		in++;
		return true;
	}
	for ( ; *in && *in != ' ' && *in != '\n' && n < (int)sizeof(word) - 1 ; in++)
		word[n++] = *in;
	word[n] = 0;
	return true;
}

static qboolean Line (void)
{
	while (*in == '\n')
	{
		in++;
		line++;
	}
	return Next () || Wrong ("it stops short");
}

static qboolean Number (int low, int high, int *n)
{
	char	*end;
	long	v;

	if (!Next ())
		return Wrong ("a number's missing");
	v = strtol (word, &end, 10);
	if (*end || end == word || v < low || v > high)
		return Wrong ("%.40s isn't a number it can be", word);
	*n = (int)v;
	return true;
}

static int ItemNumber (void)
{
	int		i;

	for (i=1 ; itemlist[i].pickup_name || itemlist[i].classname ; i++)
		if (itemlist[i].pickup_name && !strcmp (itemlist[i].pickup_name, word))
			return i;
	return 0;
}

static qboolean ReadField (const savefield_t *f, void *thing)
{
	byte	*p = (byte *)thing + f->ofs;
	char	*end;
	float	v;
	int		i, n;

	switch (f->type)
	{
	case 'i':
	case 'h':
	case 'b':
		for (i=0 ; i<f->count ; i++)
		{
			if (!Number (f->type == 'i' ? -0x7fffffff - 1 : f->type == 'h' ? -32768 : 0,
				f->type == 'i' ? 0x7fffffff : f->type == 'h' ? 32767 : 255, &n))
				return false;
			if (f->type == 'i')
				((int *)p)[i] = n;
			else if (f->type == 'h')
				((short *)p)[i] = n;
			else
				p[i] = n;
		}
		return true;
	case 'f':
		for (i=0 ; i<f->count ; i++)
		{
			if (!Next ())
				return Wrong ("a number's missing");
			v = strtof (word, &end);
			if (*end || end == word)
				return Wrong ("%.40s isn't a number", word);
			((float *)p)[i] = v;
		}
		return true;
	case '1':
	case '2':
	case '3':
		if (!Number (0, 255, &n))
			return false;
		*(int *)p = n;
		return true;
	case 'E':
		if (!Number (0, MAX_EDICTS - 1, &n))
			return false;
		*(edict_t **)p = apply ? &g_edicts[n] : &anedict;		// that there's one is all that's looked at
		return true;
	case 'N':
		if (!Number (-0x7fffffff - 1, 0x7fffffff, &n))
			return false;
		break;
	}

	if (!Next ())
		return Wrong ("%s has nothing", f->name);
	switch (f->type)
	{
	case 's':
		if ((int)strlen (word) >= f->count)
			return Wrong ("%s is too long", f->name);
		strcpy ((char *)p, word);
		return true;
	case 'L':
		if (!apply)
			*(char **)p = "";
		else		// a func_clock writes its time over its message, CLOCK_MESSAGE_SIZE of it
			*(char **)p = strcpy (gi.TagMalloc (strlen (word) + 1 < 16 ? 16 : strlen (word) + 1, TAG_LEVEL), word);
		return true;
	case 'I':
	case 'X':
	case 'N':
		i = ItemNumber ();
		if (!i)
			return Wrong ("this version has no item called %.60s", word);
		if (f->type == 'I')
			*(gitem_t **)p = &itemlist[i];
		else if (f->type == 'X')
			*(int *)p = i;
		else
			((int *)p)[i] = n;
		return true;
	case 'M':
		for (i=0 ; q2moves[i].name && strcmp (q2moves[i].name, word) ; i++)
			;
		if (!q2moves[i].name)
			return Wrong ("this version has no move called %.60s", word);
		*(void **)p = q2moves[i].move;
		return true;
	}
	for (i=0 ; q2functions[i].name && (q2functions[i].kind != f->type || strcmp (q2functions[i].name, word)) ; i++)
		;
	if (!q2functions[i].name)
		return Wrong ("this version has no function called %.60s for %s", word, f->name);
	memcpy (p, &q2functions[i].function, sizeof(q2functions[i].function));
	return true;
}

static qboolean ReadThing (const savefield_t *fields, void *thing)
{
	const savefield_t	*f;

	while (Line ())
	{
		if (!strcmp (word, "end"))
			return true;
		for (f=fields ; f->name && strcmp (f->name, word) ; f++)
			;
		if (!f->name)
			return Wrong ("this version has nothing called %.60s", word);
		if (!ReadField (f, thing))
			return false;
		if (Next ())
			return Wrong ("%s has too much", f->name);
	}
	return false;
}

static qboolean Begin (const char *text, const char *kind)
{
	int		version;

	in = text;
	line = 1;
	wrong[0] = 0;
	if (!Line () || strcmp (word, kind) || !Number (0, 0x7fffffff, &version))
		return Wrong ("it isn't a %s", kind);
	if (version != SAVE_VERSION)
		return Wrong ("it's version %i, and this plays version %i", version, SAVE_VERSION);
	return true;
}

static qboolean ReadGameText (const char *text)
{
	static const char	*const parts[] = {"game", "client", "done"};
	char	value[16];
	int		i, n;

	if (!Begin (text, "quake2game"))
		return false;
	memset (&aclient, 0, sizeof(aclient));
	if (!Line () || strcmp (word, "skill") || !Number (0, 3, &n))
		return Wrong ("it has no skill");
	if (apply)
	{
		snprintf (value, sizeof(value), "%i", n);
		gi.cvar_forceset ("skill", value);
	}
	for (i=0 ; i<3 ; i++)
		if (!Line () || strcmp (word, parts[i]))
			return Wrong ("%s was to be here", parts[i]);
		else if ((i == 0 && !ReadThing (gamefields, apply ? &game : &agame)) || (i == 1 && !ReadThing (clientfields2, apply ? &game.clients[0] : &aclient)))
			return false;
	if (!apply && Quake3_Wrong (&aclient))
		return Wrong ("%s", Quake3_Wrong (&aclient));
	return true;
}

static qboolean HasName (int first, int n, const char *field)
{
	return !n || (first == CS_MODELS && n == 255) || said[first + n][0] || Wrong ("%s is number %i, which has no name", field, n);
}

// What the game would give up over once it had begun to play it
static qboolean Playable (const edict_t *ent, qboolean player)
{
	const savefield_t	*f;
	int		n;

	for (f=edictfields ; f->name ; f++)
	{
		if (f->type != '1' && f->type != '2')
			continue;
		n = *(const int *)((const byte *)ent + f->ofs);
		if (!HasName (f->type == '1' ? CS_MODELS : CS_SOUNDS, n, f->name))
			return false;
	}
	if (ent->solid == SOLID_BSP && ent->s.modelindex != 1 && said[CS_MODELS + ent->s.modelindex][0] != '*')
		return Wrong ("a wall has no part of the map");
	if (ent->nextthink > 0 && !ent->think)
		return Wrong ("something is to think and has no thought");
	if (ent->movetype < MOVETYPE_NONE || ent->movetype > MOVETYPE_BOUNCE || (ent->movetype == MOVETYPE_WALK && !player))
		return Wrong ("nothing moves in way %i", ent->movetype);
	if (ent->think == monster_think && (!ent->monsterinfo.currentmove || !ent->monsterinfo.stand || !ent->monsterinfo.run || !ent->monsterinfo.walk
		|| !ent->monsterinfo.checkattack || (ent->monsterinfo.attack_state == AS_MELEE && !ent->monsterinfo.melee)
		|| (ent->monsterinfo.attack_state == AS_MISSILE && !ent->monsterinfo.attack)))
		return Wrong ("a monster doesn't know what to do");
	return true;
}

static qboolean ReadLevelText (const char *text)
{
	edict_t		*ent;
	int			n, last = -1;
	qboolean	locals = false;

	if (!Begin (text, "quake2level"))
		return false;
	memset (said, 0, sizeof(said));
	present[0] = present[1] = false;
	memset (&alevel, 0, sizeof(alevel));
	while (Line ())
	{
		if (!strcmp (word, "done"))
			return locals || Wrong ("it has no level");
		if (!strcmp (word, "string"))
		{
			if (!Number (0, MAX_CONFIGSTRINGS - 1, &n))
				return false;
			if (!Next () || strlen (word) >= sizeof(strings[0]))
				return Wrong ("string %i can't be read", n);
			strcpy (said[n], word);
		}
		else if (!strcmp (word, "statusbar"))
		{
			Next ();
			if (apply)
				strcpy (statusbar, word);
		}
		else if (!strcmp (word, "portal"))
		{
			if (!Number (0, MAX_PORTALS - 1, &n))
				return false;
			if (apply)
				portals[n] = 1;
		}
		else if (!strcmp (word, "level"))
		{
			if (!ReadThing (levelfields2, apply ? &level : &alevel) || !HasName (CS_IMAGES, apply ? 0 : alevel.pic_health, "pic_health"))
				return false;
			if (!apply && ((alevel.sight_entity_framenum && !alevel.sight_entity) || (alevel.sound_entity_framenum && !alevel.sound_entity)
				|| (alevel.sound2_entity_framenum && !alevel.sound2_entity)))
				return Wrong ("somebody was seen or heard, and it doesn't say who");
			locals = true;
		}
		else if (!strcmp (word, "edict"))
		{
			if (!Number (0, MAX_EDICTS - 1, &n))
				return false;
			if (n <= last)
				return Wrong ("edict %i is out of order", n);
			last = n;
			if (n < 2)
				present[n] = true;
			ent = apply ? &g_edicts[n] : &anedict;
			if (!apply)
				memset (ent, 0, sizeof(*ent));
			if (!ReadThing (edictfields, ent))
				return false;
			if (!apply)
			{
				if (n && !Playable (ent, n == 1))
					return false;
				continue;
			}
			ent->inuse = true;
			ent->s.number = n;
			if (n >= globals.num_edicts)
				globals.num_edicts = n + 1;
		}
		else
			return Wrong ("this version has nothing called %.60s", word);
	}
	return false;
}

/*
Everything that would stop it being played is to be found here, while nothing's
been given up for it.  A level is one of that map, which has so many models,
and has the player in it or not.
*/
const char *Save_Check (const char *text, const char *map, int nummodels, qboolean player)
{
	char	name[MAX_QPATH + 16];
	int		i;

	apply = false;
	if (!map)
		return ReadGameText (text) ? NULL : wrong;
	if (!ReadLevelText (text))
		return wrong;
	snprintf (name, sizeof(name), "maps/%s.bsp", map);
	if (strcmp (alevel.mapname, map))
		snprintf (wrong, sizeof(wrong), "its level is %.60s, not %.60s", alevel.mapname, map);
	else if (strcmp (said[CS_MODELS + 1], name))
		snprintf (wrong, sizeof(wrong), "the world model for %.60s should be %.80s", map, name);
	else if (!present[0] || present[1] != player)
		snprintf (wrong, sizeof(wrong), "%.60s has the wrong things in it", map);
	else
	{
		for (i=1 ; i<256 && said[CS_MODELS + i][0] ; i++)
		{
			if (said[CS_MODELS + i][0] == '*' && atoi (said[CS_MODELS + i] + 1) != i - 1)
				break;
			if (i > 1 && (said[CS_MODELS + i][0] == '*') != (i <= nummodels))
				break;
		}
		if (i <= nummodels || (i < 256 && said[CS_MODELS + i][0]))
			snprintf (wrong, sizeof(wrong), "it's of another version of the map %.60s", map);
	}
	return wrong[0] ? wrong : NULL;
}

// The rest of both is as id's ReadGame and ReadLevel have it
void Save_ReadGame (const char *text)
{
	apply = false;
	if (!ReadGameText (text))
		Fail ("the saved game, %s", wrong);
	gi.FreeTags (TAG_GAME);
	g_edicts = gi.TagMalloc (game.maxentities * sizeof(g_edicts[0]), TAG_GAME);
	globals.edicts = g_edicts;
	game.clients = gi.TagMalloc (game.maxclients * sizeof(game.clients[0]), TAG_GAME);
	memset (game.helpmessage1, 0, sizeof(game.helpmessage1));
	memset (game.helpmessage2, 0, sizeof(game.helpmessage2));
	memset (game.spawnpoint, 0, sizeof(game.spawnpoint));
	game.helpchanged = game.serverflags = 0;
	game.autosaved = true;			// so that connecting doesn't start them over
	apply = true;
	ReadGameText (text);
}

/*
The game's code has kept the numbers its models, sounds and pictures were
given as the level was set up just now, and another version may have given
them in another order.  So those stay, and what's saved is given them.
*/
static byte	renumbered[3][256];

static void Renumber (int which, int first)
{
	int		i, n;

	renumbered[which][0] = 0;
	for (i=1 ; i<256 ; i++)
	{
		renumbered[which][i] = first == CS_MODELS && i == 255 ? 255 : 0;
		if (!said[first + i][0])
			continue;
		for (n=1 ; n<255 && strings[first + n][0] && strcmp (strings[first + n], said[first + i]) ; n++)
			;
		if (n == 255)
			continue;				// there's no room: it does without
		strcpy (strings[first + n], said[first + i]);
		renumbered[which][i] = n;
	}
}

static void RenumberThing (const savefield_t *f, void *thing)
{
	int		*n;

	for ( ; f->name ; f++)
		if (strchr ("123", f->type))
		{
			n = (int *)((byte *)thing + f->ofs);
			*n = renumbered[f->type - '1'][*n & 255];
		}
}

void Save_ReadLevel (const char *text)
{
	static const byte	icons[] = {STAT_HEALTH_ICON, STAT_AMMO_ICON, STAT_ARMOR_ICON, STAT_SELECTED_ICON, STAT_PICKUP_ICON, STAT_TIMER_ICON,
		STAT_HELPICON};
	short		*stat;
	int			i;
	edict_t		*ent;

	apply = false;
	if (!ReadLevelText (text))
		Fail ("the saved level, %s", wrong);
	gi.FreeTags (TAG_LEVEL);
	memset (g_edicts, 0, game.maxentities * sizeof(g_edicts[0]));
	memset (&level, 0, sizeof(level));
	globals.num_edicts = game.maxclients + 1;
	memset (portals, 0, sizeof(portals));
	apply = true;
	ReadLevelText (text);
	Renumber (0, CS_MODELS);
	Renumber (1, CS_SOUNDS);
	Renumber (2, CS_IMAGES);
	for (i=0 ; i<MAX_CONFIGSTRINGS ; i++)
		if (i < CS_MODELS || (i >= CS_LIGHTS && i < CS_ITEMS) || i >= CS_ITEMS + MAX_ITEMS)
			strcpy (strings[i], said[i]);
	RenumberThing (levelfields2, &level);
	for (i=0 ; i<globals.num_edicts ; i++)
		RenumberThing (edictfields, &g_edicts[i]);
	RenumberThing (clientfields2, &game.clients[0]);
	for (i=0 ; i<(int)sizeof(icons) ; i++)
	{
		stat = &game.clients[0].ps.stats[icons[i]];
		*stat = renumbered[2][*stat & 255];
	}

	for (i=0 ; i<game.maxclients ; i++)
	{
		ent = &g_edicts[i+1];
		ent->client = game.clients + i;
		ent->client->pers.connected = false;
	}
	for (i=0 ; i<globals.num_edicts ; i++)
	{
		ent = &g_edicts[i];
		if (!ent->inuse)
			continue;
		gi.linkentity (ent);
		if (ent->classname && !strcmp (ent->classname, "target_crosslevel_target"))
			ent->nextthink = level.time + ent->delay;
	}
}

void Save_Free (void)
{
	free (out);
	out = NULL;
	outused = outsize = 0;
}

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
sv_botglue.c -- the server, as the native bots see it

The bots (bots/) are C++ and never include quakedef.h: everything they read
or do in the world comes through here.  See sv_bots.h.
*/

#include "quakedef.h"
#include "sv_bots.h"
#include "gameplay.h"
#include <SDL.h>

#define BOT_MAX_ARGS	80

cvar_t	sv_bots = {"sv_bots", "8", true};				// botmatch's roster when none is named
cvar_t	sv_botmemory = {"sv_botmemory", "2", true};		// 0 forget, 1 read, 2 read and write what bots learn of a map
cvar_t	sv_botlearning = {"sv_botlearning", "1", true};	// bots scout and learn routes as they play
cvar_t	sv_botprofiles = {"sv_botprofiles", "2", true};	// 0 plain, 1 characters, 2 characters that evolve
cvar_t	sv_botdebug = {"sv_botdebug", "0"};
cvar_t	sv_botnavfiles = {"sv_botnavfiles", "1", true};	// 1 a map's .nav file where there is one (the game's, else the rerelease's installed beside it), 0 always made at load
// bot training (bottrain)
// where a bot match goes next: normal, as the level says; random, one game's
// levels shuffled; mashup, those of every game installed
cvar_t	sv_maprotation = {"sv_maprotation", "normal", true};
cvar_t	sv_maprotationseed = {"sv_maprotationseed", "0"};				// the same order again; 0 is another each match
cvar_t	sv_trainingfrags = {"sv_trainingfrags", "20", true};			// the score a round is played to
cvar_t	sv_trainingcycle = {"sv_trainingcycle", "0", true};			// after it, 0 the same level again, 1 the next
cvar_t	sv_trainingautoseconds = {"sv_trainingautoseconds", "480", true};	// auto: game seconds a level is given at most
cvar_t	sv_trainingtrace = {"sv_trainingtrace", "1", true};		// record a training session's trace and report

// each bot's input, as it stands until the bot changes it
typedef struct
{
	vec3_t	angles;
	int		attack, jump, impulse;
	float	forward, side, up;
} botcmd_t;

static botcmd_t	botcmds[MAX_SCOREBOARD];
static unsigned	edictgenerations;

/*
==============================================================================

THE SERVER

==============================================================================
*/

int BotSV_Active (void) { return sv.active && sv.state == ss_active && sv.worldmodel != NULL; }
int BotSV_Dedicated (void) { return cls.state == ca_dedicated; }
int BotSV_MaxClients (void) { return svs.maxclients; }
double BotSV_Time (void) { return sv.time; }
const char *BotSV_MapName (void) { return sv.name; }
const char *BotSV_GameDir (void) { return com_gamedir; }

const char *BotSV_BrainDir (void)
{
	static char		name[MAX_OSPATH];
	static qboolean	tried;
	char			*folder;

	if (!tried)
	{
		tried = true;
		folder = SDL_GetBasePath ();
		if (!folder || snprintf (name, sizeof(name), "%sbrain", folder) >= (int)sizeof(name))
			name[0] = 0;
		SDL_free (folder);
	}
	return name;
}

const char *BotSV_WriteDir (void) { return com_writedir; }
const char *BotSV_BaseDir (void) { return host_parms.basedir; }
const char *BotSV_EntityString (void) { return sv.worldmodel ? sv.worldmodel->entities : ""; }

int BotSV_NumEdicts (void) { return sv.active || sv.state == ss_loading ? sv.num_edicts : 0; }

int BotSV_EdictInUse (int e)
{
	return e >= 0 && e < BotSV_NumEdicts () && !EDICT_NUM(e)->free;
}

/*
An edict's generation is handed out from one count that never goes back, so
no edict of any map shares one with another.  Clearing or freeing the edict
gives it a new one when it is next asked for.  A player's edict keeps its
generation for as long as the player stays, through each respawn, and gets a
new one when the slot is freed for someone else, as a reserved client slot
does.
*/
void SV_NewEdictGeneration (edict_t *ent)
{
	ent->generation = 0;
}

unsigned BotSV_EdictGeneration (int e)
{
	edict_t	*ent;

	if (e < 0 || e >= BotSV_NumEdicts ())
		return 0;
	ent = EDICT_NUM(e);
	if (!ent->generation)
	{
		if (!++edictgenerations)
			edictgenerations = 1;
		ent->generation = edictgenerations;
	}
	return ent->generation;
}

int BotSV_EntityFields (void) { return progs ? progs->entityfields : 0; }

unsigned *BotSV_EdictFields (int e)
{
	if (e < 0 || e >= BotSV_NumEdicts ())
		return NULL;
	return (unsigned *)&EDICT_NUM(e)->v;
}

unsigned *BotSV_LiveEdictFields (int e)
{
	edict_t	*ent;

	if (e < 0 || e >= BotSV_NumEdicts ())
		return NULL;
	ent = EDICT_NUM(e);
	return ent->free ? NULL : (unsigned *)&ent->v;
}

/*
==============================================================================

THE PROGS

==============================================================================
*/

int BotPR_NumFieldDefs (void) { return progs ? progs->numfielddefs : 0; }

const char *BotPR_FieldDef (int i, int *type, int *ofs)
{
	if (i < 0 || i >= BotPR_NumFieldDefs ())
		return NULL;
	*type = pr_fielddefs[i].type;
	*ofs = pr_fielddefs[i].ofs;
	return pr_strings + pr_fielddefs[i].s_name;
}

int BotPR_NumGlobalDefs (void) { return progs ? progs->numglobaldefs : 0; }

const char *BotPR_GlobalDef (int i, int *type, int *ofs)
{
	if (i < 0 || i >= BotPR_NumGlobalDefs ())
		return NULL;
	*type = pr_globaldefs[i].type;
	*ofs = pr_globaldefs[i].ofs;
	return pr_strings + pr_globaldefs[i].s_name;
}

int BotPR_NumFunctions (void) { return progs ? progs->numfunctions : 0; }

const char *BotPR_Function (int f, int *first, int *parmstart, int *locals, int *numparms)
{
	if (f < 0 || f >= BotPR_NumFunctions ())
		return NULL;
	*first = pr_functions[f].first_statement;
	*parmstart = pr_functions[f].parm_start;
	*locals = pr_functions[f].locals;
	*numparms = pr_functions[f].numparms;
	return pr_strings + pr_functions[f].s_name;
}

int BotPR_NumStatements (void) { return progs ? progs->numstatements : 0; }

int BotPR_Statement (int i, int *op, int *a, int *b, int *c)
{
	if (i < 0 || i >= BotPR_NumStatements ())
		return 0;
	*op = pr_statements[i].op;
	*a = pr_statements[i].a;
	*b = pr_statements[i].b;
	*c = pr_statements[i].c;
	return 1;
}

int BotPR_NumGlobals (void) { return progs ? progs->numglobals : 0; }
unsigned *BotPR_Globals (void) { return (unsigned *)pr_globals; }
const char *BotPR_String (int s) { return progs ? PR_GetString (s) : ""; }
unsigned short BotPR_CRC (void) { return pr_crc; }

/*
==============================================================================

COLLISION

==============================================================================
*/

void BotSV_Move (const float start[3], const float mins[3], const float maxs[3], const float end[3],
	int type, int passent, bottrace_t *out)
{
	trace_t	trace;
	vec3_t	s, mn, mx, e;

	VectorCopy (start, s);
	VectorCopy (mins, mn);
	VectorCopy (maxs, mx);
	VectorCopy (end, e);
	// the world passes nothing: SV_Move would skip whatever the world owns, which is everything unowned
	trace = SV_Move (s, mn, mx, e, type, passent > 0 && passent < sv.num_edicts ? EDICT_NUM(passent) : NULL);
	out->allsolid = trace.allsolid;
	out->startsolid = trace.startsolid;
	out->inopen = trace.inopen;
	out->inwater = trace.inwater;
	out->fraction = trace.fraction;
	VectorCopy (trace.endpos, out->endpos);
	VectorCopy (trace.plane.normal, out->normal);
	out->dist = trace.plane.dist;
	out->ent = trace.ent ? NUM_FOR_EDICT(trace.ent) : 0;
}

int BotSV_PointContents (const float p[3])
{
	vec3_t	v;

	VectorCopy (p, v);
	return SV_PointContents (v);
}

const struct cworld_s *BotSV_Collision (void)
{
	return SV_Collision ();
}

int BotSV_PadFlight (int game)
{
	return game || (sv.worldmodel && sv.worldmodel->brushes && Collide_Format (sv.worldmodel->brushes) == COLLIDE_QUAKE3);
}

int BotSV_SubmodelOf (int e)
{
	edict_t	*ent;
	model_t	*m;
	int		index;

	if (!BotSV_EdictInUse (e))
		return -1;
	ent = EDICT_NUM(e);
	index = (int)ent->v.modelindex;
	if (index < 1 || index >= MAX_MODELS || !sv.models[index] || sv.models[index]->type != mod_brush)
		return -1;
	m = sv.models[index];
	if (m->name[0] != '*')
		return index == 1 ? 0 : -1;		// the world itself, or a brush model of its own
	return atoi (m->name + 1);
}

/*
Whether every leaf a line passes through is free of slime, lava and sky.
Every leaf is visited, however thin; a node without a leaf counts against it.
*/
static qboolean LineThrough (mnode_t *node, const vec3_t start, const vec3_t end, int depth)
{
	double	front, back, frac;
	vec3_t	mid;
	int		side, contents;

	if (!node || depth > 256)
		return false;
	if (node->contents < 0)
	{
		contents = node->contents;
		return contents != CONTENTS_SLIME && contents != CONTENTS_LAVA && contents != CONTENTS_SKY;
	}
	front = DotProduct (start, node->plane->normal) - node->plane->dist;
	back = DotProduct (end, node->plane->normal) - node->plane->dist;
	side = front < 0;
	if ((back < 0) == side)
		return LineThrough (node->children[side], start, end, depth + 1);
	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;
	return LineThrough (node->children[side], start, mid, depth + 1)
		&& LineThrough (node->children[side ^ 1], mid, end, depth + 1);
}

int BotSV_LineFreeOfHazards (const float start[3], const float end[3])
{
	if (!sv.worldmodel)
		return false;
	return LineThrough (sv.worldmodel->nodes, start, end, 0);
}

/*
Whether a slime or lava leaf meets a box. A bot plays its move out against
the world only when one of these is near enough for the move to reach.
*/
static qboolean BoxBurns (mnode_t *node, vec3_t mins, vec3_t maxs, int depth)
{
	int		side;

	if (!node || depth > 256)
		return false;
	if (node->contents < 0)
		return node->contents == CONTENTS_SLIME || node->contents == CONTENTS_LAVA;
	side = BoxOnPlaneSide (mins, maxs, node->plane);
	if ((side & 1) && BoxBurns (node->children[0], mins, maxs, depth + 1))
		return true;
	return (side & 2) && BoxBurns (node->children[1], mins, maxs, depth + 1);
}

int BotSV_BurningNear (const float mins[3], const float maxs[3])
{
	vec3_t	lo, hi;

	if (!sv.worldmodel)
		return false;
	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	return BoxBurns (sv.worldmodel->nodes, lo, hi, 0);
}

// a light style's brightness now, as the client animates it
static int StyleValue (int style)
{
	if (style < 0 || style >= MAX_LIGHTSTYLES || !sv.lightstyles[style])
		return MAPLIGHT_NORMAL;
	return MapLight_StyleScale (sv.lightstyles[style], strlen (sv.lightstyles[style]), sv.time);
}

static qboolean TiledTexture (msurface_t *surf)
{
	char	*name;

	if (!surf->texinfo || !surf->texinfo->texture)
		return false;
	name = surf->texinfo->texture->name;
	return name[0] == '*' || !Q_strncasecmp (name, (char *)"sky", 3);
}

// whether a point on a face's plane lies inside its polygon, give or take a hundredth of each edge
static qboolean FaceContains (model_t *m, msurface_t *surf, const vec3_t p, const vec3_t normal)
{
	int		i, side, current, edge;
	float	*a, *b;
	vec3_t	e, d, c;
	double	cross, length;

	if (surf->numedges < 3)
		return false;
	side = 0;
	for (i = 0 ; i < surf->numedges ; i++)
	{
		edge = m->surfedges[surf->firstedge + i];
		a = edge >= 0 ? m->vertexes[m->edges[edge].v[0]].position : m->vertexes[m->edges[-edge].v[1]].position;
		edge = m->surfedges[surf->firstedge + (i + 1) % surf->numedges];
		b = edge >= 0 ? m->vertexes[m->edges[edge].v[0]].position : m->vertexes[m->edges[-edge].v[1]].position;
		VectorSubtract (b, a, e);
		VectorSubtract (p, a, d);
		CrossProduct (e, d, c);
		cross = DotProduct (c, normal);
		length = sqrt (DotProduct (e, e));
		if (fabs (cross) <= length * 0.01)
			continue;
		current = cross > 0 ? 1 : -1;
		if (side && side != current)
			return false;
		side = current;
	}
	return true;
}

// the first face a line crosses, front to back; litonly takes any face the light tool lit, unchecked
static msurface_t *FirstFace (model_t *m, mnode_t *node, const vec3_t start, const vec3_t end, qboolean litonly, vec3_t at, int depth)
{
	double		front, back, frac;
	vec3_t		mid;
	int			side, i, s, t;
	msurface_t	*surf, *found;
	mtexinfo_t	*tex;

	if (!node || node->contents < 0 || depth > 256)
		return NULL;
	front = DotProduct (start, node->plane->normal) - node->plane->dist;
	back = DotProduct (end, node->plane->normal) - node->plane->dist;
	side = front < 0;
	if ((back < 0) == side)
		return FirstFace (m, node->children[side], start, end, litonly, at, depth + 1);
	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;
	found = FirstFace (m, node->children[side], start, mid, litonly, at, depth + 1);
	if (found)
		return found;

	surf = m->surfaces + node->firstsurface;
	for (i = 0 ; i < node->numsurfaces ; i++, surf++)
	{
		if (litonly && TiledTexture (surf))
			continue;
		tex = surf->texinfo;
		s = (int)(DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3]);
		t = (int)(DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3]);
		if (s < surf->texturemins[0] || t < surf->texturemins[1])
			continue;
		if (s - surf->texturemins[0] > surf->extents[0] || t - surf->texturemins[1] > surf->extents[1])
			continue;
		if (!litonly && !FaceContains (m, surf, mid, node->plane->normal))
			continue;
		VectorCopy (mid, at);
		return surf;
	}
	return FirstFace (m, node->children[side ^ 1], mid, end, litonly, at, depth + 1);
}

int BotSV_LightPoint (const float p[3], int *light)
{
	model_t		*m = sv.worldmodel;
	msurface_t	*surf;
	vec3_t		start, end, at;
	int			ds, dt, style, scales[MAXLIGHTMAPS];

	*light = 0;
	if (!m)
		return false;
#ifdef GLQUAKE
	if (m->quake3)
	{	// as R_Quake3Light has it
		float	ambient[3], directed[3], dir[3];

		Quake3_Light (m->quake3, p, ambient, directed, dir);
		*light = (int)((ambient[0] + ambient[1] + ambient[2] + (directed[0] + directed[1] + directed[2]) / 2) / 6);
		return true;
	}
#endif
	if (!m->light.grey)
	{
		*light = 255;
		return true;
	}
	VectorCopy (p, start);
	VectorCopy (p, end);
	end[2] -= 2048;
	surf = FirstFace (m, m->nodes, start, end, true, at, 0);
	if (!surf)
		return false;
	ds = (int)(DotProduct (at, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3]) - surf->texturemins[0];
	dt = (int)(DotProduct (at, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3]) - surf->texturemins[1];
	for (style = 0 ; style < MAXLIGHTMAPS ; style++)
		scales[style] = StyleValue (surf->light.styles[style]);
	*light = MapLight_At (&surf->light, scales, ds, dt, NULL);
	return true;
}

/*
=================
BotSV_SoundReach

How much of a sound reaches a bot, by the rules the mixer shapes what a
player hears with (snd_world.c).
=================
*/
float BotSV_SoundReach (const float eye[3], const float source[3], float *walls)
{
	vec3_t	e, s;

	VectorCopy (eye, e);
	VectorCopy (source, s);
	return S_World_Reach (sv.worldmodel, e, s, walls);
}

const char *BotSV_FaceOnLine (const float start[3], const float end[3])
{
	msurface_t	*surf;
	vec3_t		s, e, at;

	if (!sv.worldmodel)
		return NULL;
	VectorCopy (start, s);
	VectorCopy (end, e);
	surf = FirstFace (sv.worldmodel, sv.worldmodel->nodes, s, e, false, at, 0);
	if (!surf || !surf->texinfo || !surf->texinfo->texture)
		return NULL;
	return surf->texinfo->texture->name;
}

/*
==============================================================================

CVARS, COMMANDS AND FILES

==============================================================================
*/

float BotSV_CvarValue (const char *name) { return Cvar_VariableValue ((char *)name); }
const char *BotSV_CvarString (const char *name) { return Cvar_VariableString ((char *)name); }
const void *BotSV_FindCvar (const char *name) { return Cvar_FindVar ((char *)name); }
const char *BotSV_CvarHandleString (const void *cvar) { return ((const cvar_t *)cvar)->string; }
float BotSV_CvarHandleValue (const void *cvar) { return Q_atof (((const cvar_t *)cvar)->string); }
void BotSV_CvarSet (const char *name, const char *value) { Cvar_Set ((char *)name, (char *)value); }
void BotSV_InsertCommands (const char *text) { Cbuf_InsertText ((char *)text); }

void BotSV_SetMaxClients (int n)
{
	if (sv.active)
		return;
	if (n < 1)
		n = 1;
	if (n > svs.maxclientslimit)
		n = svs.maxclientslimit;
	svs.maxclients = n;
}

// Another game's map, by the path one of Quake's would have: maps/q2:q2dm1.bsp
static const char *OthersMap (const char *path)
{
	static char	name[MAX_QPATH];
	int			length = (int)strlen (path) - 9;
	game_t		game;

	if (strncmp (path, "maps/", 5) || length <= 0 || length >= (int)sizeof(name))
		return NULL;
	memcpy (name, path + 5, length);
	name[length] = 0;
	MapSource_Split (name, &game);
	return game == GAME_QUAKE ? NULL : name;
}

const char *BotSV_Quake3Root (void)
{
	Host_FindGames ();
	return MapSource_Root (GAME_QUAKE3);
}

void *BotSV_LoadFile (const char *path, int *length)
{
	int		h, len;
	byte	*buf;

	if (OthersMap (path))
	{
		Host_FindGames ();
		return MapSource_LoadMap (OthersMap (path), length);
	}
	len = COM_OpenFile ((char *)path, &h);
	if (h == -1)
		return NULL;
	buf = malloc (len + 1);
	if (!buf)
	{
		COM_CloseFile (h);
		return NULL;
	}
	Sys_FileRead (h, buf, len);
	COM_CloseFile (h);
	buf[len] = 0;
	*length = len;
	return buf;
}

// The entity text of a map the bots can play: 0 for any other, or for none.
int BotSV_MapEntityRange (const void *data, int length, int *offset, int *size)
{
	mapinfo_t	info;

	if (length < 0 || Map_InspectMemory (data, length, &info) != MAP_PLAYABLE)
		return false;
	*offset = info.entityofs;
	*size = info.entitylen;
	return *size > 0;
}

char *BotSV_LoadMapEntities (const char *path)
{
	FILE		*file;
	mapinfo_t	info;
	int			length;
	char		*entities = NULL;

	if (OthersMap (path))
		return Host_MapEntities (OthersMap (path));
	length = COM_FOpenFile ((char *)path, &file);
	if (!file)
		return NULL;
	// Relative seek also works when the BSP starts inside a PAK.
	if (length >= 0 && Map_InspectStream (file, length, &info) == MAP_PLAYABLE && info.entitylen
		&& fseek (file, (long)info.entityofs, SEEK_CUR) == 0)
	{
		entities = malloc ((size_t)info.entitylen + 1);
		if (entities && fread (entities, 1, info.entitylen, file) == info.entitylen)
			entities[info.entitylen] = 0;
		else
		{
			free (entities);
			entities = NULL;
		}
	}
	fclose (file);
	return entities;
}

void *BotSV_LoadRereleaseFile (const char *path, int *length)
{
	return RR_LoadInstallFile ((char *)path, length);
}

void BotSV_ListFiles (const char *prefix, const char *suffix, void (*found) (const char *name, void *context), void *context)
{
	COM_ListFiles (prefix, suffix, found, context);
}

void BotSV_ListArenas (void (*found) (const char *name, void *context), void *context)
{
	Host_ListArenas (found, context);
}

int BotSV_MapReady (const char *map) { return Host_MapReady (map); }
int BotSV_Intermission (void) { return sv.active && SV_SpectateIntermission (); }

int BotSV_MapRevision (const char *map)
{
	game_t	game;

	MapSource_Split (map, &game);
	return game == GAME_QUAKE2 ? Q2_TRANSLATION : game == GAME_QUAKE3 ? Q3_TRANSLATION : 0;
}

void BotSV_Print (const char *text) { Con_Printf ("%s", text); }
void BotSV_SpectateOnJoin (int armed) { cl_spectatejoin = armed ? JOIN_ARMED : JOIN_SPECTATOR; }
void BotSV_DPrint (const char *text) { Con_DPrintf ("%s", text); }

void BotSV_CenterPrint (const char *text)
{
	client_t	*cl;
	int			i;

	for (i=0, cl=svs.clients ; i<svs.maxclients ; i++, cl++)
		if (cl->active && cl->spawned && !cl->bot)
		{
			MSG_WriteByte (&cl->message, svc_centerprint);
			MSG_WriteString (&cl->message, (char *)text);
		}
}

// what this machine's player watches with, and whom: for a training trace
const char *BotSV_SpectatorCamera (int *target)
{
	*target = 0;
	if (cls.state == ca_dedicated)
		return "";
	if (svs.clients[0].active && svs.clients[0].spectate)
		*target = svs.clients[0].spectarget;
	return CL_CameraName ((int)cl_spectatecamera.value);
}

// an entity a progs value holds, or 0
int BotPR_EntityNumber (int value)
{
	if (value <= 0 || value % pr_edict_size || value / pr_edict_size >= sv.num_edicts)
		return 0;
	return value / pr_edict_size;
}

// the value an entity field holds to refer to an entity, or 0 for the world
int BotPR_EntityValue (int entity)
{
	if (entity <= 0 || entity >= sv.num_edicts)
		return 0;
	return EDICT_TO_PROG(EDICT_NUM(entity));
}

int BotPR_EntityGlobal (const char *name)
{
	ddef_t	*def = ED_FindGlobal ((char *)name);

	return def ? BotPR_EntityNumber (((int *)pr_globals)[def->ofs]) : 0;
}

// QuakeC's obituary is being put together: who died, and who killed them
int BotPR_ObituaryPair (int *target, int *attacker)
{
	if (!pr_xfunction || pr_xfunction->numparms < 2 || strcmp (PR_GetString (pr_xfunction->s_name), "ClientObituary"))
		return 0;
	*target = BotPR_EntityNumber (((int *)pr_globals)[pr_xfunction->parm_start]);
	*attacker = BotPR_EntityNumber (((int *)pr_globals)[pr_xfunction->parm_start + 1]);
	return *target && *attacker;
}

// as QuakeC's changelevel: once, however often it's asked
void BotSV_ChangeLevel (const char *map)
{
	if (svs.changelevel_issued)
		return;
	svs.changelevel_issued = true;
	Cbuf_AddText (va ("changelevel %s\n", map));
}

/*
==============================================================================

CLIENTS

==============================================================================
*/

static client_t *ClientOf (int entity)
{
	if (entity < 1 || entity > svs.maxclients)
		return NULL;
	return svs.clients + entity - 1;
}

int BotSV_ClientActive (int entity) { client_t *c = ClientOf (entity); return c && c->active; }
int BotSV_ClientSpawned (int entity) { client_t *c = ClientOf (entity); return c && c->active && c->spawned; }
int BotSV_ClientIsBot (int entity) { client_t *c = ClientOf (entity); return c && c->active && c->bot; }
int BotSV_ClientPlaying (int entity) { client_t *c = ClientOf (entity); return c && c->active && c->spawned && !c->spectate; }
const char *BotSV_ClientName (int entity) { client_t *c = ClientOf (entity); return c ? c->name : ""; }
int BotSV_ClientFrags (int entity) { client_t *c = ClientOf (entity); return c && c->edict ? (int)c->edict->v.frags : 0; }
int BotSV_ClientColors (int entity) { client_t *c = ClientOf (entity); return c && c->active ? c->colors : -1; }

// tell every client who now holds a slot, as a player's own arrival and departure do
static void AnnounceClient (client_t *client)
{
	int	slot = client - svs.clients;

	MSG_WriteByte (&sv.reliable_datagram, svc_updatename);
	MSG_WriteByte (&sv.reliable_datagram, slot);
	MSG_WriteString (&sv.reliable_datagram, client->active ? client->name : "");
	MSG_WriteByte (&sv.reliable_datagram, svc_updatefrags);
	MSG_WriteByte (&sv.reliable_datagram, slot);
	MSG_WriteShort (&sv.reliable_datagram, client->active ? client->old_frags : 0);
	MSG_WriteByte (&sv.reliable_datagram, svc_updatecolors);
	MSG_WriteByte (&sv.reliable_datagram, slot);
	MSG_WriteByte (&sv.reliable_datagram, client->active ? client->colors : 0);
}

/*
A bot joins as a player does when it spawns (Host_Spawn_f), with no
connection to wait for.  A bot that came through a level change keeps its
slot and brings the parms the last level gave it; a new one asks the progs
for a newcomer's.
*/
int BotSV_ConnectBot (int entity, const char *name, int colors, char *error, int errorsize)
{
	client_t	*client = ClientOf (entity);
	edict_t		*ent;
	int			i;

	if (!sv.active || !client)
	{
		snprintf (error, errorsize, "No client slot %d", entity);
		return false;
	}
	if (client->active && (!client->bot || client->spawned))
	{
		snprintf (error, errorsize, "Client slot %d is taken", entity);
		return false;
	}

	if (!client->active)
	{
		memset (client, 0, sizeof(*client));
		client->active = true;
		client->bot = true;
		SV_Q2Connected (entity - 1);
		SV_Q3Connected (entity - 1);
		client->message.data = client->msgbuf;
		client->message.maxsize = sizeof(client->msgbuf);
		client->message.allowoverflow = true;
		client->edict = EDICT_NUM(entity);
		// a bot fills a place as a player does, so a full server refuses
		// the next player at the door rather than finding no slot for him
		net_activeconnections++;
		PR_ExecuteProgram (pr_global_struct->SetNewParms);
		for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
			client->spawn_parms[i] = (&pr_global_struct->parm1)[i];
	}
	strncpy (client->name, name, sizeof(client->name) - 1);
	client->name[sizeof(client->name) - 1] = 0;
	client->colors = colors & 255;
	client->edict = EDICT_NUM(entity);
	client->old_frags = 0;
	memset (&botcmds[entity - 1], 0, sizeof(botcmds[0]));

	ent = client->edict;
	memset (&ent->v, 0, progs->entityfields * 4);
	ent->v.colormap = entity;
	ent->v.team = (client->colors & 15) + 1;
	// on the map's hunk, past the progs, as the entities' own strings are, so
	// the name's offset is an ordinary positive one, which the bots expect
	ent->v.netname = PR_SetEngineString (ED_NewString (client->name));
	for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
		(&pr_global_struct->parm1)[i] = client->spawn_parms[i];

	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG(ent);
	PR_ExecuteProgram (pr_global_struct->ClientConnect);
	PR_ExecuteProgram (pr_global_struct->PutClientInServer);

	client->spawned = true;
	client->sendsignon = false;
	AnnounceClient (client);
	return true;
}

// as SV_DropClient, with no connection to close: QuakeC hears the bot leave, and its body stays
void BotSV_DropBot (int entity)
{
	client_t	*client = ClientOf (entity);
	int			self;

	if (!client || !client->active || !client->bot)
		return;
	BotSV_StopDemo (entity);
	if (client->spawned && sv.active)
	{
		self = pr_global_struct->self;
		pr_global_struct->self = EDICT_TO_PROG(client->edict);
		PR_ExecuteProgram (pr_global_struct->ClientDisconnect);
		pr_global_struct->self = self;
	}
	SV_NewEdictGeneration (client->edict);	// the slot is someone else's next
	net_activeconnections--;
	client->active = false;
	client->spawned = false;
	client->bot = false;
	client->name[0] = 0;
	client->old_frags = -999999;
	memset (&botcmds[entity - 1], 0, sizeof(botcmds[0]));
	if (sv.active)
		AnnounceClient (client);
}

void BotSV_StageCommand (int entity, const float angles[3], int attack, int jump, int impulse,
	float forward, float side, float up)
{
	botcmd_t	*cmd;

	if (entity < 1 || entity > MAX_SCOREBOARD)
		return;
	cmd = &botcmds[entity - 1];
	VectorCopy (angles, cmd->angles);
	cmd->attack = attack;
	cmd->jump = jump;
	cmd->impulse = impulse;
	cmd->forward = forward;
	cmd->side = side;
	cmd->up = up;
}

/*
==============================================================================

THE SERVER'S SIDE

==============================================================================
*/

/*
A bot's command, read as SV_ReadClientMove reads a player's: the buttons and
view every frame, and an impulse only once, and only if there is one.
*/
void SV_BotReadMove (client_t *client)
{
	botcmd_t	*cmd = &botcmds[client - svs.clients];
	edict_t		*ent = client->edict;

	VectorCopy (cmd->angles, ent->v.v_angle);
	VectorCopy (cmd->angles, client->cmd.viewangles);
	client->cmd.forwardmove = cmd->forward;
	client->cmd.sidemove = cmd->side;
	client->cmd.upmove = cmd->up;
	ent->v.button0 = cmd->attack;
	ent->v.button2 = cmd->jump;
	if (cmd->impulse)
	{
		ent->v.impulse = cmd->impulse;
		cmd->impulse = 0;
	}
}

static int GameNumber (gameplay_t which)
{
	return which == GAMEPLAY_QUAKE2 ? 2 : which == GAMEPLAY_QUAKE3 ? 3 : 0;
}

int BotSV_BotGame (int entity)
{
	return GameNumber (Gameplay_OfBot (entity - 1));
}

void BotSV_Arms (int entity, botarms_t *out)
{
	memset (out, 0, sizeof(*out));
	if (!ClientOf (entity))
	{
		out->game = GameNumber (sv_gameplay);
		return;
	}
	out->game = GameNumber (Gameplay_Of (EDICT_NUM(entity)));
	if (out->game == 2)
		SV_Q2Arms (EDICT_NUM(entity), out);
	else if (out->game == 3)
		SV_Q3Arms (EDICT_NUM(entity), out);
}

int BotSV_Missile (int e, botmissile_t *out)
{
	edict_t		*m;
	const char	*name;

	memset (out, 0, sizeof(*out));
	if (e <= svs.maxclients || e >= sv.num_edicts || EDICT_NUM(e)->free)
		return false;
	m = EDICT_NUM(e);
	if ((Gameplay_Weapons (GAMEPLAY_QUAKE2) && SV_Q2MissileFor (m, out)) || (Gameplay_Weapons (GAMEPLAY_QUAKE3) && SV_Q3MissileFor (m, out)))
		return true;
	name = PR_GetString (m->v.classname);
	if (!strcmp (name, "missile"))
	{
		out->gun = 6;
		out->damage = 110;
	}
	else if (!strcmp (name, "grenade"))
	{
		out->gun = 5;
		out->damage = 120;
	}
	else
		return false;
	out->splash = 120;
	out->radius = 160;		// T_RadiusDamage's 40 past the damage
	return true;
}

/*
Before T_Damage and armor: a bot learns what its shots do.  A missile tells which
gun it came from, as its owner may have another out by now.
*/
void SV_BotHit (edict_t *targ, edict_t *inflictor, edict_t *attacker, float damage)
{
	int				from = NUM_FOR_EDICT(attacker), to = NUM_FOR_EDICT(targ), bits, gun;
	botarms_t		arms;
	botmissile_t	missile;

	if (from == to || !ClientOf (from) || !ClientOf (to) || !svs.clients[from-1].bot || damage <= 0 || targ->v.health <= 0)
		return;
	BotSV_Arms (from, &arms);
	if (arms.game)
		gun = arms.game == 2 ? SV_Q2HurtingGun () : SV_Q3HurtingGun ();
	else if (BotSV_Missile (NUM_FOR_EDICT(inflictor), &missile))
		gun = missile.gun;
	else if (!strcmp (PR_GetString (inflictor->v.classname), "spike"))
		gun = damage > 9 ? 4 : 3;
	else
	{
		bits = (int)attacker->v.weapon;
		for (gun=0 ; gun<7 && !(bits & 1<<gun) ; gun++)
			;
		gun = bits >= IT_SHOTGUN && bits <= IT_LIGHTNING ? gun + 1 : 0;
	}
	Bot_Hit (from, to, gun, damage);
}

int BotSV_SeenPowers (int entity)
{
	edict_t	*ent;

	if (!ClientOf (entity))
		return 0;
	ent = EDICT_NUM(entity);
	if (GameNumber (Gameplay_Of (ent)) == 3)
		return SV_Q3SeenPowers (ent);
	return (int)ent->v.effects & EF_DIMLIGHT && (int)ent->v.items & (IT_QUAD|IT_INVULNERABILITY) ? BOTPOWER_GLOW : 0;
}

int BotSV_ItemFor (int item, int entity, botitem_t *out)
{
	edict_t		*thing;

	memset (out, 0, sizeof(*out));
	if (!ClientOf (entity) || item <= svs.maxclients || item >= sv.num_edicts)
		return false;
	thing = EDICT_NUM(item);
	return !thing->free && (SV_Q2ItemFor (thing, EDICT_NUM(entity), out) || SV_Q3ItemFor (thing, EDICT_NUM(entity), out));
}

int BotSV_PlayerGame (int entity)
{
	return ClientOf (entity) ? GameNumber (Gameplay_Of (EDICT_NUM(entity))) : 0;
}

unsigned BotSV_GamesInPlay (void)
{
	unsigned	games = 0;
	int			i;

	for (i=0 ; i<svs.maxclients ; i++)
		if (svs.clients[i].active && svs.clients[i].spawned && svs.clients[i].spectate == SPECTATE_OFF)
			games |= 1u<<BotSV_PlayerGame (i + 1);
	return games;
}

float BotSV_ItemRespawn (int item, int game)
{
	if (item <= svs.maxclients || item >= sv.num_edicts || EDICT_NUM(item)->free)
		return 0;
	return game == 2 ? SV_Q2ItemRespawn (EDICT_NUM(item)) : game == 3 ? SV_Q3ItemRespawn (EDICT_NUM(item)) : 0;
}

const char *BotSV_ItemName (int item)
{
	edict_t		*thing;
	const char	*name;

	if (item <= svs.maxclients || item >= sv.num_edicts || EDICT_NUM(item)->free)
		return "nothing";
	thing = EDICT_NUM(item);
	name = PR_GetString (thing->v.classname);
	return !strcmp (name, "q3_pickup") ? SV_Q3ItemName (thing) : !strcmp (name, "q2_pickup") ? SV_Q2ItemName (thing) : name;
}

int BotSV_ItemSounds (int item, const char *sample)
{
	const char	*two, *three;

	if (item <= svs.maxclients || item >= sv.num_edicts || EDICT_NUM(item)->free)
		return false;
	two = SV_Q2ItemSound (EDICT_NUM(item));
	three = SV_Q3ItemSound (EDICT_NUM(item));
	return (two && !strcmp (SV_Q2HeardAs (two), sample)) || (three && !strcmp (SV_Q3HeardAs (three), sample));
}

/*
What a bot's frame sends it: only a forced view, which a player's client
would take as its own.  The angle comes as the network carries it, a byte.
*/
void SV_BotFinishFrame (client_t *client)
{
	botcmd_t	*cmd = &botcmds[client - svs.clients];
	edict_t		*ent = client->edict;
	int			i, b;

	SZ_Clear (&client->message);
	client->message.overflowed = false;		// what overflowed went with it
	if (!client->spawned || !ent->v.fixangle)
		return;
	for (i=0 ; i<3 ; i++)
	{
		b = (int)(fmod (ent->v.angles[i], 360.0) * (256.0/360.0)) & 255;
		cmd->angles[i] = (b > 127 ? b - 256 : b) * (360.0/256.0);
	}
	ent->v.fixangle = 0;
}

/*
==============================================================================

A BOT'S VIEW, RECORDED

A bot's demo is the demo a player's client would have recorded in its place:
the signon a joining player is sent, every reliable message the server gives
the bot, and, at the demo's rate, a datagram built as SV_SendClientDatagram
builds one, carrying the sounds and effects of the frames since the last.
Each block carries the bot's view, as a player's demo carries his, so a demo
plays back in any client and reads as a person's does.

==============================================================================
*/

typedef struct
{
	FILE		*file;
	float		interval;			// between datagrams; 0, every frame
	double		next;				// when the next datagram is written
	float		take, save;			// the damage already written
	sizebuf_t	reliable;			// reliable messages not yet written
	sizebuf_t	datagram;			// sounds and effects not yet written
	byte		reliablebuf[MAX_MSGLEN];
	byte		datagrambuf[MAX_MSGLEN];
} botdemo_t;

static botdemo_t	botdemos[MAX_SCOREBOARD];

// as CL_WriteDemoMessage writes one
static void DemoBlock (botdemo_t *demo, edict_t *ent, sizebuf_t *msg)
{
	int		i, len;
	float	f;

	if (!msg->cursize)
		return;
	len = LittleLong (msg->cursize);
	fwrite (&len, 4, 1, demo->file);
	for (i=0 ; i<3 ; i++)
	{
		f = LittleFloat (ent->v.v_angle[i]);
		fwrite (&f, 4, 1, demo->file);
	}
	fwrite (msg->data, msg->cursize, 1, demo->file);
	fflush (demo->file);
}

/*
What SV_WriteClientdataToMessage would send the bot, changing nothing: the
bots keep dmg_take and dmg_save as running totals (a player's are cleared as
they are sent), so the damage written is what they have grown by.  A forced
view needs no message, as each block carries the view.
*/
static void DemoClientdata (botdemo_t *demo, edict_t *ent, sizebuf_t *msg)
{
	float	take = ent->v.dmg_take, save = ent->v.dmg_save;
	float	newtake, newsave;
	edict_t	*other;
	int		i;

	newtake = take >= demo->take ? take - demo->take : take;
	newsave = save >= demo->save ? save - demo->save : save;
	demo->take = take;
	demo->save = save;
	if (newtake >= 1 || newsave >= 1)
	{
		other = PROG_TO_EDICT(ent->v.dmg_inflictor);
		MSG_WriteByte (msg, svc_damage);
		MSG_WriteByte (msg, newsave > 255 ? 255 : (int)newsave);
		MSG_WriteByte (msg, newtake > 255 ? 255 : (int)newtake);
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (msg, other->v.origin[i] + 0.5*(other->v.mins[i] + other->v.maxs[i]), sv.protocolflags);
	}
	SV_WriteClientdataBody (ent, msg);
}

void BotSV_StopDemo (int entity)
{
	botdemo_t	*demo;

	if (entity < 1 || entity > MAX_SCOREBOARD)
		return;
	demo = &botdemos[entity - 1];
	if (!demo->file)
		return;
	fclose (demo->file);
	demo->file = NULL;
}

void SV_BotStopDemos (void)
{
	int		i;

	for (i=1 ; i<=MAX_SCOREBOARD ; i++)
		BotSV_StopDemo (i);
}

/*
Starts the bot's demo at path, with a datagram every interval seconds of game
time (0, every frame).  The bot is already in the game, so the demo opens
with the three signon messages a player joining now would be sent.
*/
int BotSV_StartDemo (int entity, const char *path, float interval, char *error, int errorsize)
{
	client_t	*client = ClientOf (entity);
	botdemo_t	*demo;
	edict_t		*ent;
	sizebuf_t	msg;
	byte		buf[MAX_MSGLEN];
	client_t	*c;
	char		dir[MAX_OSPATH];
	int			i;

	if (!sv.active || !client || !client->active || !client->bot || !client->spawned)
	{
		snprintf (error, errorsize, "No bot in client slot %d", entity);
		return false;
	}
	BotSV_StopDemo (entity);
	demo = &botdemos[entity - 1];
	Q_strncpy (dir, (char *)path, sizeof(dir) - 1);
	dir[sizeof(dir) - 1] = 0;
	COM_CreatePath (dir);
	demo->file = fopen (path, "wb");
	if (!demo->file)
	{
		snprintf (error, errorsize, "Cannot open %s", path);
		return false;
	}
	ent = client->edict;
	demo->interval = interval > 0 ? interval : 0;
	demo->next = sv.time;
	demo->take = ent->v.dmg_take;		// what came before isn't news
	demo->save = ent->v.dmg_save;
	demo->reliable.data = demo->reliablebuf;
	demo->reliable.maxsize = sv.protocol == PROTOCOL_VERSION ? NET_MSGLEN : sizeof(demo->reliablebuf);
	demo->datagram.data = demo->datagrambuf;
	demo->datagram.maxsize = sizeof(demo->datagrambuf);
	SZ_Clear (&demo->reliable);
	SZ_Clear (&demo->datagram);

	fprintf (demo->file, "-1\n");		// no forced cd track

	msg.data = buf;
	msg.maxsize = demo->reliable.maxsize;
	msg.allowoverflow = true;
	msg.overflowed = false;

// as SV_SendServerinfo
	SZ_Clear (&msg);
	SV_WriteServerinfo (&msg, entity);
	if (msg.overflowed)
		goto oversize;
	DemoBlock (demo, ent, &msg);

// as Host_PreSpawn_f and SV_QueueSignon: the signon's parts, a message each
	for (i=0 ; i<sv.signon.count ; i++)
	{
		SZ_Clear (&msg);
		SZ_Write (&msg, sv.signon.parts[i]->data, sv.signon.parts[i]->cursize);
		if (i == sv.signon.count-1)
		{
			MSG_WriteByte (&msg, svc_signonnum);
			MSG_WriteByte (&msg, 2);
		}
		DemoBlock (demo, ent, &msg);
	}

// as Host_Spawn_f
	SZ_Clear (&msg);
	MSG_WriteByte (&msg, svc_time);
	MSG_WriteFloat (&msg, sv.time);
	for (i=0, c = svs.clients ; i<svs.maxclients ; i++, c++)
	{
		MSG_WriteByte (&msg, svc_updatename);
		MSG_WriteByte (&msg, i);
		MSG_WriteString (&msg, c->name);
		MSG_WriteByte (&msg, svc_updatefrags);
		MSG_WriteByte (&msg, i);
		MSG_WriteShort (&msg, c->old_frags);
		MSG_WriteByte (&msg, svc_updatecolors);
		MSG_WriteByte (&msg, i);
		MSG_WriteByte (&msg, c->colors);
	}
	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		MSG_WriteByte (&msg, svc_lightstyle);
		MSG_WriteByte (&msg, (char)i);
		MSG_WriteString (&msg, sv.lightstyles[i]);
	}
	MSG_WriteByte (&msg, svc_updatestat);
	MSG_WriteByte (&msg, STAT_TOTALSECRETS);
	MSG_WriteLong (&msg, pr_global_struct->total_secrets);
	MSG_WriteByte (&msg, svc_updatestat);
	MSG_WriteByte (&msg, STAT_TOTALMONSTERS);
	MSG_WriteLong (&msg, pr_global_struct->total_monsters);
	MSG_WriteByte (&msg, svc_updatestat);
	MSG_WriteByte (&msg, STAT_SECRETS);
	MSG_WriteLong (&msg, pr_global_struct->found_secrets);
	MSG_WriteByte (&msg, svc_updatestat);
	MSG_WriteByte (&msg, STAT_MONSTERS);
	MSG_WriteLong (&msg, pr_global_struct->killed_monsters);
	MSG_WriteByte (&msg, svc_setangle);
	for (i=0 ; i < 2 ; i++)
		MSG_WriteAngle (&msg, ent->v.angles[i], sv.protocolflags);
	MSG_WriteAngle (&msg, 0, sv.protocolflags);
	DemoClientdata (demo, ent, &msg);
	SV_Q2SendStats (client, true);			// in its next frame's message
	SV_Q3SendStats (client, true);
	MSG_WriteByte (&msg, svc_signonnum);
	MSG_WriteByte (&msg, 3);
	if (msg.overflowed)
		goto oversize;
	DemoBlock (demo, ent, &msg);
	return true;

oversize:
	BotSV_StopDemo (entity);
	snprintf (error, errorsize, "The sign-on message is too large for a demo");
	return false;
}

// a reliable message held for the demo
static void DemoHold (botdemo_t *demo, edict_t *ent, sizebuf_t *held, sizebuf_t *msg)
{
	if (!msg->cursize || msg->overflowed)
		return;
	if (held->cursize + msg->cursize > held->maxsize)
	{
		DemoBlock (demo, ent, held);	// make room
		SZ_Clear (held);
	}
	if (held->cursize + msg->cursize <= held->maxsize)
		SZ_Write (held, msg->data, msg->cursize);
}

// called each frame, before the bot's message is cleared
void SV_BotRecordFrame (client_t *client)
{
	int			entity = client - svs.clients + 1;
	botdemo_t	*demo = &botdemos[entity - 1];
	edict_t		*ent = client->edict;
	sizebuf_t	msg;
	byte		buf[MAX_MSGLEN];
	// on id's protocol, only the entities any Quake holds
	int			limit = sv.protocol == PROTOCOL_VERSION ? PROTOCOL15_MAX_EDICTS : MAX_EDICTS;

	if (!demo->file)
		return;
	if (!client->spawned)
	{
		BotSV_StopDemo (entity);
		return;
	}
	DemoHold (demo, ent, &demo->reliable, &client->message);
	SV_WriteDatagramEvents (&demo->datagram, limit);	// lost if there's no room, as a player's would be
	if (sv.time < demo->next)
		return;
	demo->next += demo->interval;
	if (demo->next <= sv.time)
		demo->next = sv.time + demo->interval;

// as SV_SendClientDatagram, the entities in a datagram's room; on id's
// protocol, messages any Quake plays
	msg.data = buf;
	msg.maxsize = sv.protocol == PROTOCOL_VERSION ? NET_DATAGRAM : MAX_DATAGRAM;
	msg.allowoverflow = true;
	msg.overflowed = false;
	msg.cursize = 0;
	MSG_WriteByte (&msg, svc_time);
	MSG_WriteFloat (&msg, sv.time);
	DemoClientdata (demo, ent, &msg);
	SV_WriteEntitiesToClient (client, &msg, limit);
	msg.maxsize = sv.protocol == PROTOCOL_VERSION ? NET_MSGLEN : sizeof(buf);
	if (msg.cursize + demo->datagram.cursize <= msg.maxsize)
		SZ_Write (&msg, demo->datagram.data, demo->datagram.cursize);
	SZ_Clear (&demo->datagram);
	if (!msg.overflowed)
		DemoBlock (demo, ent, &msg);

// then the reliable messages, as SV_SendClientMessages sends them after the
// datagram: what one reports (an item picked up) the frame before already shows
	DemoBlock (demo, ent, &demo->reliable);
	SZ_Clear (&demo->reliable);
}

void SV_BotTouch (edict_t *ent, edict_t *trigger, unsigned entgen, unsigned triggergen, const vec3_t before)
{
	int	e = NUM_FOR_EDICT(ent), t = NUM_FOR_EDICT(trigger);

	if (ent->free || trigger->free || BotSV_EdictGeneration (e) != entgen || BotSV_EdictGeneration (t) != triggergen)
		return;
	Bot_TriggerTouched (e, t, before, ent->v.origin);
}

/*
==================
SV_BotPlace_f

Developer test: "sv_botplace <entity> x y z [yaw]" puts a player (the bots
are entity 2 on) there, still, off the ground and facing that way, as a
teleport would, to start a test from the same place each time. A place the
player doesn't fit is refused: the game would only put it back where it was.
==================
*/
static void SV_BotPlace_f (void)
{
	edict_t	*e;
	int		n, i;
	vec3_t	old;

	if (!sv.active)
	{
		Con_Printf ("sv_botplace needs a local game\n");
		return;
	}
	if (Cmd_Argc () < 5)
	{
		Con_Printf ("sv_botplace <entity> x y z [yaw]\n");
		return;
	}
	n = Q_atoi (Cmd_Argv (1));
	if (n < 1 || n > svs.maxclients || !svs.clients[n-1].active)
	{
		Con_Printf ("sv_botplace: no player is entity %i\n", n);
		return;
	}
	e = EDICT_NUM (n);
	VectorCopy (e->v.origin, old);
	for (i=0 ; i<3 ; i++)
		e->v.origin[i] = Q_atof (Cmd_Argv (i+2));
	if (SV_TestEntityPosition (e))
	{
		VectorCopy (old, e->v.origin);
		Con_Printf ("sv_botplace: entity %i doesn't fit at %s %s %s\n", n, Cmd_Argv (2), Cmd_Argv (3), Cmd_Argv (4));
		return;
	}
	VectorCopy (vec3_origin, e->v.velocity);
	if (Cmd_Argc () > 5)
	{
		e->v.angles[0] = e->v.angles[2] = 0;
		e->v.angles[1] = Q_atof (Cmd_Argv (5));
		VectorCopy (e->v.angles, e->v.v_angle);
		e->v.fixangle = true;
	}
	e->v.flags = (int)e->v.flags & ~FL_ONGROUND;
	SV_LinkEdict (e, true);
}

/*
==================
SV_BotDouble_f

Developer test: "sv_botdouble <entity> <n>" puts a bot that plays as Quake
II's player at the start of the map's nth double jump, from 0, and has it make
that.  The bots say in a developer's console how it went.
==================
*/
static void SV_BotDouble_f (void)
{
	edict_t	*e;
	vec3_t	old, start;
	int		n = Cmd_Argc () > 2 ? Q_atoi (Cmd_Argv (1)) : 0;

	if (!sv.active || n < 2 || n > svs.maxclients || !BotSV_ClientIsBot (n))
	{
		Con_Printf ("sv_botdouble <entity> <n>, for a bot in a local game\n");
		return;
	}
	e = EDICT_NUM (n);
	if (e->v.health <= 0)
		return;
	if (!Bot_FindDoubleJump (n, Q_atoi (Cmd_Argv (2)), start))
	{
		Con_Printf ("sv_botdouble: entity %i has no double jump %s here\n", n, Cmd_Argv (2));
		return;
	}
	VectorCopy (e->v.origin, old);
	VectorCopy (start, e->v.origin);
	if (SV_TestEntityPosition (e))
	{
		VectorCopy (old, e->v.origin);
		Con_Printf ("sv_botdouble: entity %i doesn't fit there\n", n);
		return;
	}
	VectorCopy (vec3_origin, e->v.velocity);
	e->v.flags = (int)e->v.flags & ~FL_ONGROUND;
	SV_LinkEdict (e, true);
	Bot_TryDoubleJump (n, Q_atoi (Cmd_Argv (2)));
}

/*
==================
SV_BotRocket_f

Developer test: "sv_botrocket <entity>" has a bot, with full health and a
launcher, look for a floor it could rocket jump to from where it stands and
jump there.  The bots say in a developer's console whether it found one, and
whether it came down there.
==================
*/
static void SV_BotRocket_f (void)
{
	edict_t	*e;
	int		n = Cmd_Argc () > 1 ? Q_atoi (Cmd_Argv (1)) : 0;

	if (!sv.active || n < 2 || n > svs.maxclients || !BotSV_ClientIsBot (n))
	{
		Con_Printf ("sv_botrocket <entity>, for a bot in a local game\n");
		return;
	}
	e = EDICT_NUM (n);
	if (e->v.health <= 0)
		return;
	if (!Bot_TryRocketJump (n))			// it tries when it next thinks, with what it's given here
	{
		Con_Printf ("sv_botrocket: entity %i isn't a bot in play\n", n);
		return;
	}
	if (!SV_Q2Give (e, "all", 0) && !SV_Q3Give (e, "all", 0))
	{
		e->v.items = (int)e->v.items | IT_ROCKET_LAUNCHER;
		e->v.ammo_rockets = 20;
	}
	e->v.health = 100;
}

static void ClearTime (edict_t *ent, char *field, float to)
{
	eval_t	*val = GetEdictFieldValue (ent, field);

	if (val)
		val->_float = to;
}

/*
==================
SV_BotGive_f

Developer test: "sv_botgive <entity> <what> [count]" is "give", for any
player of Quake II's or III's game and in deathmatch.
==================
*/
static void SV_BotGive_f (void)
{
	int		n = Cmd_Argc () > 2 ? Q_atoi (Cmd_Argv (1)) : 0;
	int		count = Cmd_Argc () > 3 ? Q_atoi (Cmd_Argv (3)) : 0;

	if (!sv.active || n < 1 || n > svs.maxclients || !svs.clients[n-1].active || !svs.clients[n-1].spawned)
		Con_Printf ("sv_botgive <entity> <what> [count], for a player in a local game\n");
	else if (Cmd_Argv (2)[0] == 'h' && count > 0 && EDICT_NUM (n)->v.health > 0)
		EDICT_NUM (n)->v.health = count;
	else if (!SV_Q2Give (EDICT_NUM (n), Cmd_Argv (2), count) && !SV_Q3Give (EDICT_NUM (n), Cmd_Argv (2), count))
		Con_Printf ("sv_botgive: entity %i can't be given %s\n", n, Cmd_Argv (2));
}

/*
==================
SV_BotHit_f

Developer test: "sv_bothit <attacker> <target> <damage> [energy] [quad]
[guard] [kill]" is a hit by one player on another (by entity, as above; the
same one twice hurts itself), as a weapon of the attacker's game makes it,
and says what became of it.  The target has 1000 health and 100 of its own
game's lightest armor, or with "kill" 1 and none.  "energy" is Quake II's
kind of shot, "quad" has Quake's timer for it running, and "guard" is the
target's power shield or battle suit.
==================
*/
static void SV_BotHit_f (void)
{
	static const float	lightest[4] = {0.3f, 0, 0.3f, 0.66f};
	edict_t		*ent[2];
	int			n[2], game[2], i, damage, self;
	float		health, armor, frags;
	qboolean	energy = false, quad = false, guard = false, kill = false;
	vec3_t		dir = {1, 0, 0};
	dfunction_t	*func;
	botarms_t	arms;

	if (!sv.active || Cmd_Argc () < 4)
	{
		Con_Printf ("sv_bothit <attacker> <target> <damage> [energy] [quad] [guard] [kill], in a local game\n");
		return;
	}
	for (i=0 ; i<2 ; i++)
	{
		n[i] = Q_atoi (Cmd_Argv (i+1));
		if (n[i] < 1 || n[i] > svs.maxclients || !svs.clients[n[i]-1].active || !svs.clients[n[i]-1].spawned)
		{
			Con_Printf ("sv_bothit: no player is entity %i\n", n[i]);
			return;
		}
		ent[i] = EDICT_NUM (n[i]);
		game[i] = BotSV_PlayerGame (n[i]);
	}
	BotSV_Arms (n[1], &arms);			// it has none till its first move of a life
	if (ent[1]->v.health <= 0 || !ent[1]->v.takedamage || ent[1]->v.movetype != MOVETYPE_WALK || (game[1] && !arms.weapon))
	{
		Con_Printf ("sv_bothit: entity %i can't be hurt now\n", n[1]);
		return;
	}
	damage = Q_atoi (Cmd_Argv (3));
	for (i=4 ; i<Cmd_Argc () ; i++)
	{
		energy |= !strcmp (Cmd_Argv (i), "energy");
		quad |= !strcmp (Cmd_Argv (i), "quad");
		guard |= !strcmp (Cmd_Argv (i), "guard");
		kill |= !strcmp (Cmd_Argv (i), "kill");
	}
	ent[1]->v.health = health = kill ? 1 : 1000;
	ent[1]->v.armorvalue = armor = kill ? 0 : 100;
	ent[1]->v.armortype = kill ? 0 : lightest[game[1]];
	VectorCopy (vec3_origin, ent[1]->v.velocity);
	ClearTime (ent[1], "invincible_finished", 0);
	ClearTime (ent[1], "super_damage_finished", 0);
	ClearTime (ent[0], "super_damage_finished", quad ? sv.time + 30 : 0);
	if (game[1] == 2)
		SV_Q2TestGuard (ent[1], guard);
	else if (game[1] == 3)
		SV_Q3TestGuard (ent[1], guard);
	frags = ent[0]->v.frags;

	if (game[0] == 2)
		SV_Q2TestHit (ent[1], ent[0], dir, damage, energy);
	else if (game[0] == 3)
		SV_Q3TestHit (ent[1], ent[0], dir, damage);
	else if ((func = ED_FindFunction ("T_Damage")) != NULL)
	{
		pr_global_struct->time = sv.time;
		self = pr_global_struct->self;
		G_INT(OFS_PARM0) = EDICT_TO_PROG(ent[1]);
		G_INT(OFS_PARM1) = G_INT(OFS_PARM2) = EDICT_TO_PROG(ent[0]);
		G_FLOAT(OFS_PARM3) = damage;
		PR_ExecuteProgram (func - pr_functions);
		pr_global_struct->self = self;
	}
	Con_Printf ("HIT Q%i on Q%i%s for %i%s%s%s%s: %g health, %g armor, %.0f pushed, %g frags\n", game[0] ? game[0] : 1,
		game[1] ? game[1] : 1, ent[0] == ent[1] ? " itself" : "", damage, energy ? " energy" : "", quad ? " quad" : "",
		guard ? " guard" : "", kill ? " kill" : "", health - ent[1]->v.health, armor - ent[1]->v.armorvalue,
		Length (ent[1]->v.velocity), ent[0]->v.frags - frags);
	ClearTime (ent[0], "super_damage_finished", 0);
	if (game[1] == 2)
		SV_Q2TestGuard (ent[1], false);
	else if (game[1] == 3)
		SV_Q3TestGuard (ent[1], false);
	if (ent[1]->v.health > 100)
		ent[1]->v.health = 100;
}

// the console's commands for the bots, all handed to them whole
static void SV_BotCommand_f (void)
{
	const char	*argv[BOT_MAX_ARGS];
	int			at, after, argc;
	static char	map[MAX_QPATH];

	for (at=argc=0 ; at<Cmd_Argc () && argc<BOT_MAX_ARGS ; at=after)
	{	// q2:q2dm1 comes in three.  One command names one map.
		const char	*name = at ? Host_MapArgument (at, &after) : NULL;

		if (!at)
			after = 1;
		if (name && after > at + 1)
		{
			Q_strncpy (map, (char *)name, sizeof(map) - 1);
			argv[argc++] = map;
		}
		else
			argv[argc++] = Cmd_Argv (at);
	}
	Bot_Command (argc, argv);
}

void SV_BotInit (void)
{
	static const char	*commands[] = {"botmatch", "nativebotmatch", "native_addbot", "native_removebot",
		"addbot", "removebot", "native_botmemory_clear", "native_botprofile_reset", "botstatus", "_botmatch_setup", "bottrain",
		"training_mark", "training_trace", "training_report"};
	int		i;

	Cvar_RegisterVariable (&sv_bots);
	Cvar_RegisterVariable (&sv_botmemory);
	Cvar_RegisterVariable (&sv_botlearning);
	Cvar_RegisterVariable (&sv_botprofiles);
	Cvar_RegisterVariable (&sv_botdebug);
	Cvar_RegisterVariable (&sv_botnavfiles);
	Cvar_RegisterVariable (&sv_maprotation);
	Cvar_RegisterVariable (&sv_maprotationseed);
	Cvar_RegisterVariable (&sv_trainingfrags);
	Cvar_RegisterVariable (&sv_trainingcycle);
	Cvar_RegisterVariable (&sv_trainingautoseconds);
	Cvar_RegisterVariable (&sv_trainingtrace);
	for (i=0 ; i<(int)(sizeof(commands)/sizeof(commands[0])) ; i++)
		Cmd_AddCommand ((char *)commands[i], SV_BotCommand_f);
	Cmd_AddCommand ("sv_botplace", SV_BotPlace_f);
	Cmd_AddCommand ("sv_bothit", SV_BotHit_f);
	Cmd_AddCommand ("sv_botgive", SV_BotGive_f);
	Cmd_AddCommand ("sv_botdouble", SV_BotDouble_f);
	Cmd_AddCommand ("sv_botrocket", SV_BotRocket_f);
	Bot_Init (com_argc, (const char **)com_argv);
}

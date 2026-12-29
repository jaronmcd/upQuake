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
// sv_player.c -- what sv_quake2.c and sv_quake3.c, whose players aren't Quake's, both need of Quake's server

#include "quakedef.h"
#include "sv_player.h"

float SVP_Random (void)
{
	return (rand () & 0x7fff) / (float)0x7fff;
}

float SVP_CRandom (void)
{
	return 2 * (SVP_Random () - 0.5f);
}

float SVP_FieldTime (edict_t *ent, char *field)
{
	eval_t	*v = GetEdictFieldValue (ent, field);

	return v ? v->_float : 0;
}

int SVP_LoadedIndex (char **list, int max, const char *name)
{
	int		i;

	for (i=1 ; i<max && list[i] ; i++)
		if (!strcmp (list[i], name))
			return i;
	return 0;
}

/*
A name as QuakeC's own strings are, in the map's memory after pr_strings: the
bots take one from anywhere else for a broken entity
*/
static struct {const char *from; string_t at;} names[160];
static int	numnames;

string_t SVP_Name (char *name)
{
	int		i;

	for (i=0 ; i<numnames ; i++)
		if (names[i].from == name)
			return names[i].at;
	if (i == sizeof(names)/sizeof(names[0]))
		return PR_SetEngineString (name);
	names[i].from = name;
	names[i].at = PR_SetEngineString (ED_NewString (name));
	numnames++;
	return names[i].at;
}

void SVP_SetModel (edict_t *ent, char *name)
{
	int		i = SVP_LoadedIndex (sv.model_precache, MAX_MODELS, name);

	ent->v.model = i ? SVP_Name (name) : 0;
	ent->v.modelindex = i;
}

void SVP_Sound (edict_t *ent, int channel, char *name, float volume)
{
	if (SVP_LoadedIndex (sv.sound_precache, MAX_SOUNDS, name))
		SV_StartSound (ent, channel, name, (int)(volume * 255), 1);
}

qboolean SVP_BeginTempEntity (int type, vec3_t org)
{
	int		i;

	if (sv.datagram.cursize > MAX_DATAGRAM - 64)
		return false;
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, type);
	for (i=0 ; i<3 ; i++)
		MSG_WriteCoord (&sv.datagram, org[i], sv.protocolflags);
	return true;
}

void SVP_CallProgs (func_t f, edict_t *self, edict_t *other)
{
	int		oldself = pr_global_struct->self, oldother = pr_global_struct->other;

	if (!f)
		return;
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (self);
	pr_global_struct->other = EDICT_TO_PROG (other);
	PR_ExecuteProgram (f);
	pr_global_struct->self = oldself;
	pr_global_struct->other = oldother;
}

qboolean SVP_IsSky (vec3_t end, vec3_t dir)
{
	vec3_t	in;

	VectorMA (end, 2, dir, in);
	return SV_PointContents (in) == CONTENTS_SKY;
}

func_t SVP_Function (char *name)
{
	dfunction_t	*f = ED_FindFunction (name);

	return f ? f - pr_functions : 0;
}

void SVP_Precache (char **list, int max, char *name)
{
	int		i;

	for (i=1 ; i<max && list[i] ; i++)
		if (!strcmp (list[i], name))
			return;
	if (i < max - 1)
	{
		list[i] = name;
		if (list == sv.model_precache)
			sv.models[i] = Mod_ForName (name, false);
	}
}

void SVP_NewMap (void)
{
	numnames = 0;			// they went with the last map's memory
}

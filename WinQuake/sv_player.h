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
// sv_player.h -- what sv_quake2.c and sv_quake3.c, whose players aren't Quake's, both need of Quake's server

#ifndef SV_PLAYER_H
#define SV_PLAYER_H

float SVP_Random (void);
float SVP_CRandom (void);
float SVP_FieldTime (edict_t *ent, char *field);
int SVP_LoadedIndex (char **list, int max, const char *name);
void SVP_SetModel (edict_t *ent, char *name);
void SVP_Sound (edict_t *ent, int channel, char *name, float volume);
qboolean SVP_BeginTempEntity (int type, vec3_t org);
void SVP_CallProgs (func_t f, edict_t *self, edict_t *other);
qboolean SVP_IsSky (vec3_t end, vec3_t dir);
func_t SVP_Function (char *name);
void SVP_Precache (char **list, int max, char *name);
string_t SVP_Name (char *name);
void SVP_NewMap (void);			// before any of its names

#endif

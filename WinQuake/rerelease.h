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
// rerelease.h -- the 2021 rerelease's data, when it's what's loaded, and
// where it's installed beside the original's

extern qboolean	rerelease;		// its data is loaded

void RR_Init (void);
char *RR_Text (char *s);		// a "$key"'s text, else s
void RR_Format (char *format, char **args, int numargs, char *out, int size);

// where it's installed beside the original data, for the files only it has
char *RR_InstallDir (void);		// its id1 folder, else NULL
void *RR_LoadInstallFile (char *name, int *length);	// from its paks there, else NULL; free() it

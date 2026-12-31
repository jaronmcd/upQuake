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
q3native.h -- Quake III Arena by itself, played by its own rules in glquake
*/

#ifndef Q3NATIVE_H
#define Q3NATIVE_H

// Plays Quake III from its folder, with what the command line has after a +.
// Returns only where it can't begin, with why; nothing's been opened then.
const char *Q3N_Run (const char *root);

// gl_q3relight.c, for its q3host_t
void Q3N_Relight (const void *bsp, int length, float mix);
const struct q3relit_s *Q3N_Relit (void);
void Q3N_FollowLamps (float time, float swing, const int *surfaces, int num,
	void (*patch) (int surface, int page, int s, int t, int width, int height, const unsigned char *light));
void Q3N_FollowGrid (const float *at, void (*patch) (int place, const unsigned char *light));

// Quake III's numbers for SDL's keys, 0 for one it hasn't (q3keys.c)
int Q3N_Key (int scancode, int sym);
int Q3N_MouseButton (int button);
int Q3N_Wheel (int up);
int Q3N_PadButton (int button);

#endif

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
struct q3waterview_s;
const unsigned char *Q3N_WaterFaces (int count, float (*setting) (const char *, const char *, int), unsigned (*lightmap) (int, float *));
void Q3N_DrawWater (const struct q3waterview_s *view, const int *faces, int count);
void Q3N_FollowLamps (float time, float swing, const int *surfaces, int num,
	void (*patch) (int surface, int page, int s, int t, int width, int height, const unsigned char *light));
void Q3N_FollowGrid (const float *at, void (*patch) (int place, const unsigned char *light));

// gl_q3bodies.c, for it too: the players' bodies
struct q3bodyevent_s;
struct q3bodiesin_s;
struct q3bodiesout_s;
int Q3N_BodyShape (const char *const names[3], const void *const files[3], const int lengths[3],
	const int *first, const int *num, int count);
void Q3N_BodyEvent (const struct q3bodyevent_s *event);
void Q3N_Bodies (const struct q3bodiesin_s *in, struct q3bodiesout_s *out);
const struct q3bodymesh_s *Q3N_BodyMesh (int body);
void Q3N_BodiesInit (void);

// Quake III's numbers for SDL's keys, 0 for one it hasn't (q3keys.c)
int Q3N_Key (int scancode, int sym);
int Q3N_MouseButton (int button);
int Q3N_Wheel (int up);
int Q3N_PadButton (int button);

#endif

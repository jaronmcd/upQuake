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
// snd_rocket.c -- each rocket in flight carries its motor's sound, from
// when it's first heard until it stops.
//
// Quake's data has no such sound, so it's made here: a rumble under about
// 120 Hz, a roar from about 250 to 900, and the hiss of the exhaust over
// them, from noise, sputtering as it burns.  A second and a half of it,
// whole cycles of its sputter, faded into itself, loops.  It's made at
// 11025 samples a second as Quake's own sounds are, so it sits among them,
// and made again whenever the cache lets it go.
//
// What carries one is what trails a rocket's fire (the model's EF_ROCKET):
// a rocket, and a lava ball.  The sound goes with it whatever snd_follow
// says, shifting in pitch with its speed (snd_world.c), and stops when it's
// gone.  One out of hearing waits to start until it comes near enough; one
// whose voice was taken by another sound tries again half a second later.

#include "quakedef.h"

cvar_t	snd_rockets = {"snd_rockets", "1", true};	// how loud rockets' motors are (0 to 1)

#define	MOTOR_NAME		"#rocket"		// made here, not read
#define	MOTOR_CHANNEL	7				// the rocket's own channel for it
#define	MOTOR_VOLUME	0.6f
#define	MOTOR_RETRY		0.5				// seconds before a motor that lost its voice starts again

#define	MOTOR_RATE		11025
#define	MOTOR_FRAMES	(MOTOR_RATE * 3 / 2)	// a second and a half: 33 of its sputters, 2 of its swells
#define	MOTOR_FADE		(MOTOR_RATE / 8)		// faded into itself over this
#define	MOTOR_LEVEL		0.2f			// its loudness, of full scale (RMS)

static sfx_t	*motor;
static double	retry[MAX_EDICTS];

// noise of its own, the same each time it's made, and leaving C's rand ()
// to the game
static unsigned	noiseseed;

static float Noise (void)
{
	noiseseed = noiseseed * 1664525 + 1013904223;
	return (noiseseed >> 8) * (2.0f / (1 << 24)) - 1;
}

/*
=================
MakeMotor

The motor's sound, into the cache at the mixer's rate
=================
*/
static sfxcache_t *MakeMotor (sfx_t *s)
{
	static float	wave[MOTOR_FRAMES + MOTOR_FADE];
	float	rumble1, rumble2, roarlow, roarhigh, hiss, last, noise, t, in, scale, v;
	double	power, at;
	sfxcache_t	*sc;
	int		i, k, n, width, sample;

	noiseseed = 0x524F434B;
	rumble1 = rumble2 = roarlow = roarhigh = hiss = last = 0;
	for (i=0 ; i<MOTOR_FRAMES + MOTOR_FADE ; i++)
	{
		noise = Noise ();
		// the rumble, under about 120 Hz
		rumble1 += (noise - rumble1) * 0.07f;
		rumble2 += (rumble1 - rumble2) * 0.07f;
		// the roar, from about 250 Hz to 900
		roarlow += (noise - roarlow) * 0.14f;
		roarhigh += (noise - roarhigh) * 0.4f;
		// the exhaust's hiss over them
		hiss += ((noise - last) - hiss) * 0.6f;
		last = noise;
		// sputtering as it burns
		t = (float)(i % MOTOR_FRAMES) / MOTOR_RATE;
		v = 1 + 0.2f * sin (2 * M_PI * 22 * t) * sin (2 * M_PI * (4.0 / 3) * t + 0.7);
		wave[i] = (rumble2 * 10 + (roarhigh - roarlow) * 1.6f + hiss * 0.3f) * v;
	}

	// its end runs on into its start
	for (i=0 ; i<MOTOR_FADE ; i++)
	{
		in = (float)i / MOTOR_FADE;
		wave[i] = wave[i] * in + wave[MOTOR_FRAMES + i] * (1 - in);
	}

	power = 0;
	for (i=0 ; i<MOTOR_FRAMES ; i++)
		power += wave[i] * wave[i];
	power = sqrt (power / MOTOR_FRAMES);
	scale = MOTOR_LEVEL * 32767 / (power > 1e-6 ? power : 1e-6);

	n = (int)((double)MOTOR_FRAMES * shm->speed / MOTOR_RATE);
	width = loadas8bit.value ? 1 : 2;
	sc = Cache_Alloc (&s->cache, n * width + sizeof(sfxcache_t), s->name);
	if (!sc)
		return NULL;
	sc->length = n;
	sc->loopstart = 0;
	sc->speed = shm->speed;
	sc->width = width;
	sc->stereo = 0;

	// to the mixer's rate, between its samples, round its loop
	for (i=0 ; i<n ; i++)
	{
		at = i * (double)MOTOR_RATE / shm->speed;
		k = (int)at;
		v = wave[k % MOTOR_FRAMES];
		v += (wave[(k + 1) % MOTOR_FRAMES] - v) * (float)(at - k);
		sample = (int)floor (v * scale + 0.5f);
		if (sample > 32767)
			sample = 32767;
		if (sample < -32767)
			sample = -32767;
		if (width == 2)
			((short *)sc->data)[i] = sample;
		else
			((signed char *)sc->data)[i] = sample >> 8;
	}
	return sc;
}

/*
=================
S_MakeSound

The data of a sound made here, which S_LoadSound asks for by its name
=================
*/
sfxcache_t *S_MakeSound (sfx_t *s)
{
	if (!strcmp (s->name, MOTOR_NAME))
		return MakeMotor (s);
	Con_Printf ("No sound is made as %s\n", s->name);
	return NULL;
}

// a rocket, or a lava ball, in this frame's message
static qboolean Flying (int entnum)
{
	entity_t	*ent;

	if (entnum <= 0 || entnum >= MAX_EDICTS)
		return false;
	ent = &cl_entities[entnum];
	return ent->msgtime == cl.mtime[0] && ent->model && (ent->model->flags & EF_ROCKET);
}

/*
=================
S_Rockets_Frame

Each motor stopped whose rocket's gone, and one started for each rocket
in hearing that has none.  Once a frame, before S_World_Frame moves them.
=================
*/
void S_Rockets_Frame (void)
{
	static qboolean	heard[MAX_EDICTS];
	channel_t	*ch;
	entity_t	*ent;
	vec3_t		d;
	float		loud;
	int			i;

	loud = ENHANCED (snd_rockets);
	if (loud > 1)
		loud = 1;
	if (!cl.worldmodel || cls.signon != SIGNONS)
		loud = 0;
	if (!motor)
	{
		if (loud <= 0)
			return;
		motor = S_PrecacheSound (MOTOR_NAME);
		if (!motor)
			return;
	}

	memset (heard, 0, sizeof(heard));
	for (i=NUM_AMBIENTS, ch=&channels[NUM_AMBIENTS] ; i<NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS ; i++, ch++)
	{
		if (ch->sfx != motor)
			continue;
		if (loud <= 0 || ch->entchannel != MOTOR_CHANNEL || !Flying (ch->entnum))
		{
			ch->sfx = NULL;
			ch->end = 0;
			continue;
		}
		ch->master_vol = loud * MOTOR_VOLUME * 255;		// as the setting is now
		heard[ch->entnum] = true;
	}
	if (loud <= 0)
		return;

	for (i=1, ent=cl_entities+1 ; i<cl.num_entities && i<MAX_EDICTS ; i++, ent++)
	{
		if (!Flying (i))
		{
			retry[i] = 0;
			continue;
		}
		if (heard[i])
			continue;
		if (cl.time < retry[i] && retry[i] - cl.time <= MOTOR_RETRY)
			continue;
		// one out of hearing would take a voice and be given nothing
		VectorSubtract (ent->origin, listener_origin, d);
		if (Length (d) >= sound_nominal_clip_dist)
			continue;
		retry[i] = cl.time + MOTOR_RETRY;
		S_StartSoundPitched (i, MOTOR_CHANNEL, motor, ent->origin, loud * MOTOR_VOLUME, 1, 1, true);
	}
}

void S_Rockets_Init (void)
{
	Cvar_RegisterVariable (&snd_rockets);
}

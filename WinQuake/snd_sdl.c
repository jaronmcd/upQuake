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
// snd_sdl.c -- SDL2 sound driver
//
// Quake's mixer expects a looping DMA buffer that the hardware plays out
// on its own.  Here that buffer is ordinary memory, and the SDL audio
// callback plays the part of the sound card: it copies out of the ring and
// advances shm->samplepos, which the mixer reads to know how far to mix.

#include <SDL.h>

#include "quakedef.h"

static SDL_AudioDeviceID	snd_device;

static void SNDDMA_Callback (void *userdata, Uint8 *stream, int len)
{
	volatile dma_t	*dma = &sn;		// not shm, which S_Shutdown clears while this may be running
	int				bufbytes, pos, chunk;

	if (!dma->buffer)
	{
		memset (stream, 0, len);
		return;
	}

	bufbytes = dma->samples * (dma->samplebits / 8);
	pos = dma->samplepos * (dma->samplebits / 8);

	while (len > 0)
	{
		chunk = bufbytes - pos;
		if (chunk > len)
			chunk = len;
		memcpy (stream, dma->buffer + pos, chunk);
		stream += chunk;
		len -= chunk;
		pos = (pos + chunk) % bufbytes;
	}

	dma->samplepos = pos / (dma->samplebits / 8);
}

static SDL_AudioDeviceID SNDDMA_Open (SDL_AudioSpec *desired, SDL_AudioSpec *obtained)
{
	SDL_AudioDeviceID device;

	if (SDL_InitSubSystem (SDL_INIT_AUDIO) < 0)
		return 0;
	device = SDL_OpenAudioDevice (NULL, 0, desired, obtained,
		SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_CHANNELS_CHANGE);
	if (device && obtained->channels > 2)
	{
		// The mixer only does mono and stereo.
		SDL_CloseAudioDevice (device);
		device = SDL_OpenAudioDevice (NULL, 0, desired, obtained, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
	}
	if (!device)
		SDL_QuitSubSystem (SDL_INIT_AUDIO);
	return device;
}

qboolean SNDDMA_Init (void)
{
	SDL_AudioSpec	desired, obtained;
	int				i, samples;

	memset (&desired, 0, sizeof(desired));
	desired.freq = 44100;
	i = COM_CheckParm ("-sndspeed");
	if (i && i < com_argc - 1)
		desired.freq = Q_atoi (com_argv[i+1]);
	desired.format = AUDIO_S16SYS;
	desired.channels = 2;
	desired.samples = desired.freq <= 22050 ? 256 : 512;
	desired.callback = SNDDMA_Callback;

#if defined(__linux__) && SDL_VERSION_ATLEAST(2, 24, 0)
	// On a suspended PipeWire sink SDL's PulseAudio thread can wait for
	// playback indefinitely during close. Try the native driver first.
	// Respect explicit routing and restore SDL's defaults even on failure.
	if (!SDL_GetHint (SDL_HINT_AUDIODRIVER) && !SDL_getenv ("PULSE_SERVER")
		&& !SDL_getenv ("PULSE_SINK") && SDL_SetHintWithPriority (SDL_HINT_AUDIODRIVER, "pipewire", SDL_HINT_DEFAULT))
	{
		snd_device = SNDDMA_Open (&desired, &obtained);
		SDL_ResetHint (SDL_HINT_AUDIODRIVER);
	}
#endif
	if (!snd_device)
		snd_device = SNDDMA_Open (&desired, &obtained);
	if (!snd_device)
	{
		Con_Printf ("Couldn't open SDL audio: %s\n", SDL_GetError ());
		return false;
	}

	// the mixer masks positions with samples-1, so the ring must be a power
	// of two; about half a second leaves plenty of room for mixahead
	samples = 1;
	while (samples < obtained.freq * obtained.channels / 2)
		samples <<= 1;

	shm = &sn;
	shm->splitbuffer = false;
	shm->samplebits = 16;
	shm->speed = obtained.freq;
	shm->channels = obtained.channels;
	shm->samples = samples;
	shm->samplepos = 0;
	shm->submission_chunk = 1;
	shm->buffer = calloc (samples, shm->samplebits / 8);
	if (!shm->buffer)
	{
		SDL_CloseAudioDevice (snd_device);
		SDL_QuitSubSystem (SDL_INIT_AUDIO);
		shm = NULL;
		return false;
	}

	SDL_PauseAudioDevice (snd_device, 0);

	Con_Printf ("Sound: %d Hz, %d channels, %d-sample buffer (%s)\n",
		shm->speed, shm->channels, shm->samples, SDL_GetCurrentAudioDriver ());
	return true;
}

int SNDDMA_GetDMAPos (void)
{
	int		pos;

	if (!snd_device)
		return 0;

	SDL_LockAudioDevice (snd_device);
	pos = shm->samplepos;
	SDL_UnlockAudioDevice (snd_device);
	return pos;
}

void SNDDMA_Shutdown (void)
{
	if (!snd_device)
		return;

	SDL_CloseAudioDevice (snd_device);
	snd_device = 0;
	SDL_QuitSubSystem (SDL_INIT_AUDIO);

	// S_Shutdown has already cleared shm, so free through sn
	free (sn.buffer);
	sn.buffer = NULL;
}

void SNDDMA_Submit (void)
{
// the callback reads straight from the ring
}

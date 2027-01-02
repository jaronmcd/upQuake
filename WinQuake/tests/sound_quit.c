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
// Quitting while sound plays.  S_Shutdown clears shm before the device is
// closed, with SDL's thread still asking for more: that mustn't look at shm.

#include "../snd_sdl.c"
#include <stdarg.h>

volatile dma_t	*shm, sn;
int				com_argc;
char			**com_argv;

void Con_Printf (char *fmt, ...) { (void)fmt; }
int COM_CheckParm (char *parm) { (void)parm; return 0; }
int Q_atoi (char *str) { return atoi (str); }

static int Place (void)
{
	int		pos;

	SDL_LockAudioDevice (snd_device);
	pos = sn.samplepos;
	SDL_UnlockAudioDevice (snd_device);
	return pos;
}

// Whether it goes on playing from there, given five seconds
static int Plays (int from)
{
	int		i;

	for (i=0 ; i<500 && Place () == from ; i++)
		SDL_Delay (10);
	return i < 500;
}

int main (int argc, char **argv)
{
	int		round, idle = argc == 2 && !strcmp (argv[1], "--idle");
	Uint32	start;

	// On a desktop with a suspended output, run under a timeout:
	// timeout 10s build/tests/sound_quit --idle
	// Closing must work even if the server never requests a sample.
	if (!idle)
		SDL_setenv ("SDL_AUDIODRIVER", "dummy", 1);
	for (round=0 ; round<5 ; round++)
	{
		if (!SNDDMA_Init ())
		{
			puts ("FAIL no sound to test with");
			return 1;
		}
		if (idle)
		{
			printf ("Closing %s after 300 ms of silence\n", SDL_GetCurrentAudioDriver ());
			fflush (stdout);
			SDL_Delay (300);
		}
		else if (strcmp (SDL_GetCurrentAudioDriver (), "dummy") || !Plays (0))
		{
			puts ("FAIL it never played");
			return 1;
		}
		shm = NULL;		// as S_Shutdown does
		if (!idle && !Plays (Place ()))
		{
			puts ("FAIL it stopped once shm was cleared, so it still reads that");
			return 1;
		}
		start = SDL_GetTicks ();
		SNDDMA_Shutdown ();
		if (idle && SDL_GetTicks () - start > 1000)
		{
			puts ("FAIL audio shutdown took over a second");
			return 1;
		}
		if (sn.buffer || snd_device)
		{
			puts ("FAIL it didn't shut down");
			return 1;
		}
	}
	SDL_Quit ();
	puts (idle ? "PASS quitting with idle audio" : "PASS quitting while sound plays");
	return 0;
}

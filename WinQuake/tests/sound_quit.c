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
	int		round;

	(void)argc;
	(void)argv;
	SDL_setenv ("SDL_AUDIODRIVER", "dummy", 1);		// plays to nothing, in time
	for (round=0 ; round<5 ; round++)
	{
		if (!SNDDMA_Init ())
		{
			puts ("FAIL no sound to test with");
			return 1;
		}
		if (!Plays (0))
		{
			puts ("FAIL it never played");
			return 1;
		}
		shm = NULL;		// as S_Shutdown does
		if (!Plays (Place ()))
		{
			puts ("FAIL it stopped once shm was cleared, so it still reads that");
			return 1;
		}
		SNDDMA_Shutdown ();
		if (sn.buffer || snd_device)
		{
			puts ("FAIL it didn't shut down");
			return 1;
		}
	}
	SDL_Quit ();
	puts ("PASS quitting while sound plays");
	return 0;
}

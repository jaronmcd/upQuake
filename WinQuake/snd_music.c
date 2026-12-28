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
// snd_music.c -- the CD's music, played from files.
//
// Quake played its music from the audio tracks of its CD.  Here each track
// is an Ogg Vorbis file in the game's data, music/track02.ogg and on (track
// 1 was the CD's data), looked for as any other file is: the game's own
// folder and paks first, then id1's.  Releases of Quake since the CD ship
// the tracks that way.
//
// The CDAudio_ calls and the cd command are those the CD had, so a map's
// track, a demo's, the pause and the menu's CD music volume (bgmvolume) all
// work as they did.  The music is mixed with the sounds (snd_mix.c), after
// the sound volume, so the two volumes stay apart as they were.  It's
// decoded as it plays, a little ahead of the mix, and changes track, stops
// and pauses with a fade of a fiftieth of a second rather than a click.
// A map with no track keeps what's playing, as the CD did.
//
// Quake II's maps have its own CD's tracks, named the same way.

#include "quakedef.h"
#include "gameplay.h"

#define	STB_VORBIS_HEADER_ONLY
#include "thirdparty/stb/stb_vorbis.c"

#define	MAX_TRACKS		100
#define	DECODE_FRAMES	1024		// decoded at a time
#define	FADE_TIME		0.02f		// seconds to fade in or out
#define	MUSIC_LEVEL		1.0f		// the music at full CD volume, of its own full scale
#define	ROOM_ATTACK		0.002f		// seconds the music takes to make room for a loud sound
#define	ROOM_RELEASE	0.25f		// and to come back
#define	LOWPASS_ABOVE	1.25f		// filter a track whose rate is this many times the mix's, or more
#define	LOWPASS_CUTOFF	0.42f		// at this fraction of the mix's rate
#define	LOWPASS_HALVES	4			// biquads, for an eighth-order Butterworth filter

typedef struct
{
	stb_vorbis	*vorbis;
	int			track;
	qboolean	quake2;				// one of Quake II's
	qboolean	looping;
	int			rate;				// the file's frames a second
} stream_t;

static qboolean	initialized;
static qboolean	enabled = true;
static byte		remap[MAX_TRACKS];

static stream_t	cur;				// the track playing or paused
static stream_t	next;				// one to play once that has faded out
static qboolean	paused;
static qboolean	stopping;			// fading out to nothing
static float	gain;				// now, eased toward what it should be

// the decoded frames, and the two the mix's samples fall between
static short	decoded[DECODE_FRAMES * 2];
static int		decodedframes, decodedpos;
static float	frame0[2], frame1[2];
static double	frac;

// a track played at a lower rate than its own (Quake's 11025 with -sndspeed)
// loses what's above the lower rate's highest note first, or it comes back
// folded down among the notes below
typedef struct
{
	float	b0, b1, b2, a1, a2;
	float	z1[2], z2[2];
} biquad_t;

static biquad_t	lowpass[LOWPASS_HALVES];
static qboolean	filtering;

static portable_samplepair_t	musicbuffer[PAINTBUFFER_SIZE];
static float	room = 1;			// how much of the music the sounds leave room for, carried on


static void Close (stream_t *s)
{
	if (s->vorbis)
		stb_vorbis_close (s->vorbis);
	memset (s, 0, sizeof(*s));
}

// Quake II's maps are named after their game, and their tracks' numbers are its CD's
static qboolean MapIsQuake2 (void)
{
	return cls.state == ca_connected && cl.worldmodel && strstr (cl.worldmodel->name, "q2:");
}

// one of Quake II's: in its files, in a folder beside baseq2, or among its rerelease's
static int OpenQuake2 (char *name, FILE **f)
{
	static const char	*const beside[] = {"", "rerelease/baseq2/", "../rerelease/baseq2/"};
	char	path[GAMEDATA_PATH + 64];
	int		i, length;

	*f = Quake2_OpenFile (name, &length);
	for (i=0 ; !*f && i<(int)(sizeof(beside)/sizeof(beside[0])) && MapSource_Root (GAME_QUAKE2)[0] ; i++)
	{
		snprintf (path, sizeof(path), "%s/%s%s", MapSource_Root (GAME_QUAKE2), beside[i], name);
		COM_FixPathCase (path);
		*f = fopen (path, "rb");
		if (!*f)
			continue;
		fseek (*f, 0, SEEK_END);
		length = ftell (*f);
		fseek (*f, 0, SEEK_SET);
	}
	return *f ? length : -1;
}

// a track's file: in the game's folders, or else the rerelease's beside
// them (Steam keeps the music there, which the original data hasn't)
static int OpenTrack (char *name, qboolean quake2, FILE **f)
{
	int		length;

	if (quake2)
		return OpenQuake2 (name, f);

	length = COM_FOpenFile (name, f);
	if (!*f)
		length = COM_FOpenRerelease (name, f);
	return length;
}

static char *TrackName (int track)
{
	static char	name[MAX_QPATH];

	sprintf (name, "music/track%02i.ogg", track);
	return name;
}

// opens a track's file, quietly when the game asked (a map may have no
// track), saying why not when someone typed it
static qboolean Open (stream_t *s, int track, qboolean quake2, qboolean looping, qboolean typed)
{
	char			*name;
	FILE			*f;
	int				length, error;
	stb_vorbis		*v;
	stb_vorbis_info	info;

	name = TrackName (track);
	length = OpenTrack (name, quake2, &f);
	if (!f)
	{
		if (typed)
			Con_Printf ("No %s in %s folders\n", name, quake2 ? "Quake II's" : "the game's");
		else
			Con_DPrintf ("No %s for track %i\n", name, track);
		return false;
	}

	// the decoder closes the file when it's done, or when it can't read it
	v = stb_vorbis_open_file_section (f, true, &error, NULL, length);
	if (!v)
	{
		Con_Printf ("Can't play %s (Ogg Vorbis error %i)\n", name, error);
		return false;
	}
	info = stb_vorbis_get_info (v);
	if (info.sample_rate <= 0 || info.channels <= 0)
	{
		Con_Printf ("Can't play %s: no sound in it\n", name);
		stb_vorbis_close (v);
		return false;
	}

	s->vorbis = v;
	s->track = track;
	s->quake2 = quake2;
	s->looping = looping;
	s->rate = info.sample_rate;
	return true;
}

static void SetLowpass (void)
{
	static const float	q[LOWPASS_HALVES] = {0.5098f, 0.6013f, 0.9000f, 2.5629f};
	int			i;
	float		w, cs, alpha, a0;
	biquad_t	*f;

	filtering = cur.rate >= shm->speed * LOWPASS_ABOVE;
	w = 2 * M_PI * LOWPASS_CUTOFF * shm->speed / cur.rate;
	cs = cos (w);
	for (i=0, f=lowpass ; i<LOWPASS_HALVES ; i++, f++)
	{
		alpha = sin (w) / (2 * q[i]);
		a0 = 1 + alpha;
		f->b0 = f->b2 = (1 - cs) / 2 / a0;
		f->b1 = (1 - cs) / a0;
		f->a1 = -2 * cs / a0;
		f->a2 = (1 - alpha) / a0;
		memset (f->z1, 0, sizeof(f->z1));
		memset (f->z2, 0, sizeof(f->z2));
	}
}

static float Lowpass (float x, int c)
{
	int			i;
	float		y;
	biquad_t	*f;

	for (i=0, f=lowpass ; i<LOWPASS_HALVES ; i++, f++)
	{
		y = f->b0 * x + f->z1[c];
		f->z1[c] = f->b1 * x - f->a1 * y + f->z2[c];
		f->z2[c] = f->b2 * x - f->a2 * y;
		x = y;
	}
	return x;
}

// the playing track's next frame, in stereo; silence once it has ended
static void NextFrame (float *frame)
{
	short	*d;

	if (decodedpos >= decodedframes && !stopping)
	{
		decodedpos = 0;
		decodedframes = stb_vorbis_get_samples_short_interleaved (cur.vorbis, 2, decoded, DECODE_FRAMES * 2);
		if (!decodedframes && cur.looping && stb_vorbis_seek_start (cur.vorbis))
			decodedframes = stb_vorbis_get_samples_short_interleaved (cur.vorbis, 2, decoded, DECODE_FRAMES * 2);
		if (!decodedframes)
			stopping = true;		// the track has ended
	}
	if (decodedpos >= decodedframes)
		frame[0] = frame[1] = 0;
	else
	{
		d = decoded + decodedpos * 2;
		frame[0] = d[0];
		frame[1] = d[1];
		decodedpos++;
	}
	if (filtering)
	{
		frame[0] = Lowpass (frame[0], 0);
		frame[1] = Lowpass (frame[1], 1);
	}
}

// takes the track waiting, from its start
static void TakeNext (void)
{
	Close (&cur);
	cur = next;
	memset (&next, 0, sizeof(next));
	paused = false;
	stopping = false;
	decodedframes = decodedpos = 0;
	SetLowpass ();
	NextFrame (frame0);
	NextFrame (frame1);
	frac = 0;
}

// how loud the music should be now
static float Target (void)
{
	float	v;

	if (!cur.vorbis || paused || stopping || next.vorbis || !enabled)
		return 0;
	v = bgmvolume.value;
	if (v < 0)
		v = 0;
	if (v > 1)
		v = 1;
	return v * MUSIC_LEVEL;
}

/*
=================
MakeRoom

The sounds keep their loudness, as they had it without music: where they and
the music together would pass full scale, the music dips under them, just
enough.  The block's sounds are all mixed by now, so the dip begins a little
ahead of a loud one within it.
=================
*/
static void MakeRoom (int count)
{
	int		i, c;
	float	vol, s, m, need, down, up;
	static float	g[PAINTBUFFER_SIZE];

	vol = volume.value;
	for (i=0 ; i<count ; i++)
	{
		need = 1;
		for (c=0 ; c<2 ; c++)
		{
			s = fabs ((c ? paintbuffer[i].right : paintbuffer[i].left) * vol);
			m = abs (c ? musicbuffer[i].right : musicbuffer[i].left);
			if (s + m > 32767)
			{
				s = s < 32767 ? (32767 - s) / m : 0;
				if (s < need)
					need = s;
			}
		}
		g[i] = need;
	}

	down = 1.0f / (ROOM_ATTACK * shm->speed);
	up = 1.0f / (ROOM_RELEASE * shm->speed);
	for (i=count-2 ; i>=0 ; i--)
		if (g[i] > g[i+1] + down)
			g[i] = g[i+1] + down;
	for (i=0 ; i<count ; i++)
	{
		if (g[i] > room + up)
			g[i] = room + up;
		room = g[i];
		if (room < 1)
		{
			musicbuffer[i].left = (int)(musicbuffer[i].left * room);
			musicbuffer[i].right = (int)(musicbuffer[i].right * room);
		}
	}
}

/*
=================
PaintMusic

The music's next count samples at the mix's rate, for S_TransferPaintBuffer
to add after the sound volume, under the sounds already in paintbuffer;
NULL when there's none.
=================
*/
static portable_samplepair_t *PaintMusic (int count)
{
	int		i;
	float	target, ease;
	double	step;

	if (!cur.vorbis && next.vorbis)
		TakeNext ();
	if (!cur.vorbis || !shm)
		return NULL;
	if (count > PAINTBUFFER_SIZE)
		count = PAINTBUFFER_SIZE;

	memset (musicbuffer, 0, count * sizeof(portable_samplepair_t));
	ease = 1.0f / (FADE_TIME * shm->speed);
	step = (double)cur.rate / shm->speed;
	target = Target ();

	for (i=0 ; i<count ; i++)
	{
		if (gain < target)
			gain = gain + ease < target ? gain + ease : target;
		else if (gain > target)
			gain = gain - ease > target ? gain - ease : target;

		if (gain == 0 && target == 0)
		{
			// faded out: start the track waiting, end, or hold while paused
			if (next.vorbis)
			{
				TakeNext ();
				step = (double)cur.rate / shm->speed;
				target = Target ();
				continue;
			}
			if (stopping || !enabled)
				Close (&cur);
			break;
		}

		musicbuffer[i].left = (int)((frame0[0] + (frame1[0] - frame0[0]) * frac) * gain);
		musicbuffer[i].right = (int)((frame0[1] + (frame1[1] - frame0[1]) * frac) * gain);

		frac += step;
		while (frac >= 1)
		{
			frame0[0] = frame1[0];
			frame0[1] = frame1[1];
			NextFrame (frame1);
			frac -= 1;
		}
		if (stopping)
			target = 0;
	}

	MakeRoom (count);
	return musicbuffer;
}


/*
A film's sound comes as its pictures do, a fourteenth of a second at a time,
and waits here until it's mixed.  Where it's late there's a silence, and where
there's no more room the newest is left out.
*/
#define	FILM_ROOM	65536		// pairs of samples

static short	filmring[FILM_ROOM][2];
static unsigned	filmhead, filmtail;		// written, and played
static int		filmrate;				// 0 while there's none
static double	filmfrac;

void S_FilmStart (int rate)
{
	filmhead = filmtail = 0;
	filmfrac = 0;
	filmrate = rate;
}

void S_FilmStop (void)
{
	filmrate = 0;
}

void S_FilmSamples (const short *samples, int count)
{
	for ( ; count && filmhead - filmtail < FILM_ROOM ; count--, filmhead++, samples+=2)
	{
		filmring[filmhead % FILM_ROOM][0] = samples[0];
		filmring[filmhead % FILM_ROOM][1] = samples[1];
	}
}

portable_samplepair_t *S_Music_Paint (int count)
{
	portable_samplepair_t	*music = PaintMusic (count);
	const short	*a, *b;
	double		step;
	float		vol;
	int			i;

	if (!filmrate || !shm)
		return music;
	if (count > PAINTBUFFER_SIZE)
		count = PAINTBUFFER_SIZE;
	if (!music)
		memset (musicbuffer, 0, count * sizeof(portable_samplepair_t));
	step = (double)filmrate / shm->speed;
	vol = volume.value < 0 ? 0 : volume.value > 1 ? 1 : volume.value;
	for (i=0 ; i<count && filmhead - filmtail > 1 ; i++)
	{
		a = filmring[filmtail % FILM_ROOM];
		b = filmring[(filmtail + 1) % FILM_ROOM];
		musicbuffer[i].left += (int)((a[0] + (b[0] - a[0]) * filmfrac) * vol);
		musicbuffer[i].right += (int)((a[1] + (b[1] - a[1]) * filmfrac) * vol);
		for (filmfrac += step ; filmfrac >= 1 && filmhead - filmtail > 1 ; filmfrac -= 1)
			filmtail++;
	}
	return musicbuffer;
}


// typed says why a track can't be played; the game's asking is quiet
static void Play (int track, qboolean looping, qboolean typed)
{
	stream_t	s;
	qboolean	quake2 = MapIsQuake2 ();

	if (!initialized || !enabled || !shm)
		return;
	if (track < 0 || track >= MAX_TRACKS)
	{
		Con_DPrintf ("No track %i\n", track);
		return;
	}
	track = remap[track];

	// the track already playing goes on (from where it is, as the CD did)
	if (cur.vorbis && cur.track == track && cur.quake2 == quake2 && !stopping && !next.vorbis)
	{
		cur.looping = looping;
		paused = false;
		return;
	}
	if (next.vorbis && next.track == track && next.quake2 == quake2)
	{
		next.looping = looping;
		return;
	}

	memset (&s, 0, sizeof(s));
	if (!Open (&s, track, quake2, looping, typed))
	{	// a track that isn't there leaves the music as it is, but for the other game's
		if (!typed && (cur.vorbis || next.vorbis) && (next.vorbis ? next.quake2 : cur.quake2) != quake2)
			CDAudio_Stop ();
		return;
	}
	Close (&next);
	next = s;				// started by S_Music_Paint once what's playing has faded out
}

void CDAudio_Play (byte track, qboolean looping)
{
	Play (track, looping, false);
}

void CDAudio_Stop (void)
{
	Close (&next);
	if (cur.vorbis)
		stopping = true;
}

void CDAudio_Pause (void)
{
	if (cur.vorbis)
		paused = true;
}

void CDAudio_Resume (void)
{
	if (cur.vorbis)
		paused = false;
}

void CDAudio_Update (void)
{
}

static void Info (void)
{
	int		t, found, pos, len;

	for (t=2, found=0 ; t<MAX_TRACKS ; t++, found++)
	{
		FILE	*f;

		OpenTrack (TrackName (t), MapIsQuake2 (), &f);
		if (!f)
			break;
		fclose (f);
	}
	if (MapIsQuake2 ())
		Con_Printf ("Quake II's: ");
	if (found)
		Con_Printf ("Tracks 2 to %i: music/track02.ogg to %s\n", found + 1, TrackName (found + 1) + 6);
	else
		Con_Printf ("No %s in the game's folders\n", TrackName (2));
	if (!shm)
		Con_Printf ("Sound is off\n");
	if (!enabled)
		Con_Printf ("Music is off (cd on to turn it on)\n");

	if (cur.vorbis)
	{
		pos = stb_vorbis_get_playback_sample_offset (cur.vorbis) / cur.rate;
		if (pos < 0)
			pos = 0;
		len = stb_vorbis_stream_length_in_samples (cur.vorbis) / cur.rate;
		Con_Printf ("%s %s track %i, %i:%02i of %i:%02i\n",
			paused ? "Paused" : stopping ? "Stopping" : "Now",
			cur.looping ? "looping" : "playing", cur.track,
			pos / 60, pos % 60, len / 60, len % 60);
	}
	if (next.vorbis)
		Con_Printf ("Next %s track %i\n", next.looping ? "looping" : "playing", next.track);
	Con_Printf ("Volume is %g\n", bgmvolume.value);
}

static void CD_f (void)
{
	char	*command;
	int		n, ret;

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("cd on | off | reset | remap | play | loop | stop | pause | resume | info\n");
		return;
	}
	command = Cmd_Argv (1);

	if (!Q_strcasecmp (command, "on"))
	{
		enabled = true;
		return;
	}
	if (!Q_strcasecmp (command, "off"))
	{
		CDAudio_Stop ();
		enabled = false;
		return;
	}
	if (!Q_strcasecmp (command, "reset"))
	{
		enabled = true;
		CDAudio_Stop ();
		for (n=0 ; n<MAX_TRACKS ; n++)
			remap[n] = n;
		return;
	}
	if (!Q_strcasecmp (command, "remap"))
	{
		ret = Cmd_Argc () - 2;
		if (ret <= 0)
		{
			for (n=1 ; n<MAX_TRACKS ; n++)
				if (remap[n] != n)
					Con_Printf ("  %u -> %u\n", n, remap[n]);
			return;
		}
		for (n=1 ; n<=ret && n<MAX_TRACKS ; n++)
			remap[n] = Q_atoi (Cmd_Argv (n+1));
		return;
	}
	if (!Q_strcasecmp (command, "play") || !Q_strcasecmp (command, "loop"))
	{
		n = Q_atoi (Cmd_Argv (2));
		if (n <= 0 || n >= MAX_TRACKS)
		{
			Con_Printf ("cd %s <track>: tracks 2 on\n", command);
			return;
		}
		if (!enabled)
		{
			Con_Printf ("Music is off (cd on to turn it on)\n");
			return;
		}
		if (!shm)
		{
			Con_Printf ("Sound is off\n");
			return;
		}
		Play (n, !Q_strcasecmp (command, "loop"), true);
		return;
	}
	if (!Q_strcasecmp (command, "stop") || !Q_strcasecmp (command, "eject"))
	{
		CDAudio_Stop ();
		return;
	}
	if (!Q_strcasecmp (command, "pause"))
	{
		CDAudio_Pause ();
		return;
	}
	if (!Q_strcasecmp (command, "resume"))
	{
		CDAudio_Resume ();
		return;
	}
	if (!Q_strcasecmp (command, "close"))
		return;				// no tray to close
	if (!Q_strcasecmp (command, "info"))
	{
		Info ();
		return;
	}
	Con_Printf ("cd: unknown command \"%s\"\n", command);
}

int CDAudio_Init (void)
{
	int		n;

	if (cls.state == ca_dedicated)
		return -1;
	if (COM_CheckParm ("-nocdaudio"))
		return -1;

	for (n=0 ; n<MAX_TRACKS ; n++)
		remap[n] = n;
	initialized = true;
	enabled = true;
	Cmd_AddCommand ("cd", CD_f);
	return 0;
}

void CDAudio_Shutdown (void)
{
	Close (&next);
	Close (&cur);
	initialized = false;
}

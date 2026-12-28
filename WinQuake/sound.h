/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-09, 2026-12-28.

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
// sound.h -- client sound i/o functions

#ifndef __SOUND__
#define __SOUND__

#define DEFAULT_SOUND_PACKET_VOLUME 255
#define DEFAULT_SOUND_PACKET_ATTENUATION 1.0

// !!! if this is changed, it much be changed in asm_i386.h too !!!
typedef struct
{
	int left;
	int right;
} portable_samplepair_t;

typedef struct sfx_s
{
	char 	name[MAX_QPATH];
	cache_user_t	cache;
} sfx_t;

// !!! if this is changed, it much be changed in asm_i386.h too !!!
typedef struct
{
	int 	length;
	int 	loopstart;
	int 	speed;
	int 	width;
	int 	stereo;
	byte	data[1];		// variable sized
} sfxcache_t;

typedef struct
{
	qboolean		gamealive;
	qboolean		soundalive;
	qboolean		splitbuffer;
	int				channels;
	int				samples;				// mono samples in buffer
	int				submission_chunk;		// don't mix less than this #
	int				samplepos;				// in mono samples
	int				samplebits;
	int				speed;
	unsigned char	*buffer;
} dma_t;

// !!! if this is changed, it much be changed in asm_i386.h too !!!
typedef struct
{
	sfx_t	*sfx;			// sfx number
	int		leftvol;		// 0-255 volume
	int		rightvol;		// 0-255 volume
	int		end;			// end time in global paintsamples
	int 	pos;			// sample position in sfx
	int		looping;		// where to loop, -1 = no looping
	int		entnum;			// to allow overriding a specific sound
	int		entchannel;		//
	vec3_t	origin;			// origin of sound effect
	vec_t	dist_mult;		// distance multiplier (attenuation/clipK)
	int		master_vol;		// 0-255 master volume
} channel_t;

typedef struct
{
	int		rate;
	int		width;
	int		channels;
	int		loopstart;
	int		samples;
	int		dataofs;		// chunk starts this many bytes from file start
} wavinfo_t;

void S_Init (void);
void S_Startup (void);
void S_Shutdown (void);
void S_StartSound (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol,  float attenuation);
void S_StartSoundPitched (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol, float attenuation, float pitch, qboolean always);
void S_StaticSound (sfx_t *sfx, vec3_t origin, float vol, float attenuation);
#define	S_LOOPCHANNEL	9			// past any a sound can be sent for
// A looped one a thing makes for as long as this is called: false if it's not to be heard
qboolean S_KeepLooping (int entnum, sfx_t *sfx, vec3_t origin, float fvol, float attenuation);
void S_StopSound (int entnum, int entchannel);
void S_StopAllSounds(qboolean clear);
void S_ClearBuffer (void);
void S_Update (vec3_t origin, vec3_t v_forward, vec3_t v_right, vec3_t v_up);
void S_ExtraUpdate (void);

sfx_t *S_PrecacheSound (char *sample);
void S_TouchSound (char *sample);
void S_ClearPrecache (void);
void S_BeginPrecaching (void);
void S_EndPrecaching (void);
void S_PaintChannels(int endtime);
void S_InitPaintChannels (void);

// picks a channel based on priorities, empty slots, number of channels
channel_t *SND_PickChannel(int entnum, int entchannel);

// spatializes a channel
void SND_Spatialize(channel_t *ch);

// initializes cycling through a DMA buffer and returns information on it
qboolean SNDDMA_Init(void);

// gets the current DMA position
int SNDDMA_GetDMAPos(void);

// shutdown the DMA xfer.
void SNDDMA_Shutdown(void);

// ====================================================================
// User-setable variables
// ====================================================================

// Classic Quake mixes eight sounds from things at once; enhanced, snd_voices
// of them, up to MAX_DYNAMIC_CHANNELS.  The static sounds keep the 116
// channels they always had.
#define	CLASSIC_VOICES			8
#define	MAX_DYNAMIC_CHANNELS	64
#define	MAX_STATIC_CHANNELS		116
#define	MAX_CHANNELS			(NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS + MAX_STATIC_CHANNELS)


extern	channel_t   channels[MAX_CHANNELS];
// 0 to NUM_AMBIENTS-1 = water, etc
// NUM_AMBIENTS to NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS-1 = normal entity sounds
// NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS to total_channels = static sounds

extern	int			total_channels;

extern	cvar_t		snd_voices;
int S_Voices (void);		// the sounds from things mixed at once now

// snd_world.c: what the world does to a sound on its way to the listener
struct model_s;
#define	PAINTBUFFER_SIZE	512
extern	portable_samplepair_t paintbuffer[PAINTBUFFER_SIZE];

void S_World_Init (void);
void S_World_Clear (void);					// every channel's shaping forgotten
void S_World_Start (channel_t *ch, qboolean dry, qboolean placed, float pitch, qboolean always);	// a channel just started
void S_World_Frame (void);					// once a frame, before the channels' spatializing
void S_World_Shape (channel_t *ch);		// after a channel's SND_Spatialize
qboolean S_World_Mixing (void);			// whether S_World_Paint mixes, not id's mixer
qboolean S_World_Separate (void);			// static sounds each mixed apart, not combined
float S_World_Reach (struct model_s *world, vec3_t eye, vec3_t source, float *walls);	// how much of a sound reaches eye (1 all), and how hidden its line is
void S_World_Paint (int count);			// fills paintbuffer from paintedtime on

// snd_rocket.c: each rocket's motor, a sound made here
extern	cvar_t		snd_rockets;
void S_Rockets_Init (void);
void S_Rockets_Frame (void);				// once a frame, before S_World_Frame
sfxcache_t *S_MakeSound (sfx_t *s);		// the data of a sound made here, not read ('#' names)

// snd_music.c: the CD's tracks played from files
void S_FilmStart (int rate);						// a film's sound begins, in stereo at that rate
void S_FilmSamples (const short *samples, int count);	// more of it
void S_FilmStop (void);
portable_samplepair_t *S_Music_Paint (int count);	// the music's next samples, or NULL

//
// Fake dma is a synchronous faking of the DMA progress used for
// isolating performance in the renderer.  The fakedma_updates is
// number of times S_Update() is called per second.
//

extern qboolean 		fakedma;
extern int 			fakedma_updates;
extern int		paintedtime;
extern vec3_t listener_origin;
extern vec3_t listener_forward;
extern vec3_t listener_right;
extern vec3_t listener_up;
extern volatile dma_t *shm;
extern volatile dma_t sn;
extern vec_t sound_nominal_clip_dist;

extern	cvar_t loadas8bit;
extern	cvar_t bgmvolume;
extern	cvar_t volume;

extern qboolean	snd_initialized;

extern int		snd_blocked;

void S_LocalSound (char *s);
sfxcache_t *S_LoadSound (sfx_t *s);

wavinfo_t GetWavinfo (char *name, byte *wav, int wavlength);

void SND_InitScaletable (void);
void SNDDMA_Submit(void);

void S_AmbientOff (void);
void S_AmbientOn (void);

#endif

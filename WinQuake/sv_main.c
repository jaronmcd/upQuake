/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-03,
2026-12-09, 2026-12-13, 2026-12-18, 2026-12-20, 2026-12-27, 2026-12-28,
2026-12-30.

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
// sv_main.c -- server main program

#include "quakedef.h"
#include "q2native.h"
#include "gameplay.h"

server_t		sv;
server_static_t	svs;

char	localmodels[MAX_MODELS][8];			// inline model names for precache

// the protocol a map is played on.  0 chooses: id's, 15, for every map
// within its limits, so its demos play in any Quake; 999 for a map past
// them (BSP2, its world beyond 4096 units, more than 256 models or sounds)
cvar_t	sv_protocol = {"sv_protocol", "0"};

//============================================================================

/*
===============
SV_Init
===============
*/
void SV_Init (void)
{
	int		i;
	extern	cvar_t	sv_maxvelocity;
	extern	cvar_t	sv_gravity;
	extern	cvar_t	sv_nostep;
	extern	cvar_t	sv_friction;
	extern	cvar_t	sv_edgefriction;
	extern cvar_t sv_swimsteer;
	extern cvar_t sv_swimfloat;
	extern	cvar_t	sv_stopspeed;
	extern	cvar_t	sv_maxspeed;
	extern	cvar_t	sv_accelerate;
	extern	cvar_t	sv_idealpitchscale;
	extern	cvar_t	sv_aim;
	extern	cvar_t	sv_liquiddrag;

	Cvar_RegisterVariable (&sv_maxvelocity);
	Cvar_RegisterVariable (&sv_gravity);
	Cvar_RegisterVariable (&sv_friction);
	Cvar_RegisterVariable (&sv_edgefriction);
	Cvar_RegisterVariable (&sv_swimsteer);
	Cvar_RegisterVariable (&sv_swimfloat);
	Cvar_RegisterVariable (&sv_stopspeed);
	Cvar_RegisterVariable (&sv_maxspeed);
	Cvar_RegisterVariable (&sv_accelerate);
	Cvar_RegisterVariable (&sv_idealpitchscale);
	Cvar_RegisterVariable (&sv_aim);
	Cvar_RegisterVariable (&sv_nostep);
	Cvar_RegisterVariable (&sv_liquiddrag);
	Cvar_RegisterVariable (&sv_protocol);

	for (i=0 ; i<MAX_MODELS ; i++)
		sprintf (localmodels[i], "*%i", i);

	SV_BotInit ();
	SV_SpectateInit ();
}

/*
=============================================================================

EVENT MESSAGES

=============================================================================
*/

/*
==================
SV_ClientIsLocal

The client playing on this computer, whose messages go no further than
memory: they may be as large as MAX_DATAGRAM and MAX_MSGLEN.
==================
*/
qboolean SV_ClientIsLocal (client_t *client)
{
	return client->netconnection && !strcmp (client->netconnection->address, "LOCAL");
}

/*
==================
SV_ClientEdictLimit

The entity numbers a client may be sent, one past the highest. On
protocol 15 a client elsewhere holds original Quake's 600 unless it said
it holds more ("maxedicts", before prespawn). The local client is this
engine's.
==================
*/
int SV_ClientEdictLimit (client_t *client)
{
	if (sv.protocol != PROTOCOL_VERSION || client->bot || SV_ClientIsLocal (client))
		return MAX_EDICTS;
	if (client->maxedicts <= PROTOCOL15_MAX_EDICTS)
		return PROTOCOL15_MAX_EDICTS;
	return client->maxedicts < MAX_EDICTS ? client->maxedicts : MAX_EDICTS;
}

void SV_WarnHighEntity (int entity)
{
	Con_DPrintf ("%s: QuakeC sent entity %i, past the %i entities original protocol %i clients hold.\n",
		sv.name, entity, PROTOCOL15_MAX_EDICTS, PROTOCOL_VERSION);
	sv.warned_high_entity = true;
}

/*
==================
SV_DatagramRoom

How much of sv.datagram, the sounds and particles every client is sent,
there's room for: a packet's worth on id's protocol, or while a client is
on another computer.
==================
*/
static int SV_DatagramRoom (void)
{
	int			i;
	client_t	*client;

	if (sv.protocol == PROTOCOL_VERSION)
		return NET_DATAGRAM;
	for (i=0, client = svs.clients ; i<svs.maxclients ; i++, client++)
		if (client->active && !client->bot && !SV_ClientIsLocal (client))
			return NET_DATAGRAM;
	return MAX_DATAGRAM;
}

/*
==================
SV_EntityAlpha

An entity's alpha as it's sent, ENTALPHA_, from the game's alpha field:
0 is the default, opaque.
==================
*/
static int	sv_alphafield = -1;		// its offset in an edict's fields, or -1

int SV_EntityAlpha (edict_t *ent)
{
	float	a;

	if (sv_alphafield < 0)
		return ENTALPHA_DEFAULT;
	a = ((float *)&ent->v)[sv_alphafield];
	if (a == 0)
		return ENTALPHA_DEFAULT;
	if (a < 0)
		a = 0;
	if (a > 1)
		a = 1;
	return (int)(a*254 + 1.5);		// 1 invisible to 255 opaque
}

qboolean SV_EntityNeedsExtendedProtocol (edict_t *ent)
{
	int alpha = SV_EntityAlpha (ent);

	return (alpha != ENTALPHA_DEFAULT && alpha != ENTALPHA_ONE)
		|| (int)ent->v.frame > 255 || (int)ent->v.modelindex > 255;
}

/*
==================
SV_SignonRoom

The signon is in parts that each go as one message: a new part when the
one being written hasn't room for need bytes more, so no message is ever
split between two.
==================
*/
static void SV_SignonStreamRoom (sv_signon_t *stream, int need)
{
	sizebuf_t	*part, *previous = stream->current;
	int			tail = previous && stream->qc_start >= 0 ? previous->cursize - stream->qc_start : 0;
	qboolean	toolarge;

	if (previous && need <= previous->maxsize - previous->cursize)
		return;
	toolarge = need > NET_MSGLEN - 2 - tail;
	if (stream == &sv.rmq_signon && (toolarge || stream->count == MAX_SIGNON_BUFFERS))
	{
		sv.rmq_unfit = true;
		return;
	}
	if (toolarge)
		Host_Error ("QuakeC signon write exceeds one reliable message");
	if (stream->count == MAX_SIGNON_BUFFERS)
		Host_Error ("SV_SignonRoom: the signon is over %i bytes", MAX_SIGNON_BUFFERS*(NET_MSGLEN-2));

	part = Hunk_AllocName (sizeof(sizebuf_t) + NET_MSGLEN, "signon");
	part->data = (byte *)(part + 1);
	part->maxsize = NET_MSGLEN - 2;		// room for the svc_signonnum after the last
	part->cursize = 0;
	stream->parts[stream->count++] = part;
	stream->current = part;
	// WriteByte and WriteCoord can belong to the same command. Move the
	// whole sequence to the next part when its next field won't fit.
	if (tail)
	{
		SZ_Write (part, previous->data + stream->qc_start, tail);
		previous->cursize = stream->qc_start;
	}
	stream->qc_start = previous && stream->qc_start >= 0 ? 0 : -1;
}

static void SV_ReserveSignonRoom (int need, int wide)
{
	SV_SignonStreamRoom (&sv.signon, need);
	if (sv.rmq_signon.current && !sv.rmq_unfit)
		SV_SignonStreamRoom (&sv.rmq_signon, wide);
}

void SV_SignonRoom (int need)
{
	// Native writers emit a complete command of their own.
	SV_SignonEndQC ();
	SV_ReserveSignonRoom (need, need);
}

void SV_SignonQCRoom (int need, int wide)
{
	SV_ReserveSignonRoom (need, wide);
	if (sv.signon.qc_start < 0)
		sv.signon.qc_start = sv.signon.current->cursize;
	if (sv.rmq_signon.current && !sv.rmq_unfit && sv.rmq_signon.qc_start < 0)
		sv.rmq_signon.qc_start = sv.rmq_signon.current->cursize;
}

// The size of the command at data, written with these protocol flags: 0
// while it isn't all there yet, -1 for one that can't be sized (an opcode or
// effect not known here, which no one can vouch any client parses). Known
// raw commands give QuakeC a safe split point even within a single function
// call; the remainder is kept together after one that can't be sized.
static int SV_SignonCommandSize (const byte *data, int available, int flags)
{
	int coord = flags & (PRFL_INT32COORD | PRFL_FLOATCOORD) ? 4 : flags & PRFL_24BITCOORD ? 3 : 2;
	int angle = flags & PRFL_FLOATANGLE ? 4 : flags & PRFL_SHORTANGLE ? 2 : 1;
	int prefix, bits;
	const byte *end;

	switch (data[0])
	{
	case svc_nop:
	case svc_disconnect:
	case svc_bf:
	case svc_killedmonster:
	case svc_foundsecret:
	case svc_intermission:
	case svc_sellscreen:
		return 1;
	case svc_setpause:
	case svc_signonnum:
		return 2;
	case svc_setview:
	case svc_stopsound:
	case svc_updatecolors:
	case svc_cdtrack:
		return 3;
	case svc_updatefrags:
		return 4;
	case svc_version:
	case svc_time:
		return 5;
	case svc_updatestat:
		return 6;
	case svc_fog:
		return 7;
	case svc_setangle:
		return 1 + 3 * angle;
	case svc_particle:
		return 6 + 3 * coord;
	case svc_damage:
		return 3 + 3 * coord;
	case svc_sound:
		if (available < 2)
			return 0;
		bits = data[1];
		return 5 + 3 * coord + !!(bits & SND_VOLUME) + !!(bits & SND_ATTENUATION)
			+ !!(bits & SND_LARGEENTITY) + !!(bits & SND_LARGESOUND);
	case svc_clientdata:	// as CL_ParseClientdata reads it
		{
			unsigned	su;
			int			size;

			if (available < 3)
				return 0;
			su = data[1] | data[2] << 8;
			prefix = 3;
			if (su & SU_EXTEND1)
			{
				if (available <= prefix)
					return 0;
				su |= (unsigned)data[prefix++] << 16;
			}
			if (su & SU_EXTEND2)
			{
				if (available <= prefix)
					return 0;
				su |= (unsigned)data[prefix++] << 24;
			}
			size = prefix + 12;		// items, health, the ammo and the weapon are always sent
			su &= SU_VIEWHEIGHT | SU_IDEALPITCH | SU_PUNCH1 | SU_PUNCH2 | SU_PUNCH3
				| SU_VELOCITY1 | SU_VELOCITY2 | SU_VELOCITY3 | SU_WEAPONFRAME | SU_ARMOR
				| SU_WEAPON | SU_WEAPON2 | SU_ARMOR2 | SU_AMMO2 | SU_SHELLS2 | SU_NAILS2
				| SU_ROCKETS2 | SU_CELLS2 | SU_WEAPONFRAME2 | SU_WEAPONALPHA;
			for ( ; su ; su &= su - 1)
				size++;		// a byte for each of these
			return size;
		}
	case svc_temp_entity:
		if (available < 2)
			return 0;
		switch (data[1])
		{
		case TE_LIGHTNING1:
		case TE_LIGHTNING2:
		case TE_LIGHTNING3:
		case TE_BEAM:
			return 4 + 6 * coord;
		case TE_EXPLOSION2:
			return 4 + 3 * coord;
		case TE_SPIKE:
		case TE_SUPERSPIKE:
		case TE_GUNSHOT:
		case TE_EXPLOSION:
		case TE_TAREXPLOSION:
		case TE_WIZSPIKE:
		case TE_KNIGHTSPIKE:
		case TE_LAVASPLASH:
		case TE_TELEPORT:
#ifdef QUAKE2
		case TE_IMPLOSION:
#endif
			return 2 + 3 * coord;
#ifdef QUAKE2
		case TE_RAILTRAIL:
			return 2 + 6 * coord;
#endif
		default:
			return -1;
		}
	case svc_spawnstaticsound:
		return 4 + 3 * coord;
	case svc_spawnstaticsound2:
		return 5 + 3 * coord;
	case svc_spawnstatic:
		return 5 + 3 * (coord + angle);
	case svc_spawnbaseline:
		return 7 + 3 * (coord + angle);
	case svc_spawnstatic2:
	case svc_spawnbaseline2:
		prefix = data[0] == svc_spawnbaseline2 ? 3 : 1;
		if (available <= prefix)
			return 0;
		bits = data[prefix];
		return prefix + 5 + 3 * (coord + angle) + !!(bits & B_LARGEMODEL)
			+ !!(bits & B_LARGEFRAME) + !!(bits & B_ALPHA);
	case svc_print:
	case svc_centerprint:
	case svc_stufftext:
	case svc_skybox:
	case svc_finale:
	case svc_cutscene:
	case svc_lightstyle:
	case svc_updatename:
		prefix = data[0] == svc_lightstyle || data[0] == svc_updatename ? 2 : 1;
		if (available <= prefix)
			return 0;
		end = memchr (data + prefix, 0, available - prefix);
		return end ? end - data + 1 : 0;
	default:
		return -1;
	}
}

// the protocol an svc_version names, from its long
static int SV_CommandVersion (const byte *data)
{
	return (int)(data[1] | data[2] << 8 | data[3] << 16 | (unsigned)data[4] << 24);
}

// Whether every client of protocol 15 parses the command: svc_cutscene is
// the last of id's, one that can't be sized (-1) can't be vouched for, and
// id's own commands can carry extension bits that add bytes original clients
// don't read: a large entity or sound number, or more client data. Clients
// refuse an svc_version that names a protocol other than the one in use.
static qboolean SV_IdProtocolCommand (const byte *data, int available, int size)
{
	if (data[0] > svc_cutscene || size < 0)
		return false;
	if (data[0] == svc_sound && available >= 2)
		return !(data[1] & (SND_LARGEENTITY | SND_LARGESOUND));
	if (data[0] == svc_clientdata && available >= 3)
		return !((data[1] | data[2] << 8) & SU_EXTEND1);
	if (data[0] == svc_version && available >= 5)
		return SV_CommandVersion (data) == PROTOCOL_VERSION;
	return true;
}

static void SV_NoteSpawnProtocol (const byte *data)
{
	int version = SV_CommandVersion (data);

	if (version != PROTOCOL_VERSION && version != PROTOCOL_FITZQUAKE && version != PROTOCOL_RMQ)
		Host_Error ("%s: QuakeC declares unsupported protocol %i", sv.name, version);
	if (!sv.rmq_signon.current && version != sv.protocol)
		Host_Error ("%s: QuakeC declares protocol %i while the server uses protocol %i", sv.name, version, sv.protocol);
	if (sv.spawn_protocol && sv.spawn_protocol != version)
		Host_Error ("%s: QuakeC declares both protocol %i and %i", sv.name, sv.spawn_protocol, version);
	sv.spawn_protocol = version;
}

// whether every command in the message is one protocol 15's clients parse
static qboolean SV_MessageFitsIdProtocol (sizebuf_t *msg)
{
	int		at, size;

	for (at=0 ; at < msg->cursize ; at += size)
	{
		size = SV_SignonCommandSize (msg->data + at, msg->cursize - at, sv.protocolflags);
		if (!SV_IdProtocolCommand (msg->data + at, msg->cursize - at, size) || !size || size > msg->cursize - at)
			return false;	// or cut short, which can't be vouched for either
	}
	return true;
}

// QuakeC can require protocol 15 even when the compact stream contains
// extensions. Keep commands original clients can read and draw alpha-only
// statics opaque, as the native writer does on a forced protocol 15 server.
static void SV_KeepIdCommands (sizebuf_t *msg)
{
	byte	*data, *out;
	int		at, size, written = 0;

	if (!msg || msg->overflowed)
		return;
	for (at=0 ; at < msg->cursize ; at += size)
	{
		data = msg->data + at;
		size = SV_SignonCommandSize (data, msg->cursize - at, 0);
		if (size <= 0 || size > msg->cursize - at)
			break;
		out = msg->data + written;
		if (SV_IdProtocolCommand (data, size, size))
		{
			memmove (out, data, size);
			written += size;
		}
		else if (data[0] == svc_spawnstatic2 && data[1] == B_ALPHA)
		{
			memmove (out + 1, data + 2, size - 3);
			out[0] = svc_spawnstatic;
			written += size - 2;
		}
	}
	msg->cursize = written;
}

static void SV_SignonStreamQCWritten (sv_signon_t *stream, int flags)
{
	const byte *data;
	int available, size;

	while (stream->qc_start >= 0 && stream->qc_start < stream->current->cursize)
	{
		data = stream->current->data + stream->qc_start;
		available = stream->current->cursize - stream->qc_start;
		size = SV_SignonCommandSize (data, available, flags);
		if (stream == &sv.signon && sv.protocol == PROTOCOL_VERSION && !SV_IdProtocolCommand (data, available, size))
			sv.signon_needs_rmq = true;		// not every client parses it (SV_FitsIdProtocol)
		if (size <= 0 || size > available)
			return;
		if (data[0] == svc_version && stream == &sv.signon && sv.spawning)
			SV_NoteSpawnProtocol (data);
		if (data[0] == svc_spawnstatic || data[0] == svc_spawnstatic2)
			stream->num_statics++;
		stream->commands++;
		stream->qc_start += size;
	}
	stream->qc_start = -1;
}

void SV_SignonQCWritten (void)
{
	SV_SignonStreamQCWritten (&sv.signon, sv.protocolflags);
	if (!sv.rmq_signon.current || sv.rmq_unfit)
		return;
	SV_SignonStreamQCWritten (&sv.rmq_signon, SV_RMQ_FLAGS);
	// The same write ends a command in both, unless QuakeC wrote one of its
	// coordinates or angles as plain bytes, which keep protocol 15's width.
	if (sv.rmq_signon.commands != sv.signon.commands)
		sv.rmq_unfit = true;
}

void SV_SignonEndQC (void)
{
	sv.signon.qc_start = sv.rmq_signon.qc_start = -1;
}

typedef struct sv_spawn_field_s
{
	struct sv_spawn_field_s	*next;
	sizebuf_t	*msg;
	int			offset, oldsize, size;
	byte		data[4];
} sv_spawn_field_t;

static sv_spawn_field_t *spawn_fields;

sizebuf_t *SV_ClientQCDest (int clientnum, size_t size)
{
	sizebuf_t	*msg;

	if (!sv.spawning)
		return &svs.clients[clientnum].message;
	msg = sv.spawn_messages[clientnum];
	if (!msg)
	{
		msg = Hunk_AllocName (sizeof(*msg) + MAX_MSGLEN, "spawn message");
		msg->data = (byte *)(msg + 1);
		msg->maxsize = MAX_MSGLEN;
		sv.spawn_messages[clientnum] = msg;
	}
	if (msg->overflowed || size > (size_t)(msg->maxsize - msg->cursize))
	{
		msg->overflowed = true;
		return NULL;
	}
	return msg;
}

void SV_WriteQCProtocolFloat (sizebuf_t *msg, void (*write)(sizebuf_t *, float, int), float value)
{
	sv_spawn_field_t *field;
	sizebuf_t alternate = {0};
	int		offset = msg->cursize;

	write (msg, value, sv.protocolflags);
	if (msg == sv.signon.current)
	{
		if (sv.rmq_signon.current && !sv.rmq_unfit)
			write (sv.rmq_signon.current, value, SV_RMQ_FLAGS);
		SV_SignonQCWritten ();
		return;
	}
	if (!sv.rmq_signon.current || msg == &sv.datagram)
		return;	// the first server frame clears the unreliable datagram

	// Reliable messages mix typed QuakeC fields with ordinary bytes.
	// Save the field's alternate encoding until the protocol is known.
	field = Hunk_AllocName (sizeof(*field), "spawn field");
	field->next = spawn_fields;
	spawn_fields = field;
	field->msg = msg;
	field->offset = offset;
	field->oldsize = msg->cursize - offset;
	alternate.data = field->data;
	alternate.maxsize = sizeof(field->data);
	write (&alternate, value, SV_RMQ_FLAGS);
	field->size = alternate.cursize;
}

static void SV_ExpandSpawnMessage (sizebuf_t *msg)
{
	const sv_spawn_field_t	*field;
	int		length, src, dst;

	if (!msg || msg->overflowed)
		return;
	src = dst = msg->cursize;
	for (field=spawn_fields ; field ; field=field->next)
		if (field->msg == msg)
			dst += field->size - field->oldsize;
	if (dst == src)
		return;
	if (dst > msg->maxsize)
	{
		if (msg == &sv.reliable_datagram)
			Host_Error ("Spawn broadcast is too large for protocol %i", PROTOCOL_RMQ);
		msg->overflowed = true;
		return;
	}
	msg->cursize = dst;
	for (field=spawn_fields ; field ; field=field->next)
	{
		if (field->msg != msg)
			continue;
		length = src - field->offset - field->oldsize;
		dst -= length;
		memmove (msg->data + dst, msg->data + field->offset + field->oldsize, length);
		dst -= field->size;
		memcpy (msg->data + dst, field->data, field->size);
		src = field->offset;
	}
}

// Check the version in a spawn message and whether its coordinates and
// angles can widen. The fields are taken in the order QuakeC wrote them.
static qboolean SV_CheckSpawnMessage (sizebuf_t *msg, const sv_spawn_field_t *field)
{
	int		at, size, grown;
	qboolean	widen = true;

	if (!msg || msg->overflowed)
		return true;
	for (at=0 ; at < msg->cursize ; at += size)
	{
		size = SV_SignonCommandSize (msg->data + at, msg->cursize - at, sv.protocolflags);
		if (size <= 0 || size > msg->cursize - at)
			break;	// the rest can't be told apart
		if (msg->data[at] == svc_version)
			SV_NoteSpawnProtocol (msg->data + at);
		if (!sv.rmq_signon.current)
			continue;
		for (grown=0 ; field && (field->msg != msg || field->offset < at + size) ; field=field->next)
			if (field->msg == msg)
				grown += field->size - field->oldsize;
		// a command's leading bytes, all its size depends on, don't widen
		if (SV_SignonCommandSize (msg->data + at, size, SV_RMQ_FLAGS) != size + grown)
			widen = false;
	}
	return widen;
}

static sv_spawn_field_t *SV_ReverseSpawnFields (sv_spawn_field_t *field)
{
	sv_spawn_field_t	*reversed = NULL, *next;

	for ( ; field ; field=next)
	{
		next = field->next;
		field->next = reversed;
		reversed = field;
	}
	return reversed;
}

static qboolean SV_CheckSpawnMessages (void)
{
	qboolean	widen;
	int			i;

	spawn_fields = SV_ReverseSpawnFields (spawn_fields);	// as written
	widen = SV_CheckSpawnMessage (&sv.reliable_datagram, spawn_fields);
	for (i=0 ; i<svs.maxclients ; i++)
		if (!SV_CheckSpawnMessage (sv.spawn_messages[i], spawn_fields))
			widen = false;
	spawn_fields = SV_ReverseSpawnFields (spawn_fields);	// as SV_ExpandSpawnMessage takes them
	return widen;
}

/*  
==================
SV_StartParticle

Make sure the event gets sent to all clients
==================
*/
void SV_StartParticle (vec3_t org, vec3_t dir, int color, int count)
{
	int		i, v;

	if (sv.datagram.cursize > SV_DatagramRoom()-16)
		return;	
	MSG_WriteByte (&sv.datagram, svc_particle);
	MSG_WriteCoord (&sv.datagram, org[0], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[1], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[2], sv.protocolflags);
	for (i=0 ; i<3 ; i++)
	{
		v = dir[i]*16;
		if (v > 127)
			v = 127;
		else if (v < -128)
			v = -128;
		MSG_WriteChar (&sv.datagram, v);
	}
	MSG_WriteByte (&sv.datagram, count);
	MSG_WriteByte (&sv.datagram, color);
}           

/*  
==================
SV_StartSound

Each entity can have eight independant sound sources, like voice,
weapon, feet, etc.

Channel 0 is an auto-allocate channel, the others override anything
allready running on that entity/channel pair.

An attenuation of 0 will play full volume everywhere in the level.
Larger attenuations will drop off.  (max 4 attenuation)

==================
*/  
void SV_StartSound (edict_t *entity, int channel, char *sample, int volume,
    float attenuation)
{       
    int         sound_num;
    int field_mask;
    int			i;
	int			ent, start, index;
	
	if (volume < 0 || volume > 255)
		Sys_Error ("SV_StartSound: volume = %i", volume);

	if (attenuation < 0 || attenuation > 4)
		Sys_Error ("SV_StartSound: attenuation = %f", attenuation);

	if (channel < 0 || channel > 7)
		Sys_Error ("SV_StartSound: channel = %i", channel);

// find precache number for sound
    for (sound_num=1 ; sound_num<MAX_SOUNDS
        && sv.sound_precache[sound_num] ; sound_num++)
        if (!strcmp(sample, sv.sound_precache[sound_num]))
            break;

    if ( sound_num == MAX_SOUNDS || !sv.sound_precache[sound_num] )
    {
        Con_Printf ("SV_StartSound: %s not precacheed\n", sample);
        return;
    }

	ent = NUM_FOR_EDICT(entity);

// the bots hear it, whether or not the datagram has room for it
	if (ent >= 1 && ent <= svs.maxclients)
	{
		vec3_t	org;

		for (i=0 ; i<3 ; i++)
			org[i] = entity->v.origin[i]+0.5*(entity->v.mins[i]+entity->v.maxs[i]);
		Bot_HeardSound (ent, SV_Q3HeardAs (SV_Q2HeardAs (sample)), volume / 255.0f, attenuation, org);
	}

	if (sv.datagram.cursize > SV_DatagramRoom()-24)
		return;
	if (sv.protocol == PROTOCOL_VERSION && ent >= PROTOCOL15_MAX_EDICTS
		&& sv.num_large_edict_sounds == MAX_LARGE_EDICT_SOUNDS)
		return;		// it couldn't be kept from the clients that can't take it

	field_mask = 0;
	if (volume != DEFAULT_SOUND_PACKET_VOLUME)
		field_mask |= SND_VOLUME;
	if (attenuation != DEFAULT_SOUND_PACKET_ATTENUATION)
		field_mask |= SND_ATTENUATION;
	if (ent >= 8192 || sound_num >= 256)
	{
		if (sv.protocol == PROTOCOL_VERSION)
			return;		// more than id's protocol can say
		if (ent >= 8192)
			field_mask |= SND_LARGEENTITY;
		if (sound_num >= 256)
			field_mask |= SND_LARGESOUND;
	}

	start = sv.datagram.cursize;
	MSG_WriteByte (&sv.datagram, svc_sound);
	MSG_WriteByte (&sv.datagram, field_mask);
	if (field_mask & SND_VOLUME)
		MSG_WriteByte (&sv.datagram, volume);
	if (field_mask & SND_ATTENUATION)
		MSG_WriteByte (&sv.datagram, attenuation*64);
	if (field_mask & SND_LARGEENTITY)
	{
		MSG_WriteShort (&sv.datagram, ent);
		MSG_WriteByte (&sv.datagram, channel);
	}
	else
		MSG_WriteShort (&sv.datagram, (ent<<3) | channel);
	if (field_mask & SND_LARGESOUND)
		MSG_WriteShort (&sv.datagram, sound_num);
	else
		MSG_WriteByte (&sv.datagram, sound_num);
	for (i=0 ; i<3 ; i++)
		MSG_WriteCoord (&sv.datagram, entity->v.origin[i]+0.5*(entity->v.mins[i]+entity->v.maxs[i]), sv.protocolflags);

	// Noted, to be left out for the clients that hold fewer entities
	// (SV_WriteDatagramEvents).
	if (sv.protocol == PROTOCOL_VERSION && ent >= PROTOCOL15_MAX_EDICTS)
	{
		index = sv.num_large_edict_sounds++;
		sv.large_edict_sounds[index].start = start;
		sv.large_edict_sounds[index].end = sv.datagram.cursize;
		sv.large_edict_sounds[index].ent = ent;
	}
}           

/*
==============================================================================

CLIENT SPAWNING

==============================================================================
*/

/*
================
SV_WriteServerinfo

What SV_SendServerinfo sends, into msg, for a client whose entity is
viewentity: a bot's recorded demo starts with it too.
================
*/
void SV_WriteServerinfo (sizebuf_t *msg, int viewentity)
{
	char			**s;
	char			message[2048];

	MSG_WriteByte (msg, svc_print);
	sprintf (message, "%c\nVERSION %4.2f SERVER (%i CRC)", 2, VERSION, pr_crc);
	MSG_WriteString (msg,message);
	if (svs.maxclients > 1)
	{	// it's the server's to choose, whatever a client's own says
		MSG_WriteByte (msg, svc_print);
		MSG_WriteString (msg, va ("\nThe server plays %s gameplay\n", Gameplay_Title (sv_gameplay)));
		if (sv_mixedgameplay)
		{
			MSG_WriteByte (msg, svc_print);
			MSG_WriteString (msg, "The bots play games of their own\n");
		}
	}

	MSG_WriteByte (msg, svc_serverinfo);
	MSG_WriteLong (msg, sv.protocol);
	if (sv.protocol == PROTOCOL_RMQ)
		MSG_WriteLong (msg, sv.protocolflags);
	MSG_WriteByte (msg, svs.maxclients);

	if (!coop.value && deathmatch.value)
		MSG_WriteByte (msg, GAME_DEATHMATCH);
	else
		MSG_WriteByte (msg, GAME_COOP);

	sprintf (message, "%s", PR_GetString(sv.edicts->v.message));

	MSG_WriteString (msg,message);

	for (s = sv.model_precache+1 ; *s ; s++)
		MSG_WriteString (msg, *s);
	MSG_WriteByte (msg, 0);

	for (s = sv.sound_precache+1 ; *s ; s++)
		MSG_WriteString (msg, *s);
	MSG_WriteByte (msg, 0);

// send music
	MSG_WriteByte (msg, svc_cdtrack);
	MSG_WriteByte (msg, sv.edicts->v.sounds);
	MSG_WriteByte (msg, sv.edicts->v.sounds);

// set view	
	MSG_WriteByte (msg, svc_setview);
	MSG_WriteShort (msg, viewentity);

	MSG_WriteByte (msg, svc_signonnum);
	MSG_WriteByte (msg, 1);
}

/*
================
SV_SendServerinfo

Sends the first message from the server to a connected client.
This will be sent on the initial connection and upon each server load.
================
*/
void SV_SendServerinfo (client_t *client)
{
	int		room;
	int		clientnum = client - svs.clients;
	sizebuf_t	*spawn = sv.spawn_messages[clientnum];

	// id's protocol is for any Quake, which takes no larger a message
	room = MAX_MSGLEN;
	if (sv.protocol == PROTOCOL_VERSION && !SV_ClientIsLocal (client))
		room = NET_MSGLEN;
	if (client->message.cursize <= room)
		client->message.maxsize = room;

	client->specsent = client->specsenteyes = 0;		// the client's stats start again
	client->signon_separate = false;
	SV_WriteServerinfo (&client->message, NUM_FOR_EDICT(client->edict));
	if (spawn)
	{
		if (spawn->overflowed || spawn->cursize > client->message.maxsize - client->message.cursize)
			client->message.overflowed = true;
		else
			SZ_Write (&client->message, spawn->data, spawn->cursize);
		sv.spawn_messages[clientnum] = NULL;
	}

	client->sendsignon = true;
	client->spawned = false;		// need prespawn, spawn, etc
}

/*
================
SV_ConnectClient

Initializes a client_t for a new net connection.  This will only be called
once for a player each game, not once for each level change.
================
*/
void SV_ConnectClient (int clientnum)
{
	edict_t			*ent;
	client_t		*client;
	int				edictnum;
	struct qsocket_s *netconnection;
	int				i;
	float			spawn_parms[NUM_SPAWN_PARMS];

	client = svs.clients + clientnum;

	Con_DPrintf ("Client %s connected\n", client->netconnection->address);

	edictnum = clientnum+1;

	ent = EDICT_NUM(edictnum);
	
// set up the client_t
	netconnection = client->netconnection;
	
	if (sv.loadgame)
		memcpy (spawn_parms, client->spawn_parms, sizeof(spawn_parms));
	memset (client, 0, sizeof(*client));
	client->netconnection = netconnection;

	SV_Q2Connected (clientnum);
	SV_Q3Connected (clientnum);
	strcpy (client->name, "unconnected");
	client->active = true;
	client->spawned = false;
	client->edict = ent;
	client->message.data = client->msgbuf;
	client->message.maxsize = sizeof(client->msgbuf);
	client->message.allowoverflow = true;		// we can catch it

#ifdef IDGODS
	client->privileged = IsID(&client->netconnection->addr);
#else	
	client->privileged = false;				
#endif

	if (sv.loadgame)
		memcpy (client->spawn_parms, spawn_parms, sizeof(spawn_parms));
	else
	{
	// call the progs to get default spawn parms for the new client
		PR_ExecuteProgram (pr_global_struct->SetNewParms);
		for (i=0 ; i<NUM_SPAWN_PARMS ; i++)
			client->spawn_parms[i] = (&pr_global_struct->parm1)[i];
	}

	SV_SendServerinfo (client);
}


/*
===================
SV_CheckForNewClients

===================
*/
void SV_CheckForNewClients (void)
{
	struct qsocket_s	*ret;
	int				i;
		
//
// check for new connections
//
	while (1)
	{
		ret = NET_CheckNewConnections ();
		if (!ret)
			break;

	// 
	// init a new client structure
	//	
		for (i=0 ; i<svs.maxclients ; i++)
			if (!svs.clients[i].active && !Bot_ReservesSlot (i+1))
				break;
		if (i == svs.maxclients)
		{	// the places left are kept for bots still waiting to join
			Con_Printf ("No place for a new player\n");
			NET_Close (ret);
			continue;
		}
		
		svs.clients[i].netconnection = ret;
		SV_ConnectClient (i);	
	
		net_activeconnections++;
	}
}



/*
===============================================================================

FRAME UPDATES

===============================================================================
*/

/*
==================
SV_ClearDatagram

==================
*/
void SV_ClearDatagram (void)
{
	SZ_Clear (&sv.datagram);
	sv.num_large_edict_sounds = 0;
}

/*
=============================================================================

The PVS must include a small area around the client to allow head bobbing
or other small motion on the client side.  Otherwise, a bob might cause an
entity that should be visible to not show up, especially when the bob
crosses a waterline.

=============================================================================
*/

int		fatbytes;
byte	fatpvs[MAX_MAP_LEAFS/8];

void SV_AddToFatPVS (vec3_t org, mnode_t *node)
{
	int		i;
	byte	*pvs;
	mplane_t	*plane;
	float	d;

	while (1)
	{
	// if this is a leaf, accumulate the pvs bits
		if (node->contents < 0)
		{
			if (node->contents != CONTENTS_SOLID)
			{
				pvs = Mod_LeafPVS ( (mleaf_t *)node, sv.worldmodel);
				for (i=0 ; i<fatbytes ; i++)
					fatpvs[i] |= pvs[i];
			}
			return;
		}
	
		plane = node->plane;
		d = DotProduct (org, plane->normal) - plane->dist;
		if (d > 8)
			node = node->children[0];
		else if (d < -8)
			node = node->children[1];
		else
		{	// go down both
			SV_AddToFatPVS (org, node->children[0]);
			node = node->children[1];
		}
	}
}

/*
=============
SV_FatPVS

Calculates a PVS that is the inclusive or of all leafs within 8 pixels of the
given point.
=============
*/
byte *SV_FatPVS (vec3_t org)
{
	fatbytes = (sv.worldmodel->numleafs+31)>>3;
	Q_memset (fatpvs, 0, fatbytes);
	SV_AddToFatPVS (org, sv.worldmodel->nodes);
#ifdef GLQUAKE
	// the GL client sees through liquids (gl_liquid.c), so what's across
	// them is sent too, and what Quake III's portals show
	Mod_AddLiquidPVS (sv.worldmodel, fatpvs);
	Mod_AddPortalPVS (sv.worldmodel, fatpvs);
#endif
	return fatpvs;
}

//=============================================================================


static qboolean SV_EntityHasModel (edict_t *ent)
{
	return ent->v.modelindex && *PR_GetString (ent->v.model);
}

static qboolean SV_EntityVisibleToClient (edict_t *ent, edict_t *clent, const byte *pvs)
{
	int i;

#ifdef QUAKE2
	// don't send if flagged for NODRAW and there are no lighting effects
	if (ent->v.effects == EF_NODRAW)
		return false;
#endif

// ignore if not touching a PV leaf
	if (ent != clent)	// clent is ALLWAYS sent
	{
// ignore ents without visible models
		if (!SV_EntityHasModel (ent))
			return false;

		if (pvs && ent->num_leafs <= MAX_ENT_LEAFS)
		{
			for (i=0 ; i < ent->num_leafs ; i++)
				if (pvs[ent->leafnums[i] >> 3] & (1 << (ent->leafnums[i]&7) ))
					break;

			if (i == ent->num_leafs)
				return false;		// not visible
		}
	}
	return true;
}

static qboolean SV_WriteEntityUpdate (edict_t *ent, int e, qboolean own, sizebuf_t *msg)
{
	int i, bits, alpha;
	int frame = ent->v.frame, model = ent->v.modelindex;
	float miss;

	// Two flag bytes, a short entity index, five byte fields and
	// three coordinate/angle pairs can take 18 bytes on protocol 15.
	if (msg->maxsize - msg->cursize < (sv.protocol == PROTOCOL_VERSION ? 18 : 32))
	{
		Con_Printf ("packet overflow\n");
		return false;
	}

	if (!SV_Q2Shown (ent, &model, &frame))
		SV_Q3Shown (ent, &model, &frame);

// send an update
	bits = 0;

	for (i=0 ; i<3 ; i++)
	{
		miss = ent->v.origin[i] - ent->baseline.origin[i];
		if ( miss < -0.1 || miss > 0.1 )
			bits |= U_ORIGIN1<<i;
	}

	if ( ent->v.angles[0] != ent->baseline.angles[0] )
		bits |= U_ANGLE1;

	if ( ent->v.angles[1] != ent->baseline.angles[1] )
		bits |= U_ANGLE2;

	if ( ent->v.angles[2] != ent->baseline.angles[2] )
		bits |= U_ANGLE3;

	if (ent->v.movetype == MOVETYPE_STEP)
		bits |= U_NOLERP;	// don't mess up the step animation

	if (ent->baseline.colormap != ent->v.colormap)
		bits |= U_COLORMAP;

	if (ent->baseline.skin != ent->v.skin)
		bits |= U_SKIN;

	if (sv.protocol == PROTOCOL_VERSION && (frame < 0 || frame > 255))
		frame = 0;
	if (ent->baseline.frame != frame)
		bits |= U_FRAME;

	if (ent->baseline.effects != ent->v.effects)
		bits |= U_EFFECTS;

	if (ent->baseline.modelindex != model)
		bits |= U_MODEL;

	if (sv.protocol == PROTOCOL_VERSION)
	{
		if (model & 0xff00)
			return true;	// more than id's protocol can say
		if (developer.value && !sv.warned_id_entity_fields && SV_EntityNeedsExtendedProtocol (ent))
		{
			Con_DPrintf ("%s: protocol %i cannot send extended entity fields (entity %i). Use sv_protocol %i.\n",
				sv.name, PROTOCOL_VERSION, e, PROTOCOL_RMQ);
			sv.warned_id_entity_fields = true;
		}
	}
	else
	{
		alpha = SV_EntityAlpha (ent);
		if (alpha == ENTALPHA_ZERO && !ent->v.effects && !own)
			return true;	// unseen
		if (ent->baseline.alpha != alpha)
			bits |= U_ALPHA;
		if ((bits & U_FRAME) && (frame & 0xff00))
			bits |= U_FRAME2;
		if ((bits & U_MODEL) && (model & 0xff00))
			bits |= U_MODEL2;
		if (bits >= 65536)
			bits |= U_EXTEND1;
		if (bits >= 16777216)
			bits |= U_EXTEND2;
	}

	if (e >= 256)
		bits |= U_LONGENTITY;

	if (bits >= 256)
		bits |= U_MOREBITS;

//
// write the message
//
	MSG_WriteByte (msg,bits | U_SIGNAL);

	if (bits & U_MOREBITS)
		MSG_WriteByte (msg, bits>>8);
	if (bits & U_EXTEND1)
		MSG_WriteByte (msg, bits>>16);
	if (bits & U_EXTEND2)
		MSG_WriteByte (msg, bits>>24);
	if (bits & U_LONGENTITY)
		MSG_WriteShort (msg,e);
	else
		MSG_WriteByte (msg,e);

	if (bits & U_MODEL)
		MSG_WriteByte (msg,	model);
	if (bits & U_FRAME)
		MSG_WriteByte (msg, frame);
	if (bits & U_COLORMAP)
		MSG_WriteByte (msg, ent->v.colormap);
	if (bits & U_SKIN)
		MSG_WriteByte (msg, ent->v.skin);
	if (bits & U_EFFECTS)
		MSG_WriteByte (msg, ent->v.effects);
	if (bits & U_ORIGIN1)
		MSG_WriteCoord (msg, ent->v.origin[0], sv.protocolflags);
	if (bits & U_ANGLE1)
		MSG_WriteAngle(msg, ent->v.angles[0], sv.protocolflags);
	if (bits & U_ORIGIN2)
		MSG_WriteCoord (msg, ent->v.origin[1], sv.protocolflags);
	if (bits & U_ANGLE2)
		MSG_WriteAngle(msg, ent->v.angles[1], sv.protocolflags);
	if (bits & U_ORIGIN3)
		MSG_WriteCoord (msg, ent->v.origin[2], sv.protocolflags);
	if (bits & U_ANGLE3)
		MSG_WriteAngle(msg, ent->v.angles[2], sv.protocolflags);

	if (bits & U_ALPHA)
		MSG_WriteByte (msg, alpha);
	if (bits & U_FRAME2)
		MSG_WriteByte (msg, frame >> 8);
	if (bits & U_MODEL2)
		MSG_WriteByte (msg, model >> 8);
	return true;
}

typedef struct
{
	int		entnum;
	int		priority;
	float	distance;
} sv_visible_entity_t;

static int SV_CompareEntityUpdates (const void *a, const void *b)
{
	const sv_visible_entity_t *ea = a, *eb = b;

	if (ea->priority != eb->priority)
		return eb->priority - ea->priority;
	if (ea->distance < eb->distance)
		return -1;
	if (ea->distance > eb->distance)
		return 1;
	return ea->entnum - eb->entnum;
}

// A solid leaf has no visibility set. Keep nearby entities in the
// snapshot for cameras that can leave the map without sending the
// entire level. Brush origins can be far from their linked bounds.
#define SV_OUTSIDE_RADIUS 1024

static float SV_EntityDistanceSquared (edict_t *ent, vec3_t org)
{
	vec3_t delta;
	int i;

	for (i=0 ; i<3 ; i++)
		delta[i] = fmaxf (0, fmaxf (ent->v.absmin[i] - org[i], org[i] - ent->v.absmax[i]));
	return DotProduct (delta, delta);
}

/*
=============
SV_WriteEntitiesToClient

The entities the client sees, numbered below limit (SV_ClientEdictLimit).
Free spectators also get player updates from outside their PVS.
=============
*/
void SV_WriteEntitiesToClient (client_t *client, sizebuf_t *msg, int limit)
{
	static sv_visible_entity_t visible[MAX_EDICTS];
	edict_t	*ent, *clent = client->edict;
	byte	*pvs;
	vec3_t	org;
	int		e, count = 0;
	qboolean limited = msg->maxsize == NET_DATAGRAM;
	qboolean nearest = sv.protocol != PROTOCOL_VERSION && limited;
	qboolean freecam = client->spectate == SPECTATE_FREE;
	qboolean ownfirst = limited || freecam;
	qboolean outside;

	VectorAdd (clent->v.origin, clent->v.view_ofs, org);
	pvs = SV_FatPVS (org);
	outside = (freecam || (!client->spectate && clent->v.movetype == MOVETYPE_NOCLIP))
		&& Mod_PointInLeaf (org, sv.worldmodel)->contents == CONTENTS_SOLID;

	if (ownfirst && !SV_WriteEntityUpdate (clent, NUM_FOR_EDICT(clent), true, msg))
		return;
	if (limit > sv.num_edicts)
		limit = sv.num_edicts;	// SV_ClientEdictLimit's
	for (e=1, ent=NEXT_EDICT(sv.edicts) ; e<limit ; e++, ent=NEXT_EDICT(ent))
	{
		qboolean player = false;
		float distance = 0;

		if (freecam && e <= svs.maxclients)
		{
			client_t *other = &svs.clients[e-1];
			player = other->active && other->spawned && !other->spectate;
		}
		if (ownfirst && ent == clent)
			continue;
		// Keep the regular PVS where it overlaps the wall, and the
		// spectator's player updates regardless of distance.
		if (outside)
			distance = SV_EntityDistanceSquared (ent, org);
		if (!SV_EntityVisibleToClient (ent, clent,
			player || (outside && distance <= SV_OUTSIDE_RADIUS * SV_OUTSIDE_RADIUS) ? NULL : pvs))
			continue;
		if (!limited || player)
		{
			if (!SV_WriteEntityUpdate (ent, e, ent == clent, msg))
				return;
			continue;
		}

		// Keep moving solids in the packet even behind many nearer pickups.
		// Include waypoint waits so a train doesn't disappear as it reverses.
		// Players and incoming projectiles still take precedence.
		if (e <= svs.maxclients || ent->v.movetype == MOVETYPE_FLYMISSILE
			|| ent->v.movetype == MOVETYPE_BOUNCE)
			visible[count].priority = 2;
		else if (ent->v.movetype == MOVETYPE_PUSH && ent->v.solid == SOLID_BSP
			&& (outside || ent->v.nextthink > 0 || !VectorCompare (ent->v.velocity, vec3_origin)))
			visible[count].priority = 1;
		else
			visible[count].priority = 0;

		// Preserve protocol 15's normal entity order inside the map.
		if (nearest && !outside)
			distance = SV_EntityDistanceSquared (ent, org);
		visible[count].distance = distance;
		visible[count++].entnum = e;
	}

	if (count && (nearest || count * 18 > msg->maxsize - msg->cursize))
		qsort (visible, count, sizeof(visible[0]), SV_CompareEntityUpdates);
	for (e=0 ; e<count ; e++)
		if (!SV_WriteEntityUpdate (EDICT_NUM(visible[e].entnum), visible[e].entnum, false, msg))
			return;
}

/*
=============
SV_CleanupEnts

=============
*/
void SV_CleanupEnts (void)
{
	int		e;
	edict_t	*ent;
	
	ent = NEXT_EDICT(sv.edicts);
	for (e=1 ; e<sv.num_edicts ; e++, ent = NEXT_EDICT(ent))
	{
		if (e <= svs.maxclients && ((int)ent->v.effects & EF_MUZZLEFLASH) && !ent->free)
			Bot_MuzzleFlash (e);	// the bots see a shot for a moment longer than the flash lasts
		ent->v.effects = (int)ent->v.effects & ~EF_MUZZLEFLASH;
	}

}

/*
==================
SV_WriteClientdataToMessage

==================
*/
void SV_WriteClientdataToMessage (edict_t *ent, sizebuf_t *msg)
{
	int		i;
	edict_t	*other;

//
// send a damage message
//
	if (ent->v.dmg_take || ent->v.dmg_save)
	{
		other = PROG_TO_EDICT(ent->v.dmg_inflictor);
		MSG_WriteByte (msg, svc_damage);
		MSG_WriteByte (msg, ent->v.dmg_save);
		MSG_WriteByte (msg, ent->v.dmg_take);
		for (i=0 ; i<3 ; i++)
			MSG_WriteCoord (msg, other->v.origin[i] + 0.5*(other->v.mins[i] + other->v.maxs[i]), sv.protocolflags);
	
		ent->v.dmg_take = 0;
		ent->v.dmg_save = 0;
	}

//
// send the current viewpos offset from the view entity
//
	SV_SetIdealPitch ();		// how much to look up / down ideally

// a fixangle might get lost in a dropped packet.  Oh well.
	if ( ent->v.fixangle )
	{
		MSG_WriteByte (msg, svc_setangle);
		for (i=0 ; i < 3 ; i++)
			MSG_WriteAngle (msg, ent->v.angles[i], sv.protocolflags);
		ent->v.fixangle = 0;
	}

	SV_WriteClientdataBody (ent, msg);
}

/*
==================
SV_WriteClientdataBody

The view's state: its height, kick, speed, items, weapon, health and
ammo.  Read-only, so a spectator can be sent another player's
(sv_spectate.c) without taking anything from them.
==================
*/
void SV_WriteClientdataBody (edict_t *ent, sizebuf_t *msg)
{
	int		bits;
	int		i;
	int		items;
	int		weaponmodel;
	string_t model = ent->v.weaponmodel;
	float weaponframe = ent->v.weaponframe;
#ifndef QUAKE2
	eval_t	*val;
#endif

	SV_LootView (ent, &model, &weaponframe);
	bits = 0;
	
	if (ent->v.view_ofs[2] != DEFAULT_VIEWHEIGHT)
		bits |= SU_VIEWHEIGHT;
		
	if (ent->v.idealpitch)
		bits |= SU_IDEALPITCH;

// stuff the sigil bits into the high bits of items for sbar, or else
// mix in items2
#ifdef QUAKE2
	items = (int)ent->v.items | ((int)ent->v.items2 << 23);
#else
	val = GetEdictFieldValue(ent, "items2");

	if (val)
		items = (int)ent->v.items | ((int)val->_float << 23);
	else
		items = (int)ent->v.items | ((int)pr_global_struct->serverflags << 28);
#endif

	bits |= SU_ITEMS;
	
	if ( (int)ent->v.flags & FL_ONGROUND)
		bits |= SU_ONGROUND;
	
	if ( ent->v.waterlevel >= 2)
		bits |= SU_INWATER;
	
	for (i=0 ; i<3 ; i++)
	{
		if (ent->v.punchangle[i])
			bits |= (SU_PUNCH1<<i);
		if (ent->v.velocity[i])
			bits |= (SU_VELOCITY1<<i);
	}
	
	if (weaponframe)
		bits |= SU_WEAPONFRAME;

	if (ent->v.armorvalue)
		bits |= SU_ARMOR;

//	if (ent->v.weapon)
		bits |= SU_WEAPON;

	weaponmodel = SV_ModelIndex(PR_GetString(model));
	if (sv.protocol != PROTOCOL_VERSION)
	{	// the high bytes of what's sent as bytes
		if (weaponmodel & 0xff00)
			bits |= SU_WEAPON2;
		if ((int)ent->v.armorvalue & 0xff00)
			bits |= SU_ARMOR2;
		if ((int)ent->v.currentammo & 0xff00)
			bits |= SU_AMMO2;
		if ((int)ent->v.ammo_shells & 0xff00)
			bits |= SU_SHELLS2;
		if ((int)ent->v.ammo_nails & 0xff00)
			bits |= SU_NAILS2;
		if ((int)ent->v.ammo_rockets & 0xff00)
			bits |= SU_ROCKETS2;
		if ((int)ent->v.ammo_cells & 0xff00)
			bits |= SU_CELLS2;
		if ((bits & SU_WEAPONFRAME) && ((int)weaponframe & 0xff00))
			bits |= SU_WEAPONFRAME2;
		if (SV_EntityAlpha (ent) != ENTALPHA_DEFAULT)
			bits |= SU_WEAPONALPHA;		// the view weapon is as seen as its holder
		if (bits >= 65536)
			bits |= SU_EXTEND1;
		if (bits >= 16777216)
			bits |= SU_EXTEND2;
	}

// send the data

	MSG_WriteByte (msg, svc_clientdata);
	MSG_WriteShort (msg, bits);
	if (bits & SU_EXTEND1)
		MSG_WriteByte (msg, bits>>16);
	if (bits & SU_EXTEND2)
		MSG_WriteByte (msg, bits>>24);

	if (bits & SU_VIEWHEIGHT)
		MSG_WriteChar (msg, ent->v.view_ofs[2]);

	if (bits & SU_IDEALPITCH)
		MSG_WriteChar (msg, ent->v.idealpitch);

	for (i=0 ; i<3 ; i++)
	{
		if (bits & (SU_PUNCH1<<i))
			MSG_WriteChar (msg, ent->v.punchangle[i]);
		if (bits & (SU_VELOCITY1<<i))
			MSG_WriteChar (msg, ent->v.velocity[i]/16);
	}

// [always sent]	if (bits & SU_ITEMS)
	MSG_WriteLong (msg, items);

	if (bits & SU_WEAPONFRAME)
		MSG_WriteByte (msg, weaponframe);
	if (bits & SU_ARMOR)
		MSG_WriteByte (msg, ent->v.armorvalue);
	if (bits & SU_WEAPON)
		MSG_WriteByte (msg, weaponmodel);
	
	MSG_WriteShort (msg, ent->v.health);
	MSG_WriteByte (msg, ent->v.currentammo);
	MSG_WriteByte (msg, ent->v.ammo_shells);
	MSG_WriteByte (msg, ent->v.ammo_nails);
	MSG_WriteByte (msg, ent->v.ammo_rockets);
	MSG_WriteByte (msg, ent->v.ammo_cells);

	if (standard_quake)
	{
		MSG_WriteByte (msg, ent->v.weapon);
	}
	else
	{
		unsigned int weapon = (int)ent->v.weapon;

		for (i=0 ; i<32 && !(weapon & (1u << i)) ; i++)
			;
		MSG_WriteByte (msg, i < 32 ? i : 0);
	}

	if (bits & SU_WEAPON2)
		MSG_WriteByte (msg, weaponmodel >> 8);
	if (bits & SU_ARMOR2)
		MSG_WriteByte (msg, (int)ent->v.armorvalue >> 8);
	if (bits & SU_AMMO2)
		MSG_WriteByte (msg, (int)ent->v.currentammo >> 8);
	if (bits & SU_SHELLS2)
		MSG_WriteByte (msg, (int)ent->v.ammo_shells >> 8);
	if (bits & SU_NAILS2)
		MSG_WriteByte (msg, (int)ent->v.ammo_nails >> 8);
	if (bits & SU_ROCKETS2)
		MSG_WriteByte (msg, (int)ent->v.ammo_rockets >> 8);
	if (bits & SU_CELLS2)
		MSG_WriteByte (msg, (int)ent->v.ammo_cells >> 8);
	if (bits & SU_WEAPONFRAME2)
		MSG_WriteByte (msg, (int)weaponframe >> 8);
	if (bits & SU_WEAPONALPHA)
		MSG_WriteByte (msg, SV_EntityAlpha (ent));
}

/*
=======================
SV_WriteDatagramEvents

The frame's sounds and effects, if there's room for them all, without the
sounds of entities numbered limit and above (SV_ClientEdictLimit).
=======================
*/
void SV_WriteDatagramEvents (sizebuf_t *msg, int limit)
{
	int i, start, size = sv.datagram.cursize;

	for (i=0 ; i<sv.num_large_edict_sounds ; i++)
		if (sv.large_edict_sounds[i].ent >= limit)
			size -= sv.large_edict_sounds[i].end - sv.large_edict_sounds[i].start;
	if (size >= msg->maxsize - msg->cursize)
		return;
	for (i=start=0 ; i<sv.num_large_edict_sounds ; i++)
	{
		if (sv.large_edict_sounds[i].ent < limit)
			continue;
		SZ_Write (msg, sv.datagram.data + start, sv.large_edict_sounds[i].start - start);
		start = sv.large_edict_sounds[i].end;
	}
	SZ_Write (msg, sv.datagram.data + start, sv.datagram.cursize - start);
}

/*
=======================
SV_SendClientDatagram
=======================
*/
qboolean SV_SendClientDatagram (client_t *client)
{
	byte		buf[MAX_DATAGRAM];
	sizebuf_t	msg;
	qboolean	local = SV_ClientIsLocal (client);
	int			limit = SV_ClientEdictLimit (client);
	
	msg.data = buf;
	msg.maxsize = sizeof(buf);
	msg.cursize = 0;
	if (!local || sv.protocol == PROTOCOL_VERSION)
		msg.maxsize = NET_DATAGRAM;		// a packet's worth, as id's always was

	MSG_WriteByte (&msg, svc_time);
	MSG_WriteFloat (&msg, sv.time);

// add the client specific data to the datagram
	if (!SV_SpectateClientdata (client, &msg))	// through another's eyes
		SV_WriteClientdataToMessage (client->edict, &msg);

	SV_WriteEntitiesToClient (client, &msg, limit);
	SV_WriteDatagramEvents (&msg, limit);

// send the datagram
	if (NET_SendUnreliableMessage (client->netconnection, &msg) == -1)
	{
		SV_DropClient (true);// if the message couldn't send, kick off
		return false;
	}
	
	return true;
}

/*
=======================
SV_UpdateToReliableMessages
=======================
*/
void SV_UpdateToReliableMessages (void)
{
	int			i, j;
	client_t *client;

// check for changes to be sent over the reliable streams
	for (i=0, host_client = svs.clients ; i<svs.maxclients ; i++, host_client++)
	{
		if (host_client->old_frags != host_client->edict->v.frags)
		{
			for (j=0, client = svs.clients ; j<svs.maxclients ; j++, client++)
			{
				if (!client->active)
					continue;
				MSG_WriteByte (&client->message, svc_updatefrags);
				MSG_WriteByte (&client->message, i);
				MSG_WriteShort (&client->message, host_client->edict->v.frags);
			}

			host_client->old_frags = host_client->edict->v.frags;
		}
	}
	
	for (j=0, client = svs.clients ; j<svs.maxclients ; j++, client++)
	{
		if (!client->active)
			continue;
		if (client->spawned)
		{
			SV_Q2SendStats (client, false);
			SV_Q3SendStats (client, false);
		}
		SZ_Write (&client->message, sv.reliable_datagram.data, sv.reliable_datagram.cursize);
	}

	SZ_Clear (&sv.reliable_datagram);
}


/*
=======================
SV_SendNop

Send a nop message without trashing or sending the accumulated client
message buffer
=======================
*/
void SV_SendNop (client_t *client)
{
	sizebuf_t	msg;
	byte		buf[4];
	
	msg.data = buf;
	msg.maxsize = sizeof(buf);
	msg.cursize = 0;

	MSG_WriteChar (&msg, svc_nop);

	if (NET_SendUnreliableMessage (client->netconnection, &msg) == -1)
		SV_DropClient (true);	// if the message couldn't send, kick off
	client->last_message = realtime;
}

/*
=======================
SV_QueueSignon

After prespawn: queue the next signon part, or return it for a separate
send if it won't fit beside pending updates.
=======================
*/
static sizebuf_t *SV_QueueSignon (client_t *client)
{
	sizebuf_t	*part;
	int			room = client->message.maxsize - client->message.cursize;

	if (client->signonidx < sv.signon.count)
	{
		part = sv.signon.parts[client->signonidx];
		if (part->cursize > room)
			return part;
		SZ_Write (&client->message, part->data, part->cursize);
		client->signonidx++;
		room -= part->cursize;
	}
	if (client->signonidx == sv.signon.count && room >= 2)
	{
		MSG_WriteByte (&client->message, svc_signonnum);
		MSG_WriteByte (&client->message, 2);
		client->sendsignon = true;
	}
	return NULL;
}

/*
=======================
SV_SendClientMessages
=======================
*/
void SV_SendClientMessages (void)
{
	int			i;
	sizebuf_t	*part, *send;
	
// update frags, names, etc
	SV_UpdateToReliableMessages ();

// build individual updates
	for (i=0, host_client = svs.clients ; i<svs.maxclients ; i++, host_client++)
	{
		if (!host_client->active)
			continue;

		if (host_client->bot)
		{	// nobody to send it to, but its demo
			SV_BotRecordFrame (host_client);
			SV_BotFinishFrame (host_client);
			continue;
		}

		if (host_client->spawned)
		{
			if (!SV_SendClientDatagram (host_client))
				continue;
		}
		else
		{
		// the player isn't totally in the game yet
		// send small keepalive messages if too much time has passed
		// send a full message when the next signon stage has been requested
		// some other message data (name changes, etc) may accumulate 
		// between signon stages
			if (!host_client->sendsignon)
			{
				if (realtime - host_client->last_message > 5)
					SV_SendNop (host_client);
				continue;	// don't send out non-signon messages
			}
		}

		// check for an overflowed message.  Should only happen
		// on a very fucked up connection that backs up a lot, then
		// changes level
		if (host_client->message.overflowed)
		{
			SV_DropClient (true);
			host_client->message.overflowed = false;
			continue;
		}
			
		if (host_client->message.cursize || host_client->dropasap
			|| host_client->sendsignon == SENDSIGNON_PARTS)
		{
			if (!NET_CanSendMessage (host_client->netconnection))
			{
//				I_Printf ("can't write\n");
				continue;
			}

			if (host_client->dropasap)
				SV_DropClient (false);	// went to another level
			else
			{
				// Queue and send in the same frame so a separate part
				// can't overtake one buffered while waiting for an ACK.
				part = host_client->sendsignon == SENDSIGNON_PARTS
					? SV_QueueSignon (host_client) : NULL;
				// Alternate when they won't fit together so neither
				// signon nor regular reliable updates starve.
				send = part && !host_client->signon_separate ? part : &host_client->message;
				if (NET_SendMessage (host_client->netconnection, send) == -1)
				{
					SV_DropClient (true);	// if the message couldn't send, kick off
					continue;
				}
				host_client->last_message = realtime;
				host_client->signon_separate = send == part;
				if (send == part)
					host_client->signonidx++;
				else
					SZ_Clear (&host_client->message);
				if (host_client->sendsignon != SENDSIGNON_PARTS)
					host_client->sendsignon = false;
			}
		}
	}
	
	
// clear muzzle flashes
	SV_CleanupEnts ();
}


/*
==============================================================================

SERVER SPAWNING

==============================================================================
*/

/*
================
SV_ModelIndex

================
*/
int SV_ModelIndex (char *name)
{
	int		i;
	
	if (!name || !name[0])
		return 0;

	for (i=0 ; i<MAX_MODELS && sv.model_precache[i] ; i++)
		if (!strcmp(sv.model_precache[i], name))
			return i;
	if (i==MAX_MODELS || !sv.model_precache[i])
		Sys_Error ("SV_ModelIndex: model %s not precached", name);
	return i;
}

/*
================
SV_CreateBaseline

================
*/
void SV_CreateBaseline (void)
{
	int			i;
	edict_t			*svent;
	int				entnum;	
	int				bits;
		
	for (entnum = 0; entnum < sv.num_edicts ; entnum++)
	{
		// Protocol 15 sign-on is shared by local and remote clients. High
		// entities can still appear locally as updates from a zero baseline.
		if (sv.protocol == PROTOCOL_VERSION && entnum >= PROTOCOL15_MAX_EDICTS)
			break;
	// get the current server version
		svent = EDICT_NUM(entnum);
		if (svent->free)
			continue;
		if (entnum > svs.maxclients && !svent->v.modelindex)
			continue;

	//
	// create entity baseline
	//
		VectorCopy (svent->v.origin, svent->baseline.origin);
		VectorCopy (svent->v.angles, svent->baseline.angles);
		svent->baseline.frame = svent->v.frame;
		svent->baseline.skin = svent->v.skin;
		svent->baseline.alpha = SV_EntityAlpha (svent);
		if (entnum > 0 && entnum <= svs.maxclients)
		{
			svent->baseline.colormap = entnum;
			svent->baseline.modelindex = sv_gameplay == GAMEPLAY_NATIVE ? 0		// Quake II's game has its own body for it
				: SV_ModelIndex("progs/player.mdl");
		}
		else
		{
			svent->baseline.colormap = 0;
			svent->baseline.modelindex =
				SV_ModelIndex(PR_GetString(svent->v.model));
		}
		
		bits = 0;
		if (sv.protocol == PROTOCOL_VERSION)
		{	// what id's protocol can't say is left at nothing
			if (svent->baseline.modelindex & 0xff00)
				svent->baseline.modelindex = 0;
			if (svent->baseline.frame & 0xff00)
				svent->baseline.frame = 0;
			svent->baseline.alpha = ENTALPHA_DEFAULT;
		}
		else
		{
			if (svent->baseline.modelindex & 0xff00)
				bits |= B_LARGEMODEL;
			if (svent->baseline.frame & 0xff00)
				bits |= B_LARGEFRAME;
			if (svent->baseline.alpha != ENTALPHA_DEFAULT)
				bits |= B_ALPHA;
		}

	//
	// add to the message
	//
		SV_SignonRoom (48);
		if (bits)
			MSG_WriteByte (sv.signon.current, svc_spawnbaseline2);
		else
			MSG_WriteByte (sv.signon.current, svc_spawnbaseline);
		MSG_WriteShort (sv.signon.current,entnum);
		if (bits)
			MSG_WriteByte (sv.signon.current, bits);

		if (bits & B_LARGEMODEL)
			MSG_WriteShort (sv.signon.current, svent->baseline.modelindex);
		else
			MSG_WriteByte (sv.signon.current, svent->baseline.modelindex);
		if (bits & B_LARGEFRAME)
			MSG_WriteShort (sv.signon.current, svent->baseline.frame);
		else
			MSG_WriteByte (sv.signon.current, svent->baseline.frame);
		MSG_WriteByte (sv.signon.current, svent->baseline.colormap);
		MSG_WriteByte (sv.signon.current, svent->baseline.skin);
		for (i=0 ; i<3 ; i++)
		{
			MSG_WriteCoord(sv.signon.current, svent->baseline.origin[i], sv.protocolflags);
			MSG_WriteAngle(sv.signon.current, svent->baseline.angles[i], sv.protocolflags);
		}
		if (bits & B_ALPHA)
			MSG_WriteByte (sv.signon.current, svent->baseline.alpha);
	}
}


/*
================
SV_SendReconnect

Tell all the clients that the server is changing levels
================
*/
void SV_SendReconnect (void)
{
	char	data[128];
	sizebuf_t	msg;

	msg.data = data;
	msg.cursize = 0;
	msg.maxsize = sizeof(data);

	MSG_WriteChar (&msg, svc_stufftext);
	MSG_WriteString (&msg, "reconnect\n");
	NET_SendToAll (&msg, 5);
	
	if (cls.state != ca_dedicated)
#ifdef QUAKE2
		Cbuf_InsertText ("reconnect\n");
#else
		Cmd_ExecuteString ("reconnect\n", src_command);
#endif
}


/*
================
SV_SaveSpawnparms

Grabs the current state of each client for saving across the
transition to another level
================
*/
void SV_SaveSpawnparms (void)
{
	int		i, j;

	svs.serverflags = pr_global_struct->serverflags;
	SV_Q2Leaving ();
	SV_Q3Leaving ();
	Q2N_Leaving ();

	for (i=0, host_client = svs.clients ; i<svs.maxclients ; i++, host_client++)
	{
		if (!host_client->active)
			continue;

	// call the progs to get default spawn parms for the new client
		pr_global_struct->self = EDICT_TO_PROG(host_client->edict);
		PR_ExecuteProgram (pr_global_struct->SetChangeParms);
		for (j=0 ; j<NUM_SPAWN_PARMS ; j++)
			host_client->spawn_parms[j] = (&pr_global_struct->parm1)[j];
	}
}


/*
================
SV_ChooseProtocol

The protocol a map is played on, as sv_protocol says: when it chooses,
id's for a map within its limits, else 999.  Whether a map's models and
sounds fit is known only once it's loaded (SV_FitsIdProtocol).
================
*/
static int SV_ChooseProtocol (model_t *world, qboolean *automatic)
{
	int		i;
	float	requested = sv_protocol.value;

	*automatic = requested != PROTOCOL_VERSION && requested != PROTOCOL_FITZQUAKE && requested != PROTOCOL_RMQ;
	if (!*automatic)
		return (int)requested;
	if (requested)
		Con_Printf ("sv_protocol %s is none of 0, %i, %i or %i. Using automatic selection.\n", sv_protocol.string,
			PROTOCOL_VERSION, PROTOCOL_FITZQUAKE, PROTOCOL_RMQ);

	if (world->bspversion != BSPVERSION)
		return PROTOCOL_RMQ;
	for (i=0 ; i<3 ; i++)
		if (world->mins[i] < -4095 || world->maxs[i] > 4095)
			return PROTOCOL_RMQ;		// past what a short holds in eighths
	if (world->numsubmodels > 255)
		return PROTOCOL_RMQ;
	return PROTOCOL_VERSION;
}

/*
================
SV_FitsIdProtocol

Whether the loaded map fits id's protocol, including its entity fields
and the size of its serverinfo.
================
*/
static qboolean SV_FitsIdProtocol (void)
{
	int		i, size, extra, largest = 0;
	edict_t	*ent;
	sizebuf_t	*spawn;

	// Limits of clients built against the original protocol 15 engine.
	if (sv.signon_needs_rmq || sv.num_edicts > PROTOCOL15_MAX_EDICTS
		|| sv.signon.num_statics > PROTOCOL15_MAX_STATICS)
		return false;
	for (i=1 ; i<sv.num_edicts ; i++)
	{
		ent = EDICT_NUM(i);
		if (!ent->free && SV_EntityHasModel (ent) && SV_EntityNeedsExtendedProtocol (ent))
			return false;
	}
	// What QuakeC sent everyone, or one player, while the map spawned reaches
	// them after the serverinfo, on whichever protocol it says.
	if (!SV_MessageFitsIdProtocol (&sv.reliable_datagram))
		return false;
	for (i=0 ; i<svs.maxclients ; i++)
	{
		spawn = sv.spawn_messages[i];
		if (spawn && !spawn->overflowed && !SV_MessageFitsIdProtocol (spawn))
			return false;
	}

	size = 64 + strlen (PR_GetString(sv.edicts->v.message));
	for (i=1 ; i<MAX_MODELS && sv.model_precache[i] ; i++)
		size += strlen (sv.model_precache[i]) + 1;
	if (i > 256)
		return false;
	for (i=1 ; i<MAX_SOUNDS && sv.sound_precache[i] ; i++)
		size += strlen (sv.sound_precache[i]) + 1;
	if (i > 256)
		return false;
	for (i=0 ; i<svs.maxclients ; i++)
	{
		spawn = sv.spawn_messages[i];
		extra = spawn && !spawn->overflowed ? spawn->cursize : 0;
		if (svs.clients[i].active && !svs.clients[i].bot)
			extra += svs.clients[i].message.cursize;
		if (largest < extra)
			largest = extra;
	}
	return size <= NET_MSGLEN - largest - sv.reliable_datagram.cursize;
}

/*
================
SV_SpawnServer

This is called at the start of each level
================
*/
extern float		scr_centertime_off;
extern ddef_t		*ED_FindField (char *name);

#ifdef QUAKE2
void SV_SpawnServer (char *server, char *startspot)
#else
void SV_SpawnServer (char *server)
#endif
{
	edict_t		*ent;
	int			i, j;
	gameplay_t	was[MAX_SCOREBOARD];
	qboolean	automatic, widen;
	double		loadstart = CPU_Now ();

	// let's not have any servers with no name
	if (hostname.string[0] == 0)
		Cvar_Set ("hostname", "UNNAMED");
	scr_centertime_off = 0;

	Con_DPrintf ("SpawnServer: %s\n",server);
	svs.changelevel_issued = false;		// now safe to issue another
	CL_FilmStop ();

//
// tell all connected clients that we are going to a new level
//
	if (sv.active)
	{
		Bot_MapEnding (true);	// a level change: the bots come along, as players do
		SV_BotStopDemos ();		// a bot's demo is of one level
		SV_SendReconnect ();
	}

//
// make cvars consistant
//
	if (coop.value)
		Cvar_SetValue ("deathmatch", 0);
	// debug mode plays every map on Nightmare, even one loaded in the same
	// breath as it's turned on ("+debugmode 1 +map e1m1")
	if (debugmode.value && !deathmatch.value && !coop.value)
		Cvar_SetValue ("skill", 3);
	current_skill = (int)(skill.value + 0.5);
	if (current_skill < 0)
		current_skill = 0;
	if (current_skill > 3)
		current_skill = 3;

	Cvar_SetValue ("skill", (float)current_skill);
	
//
// set up the new server
//
	Host_ClearMemory ();

	memset (&sv, 0, sizeof(sv));
	spawn_fields = NULL;
	sv.spawning = true;

	strcpy (sv.name, server);
#ifdef QUAKE2
	if (startspot)
		strcpy(sv.startspot, startspot);
#endif

// load progs to get entity field count
	PR_LoadProgs ();

// allocate server memory
	sv.max_edicts = MAX_EDICTS;
	
	sv.edicts = Hunk_AllocName (sv.max_edicts*pr_edict_size, "edicts");

	sv.datagram.maxsize = sizeof(sv.datagram_buf);
	sv.datagram.cursize = 0;
	sv.datagram.data = sv.datagram_buf;
	
	sv.reliable_datagram.maxsize = sizeof(sv.reliable_datagram_buf);
	sv.reliable_datagram.cursize = 0;
	sv.reliable_datagram.data = sv.reliable_datagram_buf;
	
	{	// the game's alpha field, if it has one
		ddef_t	*def = ED_FindField ("alpha");
		sv_alphafield = (def && (def->type & ~DEF_SAVEGLOBAL) == ev_float) ? def->ofs : -1;
	}
	
// leave slots at start for clients only
	sv.num_edicts = svs.maxclients+1;
	for (i=0 ; i<svs.maxclients ; i++)
	{
		ent = EDICT_NUM(i+1);
		svs.clients[i].edict = ent;
	}
	
	sv.state = ss_loading;
	sv.paused = false;

	sv.time = 1.0;
	
	strcpy (sv.name, server);
	sprintf (sv.modelname,"maps/%s.bsp", server);
	sv.worldmodel = MapSource_Begin (server) ? Mod_ForName (sv.modelname, false) : NULL;
	if (!sv.worldmodel)
	{
		Con_Printf ("Couldn't spawn server %s\n", sv.modelname);
		sv.active = false;
		return;
	}
	sv.models[1] = sv.worldmodel;

	for (i=0 ; i<svs.maxclients ; i++)
		was[i] = svs.clients[i].bot ? Gameplay_OfBot (i) : sv_gameplay;
	Gameplay_Choose ();
	SV_Q2NewMap ();
	SV_Q3NewMap ();
	SV_LootNewMap ();
	sv.protocol = SV_ChooseProtocol (sv.worldmodel, &automatic);
	if (automatic && (Gameplay_Weapons (GAMEPLAY_QUAKE2) || Gameplay_Weapons (GAMEPLAY_QUAKE3)))
		sv.protocol = PROTOCOL_RMQ;		// a railgun's aim wants the finer angles
	sv.protocolflags = 0;
	if (sv.protocol == PROTOCOL_RMQ)
		sv.protocolflags = SV_RMQ_FLAGS;
	SV_SignonRoom (0);
	if (sv.protocol == PROTOCOL_VERSION && automatic)
		SV_SignonStreamRoom (&sv.rmq_signon, 0);
	
//
// clear world interaction links
//
	SV_ClearWorld ();
	
	sv.sound_precache[0] = pr_strings;

	sv.model_precache[0] = pr_strings;
	sv.model_precache[1] = sv.modelname;
	for (i=1 ; i<sv.worldmodel->numsubmodels ; i++)
	{
		sv.model_precache[1+i] = localmodels[i];
		sv.models[i+1] = Mod_ForName (localmodels[i], false);
	}

//
// load the rest of the entities
//	
	ent = EDICT_NUM(0);
	memset (&ent->v, 0, progs->entityfields * 4);
	ent->free = false;
	ent->v.model = PR_SetEngineString (sv.worldmodel->name);
	ent->v.modelindex = 1;		// world model
	ent->v.solid = SOLID_BSP;
	ent->v.movetype = MOVETYPE_PUSH;

	if (coop.value)
		pr_global_struct->coop = coop.value;
	else
		pr_global_struct->deathmatch = deathmatch.value;

	pr_global_struct->mapname = PR_SetEngineString (sv.name);
#ifdef QUAKE2
	pr_global_struct->startspot = PR_SetEngineString (sv.startspot);
#endif

// serverflags are for cross level information (sigils)
	pr_global_struct->serverflags = svs.serverflags;

// what's carried is of one game, and another's levels begin with its own
	for (i=0 ; i<svs.maxclients ; i++)
	{
		if (!svs.clients[i].active || was[i] == (svs.clients[i].bot ? Gameplay_OfBot (i) : sv_gameplay))
			continue;
		PR_ExecuteProgram (pr_global_struct->SetNewParms);
		for (j=0 ; j<NUM_SPAWN_PARMS ; j++)
			svs.clients[i].spawn_parms[j] = (&pr_global_struct->parm1)[j];
	}
	
	SV_Q2Precache ();
	SV_Q3Precache ();
	ED_LoadFromFile (sv_gameplay == GAMEPLAY_NATIVE ? Q2N_MapEntities () : sv.worldmodel->entities);
#ifdef GLQUAKE
	RagRev_MapLoading ();	// cl_ragreview: its subjects precached while that's allowed
#endif

	sv.active = true;
	if (sv_gameplay == GAMEPLAY_NATIVE)
		Q2N_Spawn ();
	else
		Q2N_Stop ();

// all setup is completed, any further precache statements are errors
	sv.state = ss_active;

// run two frames to allow everything to settle
	host_frametime = 0.1;
	SV_Physics ();
	SV_Physics ();

	widen = SV_CheckSpawnMessages ();
	if (sv.rmq_signon.current)
	{
		if (!SV_FitsIdProtocol ())
		{
			sv.protocol = sv.spawn_protocol ? sv.spawn_protocol : PROTOCOL_RMQ;
			if (sv.protocol == PROTOCOL_VERSION)
			{
				Con_Printf ("%s exceeds the original limits for protocol %i. Keeping it as declared by QuakeC.\n",
					sv.name, PROTOCOL_VERSION);
				for (i=0 ; i<sv.signon.count ; i++)
					SV_KeepIdCommands (sv.signon.parts[i]);
				SV_KeepIdCommands (&sv.reliable_datagram);
				for (i=0 ; i<svs.maxclients ; i++)
					SV_KeepIdCommands (sv.spawn_messages[i]);
			}
			else if (sv.protocol == PROTOCOL_RMQ && !sv.rmq_unfit && widen)
			{
				sv.protocolflags = SV_RMQ_FLAGS;
				sv.signon = sv.rmq_signon;
				SV_ExpandSpawnMessage (&sv.reliable_datagram);
				for (i=0 ; i<svs.maxclients ; i++)
					SV_ExpandSpawnMessage (sv.spawn_messages[i]);
			}
		}
		sv.rmq_signon.current = NULL;
	}
	else if (sv.protocol == PROTOCOL_VERSION && (sv.num_edicts > PROTOCOL15_MAX_EDICTS
		|| sv.signon.num_statics > PROTOCOL15_MAX_STATICS))
		Con_Printf ("%s has %i entities and %i static ones, past the %i and %i original clients "
			"hold on protocol %i; sv_protocol 0 plays it on %i\n", sv.name, sv.num_edicts,
			sv.signon.num_statics, PROTOCOL15_MAX_EDICTS, PROTOCOL15_MAX_STATICS,
			PROTOCOL_VERSION, PROTOCOL_RMQ);
	spawn_fields = NULL;
	sv.spawning = false;
	if (sv.protocol == PROTOCOL_VERSION && sv.spawn_high_entity)
		SV_WarnHighEntity (sv.spawn_high_entity);
	if (sv.protocol != PROTOCOL_VERSION)
		Con_DPrintf ("%s is played on protocol %i\n", sv.name, sv.protocol);

// create a baseline for more efficient communications
	SV_CreateBaseline ();

// send serverinfo to all connected clients
	for (i=0,host_client = svs.clients ; i<svs.maxclients ; i++, host_client++)
		if (host_client->active && host_client->bot)
			host_client->spawned = false;	// it rejoins when the bots start on this map
		else if (host_client->active)
			SV_SendServerinfo (host_client);
	memset (sv.spawn_messages, 0, sizeof(sv.spawn_messages));

	Con_DPrintf ("Server spawned.\n");

	Bot_MapSpawned ();
	CPU_Once ("the map loaded by the server", loadstart);
}


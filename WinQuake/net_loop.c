/*
Copyright (C) 1996-1997 Id Software, Inc.
Modified by the upQuake developers on 2026-12-13.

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
// net_loop.c

#include "quakedef.h"
#include "net_loop.h"

qboolean	localconnectpending = false;
qsocket_t	*loop_client = NULL;
qsocket_t	*loop_server = NULL;

int Loop_Init (void)
{
	if (cls.state == ca_dedicated)
		return -1;
	return 0;
}


void Loop_Shutdown (void)
{
}


void Loop_Listen (qboolean state)
{
}


void Loop_SearchForHosts (qboolean xmit)
{
	if (!sv.active)
		return;

	hostCacheCount = 1;
	if (Q_strcmp(hostname.string, "UNNAMED") == 0)
		Q_strcpy(hostcache[0].name, "local");
	else
		Q_strcpy(hostcache[0].name, hostname.string);
	Q_strcpy(hostcache[0].map, sv.name);
	hostcache[0].users = net_activeconnections;
	hostcache[0].maxusers = svs.maxclients;
	hostcache[0].driver = net_driverlevel;
	Q_strcpy(hostcache[0].cname, "local");
}


qsocket_t *Loop_Connect (char *host)
{
	if (Q_strcmp(host,"local") != 0)
		return NULL;
	
	localconnectpending = true;

	if (!loop_client)
	{
		if ((loop_client = NET_NewQSocket ()) == NULL)
		{
			Con_Printf("Loop_Connect: no qsocket available\n");
			return NULL;
		}
		Q_strcpy (loop_client->address, "localhost");
	}
	loop_client->receiveMessageLength = 0;
	loop_client->sendMessageLength = 0;
	loop_client->canSend = true;

	if (!loop_server)
	{
		if ((loop_server = NET_NewQSocket ()) == NULL)
		{
			Con_Printf("Loop_Connect: no qsocket available\n");
			return NULL;
		}
		Q_strcpy (loop_server->address, "LOCAL");
	}
	loop_server->receiveMessageLength = 0;
	loop_server->sendMessageLength = 0;
	loop_server->canSend = true;

	loop_client->driverdata = (void *)loop_server;
	loop_server->driverdata = (void *)loop_client;
	
	return loop_client;	
}


qsocket_t *Loop_CheckNewConnections (void)
{
	if (!localconnectpending)
		return NULL;

	localconnectpending = false;
	loop_server->sendMessageLength = 0;
	loop_server->receiveMessageLength = 0;
	loop_server->canSend = true;
	loop_client->sendMessageLength = 0;
	loop_client->receiveMessageLength = 0;
	loop_client->canSend = true;
	return loop_server;
}


#define LOOP_HEADER 4
#define LOOP_QUEUE_SIZE (MAX_DATAGRAM + MAX_MSGLEN + 2 * (LOOP_HEADER + sizeof(int) - 1))

// The UDP reassembly limit is for one message. Each direction here can
// have both a full reliable message and an unreliable datagram waiting.
static byte loop_queue[2][LOOP_QUEUE_SIZE];

static byte *Loop_ReceiveBuffer (qsocket_t *sock)
{
	return loop_queue[sock == loop_server];
}

static int IntAlign (int value)
{
	return (value + (sizeof(int) - 1)) & (~(sizeof(int) - 1));
}

int Loop_GetMessage (qsocket_t *sock)
{
	byte	*buffer;
	int		ret, length;

	if (!sock->receiveMessageLength)
		return 0;

	buffer = Loop_ReceiveBuffer (sock);
	ret = buffer[0];
	length = buffer[1] + (buffer[2] << 8);
	SZ_Clear (&net_message);
	SZ_Write (&net_message, buffer + LOOP_HEADER, length);

	length = IntAlign (length + LOOP_HEADER);
	sock->receiveMessageLength -= length;
	if (sock->receiveMessageLength)
		memmove (buffer, buffer + length, sock->receiveMessageLength);
	if (sock->driverdata && ret == 1)
		((qsocket_t *)sock->driverdata)->canSend = true;
	return ret;
}

static int Loop_QueueMessage (qsocket_t *sock, sizebuf_t *data, qboolean reliable)
{
	qsocket_t *peer = sock->driverdata;
	int size, room;
	byte *buffer;

	if (!peer)
		return -1;

	// The loopback header carries a 16-bit length.
	if (data->cursize < 0 || data->cursize >= NET_MAXMESSAGE)
		return reliable ? -1 : 0;
	size = IntAlign (data->cursize + LOOP_HEADER);
	room = LOOP_QUEUE_SIZE - peer->receiveMessageLength;
	if (!reliable && sock->canSend)
		room -= IntAlign (MAX_MSGLEN + LOOP_HEADER);
	if (size > room)
		return reliable ? -1 : 0;

	buffer = Loop_ReceiveBuffer (peer) + peer->receiveMessageLength;
	buffer[0] = reliable ? 1 : 2;
	buffer[1] = data->cursize & 0xff;
	buffer[2] = data->cursize >> 8;
	Q_memcpy (buffer + LOOP_HEADER, data->data, data->cursize);
	peer->receiveMessageLength += size;
	if (reliable)
		sock->canSend = false;
	return 1;
}

int Loop_SendMessage (qsocket_t *sock, sizebuf_t *data)
{
	return Loop_QueueMessage (sock, data, true);
}

int Loop_SendUnreliableMessage (qsocket_t *sock, sizebuf_t *data)
{
	return Loop_QueueMessage (sock, data, false);
}

qboolean Loop_CanSendMessage (qsocket_t *sock)
{
	if (!sock->driverdata)
		return false;
	return sock->canSend;
}


qboolean Loop_CanSendUnreliableMessage (qsocket_t *sock)
{
	return true;
}


void Loop_Close (qsocket_t *sock)
{
	if (sock->driverdata)
		((qsocket_t *)sock->driverdata)->driverdata = NULL;
	sock->receiveMessageLength = 0;
	sock->sendMessageLength = 0;
	sock->canSend = true;
	if (sock == loop_client)
		loop_client = NULL;
	else
		loop_server = NULL;
}

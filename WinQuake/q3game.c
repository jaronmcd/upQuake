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
q3game.c -- the library's side of q3game.h

What id's own source asks of the system it runs on (its unix/ and win32/
directories), had from the program instead.  There's no network here: games
are played in the process, and nothing opens a socket.
*/

#include "thirdparty/quake3/client/client.h"
#include "thirdparty/quake3/client/snd_local.h"
#include "thirdparty/quake3/botlib/aasfile.h"
#include "q3game.h"
#include "q3library.h"

#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

const q3host_t	*q3host;

#define	MODULE_PREFIX	"q3"

/*
=============================================================================

MODULES

=============================================================================
*/

void *Sys_LoadDll( const char *name, vmMain_t *entryPoint, vmSyscall_t systemcalls ) {
	void	*module;
	void	(*dllEntry)( vmSyscall_t );
	char	file[MAX_QPATH];

	Com_sprintf( file, sizeof( file ), MODULE_PREFIX "%s", name );
	module = q3host->LoadModule( file );
	if ( !module ) {
		Com_Printf( S_COLOR_RED "%s isn't beside the program, or can't be loaded\n", file );
		return NULL;
	}
	dllEntry = (void (*)( vmSyscall_t ))q3host->Symbol( module, "dllEntry" );
	*entryPoint = (vmMain_t)q3host->Symbol( module, "vmMain" );
	if ( !dllEntry || !*entryPoint ) {
		q3host->FreeModule( module );
		Com_Printf( S_COLOR_RED "%s isn't one of this program's\n", file );
		return NULL;
	}
	dllEntry( systemcalls );
	return module;
}

void Sys_UnloadDll( void *dllHandle ) {
	if ( dllHandle ) {
		q3host->FreeModule( dllHandle );
	}
}

/*
=============================================================================

THE PROGRAM

=============================================================================
*/

int Sys_Milliseconds( void ) {
	return q3host->Milliseconds();
}

void Sys_Sleep( int msec ) {
	q3host->Sleep( msec );
}

void Sys_Print( const char *msg ) {
	q3host->Print( msg );
}

void Sys_Quit( void ) {
	q3host->Quit( Q3QUIT_EXIT );
}

void QDECL Sys_Error( const char *error, ... ) {
	va_list		argptr;
	char		text[1024];

	va_start( argptr, error );
	Q_vsnprintf( text, sizeof( text ), error, argptr );
	va_end( argptr );
	q3host->Error( text );
}

// Read only the collision hulls. A player's wake is independent of how
// the renderer poses the model, including when ragdolls are switched off.
void Q3_WaterPlayers( q3waterview_t *view ) {
	const playerState_t *ps = &cl.snap.ps;
	q3waterplayer_t *player;
	int i;

	view->numplayers = 0;
	if ( !cl.snap.valid ) {
		return;
	}
	if ( ps->pm_type == PM_NORMAL ) {
		player = &view->players[view->numplayers++];
		player->entity = ps->clientNum;
		VectorCopy( ps->origin, player->feet );
		player->feet[2] += MINS_Z;
		player->head = ps->origin[2] + ( (ps->pm_flags & PMF_DUCKED) ? 16 : 32 );
		player->width = 30;
		player->vz = ps->velocity[2];
	}
	for ( i = 0; i < cl.snap.numEntities && view->numplayers < Q3_WATER_PLAYERS; i++ ) {
		const entityState_t *es = &cl.parseEntities[(cl.snap.parseEntitiesNum + i) & (MAX_PARSE_ENTITIES - 1)];
		if ( es->eType != ET_PLAYER || es->number == ps->clientNum || (es->eFlags & EF_DEAD)
				|| !es->solid || es->solid == SOLID_BMODEL ) {
			continue;
		}
		// Arena packs the width and vertical extents into solid.
		player = &view->players[view->numplayers++];
		player->entity = es->number;
		VectorCopy( es->pos.trBase, player->feet );
		player->feet[2] -= (es->solid >> 8) & 255;
		player->head = es->pos.trBase[2] + ((es->solid >> 16) & 255) - 32;
		player->width = 2 * (es->solid & 255);
		player->vz = es->pos.trDelta[2];
	}
}

// the players' bodies: what id's game says of them, and its client game (cg_bodies.c)
void Sys_BodyEvent( const void *event ) {
	q3host->BodyEvent( event );
}

void Sys_Bodies( const void *in, void *out ) {
	q3host->Bodies( in, out );
}

const void *Sys_UpFx( void ) {
	return q3host->UpFx;
}

// back to upQuake's list of games, as Quake and Quake II go
static void Sys_Launcher_f( void ) {
	Com_ShutdownAll( "Server quit\n" );
	q3host->Quit( Q3QUIT_LAUNCHER );
}

void Sys_Init( void ) {
	Cmd_AddCommand( "launcher", Sys_Launcher_f );
	Cvar_Get( "arch", CPUSTRING, CVAR_ROM );
}

qboolean Sys_LowPhysicalMemory( void ) {
	return qfalse;
}

void Sys_ShowConsole( int level, qboolean quitOnClose ) {
}

void Sys_BeginProfiling( void ) {
}

void Sys_SnapVector( float *v ) {
	v[0] = rintf( v[0] );
	v[1] = rintf( v[1] );
	v[2] = rintf( v[2] );
}

char *Sys_GetClipboardData( void ) {
	char	text[MAX_STRING_CHARS], *data;

	if ( !q3host->Clipboard( text, sizeof( text ) ) ) {
		return NULL;
	}
	data = Z_Malloc( strlen( text ) + 1 );
	strcpy( data, text );
	return data;
}

/*
=============================================================================

EVENTS

=============================================================================
*/

sysEvent_t Sys_GetEvent( void ) {
	sysEvent_t	ev;
	q3event_t	from;

	Com_Memset( &ev, 0, sizeof( ev ) );
	Com_Memset( &from, 0, sizeof( from ) );
	if ( q3host->Event( &from ) ) {
		ev.evValue = from.value;
		ev.evValue2 = from.value2;
		switch ( from.type ) {
		case Q3E_KEY:
			ev.evType = SE_KEY;
			break;
		case Q3E_CHAR:
			ev.evType = SE_CHAR;
			break;
		case Q3E_MOUSE:
			ev.evType = SE_MOUSE;
			break;
		case Q3E_AXIS:
			ev.evType = SE_JOYSTICK_AXIS;
			break;
		case Q3E_COMMAND:
			ev.evType = SE_CONSOLE;
			ev.evPtrLength = strlen( from.text ) + 1;
			ev.evPtr = Z_Malloc( ev.evPtrLength );
			strcpy( ev.evPtr, from.text );
			break;
		}
	}
	ev.evTime = Sys_Milliseconds();
	return ev;
}

/*
=============================================================================

FILES

=============================================================================
*/

char *Sys_DefaultInstallPath( void ) {
	return (char *)q3host->root;
}

char *Sys_DefaultHomePath( void ) {
	return (char *)q3host->user;
}

qboolean Sys_FindPath( const char *dir, const char *name, char *path, int size ) {
	return q3host->FindPath( dir, name, path, size ) != 0;
}

void Sys_Mkdir( const char *path ) {
#ifdef _WIN32
	_mkdir( path );
#else
	mkdir( path, 0777 );
#endif
}

// a pak's file is read as it's wanted
void Sys_BeginStreamedFile( fileHandle_t f, int readahead ) {
}

void Sys_EndStreamedFile( fileHandle_t f ) {
}

int Sys_StreamedRead( void *buffer, int size, int count, fileHandle_t f ) {
	return FS_Read( buffer, size * count, f );
}

void Sys_StreamSeek( fileHandle_t f, int offset, int origin ) {
	FS_Seek( f, offset, origin );
}

#define	MAX_FOUND_FILES		0x1000

typedef struct {
	char	*names[MAX_FOUND_FILES];
	int		num;
} found_t;

static void Sys_Found( found_t *found, const char *name ) {
	if ( found->num < MAX_FOUND_FILES - 1 ) {
		found->names[found->num++] = CopyString( name );
	}
}

static void Sys_ListFiltered( const char *base, const char *under, char *filter, found_t *found, int depth ) {
	char			folder[MAX_OSPATH], name[MAX_OSPATH], file[MAX_OSPATH];
	DIR				*dir;
	struct dirent	*d;
	struct stat		st;

	if ( depth > 16 || snprintf( folder, sizeof( folder ), "%s%s%s", base, under[0] ? "/" : "", under ) >= (int)sizeof( folder ) ) {
		return;
	}
	dir = opendir( folder );
	if ( !dir ) {
		return;
	}
	while ( ( d = readdir( dir ) ) != NULL ) {
		if ( d->d_name[0] == '.' ) {
			continue;
		}
		if ( snprintf( name, sizeof( name ), "%s%s%s", under, under[0] ? "/" : "", d->d_name ) >= (int)sizeof( name )
			|| snprintf( file, sizeof( file ), "%s/%s", base, name ) >= (int)sizeof( file ) || stat( file, &st ) == -1 ) {
			continue;
		}
		if ( S_ISDIR( st.st_mode ) ) {
			Sys_ListFiltered( base, name, filter, found, depth + 1 );
		}
		if ( Com_FilterPath( filter, name, qfalse ) ) {
			Sys_Found( found, name );
		}
	}
	closedir( dir );
}

char **Sys_ListFiles( const char *directory, const char *extension, char *filter, int *numfiles, qboolean wantsubs ) {
	static found_t	found;
	char			file[MAX_OSPATH], **list;
	DIR				*dir;
	struct dirent	*d;
	struct stat		st;
	int				length, extlength;

	found.num = 0;
	*numfiles = 0;
	if ( filter ) {
		Sys_ListFiltered( directory, "", filter, &found, 0 );
	} else {
		if ( !extension ) {
			extension = "";
		}
		if ( extension[0] == '/' && extension[1] == 0 ) {
			extension = "";
			wantsubs = qtrue;
		}
		extlength = strlen( extension );
		dir = opendir( directory );
		if ( !dir ) {
			return NULL;
		}
		while ( ( d = readdir( dir ) ) != NULL ) {
			length = strlen( d->d_name );
			if ( length < extlength || Q_stricmp( d->d_name + length - extlength, extension )
				|| snprintf( file, sizeof( file ), "%s/%s", directory, d->d_name ) >= (int)sizeof( file )
				|| stat( file, &st ) == -1 || !S_ISDIR( st.st_mode ) != !wantsubs ) {
				continue;
			}
			Sys_Found( &found, d->d_name );
		}
		closedir( dir );
	}
	if ( !found.num ) {
		return NULL;
	}
	list = Z_Malloc( ( found.num + 1 ) * sizeof( *list ) );
	Com_Memcpy( list, found.names, found.num * sizeof( *list ) );
	list[found.num] = NULL;
	*numfiles = found.num;
	return list;
}

void Sys_FreeFileList( char **list ) {
	int		i;

	if ( !list ) {
		return;
	}
	for ( i = 0 ; list[i] ; i++ ) {
		Z_Free( list[i] );
	}
	Z_Free( list );
}

/*
=============================================================================

WHAT THE BOTS GO BY

A map's .aas file is found, read and matched to the map before a match with
bots is offered, and again before one is let in.

=============================================================================
*/

qboolean Q3_BotsKnowMap( const char *map, char *why, int whysize ) {
	static char		lastmap[MAX_QPATH], lastwhy[MAX_STRING_CHARS];
	static qboolean	lastknown;
	aas_header_t	header;
	fileHandle_t	f;
	void			*bsp;
	byte			*scrambled;
	int				i, length;
	unsigned		checksum;

	if ( !lastmap[0] || Q_stricmp( map, lastmap ) ) {
		Q_strncpyz( lastmap, map, sizeof( lastmap ) );
		lastwhy[0] = 0;
		length = FS_FOpenFileRead( va( "maps/%s.aas", map ), &f, qtrue );
		if ( !f ) {
			Com_sprintf( lastwhy, sizeof( lastwhy ), "Bots can't play %s: it has no maps/%s.aas", map, map );
		} else {
			Com_Memset( &header, 0, sizeof( header ) );
			if ( length >= (int)sizeof( header ) ) {
				FS_Read( &header, sizeof( header ), f );
			}
			FS_FCloseFile( f );
			if ( length < (int)sizeof( header ) || header.ident != AASID ) {
				Com_sprintf( lastwhy, sizeof( lastwhy ), "Bots can't play %s: maps/%s.aas is damaged", map, map );
			} else if ( header.version != AASVERSION && header.version != AASVERSION_OLD ) {
				Com_sprintf( lastwhy, sizeof( lastwhy ), "Bots can't play %s: maps/%s.aas is version %i, not %i",
					map, map, header.version, AASVERSION );
			} else {
				if ( header.version == AASVERSION ) {	// as AAS_DData does
					scrambled = (byte *)&header + 8;
					for ( i = 0 ; i < (int)sizeof( header ) - 8 ; i++ ) {
						scrambled[i] ^= (byte)( i * 119 );
					}
				}
				length = FS_ReadFile( va( "maps/%s.bsp", map ), &bsp );
				if ( !bsp ) {
					Com_sprintf( lastwhy, sizeof( lastwhy ), "There's no map %s", map );
				} else {
					checksum = Com_BlockChecksum( bsp, length );
					FS_FreeFile( bsp );
					if ( checksum != (unsigned)header.bspchecksum ) {
						Com_sprintf( lastwhy, sizeof( lastwhy ), "Bots can't play %s: maps/%s.aas was made for another version of the map", map, map );
					}
				}
			}
		}
		lastknown = !lastwhy[0];
	}
	if ( why && whysize > 0 ) {
		Q_strncpyz( why, lastwhy, whysize );
	}
	return lastknown;
}

/*
=============================================================================

SOUND

=============================================================================
*/

static qboolean	sounding;

qboolean SNDDMA_Init( void ) {
	q3sound_t	sound;

	if ( sounding ) {
		return qtrue;
	}
	Com_Memset( &sound, 0, sizeof( sound ) );
	if ( !q3host->OpenSound( &sound ) ) {
		return qfalse;
	}
	dma.channels = sound.channels;
	dma.samples = sound.samples;
	dma.samplebits = sound.bits;
	dma.speed = sound.speed;
	dma.submission_chunk = 1;
	dma.buffer = sound.buffer;
	sounding = qtrue;
	return qtrue;
}

int SNDDMA_GetDMAPos( void ) {
	return sounding ? q3host->SoundPosition() : 0;
}

void SNDDMA_Shutdown( void ) {
	if ( sounding ) {
		q3host->CloseSound();
	}
	sounding = qfalse;
	dma.buffer = NULL;
}

void SNDDMA_BeginPainting( void ) {
}

void SNDDMA_Submit( void ) {
}

/*
=============================================================================

THE WAY IN

=============================================================================
*/

static void Q3Game_Start( const char *commands ) {
	static char	line[MAX_STRING_CHARS * 4];		// id's parser cuts it up and keeps the pieces

	Q_strncpyz( line, commands, sizeof( line ) );
	Com_Init( line );
}

static void Q3Game_Frame( void ) {
	q3host->GrabMouse( !( cls.keyCatchers & KEYCATCH_CONSOLE ) );
	Com_Frame();
}

static const q3game_t	q3game = {Q3GAME_VERSION, sizeof( q3game_t ), Q3Game_Start, Q3Game_Frame};

VM_EXPORT const q3game_t *Q3Game_Open( const q3host_t *host ) {
	if ( !host || host->version != Q3GAME_VERSION || host->size != (int)sizeof( *host ) ) {
		return NULL;
	}
	q3host = host;
	return &q3game;
}

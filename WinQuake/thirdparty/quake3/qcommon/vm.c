/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.

This file is part of Quake III Arena source code.
Modified by the upQuake developers on 2026-12-28.

Quake III Arena source code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of the License,
or (at your option) any later version.

Quake III Arena source code is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Foobar; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/
// vm.c -- the game, client game and UI, each a library built from the source
// beside this and shipped with the program.
//
// id's interpreter and compilers of .qvm files aren't here, so whatever
// a pak brings in vm/ is never run. (Rewritten for upQuake, 2026-12-28.)

#include "../game/q_shared.h"
#include "qcommon.h"

struct vm_s {
	char		name[MAX_QPATH];
	void		*dllHandle;
	vmSyscall_t	systemCall;		// what the module asks of the engine
	vmMain_t	entryPoint;		// what the engine asks of it
};

#define	MAX_VM		3
static vm_t	vmTable[MAX_VM];

static vm_t	*currentVM = NULL;

static void VM_VmInfo_f( void ) {
	int		i;

	Com_Printf( "Modules running:\n" );
	for ( i = 0 ; i < MAX_VM ; i++ ) {
		if ( vmTable[i].name[0] ) {
			Com_Printf( "%s: native\n", vmTable[i].name );
		}
	}
}

void VM_Init( void ) {
	Cmd_AddCommand( "vminfo", VM_VmInfo_f );
	Com_Memset( vmTable, 0, sizeof( vmTable ) );
}

/*
================
VM_Create

The module by its bare name ("cgame"). NULL where it can't be loaded.
The library is loaded afresh each time: the modules count on their statics
being as they were built whenever a level starts.
================
*/
vm_t *VM_Create( const char *module, vmSyscall_t systemCalls ) {
	vm_t	*vm;
	int		i;

	if ( !module || !module[0] || !systemCalls ) {
		Com_Error( ERR_FATAL, "VM_Create: bad parms" );
	}
	for ( i = 0 ; i < MAX_VM ; i++ ) {
		if ( !Q_stricmp( vmTable[i].name, module ) ) {
			return &vmTable[i];
		}
	}
	for ( i = 0 ; i < MAX_VM && vmTable[i].name[0] ; i++ ) {
	}
	if ( i == MAX_VM ) {
		Com_Error( ERR_FATAL, "VM_Create: no free vm_t" );
	}
	vm = &vmTable[i];
	vm->dllHandle = Sys_LoadDll( module, &vm->entryPoint, systemCalls );
	if ( !vm->dllHandle ) {
		Com_Memset( vm, 0, sizeof( *vm ) );
		return NULL;
	}
	Q_strncpyz( vm->name, module, sizeof( vm->name ) );
	vm->systemCall = systemCalls;
	return vm;
}

void VM_Free( vm_t *vm ) {
	if ( vm->dllHandle ) {
		Sys_UnloadDll( vm->dllHandle );
	}
	Com_Memset( vm, 0, sizeof( *vm ) );
	currentVM = NULL;
}

void VM_Clear( void ) {
	int		i;

	for ( i = 0 ; i < MAX_VM ; i++ ) {
		VM_Free( &vmTable[i] );
	}
}

vm_t *VM_Restart( vm_t *vm ) {
	char		name[MAX_QPATH];
	vmSyscall_t	systemCall;

	systemCall = vm->systemCall;
	Q_strncpyz( name, vm->name, sizeof( name ) );
	VM_Free( vm );
	return VM_Create( name, systemCall );
}

/*
==============
VM_CallArgs

The call's number, then its arguments: see VM_Call
==============
*/
intptr_t VM_CallArgs( vm_t *vm, const intptr_t *args ) {
	vm_t		*oldVM;
	intptr_t	r;

	if ( !vm ) {
		Com_Error( ERR_FATAL, "VM_Call with NULL vm" );
	}
	oldVM = currentVM;
	currentVM = vm;
	r = vm->entryPoint( (int)args[0], args + 1 );
	if ( oldVM ) {
		currentVM = oldVM;
	}
	return r;
}

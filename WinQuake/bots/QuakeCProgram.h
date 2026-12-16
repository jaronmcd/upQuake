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
#pragma once

#include "CoreMinimal.h"

// upQuake: the progs the engine has loaded, as the bots read
// them. Definitions, functions and statements are copied when a map starts;
// strings and globals stay the engine's own.

struct FQuakeCStatement
{
    uint16 Opcode = 0;
    int16 A = 0, B = 0, C = 0;
};
struct FQuakeCDefinition
{
    uint16 Type = 0;
    uint16 Offset = 0;
    int32 Name = 0;
};
struct FQuakeCFunction
{
    int32 FirstStatement = 0;
    int32 ParameterStart = 0;
    int32 LocalCount = 0;
    int32 ParameterCount = 0;
    FString Name;
};

class FQuakeCProgram
{
public:
    bool Load(FString& OutError);
    void Reset();
    bool IsLoaded() const { return bLoaded; }
    int32 GetCRC() const { return CRC; }
    int32 GetStatementCount() const { return Statements.Num(); }
    int32 GetFunctionCount() const { return Functions.Num(); }
    int32 GetGlobalCount() const { return GlobalCount; }
    int32 GetEntityFieldCount() const { return EntityFields; }
    // A name written in the code (TEXT("solid")) is looked up by its text in
    // one step; see the definitions.
    int32 FindFunction(const FString& Name) const;
    int32 FindFunction(const TCHAR* Name) const;
    // Empty for an invalid index; used for diagnostics.
    FString GetFunctionName(int32 Function) const;
    // Return the prevalidated movetarget callback guard, if present. It returns
    // when other.<entity field> differs from self; output holds the field global.
    bool GetOtherEntityGuardFieldGlobal(int32 Function,int32& OutGlobal) const;
    int32 FindGlobal(const FString& Name) const;
    bool FindField(const FString& Name, FQuakeCDefinition& OutDefinition) const;
    bool FindField(const TCHAR* Name, FQuakeCDefinition& OutDefinition) const;
    // Which load of a program this is: none of any two loads share one.
    uint64 GetSerial() const { return Serial; }
    FString GetString(int32 Offset) const;
    const TArray<FQuakeCDefinition>& GetGlobalDefinitions() const { return GlobalDefinitions; }
    const TArray<FQuakeCDefinition>& GetFieldDefinitions() const { return FieldDefinitions; }

private:
    bool ComputeOtherEntityGuardFieldGlobal(int32 Function,int32& OutGlobal) const;
    TArray<FQuakeCStatement> Statements;
    TArray<FQuakeCFunction> Functions;
    TArray<FQuakeCDefinition> GlobalDefinitions, FieldDefinitions;
    TMap<FString, int32> FunctionIndex, GlobalIndex;
    TMap<FString, FQuakeCDefinition> FieldIndex;
    TMap<int32, int32> VerifiedOtherEntityGuards;
    int32 GlobalCount = 0, EntityFields = 0, CRC = 0;
    uint64 Serial = 0;
    bool bLoaded = false;
};

/** The program's globals, live. */
class FQuakeCRuntime
{
public:
    bool GetWord(int32 Offset, uint32& OutValue) const;
    bool GetFloat(int32 Offset, float& OutValue) const;
    FString GetString(int32 Offset) const;
};

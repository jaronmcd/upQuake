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
#include "QuakeCHost.h"
#include "QuakeLimits.h"

/** upQuake: the running server, as the bots need it. There is one. */
class FQuakeCServer
{
public:
    FQuakeCEntityHost& GetHost() { return Host; }
    FQuakeCRuntime& GetRuntime() { return Runtime; }
    const FQuakeCProgram& GetProgram() const { return Program; }
    FQuakeCProgram& GetMutableProgram() { return Program; }
    float GetTime() const;
    int32 GetMaxClients() const;
    // Opt-in, bounded observations of completed trigger callbacks for a
    // reserved client. Records never change QuakeC behavior and are scoped to
    // both the client and trigger generations.
    void EnableClientTriggerReceipts(int32 Entity);
    bool RecordsClientTrigger(int32 Entity) const;
    uint64 GetClientTriggerSequence(int32 Entity) const;
    bool HasClientTriggerReceipt(int32 Entity,int32 Trigger,uint64 TriggerGeneration,uint64 Since,const FVector& Destination,bool bRequireMovement=false) const;
    // Whether the client met the trigger at all, moved by it or not, and when last.
    bool HasClientTouched(int32 Entity,int32 Trigger,uint64 TriggerGeneration,uint64 Since,uint64* OutSequence=nullptr) const;
    void RecordClientTrigger(int32 Entity,uint64 EntityGeneration,int32 Trigger,uint64 TriggerGeneration,const FVector& Before,const FVector& After);
    // Changes each time a bot joins its slot.
    uint64 GetClientFrameGeneration(int32 Entity) const
    { return Entity >= 1 && Entity <= FQuakeLimits::MaxPlayers ? ClientFrameGenerations[Entity] : 0; }
    void NoteClientJoined(int32 Entity)
    { if (Entity >= 1 && Entity <= FQuakeLimits::MaxPlayers) ClientFrameGenerations[Entity] = ++ClientFrameSerial; }
    void ResetMap();

private:
    FQuakeCProgram Program;
    FQuakeCRuntime Runtime;
    FQuakeCEntityHost Host;
    struct FTriggerReceipt { uint64 Sequence=0,ClientGeneration=0,TriggerGeneration=0; int32 Trigger=0; FVector Before=FVector::ZeroVector,After=FVector::ZeroVector; };
    struct FTriggerReceiptLog { bool bEnabled=false; uint64 Sequence=0,Used=0; FTriggerReceipt Records[8]; };
    FTriggerReceiptLog TriggerReceipts[FQuakeLimits::MaxPlayers + 1];
    uint64 ClientFrameGenerations[FQuakeLimits::MaxPlayers + 1] = {};
    uint64 ClientFrameSerial = 0;
};

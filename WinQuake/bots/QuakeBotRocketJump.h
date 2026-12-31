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

class FQuakeCServer;
class FQuakeCHullTrace;
struct FQuakeCPlayerCommand;

/** A deliberately bounded rocket jump to a nearby raised floor, with the
 * rocket, blast and air control of whichever game the bot plays. Only issues
 * player input; the game owns the rocket, damage and momentum. */
class FQuakeBotRocketJump
{
public:
    bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        const FVector& Target,float Time,bool& bFound,FString& Error);
    bool Advance(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        float Time,FQuakeCPlayerCommand& Command,bool& bFinished,FString& Error);
    void Reset() { *this=FQuakeBotRocketJump(); }
    bool IsActive() const { return bActive; }
    bool Succeeded() const { return bSucceeded; }
    bool HasLaunched() const { return bLaunched; }
    const TCHAR* GetEnding() const { return Ending; }	// why it stopped, for the log
    const FVector& GetLanding() const { return Landing; }
    const FVector& GetTarget() const { return Target; }
    const TArray<FVector>& GetPath() const { return Path; }
private:
    const TCHAR* Ending=TEXT("");
    const FQuakeCServer* Owner=nullptr;
    const FQuakeCHullTrace* World=nullptr;
    int32 Client=0;
    uint64 Generation=0,Revision=0;
    FVector Start=FVector::ZeroVector,Landing=FVector::ZeroVector,Target=FVector::ZeroVector;
    TArray<FVector> Path;
    float Started=0.f,Launched=0.f,LastTime=0.f;
    bool bActive=false,bLaunched=false,bSucceeded=false,bReleased=false;
};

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

/** Observed-projectile avoidance, from all of them at once (FQuakeBotEvasion). Produces only a bounded horizontal wish move;
 * callers retain attack/aim and decide whether normal walking owns movement. */
class FQuakeBotDodge
{
public:
    bool Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        const FVector& ViewOffset,const FVector& ViewAngles,const FVector& Wish,float Time,float Skill,FVector& OutWorldMove,
        bool& bDodge,FString& Error);
    void Reset() { *this=FQuakeBotDodge(); }
    bool IsDodging() const { return bDodging; }
    int32 GetProjectile() const { return Projectile; }
private:
    struct FObservation { int32 Entity=0; uint64 Generation=0; float FirstSeen=0,LastSeen=0; double Urgency=0; };
    // How many it can keep track of
    static int32 MostAtOnce(float Skill) { return Skill<1.f ? 1 : Skill<2.f ? 3 : 6; }
    TArray<FObservation> Seen;
    const FQuakeCServer* Owner=nullptr;
    const FQuakeCHullTrace* World=nullptr;
    uint64 Generation=0,Revision=0;
    int32 Client=0,Projectile=INDEX_NONE;
    float LastTime=-1.f,NextScan=0.f;
    FVector LastDirection=FVector::ZeroVector;
    bool bDodging=false;
};

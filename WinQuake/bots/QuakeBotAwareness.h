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

// Damage is player feedback, not a second way to track an unseen opponent.
// Retain the impact snapshot only; normal sight still decides enemy identity.
class FQuakeBotAwareness
{
public:
    struct FDamageStimulus
    {
        float Amount=0.f,Time=-1000.f;
        bool bNewDamage=false,bHasDirection=false;
        FVector Direction=FVector::ZeroVector,Origin=FVector::ZeroVector;
    };
    bool UpdateDamage(FQuakeCServer& Server,int32 Client,const FVector& Origin,float Time,FString& Error);
    void Reset();
    const FDamageStimulus& GetDamage() const { return Damage; }
    bool IsAlert(float Time) const;
    bool GetDangerOrigin(float Time,FVector& Out) const;
    // Retain a visible current target through small distance fluctuations. A
    // substantially closer visible opponent still wins; lower score is better.
    static double TargetScore(double DistanceSquared,bool bCurrentTarget);
private:
    const FQuakeCServer* Owner=nullptr;
    int32 Entity=INDEX_NONE;
    uint64 Generation=0,FrameGeneration=0;
    float LastTime=-1.f,PreviousTake=0.f,PreviousSave=0.f;
    bool bHasBaseline=false,bWasAlive=false;
    FDamageStimulus Damage;
};

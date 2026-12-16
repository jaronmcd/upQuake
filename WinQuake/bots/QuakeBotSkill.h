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

/** Six experimental profiles interpolated over Quake's 0–3 skill range. */
struct FQuakeBotSkill
{
    float Reaction=0,MaxTurnSpeed=0,TurnAcceleration=0,FieldOfView=0,InvisibleRange=0,Memory=0;
    static FQuakeBotSkill FromValue(float Value)
    {
        static constexpr FQuakeBotSkill Profiles[6]={
            {.50f,120,360,120,128,1}, {.41f,156,570,130,256,1.5f},
            {.32f,198,800,140,384,2}, {.23f,252,1050,160,512,4},
            {.17f,306,1250,170,768,5}, {.12f,360,1440,180,1024,6}};
        const float Index=FMath::Clamp(Value,0.f,3.f)*(5.f/3.f);
        const int32 Low=FMath::Min(FMath::FloorToInt(Index),5),High=FMath::Min(Low+1,5);
        const float T=Index-Low; const auto& A=Profiles[Low]; const auto& B=Profiles[High];
        return {FMath::Lerp(A.Reaction,B.Reaction,T),FMath::Lerp(A.MaxTurnSpeed,B.MaxTurnSpeed,T),
            FMath::Lerp(A.TurnAcceleration,B.TurnAcceleration,T),FMath::Lerp(A.FieldOfView,B.FieldOfView,T),
            FMath::Lerp(A.InvisibleRange,B.InvisibleRange,T),FMath::Lerp(A.Memory,B.Memory,T)};
    }
};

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
struct FQuakeCHeardSound;
class FQuakeCHullTrace;

/** Basic view-cone geometry in Quake coordinates. Visibility still requires
 * a separate world/entity trace and gameplay-state checks. */
struct FQuakeBotSenses
{
    static bool InViewCone(const FVector& ViewAngles,const FVector& Direction,double HorizontalFovDegrees);
    // Reach scales how far the sound carries: what of it gets through the
    // walls and liquids between, by SoundReach.
    static bool CanHear(const FVector& Listener,int32 ListenerEntity,const FQuakeCHeardSound& Sound,float Time,float Reaction,
        float Reach=1.f);
    // How much of a sound made at Source reaches the Eye, by the same rules
    // the mixer shapes a player's hearing with: walls between muffle it, a
    // doorway's width round their edges lets some through, and a liquid's
    // surface between halves it. Walls is how hidden the line is, 0 to 1.
    static float SoundReach(const FQuakeCHullTrace& Trace,const FVector& Eye,const FVector& Source,float& Walls);
    // Gameplay illumination in Quake coordinates, using the map's baked light
    // and animated Quake styles regardless of the selected video mode.
    static int32 SampleLight(const FQuakeCHullTrace& Trace,const FVector& Position);
    // Close players remain visible even in an unlit place. Skill affects dark
    // vision modestly; normal bright-room vision retains the existing limit.
    static float SightRange(int32 Light,float Skill);
};

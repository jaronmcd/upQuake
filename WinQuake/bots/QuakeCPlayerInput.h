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

/** One client input command. View angles use Quake coordinates; movement is
 * Quake's usercmd forward/side speed after the client's speed and run keys. */
struct FQuakeCPlayerCommand
{
    FVector ViewAngles = FVector::ZeroVector; // pitch, yaw, roll in degrees
    bool bAttack = false;
    bool bJump = false;
    uint8 Impulse = 0;
    float ForwardMove = 0.f; // units per second
    float SideMove = 0.f;
    float UpMove = 0.f;
};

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

/** upQuake: the engine's console variables, read by name. */
class FQuakeCvars
{
public:
    static FQuakeCvars& Get();
    float GetFloat(const FString& Name, float Fallback = 0.f) const;
    // A name written in the code finds its cvar once; the value is read each time.
    float GetFloat(const TCHAR* Name, float Fallback = 0.f) const;
    FString GetString(const FString& Name) const;
    static FString EngineName(const FString& Name);
};

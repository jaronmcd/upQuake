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

class FQuakeCvars;

/** Captured once per map. Memory controls disk persistence; learning controls
 * whether bots may discover new routes during this match. */
struct FQuakeBotNavMemorySettings
{
    enum class EMode : uint8 { Off=0,ReadOnly=1,LearnSave=2 };
    EMode Mode=EMode::Off;
    bool bLearning=false;
    bool CanLoad() const { return Mode!=EMode::Off; }
    bool CanSave() const { return Mode==EMode::LearnSave; }
    static FQuakeBotNavMemorySettings Capture();
    // Explicit dependencies keep automation policy testable without changing
    // the process command line, user settings or automation's global state.
    static FQuakeBotNavMemorySettings Resolve(const TCHAR* CommandLine,const FQuakeCvars& Cvars,bool bAutomation);
};

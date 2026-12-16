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

class FQuakeBotRoster;
class FQuakeCMapWorld;
struct FQuakeCPlayerCommand;

/** upQuake: the running game, and its bots' clients. There is one. */
class FQuakeCGameWorld
{
public:
    bool IsActive() const;
    FQuakeCMapWorld* GetMap() const;
    // Scripted clients use reserved slots 2 through 16. Calls must be between frames.
    bool AddScriptedClient(int32 Entity, const FString& Name, int32 Colors, FString& Error);
    bool StageScriptedClientCommand(int32 Entity, const FQuakeCPlayerCommand& Command, FString& Error);
    bool RemoveScriptedClient(int32 Entity, FString& Error);
    void Shutdown();
    // While a level change is under way the bots keep their clients for the next level.
    bool bTransition = false;
    bool bShutdownRequested = false;

private:
    friend class FQuakeBotRoster;
    bool SetLocalBotTransitions(bool bEnabled,int32 ExpectedClients,FString& Error) { return true; }
};

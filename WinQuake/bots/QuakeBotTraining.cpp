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
#include "QuakeBotTraining.h"
#include "QuakeCServer.h"

TArray<FString> FQuakeBotTraining::MakePlaylist(TArray<FString> Maps, TFunctionRef<bool(const FString&)> CanPlay)
{
    Maps.Sort([](const FString& A,const FString& B) { return A.Compare(B,ESearchCase::IgnoreCase)<0; });
    TArray<FString> Result;
    for (const FString& Map : Maps)
        if (!Result.ContainsByPredicate([&](const FString& Existing) { return Existing.Equals(Map,ESearchCase::IgnoreCase); }) && CanPlay(Map))
            Result.Add(Map);
    return Result;
}

FString FQuakeBotTraining::NextMap(const TArray<FString>& Maps,const FString& Current,bool bCycle)
{
    if (!bCycle || Maps.IsEmpty()) return Current;
    const int32 Index=Maps.IndexOfByPredicate([&](const FString& Map) { return Map.Equals(Current,ESearchCase::IgnoreCase); });
    return Maps[(Index+1)%Maps.Num()];
}

void FQuakeBotTraining::Start(TArray<FString> InMaps,int32 InLimit)
{
    Maps=MoveTemp(InMaps); Limit=FMath::Clamp(InLimit,1,10000); bActive=!Maps.IsEmpty(); ResetRound();
}

bool FQuakeBotTraining::Observe(FQuakeCServer& Server,int32 Bots,double Now,FString& Error)
{
    if (!bActive || Winner>0) return true;
    FQuakeCDefinition Frags;
    if (!Server.GetProgram().FindField(TEXT("frags"),Frags)) { Error=TEXT("Training requires player scores"); return false; }
    auto& Host=Server.GetHost();
    for (int32 Entity=2; Entity<=FMath::Min(Bots+1,Server.GetMaxClients()); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 Word=0; float Score=0;
        if (!Host.ReadEntityField(Entity,Frags.Offset,1,&Word,Error)) return false;
        FMemory::Memcpy(&Score,&Word,sizeof(Score));
        if (FMath::IsFinite(Score) && Score>=Limit) { Winner=Entity; AdvanceAt=Now+5.0; break; }
    }
    return true;
}

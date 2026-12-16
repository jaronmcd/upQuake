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
#include "QuakeBotAwareness.h"
#include "QuakeCServer.h"

void FQuakeBotAwareness::Reset()
{
    Owner=nullptr; Entity=INDEX_NONE; Generation=FrameGeneration=0;
    LastTime=-1.f; PreviousTake=PreviousSave=0.f; bHasBaseline=bWasAlive=false;
    Damage={};
}

bool FQuakeBotAwareness::IsAlert(float Time) const
{
    const float Age=Time-Damage.Time;
    return FMath::IsFinite(Time) && Damage.Amount>0.f && Age>=0.f && Age<=1.5f;
}

bool FQuakeBotAwareness::GetDangerOrigin(float Time,FVector& Out) const
{
    Out=FVector::ZeroVector;
    const float Age=Time-Damage.Time;
    if (!FMath::IsFinite(Time) || Damage.Amount<=0.f || !Damage.bHasDirection || Age<0.f || Age>3.f) return false;
    Out=Damage.Origin; return true;
}

double FQuakeBotAwareness::TargetScore(double DistanceSquared,bool bCurrentTarget)
{
    if (!FMath::IsFinite(DistanceSquared) || DistanceSquared<0.0) return TNumericLimits<double>::Max();
    return DistanceSquared*(bCurrentTarget ? .70 : 1.0);
}

bool FQuakeBotAwareness::UpdateDamage(FQuakeCServer& Server,int32 Client,const FVector& Origin,float Time,FString& Error)
{
    Error.Reset();
    if (Client<1 || Client>Server.GetMaxClients() || !Server.GetHost().IsAlive(Client) ||
        Origin.ContainsNaN() || Origin.GetAbsMax()>MAX_flt || !FMath::IsFinite(Time))
    { Reset(); Error=TEXT("Invalid bot damage-awareness context"); return false; }
    const uint64 CurrentGeneration=Server.GetHost().GetEntityGeneration(Client);
    const uint64 CurrentFrameGeneration=Server.GetClientFrameGeneration(Client);
    if (Owner!=&Server || Entity!=Client || Generation!=CurrentGeneration || FrameGeneration!=CurrentFrameGeneration ||
        (LastTime>=0.f && Time<LastTime)) Reset();
    Owner=&Server; Entity=Client; Generation=CurrentGeneration; FrameGeneration=CurrentFrameGeneration; LastTime=Time;
    Damage.bNewDamage=false;

    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    const auto Number=[&](const TCHAR* Name,float& Out) {
        FQuakeCDefinition Field; uint32 Word=0; FString Ignored;
        if (!Program.FindField(Name,Field) || !Host.ReadEntityField(Client,Field.Offset,1,&Word,Ignored)) return false;
        FMemory::Memcpy(&Out,&Word,sizeof(Out)); return FMath::IsFinite(Out);
    };
    float Health=0.f,Dead=0.f,Take=0.f,Save=0.f;
    if (!Number(TEXT("health"),Health))
    { Damage={}; bHasBaseline=bWasAlive=false; return true; }
    Number(TEXT("deadflag"),Dead);
    if (Health<=0.f || Dead!=0.f)
    { Damage={}; bHasBaseline=bWasAlive=false; return true; }
    // These are optional feedback fields in non-stock programs. Missing or
    // malformed metadata disables awareness rather than breaking bot commands.
    if (!Number(TEXT("dmg_take"),Take) || !Number(TEXT("dmg_save"),Save) || Take<0.f || Save<0.f)
    { Damage={}; bHasBaseline=false; bWasAlive=true; return true; }
    if (!bHasBaseline || !bWasAlive)
    {
        PreviousTake=Take; PreviousSave=Save; bHasBaseline=bWasAlive=true;
        Damage={}; return true;
    }
    // Scripted clients retain accumulating counters. A clear starts a new
    // accumulation; rereading an unchanged lifetime total is not another hit.
    const float NewTake=Take>=PreviousTake ? Take-PreviousTake : Take;
    const float NewSave=Save>=PreviousSave ? Save-PreviousSave : Save;
    PreviousTake=Take; PreviousSave=Save;
    const float Amount=NewTake+NewSave;
    if (!FMath::IsFinite(Amount) || Amount<=0.f) return true;

    Damage={}; Damage.Amount=Amount; Damage.Time=Time; Damage.bNewDamage=true;
    FQuakeCDefinition Inflictor,Position,Mins,Maxs;
    uint32 SourceWord=0; FString Ignored;
    if (!Program.FindField(TEXT("dmg_inflictor"),Inflictor) ||
        !Host.ReadEntityField(Client,Inflictor.Offset,1,&SourceWord,Ignored) || SourceWord>MAX_int32) return true;
    const int32 Source=static_cast<int32>(SourceWord);
    // World and self damage have no remote opponent direction. Do not infer a
    // player identity from this field or keep looking the source up afterward.
    if (Source<=0 || Source==Client || !Host.IsAlive(Source) || !Program.FindField(TEXT("origin"),Position) ||
        !Program.FindField(TEXT("mins"),Mins) || !Program.FindField(TEXT("maxs"),Maxs)) return true;
    const auto Vector=[&](const FQuakeCDefinition& Field,FVector& Out) {
        uint32 Words[3]; float Values[3];
        if (!Host.ReadEntityField(Source,Field.Offset,3,Words,Ignored)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]);
        return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    };
    FVector SourcePosition,SourceMins,SourceMaxs;
    if (!Vector(Position,SourcePosition) || !Vector(Mins,SourceMins) || !Vector(Maxs,SourceMaxs)) return true;
    const FVector Center=SourcePosition+(SourceMins+SourceMaxs)*.5;
    if (Center.ContainsNaN() || Center.GetAbsMax()>MAX_flt) return true;
    const FVector Direction=(Center-Origin).GetSafeNormal();
    if (Direction.IsNearlyZero()) return true;
    Damage.bHasDirection=true; Damage.Direction=Direction; Damage.Origin=Center;
    return true;
}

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
#include "QuakeBotPlatforms.h"
#include "QuakeBotGeneratedNav.h"
#include "QuakeBotNavigation.h"
#include "QuakeBotButtons.h"
#include "QuakeCServer.h"
#include "Misc/DefaultValueHelper.h"

bool FQuakeBotPlatforms::IsDoorLift(FQuakeCServer& Server,int32 Entity,bool& bValid,FString& Error)
{
    bValid=false; auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    if (Entity<=Server.GetMaxClients() || !Host.IsAlive(Entity)) return true;
    FQuakeCDefinition Class; uint32 ClassWord=0;
    if (!Program.FindField(TEXT("classname"),Class) || !Host.ReadEntityField(Entity,Class.Offset,1,&ClassWord,Error) || ClassWord>MAX_int32) return false;
    const FString ClassName=Server.GetRuntime().GetString(int32(ClassWord));
    if (!QuakeBotDevices::IsDoor(ClassName)) return true;
    auto Number=[&](const TCHAR* Name,float& Value) {
        FQuakeCDefinition Field; uint32 Word=0;
        if (!Program.FindField(Name,Field) || !Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error)) return false;
        FMemory::Memcpy(&Value,&Word,4); return FMath::IsFinite(Value);
    };
    auto Vector=[&](const TCHAR* Name,FVector& Value) {
        FQuakeCDefinition Field; uint32 Words[3]; float V[3];
        if (!Program.FindField(Name,Field) || !Host.ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); Value=FVector(V[0],V[1],V[2]); return !Value.ContainsNaN();
    };
    auto Callback=[&](const TCHAR* FieldName,const TCHAR* Function,bool& Matches) {
        FQuakeCDefinition Field; uint32 Word=0;
        if (!Program.FindField(FieldName,Field) || !Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error)) return false;
        Matches=Word>0 && Word<=MAX_int32 && Program.GetFunctionName(int32(Word))==Function; return true;
    };
    bool Use=false,Blocked=false;
    if (!Callback(TEXT("use"),TEXT("door_use"),Use) || !Callback(TEXT("blocked"),TEXT("door_blocked"),Blocked)) return false;
    if (!Use || !Blocked) return true;
    for (const TCHAR* Name : {TEXT("target"),TEXT("killtarget")})
    {
        FQuakeCDefinition Field; uint32 Word=0;
        if (!Program.FindField(Name,Field) || !Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error) || Word>MAX_int32) return false;
        if (!Server.GetRuntime().GetString(int32(Word)).IsEmpty()) return true;
    }
    float Flags=0,Wait=0,Move=0,Solid=0,Speed=0,State=0; FVector Bottom,Top,Origin,Velocity;
    if (!Number(TEXT("spawnflags"),Flags) || !Number(TEXT("wait"),Wait) || !Number(TEXT("movetype"),Move) ||
        !Number(TEXT("solid"),Solid) || !Number(TEXT("speed"),Speed) || !Number(TEXT("state"),State) ||
        !Vector(TEXT("pos1"),Top) || !Vector(TEXT("pos2"),Bottom) || !Vector(TEXT("origin"),Origin) || !Vector(TEXT("velocity"),Velocity)) return false;
    const FVector Travel=Top-Bottom;
    if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || (int32(Flags)&33)!=0 ||
        Wait<1 || Wait>30 || Move!=7 || Solid!=4 || Speed<=0 || Speed>1000 || State<0 || State>3 || State!=FMath::FloorToFloat(State) ||
        Travel.SizeSquared2D()>.0001 || Travel.Z<32 || Travel.Z>FQuakeBotGeneratedNav::MaxPlatformTravel ||
        FMath::Abs(Origin.X-Bottom.X)>.01 || FMath::Abs(Origin.Y-Bottom.Y)>.01 || Origin.Z<Bottom.Z-.25 || Origin.Z>Top.Z+.25) return true;
    int32 Master=0; bool Linked=false; FQuakeCDefinition Enemy; uint32 Next=0;
    if (!FQuakeBotButtons::ResolveDoorOwner(Server,Entity,Master,Linked,Error) ||
        !Program.FindField(TEXT("enemy"),Enemy) || !Host.ReadEntityField(Entity,Enemy.Offset,1,&Next,Error)) return false;
    if (!Linked || Master!=Entity || Next!=uint32(Entity)) return true;
    if (State==0 || State==1)
    {
        if (!Velocity.IsNearlyZero(.01) || !Origin.Equals(State==0 ? Bottom : Top,.25)) return true;
        float Due=0,Local=0; bool Return=false;
        if (!Number(TEXT("nextthink"),Due) || !Number(TEXT("ltime"),Local)) return false;
        if (State==0)
        {
            if (!Callback(TEXT("think"),TEXT("door_go_down"),Return)) return false;
            if (!Return || Due<=Local || Due>Local+Wait+.1f) return true;
        }
        else if (Due>0.f) return true;
    }
    else
    {
        bool Think=false,Done=false; FVector Final; float Due=0,Local=0;
        if (!Callback(TEXT("think"),TEXT("SUB_CalcMoveDone"),Think) ||
            !Callback(TEXT("think1"),State==2 ? TEXT("door_hit_top") : TEXT("door_hit_bottom"),Done) ||
            !Vector(TEXT("finaldest"),Final) || !Number(TEXT("nextthink"),Due) || !Number(TEXT("ltime"),Local)) return false;
        if (!Think || !Done || Due<=Local || !Final.Equals(State==2 ? Bottom : Top,.01) ||
            Velocity.SizeSquared2D()>.0001 || FMath::Abs(Velocity.Z)>Speed+.01 || (State==2 ? Velocity.Z>.01 : Velocity.Z<-.01)) return true;
    }
    bValid=true; return true;
}

bool FQuakeBotPlatforms::Build(const FQuakeBotNavigation& Graph,FQuakeCServer& InServer,FString& Error)
{
    Error.Reset(); Entries.Reset(); Server=&InServer;
    const auto& Program=Server->GetProgram(); auto& Host=Server->GetHost();
    FQuakeCDefinition Class,Solid,Min,Max,Enemy,Touch,Model,Origin,Bottom,Top;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max)) return true;
    ClassOffset=Class.Offset; SolidOffset=Solid.Offset; MinOffset=Min.Offset; MaxOffset=Max.Offset;
    EnemyOffset=Program.FindField(TEXT("enemy"),Enemy) ? Enemy.Offset : INDEX_NONE;
    TouchOffset=Program.FindField(TEXT("touch"),Touch) ? Touch.Offset : INDEX_NONE;
    ModelOffset=Program.FindField(TEXT("model"),Model) ? Model.Offset : INDEX_NONE;
    OriginOffset=Program.FindField(TEXT("origin"),Origin) ? Origin.Offset : INDEX_NONE;
    BottomOffset=Program.FindField(TEXT("pos2"),Bottom) ? Bottom.Offset : INDEX_NONE;
    TopOffset=Program.FindField(TEXT("pos1"),Top) ? Top.Offset : INDEX_NONE;
    auto ReadVector=[&](int32 Entity,int32 Offset,FVector& Out) {
        uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(Entity,Offset,3,Words,Error)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    };
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    for (int32 From=0; From<Nodes.Num(); ++From)
        for (int32 Edge=Nodes[From].FirstLink; Edge<Nodes[From].FirstLink+Nodes[From].LinkCount; ++Edge)
        {
            const auto& Link=Links[Edge];
            if (Link.Type!=6 || !Graph.GetTraversals().IsValidIndex(Link.Traversal)) continue;
            const auto& Traversal=Graph.GetTraversals()[Link.Traversal];
            const float Rise=static_cast<float>(Graph.GetVersion()==0 ? Traversal.Points[2].Z-Traversal.Points[1].Z :
                Nodes[Link.Target].Origin.Z-Nodes[From].Origin.Z);
            if (Rise<=0 || Rise>FQuakeBotGeneratedNav::MaxPlatformTravel) continue;
            int32 Matches=0; FEntry Match;
            for (const auto& Binding : Graph.GetEntityLinks())
            {
                if (Binding.Link!=Edge) continue;
                for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
                {
                    if (!Host.IsAlive(Entity)) continue;
                    if (Graph.GetVersion()==0 && (Binding.Entity!=Entity || Host.GetEntityGeneration(Entity)!=Binding.EntityGeneration ||
                        Binding.Trigger<=0 || Binding.ModelIndex<=0 || EnemyOffset==INDEX_NONE || TouchOffset==INDEX_NONE || ModelOffset==INDEX_NONE)) continue;
                    uint32 Name=0,SolidWord=0; float SolidValue=0; FVector CurrentMin,CurrentMax;
                    if (!Host.ReadEntityField(Entity,ClassOffset,1,&Name,Error) || Name>MAX_int32 ||
                        !Host.ReadEntityField(Entity,SolidOffset,1,&SolidWord,Error)) return false;
                    const FString DeviceClass=Server->GetRuntime().GetString(static_cast<int32>(Name));
                    bool DoorLift=false;
                    if (QuakeBotDevices::IsDoor(DeviceClass))
                    {
                        if (Graph.GetVersion()==0) continue;
                        if (!IsDoorLift(*Server,Entity,DoorLift,Error)) return false;
                    }
                    if (!QuakeBotDevices::IsPlat(DeviceClass) && !DoorLift) continue;
                    if (Graph.GetVersion()==0)
                    {
                        uint32 ModelWord=0;
                        if (!Host.ReadEntityField(Entity,ModelOffset,1,&ModelWord,Error) || ModelWord>MAX_int32) return false;
                        if (Server->GetRuntime().GetString(static_cast<int32>(ModelWord))!=FString::Printf(TEXT("*%d"),Binding.ModelIndex)) continue;
                    }
                    FMemory::Memcpy(&SolidValue,&SolidWord,sizeof(SolidValue)); if (SolidValue!=4.f) continue;
                    if (!ReadVector(Entity,MinOffset,CurrentMin) || !ReadVector(Entity,MaxOffset,CurrentMax)) return false;
                    FBox Captured(Binding.Mins,Binding.Maxs);
                    FBox Base=FBox(ForceInit); FVector BottomOrigin=FVector::ZeroVector,TopOrigin=FVector::ZeroVector;
                    int32 ModelIndex=Binding.ModelIndex; float MaxRise=Rise;
                    if (Graph.GetVersion()==0)
                    {
                        // A live lift may have moved after the worker captured
                        // the graph. Preserve the captured lower-deck bounds
                        // and accept only the same brush translated vertically
                        // within this link's screened rise.
                        // The snapshot itself may have captured the lift in
                        // motion. Traversal point 1 is the lower deck minus
                        // one unit, independent of that capture position.
                        const double Shift=Traversal.Points[1].Z+1.0-Captured.Max.Z;
                        Captured.Min.Z+=Shift; Captured.Max.Z+=Shift;
                        if (!FVector(CurrentMin.X,CurrentMin.Y,0).Equals(FVector(Captured.Min.X,Captured.Min.Y,0),1.f) ||
                            !FVector(CurrentMax.X,CurrentMax.Y,0).Equals(FVector(Captured.Max.X,Captured.Max.Y,0),1.f) ||
                            !FMath::IsNearlyEqual(CurrentMax.Z-CurrentMin.Z,Captured.Max.Z-Captured.Min.Z,1.f) ||
                            CurrentMin.Z<Captured.Min.Z-2 || CurrentMin.Z>Captured.Min.Z+Rise+32) continue;
                        Base=Captured;
                    }
                    else
                    {
                        // NAV bounds capture a pose, not a permanent location.
                        // Recognize the same vertical plat while it is moving
                        // or upstairs, without treating an absent deck as ready
                        // to board. The navigator still checks its live height.
                        if (OriginOffset==INDEX_NONE || BottomOffset==INDEX_NONE || TopOffset==INDEX_NONE || ModelOffset==INDEX_NONE) continue;
                        FVector CurrentOrigin; uint32 ModelWord=0;
                        if (!ReadVector(Entity,OriginOffset,CurrentOrigin) || !ReadVector(Entity,BottomOffset,BottomOrigin) ||
                            !ReadVector(Entity,TopOffset,TopOrigin) || !Host.ReadEntityField(Entity,ModelOffset,1,&ModelWord,Error) || ModelWord>MAX_int32) return false;
                        const FString ModelName=Server->GetRuntime().GetString(static_cast<int32>(ModelWord));
                        if (!ModelName.StartsWith(TEXT("*")) || !FDefaultValueHelper::ParseInt(*ModelName.Mid(1),ModelIndex) || ModelIndex<=0) continue;
                        const FVector Travel=TopOrigin-BottomOrigin;
                        if (FMath::Abs(Travel.X)>.01 || FMath::Abs(Travel.Y)>.01 || Travel.Z<=0 || Travel.Z>FQuakeBotGeneratedNav::MaxPlatformTravel ||
                            FMath::Abs(Travel.Z-Rise)>32 || FMath::Abs(CurrentOrigin.X-BottomOrigin.X)>.01 ||
                            FMath::Abs(CurrentOrigin.Y-BottomOrigin.Y)>.01 || CurrentOrigin.Z<BottomOrigin.Z-1 || CurrentOrigin.Z>TopOrigin.Z+1) continue;
                        Base=FBox(CurrentMin+BottomOrigin-CurrentOrigin,CurrentMax+BottomOrigin-CurrentOrigin);
                        const double CaptureShift=Captured.Min.Z-Base.Min.Z;
                        if (!FVector(Captured.Min.X,Captured.Min.Y,0).Equals(FVector(Base.Min.X,Base.Min.Y,0),1.f) ||
                            !FVector(Captured.Max.X,Captured.Max.Y,0).Equals(FVector(Base.Max.X,Base.Max.Y,0),1.f) ||
                            !FMath::IsNearlyEqual(Captured.Max.Z-Captured.Min.Z,Base.Max.Z-Base.Min.Z,1.f) ||
                            CaptureShift<-1 || CaptureShift>Travel.Z+1) continue;
                        MaxRise=static_cast<float>(Travel.Z);
                    }
                    if (FMath::Abs(Nodes[From].Origin.Z-Base.Max.Z)>16) continue;
                    const FVector Board=Traversal.Points[1];
                    if (Graph.GetVersion()!=0 && (Board.X<CurrentMin.X || Board.X>CurrentMax.X ||
                        Board.Y<CurrentMin.Y || Board.Y>CurrentMax.Y || FMath::Abs(Board.Z-Base.Max.Z)>16)) continue;
                    if (Graph.GetVersion()==0 && Base.ComputeSquaredDistanceToPoint(Nodes[From].Origin)>192.0*192.0) continue;
                    uint32 TriggerTouch=0;
                    if (Binding.Trigger>0)
                    {
                        if (TouchOffset==INDEX_NONE || !Host.IsAlive(Binding.Trigger) ||
                            Host.GetEntityGeneration(Binding.Trigger)!=Binding.TriggerGeneration) continue;
                        if (!Host.ReadEntityField(Binding.Trigger,TouchOffset,1,&TriggerTouch,Error)) return false;
                        if (TriggerTouch==0) continue;
                    }
                    ++Matches; Match={Entity,Host.GetEntityGeneration(Entity),Base,MaxRise,
                        Binding.Trigger,ModelIndex,Binding.TriggerGeneration,Binding.TriggerBounds,TriggerTouch,
                        BottomOrigin,TopOrigin,Graph.GetVersion()!=0,DoorLift};
                }
            }
            if (Matches==1) Entries.Add(Edge,Match);
        }
    return true;
}

bool FQuakeBotPlatforms::GetBounds(int32 Link,FBox& Bounds) const
{
    const FEntry* Entry=Entries.Find(Link); if (!Server || !Entry) return false;
    auto& Host=Server->GetHost();
    if (!Host.IsAlive(Entry->Entity) || Host.GetEntityGeneration(Entry->Entity)!=Entry->Generation) return false;
    FString Ignored; uint32 Name=0,Word=0,Words[3]; float Solid=0,V[3]; FVector Min,Max;
    if (!Host.ReadEntityField(Entry->Entity,ClassOffset,1,&Name,Ignored) || Name>MAX_int32 ||
        !Host.ReadEntityField(Entry->Entity,SolidOffset,1,&Word,Ignored)) return false;
    const FString Class=Server->GetRuntime().GetString(static_cast<int32>(Name));
    if (Entry->bDoorLift)
    {
        bool Valid=false; if (!QuakeBotDevices::IsDoor(Class) || !IsDoorLift(*Server,Entry->Entity,Valid,Ignored) || !Valid) return false;
    }
    else if (!QuakeBotDevices::IsPlat(Class)) return false;
    FMemory::Memcpy(&Solid,&Word,sizeof(Solid)); if (Solid!=4.f) return false;
    if (!Host.ReadEntityField(Entry->Entity,MinOffset,3,Words,Ignored)) return false;
    FMemory::Memcpy(V,Words,sizeof(V)); Min=FVector(V[0],V[1],V[2]);
    if (!Host.ReadEntityField(Entry->Entity,MaxOffset,3,Words,Ignored)) return false;
    FMemory::Memcpy(V,Words,sizeof(V)); Max=FVector(V[0],V[1],V[2]);
    if (Min.ContainsNaN() || Max.ContainsNaN() || Min.GetAbsMax()>MAX_flt || Max.GetAbsMax()>MAX_flt ||
        !FVector(Min.X,Min.Y,0).Equals(FVector(Entry->Base.Min.X,Entry->Base.Min.Y,0),1.f) ||
        !FVector(Max.X,Max.Y,0).Equals(FVector(Entry->Base.Max.X,Entry->Base.Max.Y,0),1.f) ||
        !FMath::IsNearlyEqual(Max.Z-Min.Z,Entry->Base.Max.Z-Entry->Base.Min.Z,1.f) ||
        Min.Z<Entry->Base.Min.Z-2 || Min.Z>Entry->Base.Min.Z+Entry->MaxRise+32) return false;
    if (Entry->ModelIndex>0)
    {
        uint32 ModelWord=0;
        if (ModelOffset==INDEX_NONE || !Host.ReadEntityField(Entry->Entity,ModelOffset,1,&ModelWord,Ignored) || ModelWord>MAX_int32 ||
            Server->GetRuntime().GetString(static_cast<int32>(ModelWord))!=FString::Printf(TEXT("*%d"),Entry->ModelIndex)) return false;
    }
    if (Entry->bValidateTrack)
    {
        auto Vector=[&](int32 Offset,FVector& Out) {
            if (Offset==INDEX_NONE || !Host.ReadEntityField(Entry->Entity,Offset,3,Words,Ignored)) return false;
            FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
        };
        FVector Origin,Bottom,Top;
        if (!Vector(OriginOffset,Origin) || !Vector(BottomOffset,Bottom) || !Vector(TopOffset,Top) ||
            !Bottom.Equals(Entry->BottomOrigin,.01) || !Top.Equals(Entry->TopOrigin,.01) ||
            FMath::Abs(Origin.X-Bottom.X)>.01 || FMath::Abs(Origin.Y-Bottom.Y)>.01 || Origin.Z<Bottom.Z-1 || Origin.Z>Top.Z+1 ||
            !Min.Equals(Entry->Base.Min+Origin-Bottom,1.0) || !Max.Equals(Entry->Base.Max+Origin-Bottom,1.0)) return false;
    }
    if (Entry->Trigger>0)
    {
        if (EnemyOffset==INDEX_NONE || TouchOffset==INDEX_NONE || ModelOffset==INDEX_NONE || !Host.IsAlive(Entry->Trigger) ||
            Host.GetEntityGeneration(Entry->Trigger)!=Entry->TriggerGeneration) return false;
        uint32 TriggerSolid=0,Enemy=0,Touch=0; float TriggerSolidity=0; FVector A,B;
        if (!Host.ReadEntityField(Entry->Trigger,SolidOffset,1,&TriggerSolid,Ignored) ||
            !Host.ReadEntityField(Entry->Trigger,EnemyOffset,1,&Enemy,Ignored) ||
            !Host.ReadEntityField(Entry->Trigger,TouchOffset,1,&Touch,Ignored) ||
            !Host.ReadEntityField(Entry->Trigger,MinOffset,3,Words,Ignored)) return false;
        FMemory::Memcpy(&TriggerSolidity,&TriggerSolid,sizeof(TriggerSolidity)); FMemory::Memcpy(V,Words,sizeof(V)); A=FVector(V[0],V[1],V[2]);
        if (!Host.ReadEntityField(Entry->Trigger,MaxOffset,3,Words,Ignored)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); B=FVector(V[0],V[1],V[2]);
        if (TriggerSolidity!=1.f || Enemy!=static_cast<uint32>(Entry->Entity) || Touch==0 || Touch!=Entry->TriggerTouch ||
            !A.Equals(Entry->TriggerBounds.Min,.01) || !B.Equals(Entry->TriggerBounds.Max,.01)) return false;
    }
    Bounds=FBox(Min,Max); return true;
}

bool FQuakeBotPlatforms::GetPlatform(int32 Link,int32& Entity,FBox& Bounds) const
{
    if (!GetBounds(Link,Bounds)) return false;
    const FEntry* Entry=Entries.Find(Link);
    if (!Entry) return false;
    Entity=Entry->Entity; return true;
}

bool FQuakeBotPlatforms::FindButton(FQuakeCServer& Server,int32 Platform,FButtonLink& Out,bool& bFound,FString& Error)
{
    Error.Reset(); bFound=false; Out=FButtonLink{};
    auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    FQuakeCDefinition Class,TargetName,Target,Touch,Use,Solid,State,KillTarget;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("targetname"),TargetName) ||
        !Program.FindField(TEXT("target"),Target) || !Program.FindField(TEXT("touch"),Touch) ||
        !Program.FindField(TEXT("use"),Use) || !Program.FindField(TEXT("solid"),Solid) || !Program.FindField(TEXT("state"),State) ||
        !Program.FindField(TEXT("killtarget"),KillTarget)) return true;
    if (Platform<=Server.GetMaxClients() || !Host.IsAlive(Platform)) return true;
    auto Word=[&](int32 Entity,const FQuakeCDefinition& Field,uint32& Value) {
        return Host.ReadEntityField(Entity,Field.Offset,1,&Value,Error);
    };
    auto Text=[&](int32 Entity,const FQuakeCDefinition& Field,FString& Value) {
        uint32 W=0; if (!Word(Entity,Field,W)) return false;
        if (W>MAX_int32) { Error=TEXT("Invalid platform button string"); return false; }
        Value=Server.GetRuntime().GetString(static_cast<int32>(W)); return true;
    };
    FString PlatformClass,Name; uint32 UseWord=0,SolidWord=0,StateWord=0; float Solidity=0,PlatformState=0;
    if (!Text(Platform,Class,PlatformClass) || !Text(Platform,TargetName,Name) ||
        !Word(Platform,Use,UseWord) || !Word(Platform,Solid,SolidWord) || !Word(Platform,State,StateWord)) return false;
    FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
    FMemory::Memcpy(&PlatformState,&StateWord,sizeof(PlatformState));
    // Stock plat_use faults the game if a target-enabled platform is not in
    // its initial STATE_UP (2). Never issue an action for any other state.
    if (!QuakeBotDevices::IsPlat(PlatformClass) || Name.IsEmpty() || Solidity!=4.f || PlatformState!=2.f || UseWord==0 || UseWord>MAX_int32 ||
        Program.GetFunctionName(static_cast<int32>(UseWord))!=TEXT("plat_use")) return true;
    int32 TargetCount=0,ButtonCount=0,Button=INDEX_NONE; uint32 ButtonTouch=0;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString EntityName,EntityClass,EntityTarget,Kill;
        if (!Text(Entity,TargetName,EntityName) || !Text(Entity,Class,EntityClass)) return false;
        if (EntityName==Name) ++TargetCount;
        if (EntityClass!=TEXT("func_button")) continue;
        if (!Text(Entity,Target,EntityTarget)) return false;
        if (EntityTarget!=Name) continue;
        ++ButtonCount; Button=Entity;
        if (!Word(Entity,Touch,ButtonTouch) || !Word(Entity,Solid,SolidWord) || !Text(Entity,KillTarget,Kill)) return false;
        FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
        if (!Kill.IsEmpty() || Solidity!=4.f || ButtonTouch==0 || ButtonTouch>MAX_int32 ||
            Program.GetFunctionName(static_cast<int32>(ButtonTouch))!=TEXT("button_touch")) Button=INDEX_NONE;
    }
    if (TargetCount!=1 || ButtonCount!=1 || Button==INDEX_NONE) return true;
    Out.Platform=Platform; Out.Button=Button; Out.PlatformGeneration=Host.GetEntityGeneration(Platform);
    Out.ButtonGeneration=Host.GetEntityGeneration(Button); Out.PlatformUse=UseWord; Out.ButtonTouch=ButtonTouch;
    Out.TargetName=MoveTemp(Name); bFound=true; return true;
}

bool FQuakeBotPlatforms::ValidateButton(FQuakeCServer& Server,const FButtonLink& Link,bool& bValid,FString& Error)
{
    bValid=false; Error.Reset(); auto& Host=Server.GetHost();
    if (!Host.IsAlive(Link.Platform) || !Host.IsAlive(Link.Button) ||
        Host.GetEntityGeneration(Link.Platform)!=Link.PlatformGeneration || Host.GetEntityGeneration(Link.Button)!=Link.ButtonGeneration)
        return true;
    FButtonLink Current; bool bFound=false;
    if (!FindButton(Server,Link.Platform,Current,bFound,Error)) return false;
    bValid=bFound && Current.Button==Link.Button && Current.ButtonGeneration==Link.ButtonGeneration &&
        Current.TargetName==Link.TargetName && Current.PlatformUse==Link.PlatformUse && Current.ButtonTouch==Link.ButtonTouch;
    return true;
}

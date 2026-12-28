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
#include "QuakeBotTeleports.h"
#include "QuakeCServer.h"

bool FQuakeBotTeleports::Build(const FQuakeBotNavigation& Graph,FQuakeCServer& InServer,FString& Error)
{
    Error.Reset(); Entries.Reset(); Pads.Reset(); Server=&InServer; SolidOffset=TouchOffset=INDEX_NONE;
    const FQuakeCProgram& Program=Server->GetProgram(); auto& Host=Server->GetHost();
    FQuakeCDefinition Class,Target,TargetName,Origin,Min,Max,Solid,Touch;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("target"),Target) ||
        !Program.FindField(TEXT("targetname"),TargetName) || !Program.FindField(TEXT("origin"),Origin) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("touch"),Touch))
        return true; // A nonstandard program simply has no verified teleport links.
    SolidOffset=Solid.Offset; TouchOffset=Touch.Offset; ClassOffset=Class.Offset; TargetOffset=Target.Offset; TargetNameOffset=TargetName.Offset;
    MinOffset=Min.Offset; MaxOffset=Max.Offset; OriginOffset=Origin.Offset;
    auto Text=[&](int32 Entity,const FQuakeCDefinition& Field,FString& Out) {
        uint32 Word=0; if (!Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error) || Word>MAX_int32) return false;
        Out=Server->GetRuntime().GetString(static_cast<int32>(Word)); return true;
    };
    auto Vector=[&](int32 Entity,const FQuakeCDefinition& Field,FVector& Out) {
        uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    };
    struct FTrigger { int32 Entity; uint64 Generation; uint32 Touch; FString Target; FVector Min,Max; };
    struct FDestination { int32 Entity; uint64 Generation; FString Name; FVector Origin; };
    TArray<FTrigger> Triggers; TArray<FDestination> Destinations;
    for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Name; if (!Text(Entity,Class,Name)) return false;
        if (Name==TEXT("trigger_teleport"))
        {
            FTrigger T{Entity,Host.GetEntityGeneration(Entity),0,{},FVector::ZeroVector,FVector::ZeroVector};
            if (!Text(Entity,Target,T.Target) || !Vector(Entity,Min,T.Min) || !Vector(Entity,Max,T.Max) ||
                !Host.ReadEntityField(Entity,Touch.Offset,1,&T.Touch,Error)) return false;
            if (!T.Target.IsEmpty() && T.Touch!=0) Triggers.Add(MoveTemp(T));
        }
        else if (Name==TEXT("info_teleport_destination"))
        {
            FDestination D{Entity,Host.GetEntityGeneration(Entity),{},FVector::ZeroVector};
            if (!Text(Entity,TargetName,D.Name) || !Vector(Entity,Origin,D.Origin)) return false;
            if (!D.Name.IsEmpty()) Destinations.Add(MoveTemp(D));
        }
    }
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    // A pad's own bounds and throw say which it is.
    TArray<FEntry> Live; Live.SetNum(Graph.GetPads().Num());
    if (!Live.IsEmpty())
        for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
        {
            if (!Host.IsAlive(Entity)) continue;
            FQuakeBotGeneratedNav::FPad Found; bool bPad=false;
            if (!FQuakeBotGeneratedNav::ReadPad(*Server,Entity,Found,bPad,Error)) return false;
            if (!bPad) continue;
            for (int32 I=0; I<Live.Num(); ++I)
            {
                const auto& Pad=Graph.GetPads()[I];
                if (Live[I].bPad || !Pad.Same(Found)) continue;
                FEntry& Entry=Live[I]; Entry.bPad=true; Entry.Trigger=Entity; Entry.TriggerGeneration=Host.GetEntityGeneration(Entity);
                Entry.Min=Found.Bounds.Min; Entry.Max=Found.Bounds.Max; Entry.Center=Found.Bounds.GetCenter(); Entry.Pad=Pad;
                Pads.Add({Entity,Entry.TriggerGeneration,Pad}); break;
            }
        }
    for (const auto& Link : Graph.GetPadLinks())
        if (Live.IsValidIndex(Link.Pad) && Live[Link.Pad].bPad)
        { FEntry Entry=Live[Link.Pad]; Entry.DestinationOrigin=Link.Landing; Entries.Add(Link.Link,Entry); }
    const double EntryPadding=Graph.GetVersion()==0 ? FQuakeBotGeneratedNav::TeleportApproachPadding : 32.0;
    for (int32 Node=0; Node<Nodes.Num(); ++Node)
        for (int32 I=0; I<Nodes[Node].LinkCount; ++I)
        {
            const int32 Edge=Nodes[Node].FirstLink+I; const auto& Link=Links[Edge];
            if (Link.Type!=2 || Graph.FindPadLink(Edge)) continue;
            const FVector Start=Nodes[Node].Origin+FVector(0,0,24),End=Nodes[Link.Target].Origin;
            FEntry Match; int32 Matches=0;
            for (const FTrigger& Trigger : Triggers)
            {
                if (Start.X<Trigger.Min.X-EntryPadding || Start.X>Trigger.Max.X+EntryPadding || Start.Y<Trigger.Min.Y-EntryPadding || Start.Y>Trigger.Max.Y+EntryPadding ||
                    Start.Z+32<Trigger.Min.Z || Start.Z-24>Trigger.Max.Z) continue;
                for (const FDestination& Destination : Destinations)
                {
                    if (Trigger.Target!=Destination.Name || FVector::Dist2D(End,Destination.Origin)>160 || FMath::Abs(End.Z-Destination.Origin.Z)>96) continue;
                    ++Matches; Match={Trigger.Entity,Destination.Entity,Trigger.Generation,Destination.Generation,Trigger.Touch,
                        (Trigger.Min+Trigger.Max)*.5,Trigger.Min,Trigger.Max,Destination.Origin,Trigger.Target};
                }
            }
            if (Matches==1) Entries.Add(Edge,Match);
        }
    return true;
}

bool FQuakeBotTeleports::GetEntry(int32 Link,FVector& Center,FVector* OutDestination,FBox* OutTriggerBounds,int32* OutTriggerEntity) const
{
    const FEntry* Entry=Entries.Find(Link);
    if (!Server || !Entry || SolidOffset==INDEX_NONE || TouchOffset==INDEX_NONE) return false;
    auto& Host=Server->GetHost();
    if (Entry->bPad)
    {
        FString PadError; FQuakeBotGeneratedNav::FPad Found; bool bPad=false;
        // Under another gravity one throws a player somewhere else.
        if (!Host.IsAlive(Entry->Trigger) || Host.GetEntityGeneration(Entry->Trigger)!=Entry->TriggerGeneration ||
            !FQuakeBotGeneratedNav::ReadPad(*Server,Entry->Trigger,Found,bPad,PadError) || !bPad || !Found.Same(Entry->Pad) ||
            FMath::Abs(Found.Gravity-Entry->Pad.Gravity)>.5) return false;
        Center=Entry->Center; if (OutDestination) *OutDestination=Entry->DestinationOrigin;
        if (OutTriggerBounds) *OutTriggerBounds=FBox(Entry->Min,Entry->Max);
        if (OutTriggerEntity) *OutTriggerEntity=Entry->Trigger;
        return true;
    }
    if (!Host.IsAlive(Entry->Trigger) || !Host.IsAlive(Entry->Destination) ||
        Host.GetEntityGeneration(Entry->Trigger)!=Entry->TriggerGeneration ||
        Host.GetEntityGeneration(Entry->Destination)!=Entry->DestinationGeneration) return false;
    uint32 Word=0; float Solid=0; FString Ignored;
    if (!Host.ReadEntityField(Entry->Trigger,SolidOffset,1,&Word,Ignored)) return false;
    FMemory::Memcpy(&Solid,&Word,sizeof(Solid));
    if (Solid!=1.f) return false; // SOLID_TRIGGER
    if (!Host.ReadEntityField(Entry->Trigger,TouchOffset,1,&Word,Ignored) || Word!=Entry->Touch || Word==0) return false;
    auto ReadText=[&](int32 Entity,int32 Offset,FString& Value) {
        uint32 TextWord=0; if (!Host.ReadEntityField(Entity,Offset,1,&TextWord,Ignored) || TextWord>MAX_int32) return false;
        Value=Server->GetRuntime().GetString(static_cast<int32>(TextWord)); return true;
    };
    auto ReadVector=[&](int32 Entity,int32 Offset,FVector& Value) {
        uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(Entity,Offset,3,Words,Ignored)) return false;
        FMemory::Memcpy(V,Words,sizeof(V)); Value=FVector(V[0],V[1],V[2]); return !Value.ContainsNaN();
    };
    FString TriggerClass,DestinationClass,Target,Name; FVector Min,Max,Destination;
    if (!ReadText(Entry->Trigger,ClassOffset,TriggerClass) || !ReadText(Entry->Destination,ClassOffset,DestinationClass) ||
        TriggerClass!=TEXT("trigger_teleport") || DestinationClass!=TEXT("info_teleport_destination") ||
        !ReadText(Entry->Trigger,TargetOffset,Target) || !ReadText(Entry->Destination,TargetNameOffset,Name) ||
        Target!=Entry->TargetName || Name!=Entry->TargetName || !ReadVector(Entry->Trigger,MinOffset,Min) ||
        !ReadVector(Entry->Trigger,MaxOffset,Max) || !ReadVector(Entry->Destination,OriginOffset,Destination) ||
        !Min.Equals(Entry->Min,.01) || !Max.Equals(Entry->Max,.01) || !Destination.Equals(Entry->DestinationOrigin,.01)) return false;
    Center=Entry->Center; if (OutDestination) *OutDestination=Entry->DestinationOrigin;
    if (OutTriggerBounds) *OutTriggerBounds=FBox(Entry->Min,Entry->Max);
    if (OutTriggerEntity) *OutTriggerEntity=Entry->Trigger;
    return true;
}

bool FQuakeBotTeleports::WasTriggeredSince(int32 Link,int32 Client,uint64 Sequence) const
{
    const FEntry* Entry=Entries.Find(Link); FVector Center,Destination;
    if (Entry && Entry->bPad)
    {
        return Server->HasClientTouched(Client,Entry->Trigger,Entry->TriggerGeneration,Sequence);
    }
    return Entry && GetEntry(Link,Center,&Destination) &&
        Server->HasClientTriggerReceipt(Client,Entry->Trigger,Entry->TriggerGeneration,Sequence,Destination,true);
}

bool FQuakeBotTeleports::IsPad(int32 Link) const
{
    const FEntry* Entry=Entries.Find(Link);
    return Entry && Entry->bPad;
}

bool FQuakeBotTeleports::GetFlight(int32 Client,uint64 Sequence,FQuakeBotGeneratedNav::FPad& Out) const
{
    if (!Server) return false;
    uint64 Latest=0;
    for (const FLivePad& Pad : Pads)
    {
        uint64 At=0;
        if (Server->HasClientTouched(Client,Pad.Entity,Pad.Generation,Sequence,&At) && At>Latest) { Latest=At; Out=Pad.Pad; }
    }
    return Latest>0;
}

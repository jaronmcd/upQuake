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
#include "QuakeBotPickups.h"
#include "QuakeBotArms.h"
#include "QuakeBotNavigator.h"
#include "QuakeBotSenses.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"


namespace
{
    constexpr float MegaGrace=5.f,FullMegaDecay=MegaGrace+100.f;

    float NativeRespawnDelay(const FString& Class,const FQuakeBotGoals::FPickupInfo& Pickup,
        int32 Touch,const FQuakeCProgram& Program)
    {
        if (Touch<=0) return 0.f;
        if (Class==TEXT("item_health") && !Pickup.bMegaHealth && Touch==Program.FindFunction(TEXT("health_touch"))) return 20.f;
        if ((Class==TEXT("item_armor1") || Class==TEXT("item_armor2") || Class==TEXT("item_armorInv")) &&
            Touch==Program.FindFunction(TEXT("armor_touch"))) return 20.f;
        if ((Class==TEXT("item_shells") || Class==TEXT("item_spikes") || Class==TEXT("item_rockets") || Class==TEXT("item_cells")) &&
            Touch==Program.FindFunction(TEXT("ammo_touch"))) return 30.f;
        if ((Class==TEXT("weapon_supershotgun") || Class==TEXT("weapon_nailgun") || Class==TEXT("weapon_supernailgun") ||
            Class==TEXT("weapon_grenadelauncher") || Class==TEXT("weapon_rocketlauncher") || Class==TEXT("weapon_lightning")) &&
            Touch==Program.FindFunction(TEXT("weapon_touch"))) return 30.f;
        // items.qc's powerup_touch: five minutes for the pentagram and the ring, one for the rest.
        if (Class.StartsWith(TEXT("item_artifact_")) && Touch==Program.FindFunction(TEXT("powerup_touch")))
            return Class==TEXT("item_artifact_invulnerability") || Class==TEXT("item_artifact_invisibility") ? 300.f : 60.f;
        return 0.f;
    }
    // How long it's gone when nobody knows who took it: as long as it is for
    // any of those playing. 0 for one the bots don't time.
    float LongestRespawn(int32 Item,const FString& Class,float QuakeDelay,uint32 Games,bool bMega)
    {
        if (QuakeDelay<=0.f && !bMega && !FQuakeBotPickups::IsNative(Class)) return 0.f;
        float Longest=0.f;
        for (const int32 Game : {0,2,3})
        {
            if (!(Games&(1u<<Game))) continue;
            float Delay=BotSV_ItemRespawn(Item,Game);
            // For somebody else's mega assume the full 100 extra points
            // wear off, starting after five seconds (sv_quake2.c RunMega).
            if (bMega && Game==2 && Delay>0.f) Delay+=FullMegaDecay;
            Longest=FMath::Max(Longest,Delay>0.f ? Delay : QuakeDelay);
        }
        return Longest>0.f ? Longest : QuakeDelay;
    }
}

void FQuakeBotPickups::FItemMemory::Reset()
{
    Entries.Reset(); Owner=nullptr; World=nullptr; WorldRevision=ClientGeneration=0;
    ClientEntity=0; LastTime=-1.f; bTrackingMega=false;
}

void FQuakeBotPickups::FItemMemory::ObservePresent(const FObservedItem& Item,float Time)
{
    if (Item.Entity<=0 || Item.Generation==0 || Item.Position.ContainsNaN() || !FMath::IsFinite(Time) ||
        !FMath::IsFinite(Item.RespawnDelay) || Item.RespawnDelay<=0.f || Item.RespawnDelay>300.f) return;
    FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Item.Entity; });
    if (!Entry)
    {
        if (Entries.Num()>=Maximum)
        {
            int32 Oldest=0;
            for (int32 I=1; I<Entries.Num(); ++I) if (Entries[I].LastSeen<Entries[Oldest].LastSeen) Oldest=I;
            Entries.RemoveAt(Oldest);
        }
        Entry=&Entries.AddDefaulted_GetRef();
    }
    if (Entry->Item.Generation!=Item.Generation || !Entry->Item.Position.Equals(Item.Position,1.))
        *Entry=FEntry{};
    Entry->Item=Item; Entry->Item.AvailableAt=0.f; Entry->LastSeen=Entry->LastPresent=Time; Entry->MissingSince=-1.f;
    Entry->MegaOwner=INDEX_NONE;
}

void FQuakeBotPickups::FItemMemory::ObserveMissing(int32 Entity,uint64 Generation,float Time,bool bNativeRegen)
{
    FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Entity && E.Item.Generation==Generation; });
    if (!Entry || !FMath::IsFinite(Time) || Time<Entry->LastSeen) return;
    // Quake II doesn't schedule SUB_regen until the extra health is gone.
    if (!bNativeRegen && !Entry->Item.Pickup.bMegaHealth)
    { Entries.RemoveAll([&](const FEntry& E) { return E.Item.Entity==Entity; }); return; }
    // A late sighting gives a conservative availability estimate: it never
    // guesses that a respawn occurred before the observed disappearance.
    if (Entry->MissingSince<0.f)
    { Entry->MissingSince=Time; Entry->Item.AvailableAt=Time+Entry->Item.RespawnDelay; }
    Entry->LastSeen=Time;
}

bool FQuakeBotPickups::FItemMemory::BelievedPresent(int32 Entity,uint64 Generation,float Time) const
{
    const FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Entity && E.Item.Generation==Generation; });
    return !Entry || Entry->MissingSince<0.f || !FMath::IsFinite(Time) || Time>=Entry->Item.AvailableAt;
}

bool FQuakeBotPickups::Believe(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& Eye,
    const FVector& Angles,float FieldOfView,float Time,int32 Entity,uint64 Generation,FItemMemory* Memory,
    bool& bOutPresent,FString& Error)
{
    bOutPresent=false;
    auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    if (!Host.IsAlive(Entity) || Host.GetEntityGeneration(Entity)!=Generation) return true;
    FQuakeCDefinition ClassField,ModelField,SolidField,OriginField,TouchField,ThinkField;
    if (!Program.FindField(TEXT("classname"),ClassField) || !Program.FindField(TEXT("modelindex"),ModelField) ||
        !Program.FindField(TEXT("solid"),SolidField) || !Program.FindField(TEXT("origin"),OriginField))
    { Error=TEXT("Bot pickup fields are unavailable"); return false; }
    uint32 ClassWord=0,ModelWord=0,SolidWord=0,Touch=0,Think=0,PositionWords[3]={};
    if (!Host.ReadEntityField(Entity,ClassField.Offset,1,&ClassWord,Error) || !Host.ReadEntityField(Entity,ModelField.Offset,1,&ModelWord,Error) ||
        !Host.ReadEntityField(Entity,SolidField.Offset,1,&SolidWord,Error) || !Host.ReadEntityField(Entity,OriginField.Offset,3,PositionWords,Error)) return false;
    float Model=0.f,Solid=0.f,Position[3];
    FMemory::Memcpy(&Model,&ModelWord,4); FMemory::Memcpy(&Solid,&SolidWord,4); FMemory::Memcpy(Position,PositionWords,sizeof(Position));
    const bool bLive=Model>0.f && Solid==1.f;
    bOutPresent=bLive;
    const int32 Regen=Program.FindFunction(TEXT("SUB_regen")),DeathmatchGlobal=Program.FindGlobal(TEXT("deathmatch"));
    float Deathmatch=0.f;
    if (!Memory || Regen<=0 || DeathmatchGlobal<0 || !Server.GetRuntime().GetFloat(DeathmatchGlobal,Deathmatch) || Deathmatch!=1.f ||
        ClassWord>MAX_int32 || !Program.FindField(TEXT("touch"),TouchField) || !Program.FindField(TEXT("think"),ThinkField) ||
        !Host.ReadEntityField(Entity,TouchField.Offset,1,&Touch,Error) || !Host.ReadEntityField(Entity,ThinkField.Offset,1,&Think,Error)) return true;
    const FString ClassName=Server.GetRuntime().GetString(static_cast<int32>(ClassWord));
    FQuakeBotGoals::FPickupInfo Pickup;
    if (ClassName==TEXT("item_health"))
    {
        FQuakeCDefinition HealType; uint32 Word=0; float Value=0.f;
        if (Program.FindField(TEXT("healtype"),HealType) && Host.ReadEntityField(Entity,HealType.Offset,1,&Word,Error))
        { FMemory::Memcpy(&Value,&Word,4); Pickup.bMegaHealth=Value==2.f; }
    }
    const float QuakeDelay=NativeRespawnDelay(ClassName,Pickup,static_cast<int32>(Touch),Program);
    if (IsNative(ClassName)) Pickup.bMegaHealth=!strcmp(BotSV_ItemName(Entity),"item_health_mega");
    const float RespawnDelay=LongestRespawn(Entity,ClassName,QuakeDelay,BotSV_GamesInPlay(),Pickup.bMegaHealth);
    if (RespawnDelay<=0.f) return true;
    const FVector ItemOrigin(Position[0],Position[1],Position[2]),Target=ItemOrigin+FVector(0,0,16);
    bool bVisible=false;
    if (FVector::Distance(Eye,Target)<=1024.0 && FQuakeBotSenses::InViewCone(Angles,Target-Eye,FieldOfView))
    {
        FQuakeCTraceResult Sight;
        if (!Trace.TraceLine(Eye,Target,0,Client,Sight,Error)) return false;
        bVisible=!Sight.bStartSolid && !Sight.bAllSolid && (Sight.Fraction>=1.f || Sight.HitEntity==Entity);
    }
    if (!bVisible) { bOutPresent=Memory->BelievedPresent(Entity,Generation,Time); return true; }
    if (bLive)
    {
        FObservedItem Observed; Observed.Entity=Entity; Observed.Generation=Generation; Observed.ClassName=ClassName;
        Observed.Position=ItemOrigin; Observed.Pickup=Pickup; Observed.RespawnDelay=RespawnDelay; Observed.QuakeDelay=QuakeDelay;
        Observed.TouchFunction=static_cast<int32>(Touch);
        FObservedItem Known;
        // A sighting keeps what Gather knew of its pickup.
        if (Memory->GetObservedItem(Entity,Generation,Known)) Observed.Pickup=Known.Pickup;
        Memory->ObservePresent(Observed,Time);
    }
    else Memory->ObserveMissing(Entity,Generation,Time,Think==static_cast<uint32>(Regen));
    return true;
}

bool FQuakeBotPickups::FItemMemory::PickupSoundMatches(const FString& Sample,const FString& ClassName)
{
    // The sound each touch function in items.qc plays.
    if (Sample==TEXT("items/armor1.wav")) return ClassName.StartsWith(TEXT("item_armor"));
    if (Sample==TEXT("items/health1.wav") || Sample==TEXT("items/r_item1.wav")) return ClassName==TEXT("item_health");
    if (Sample==TEXT("items/damage.wav")) return ClassName==TEXT("item_artifact_super_damage");
    if (Sample==TEXT("items/protect.wav")) return ClassName==TEXT("item_artifact_invulnerability");
    if (Sample==TEXT("items/inv1.wav")) return ClassName==TEXT("item_artifact_invisibility");
    if (Sample==TEXT("items/suit.wav")) return ClassName==TEXT("item_artifact_envirosuit");
    if (Sample==TEXT("weapons/pkup.wav")) return ClassName.StartsWith(TEXT("weapon_"));
    if (Sample==TEXT("weapons/lock4.wav"))
        return ClassName==TEXT("item_shells") || ClassName==TEXT("item_spikes") || ClassName==TEXT("item_rockets") || ClassName==TEXT("item_cells");
    return false;
}

bool FQuakeBotPickups::FItemMemory::ObserveHeardPickup(const FString& Sample,const FVector& Origin,float Time,
    int32 Rival,uint64 RivalGeneration,const FVector& Approach,int32 Taker,int32* OutItem)
{
    if (Origin.ContainsNaN() || !FMath::IsFinite(Time)) return false;
    // The sound comes from the centre of the taker's box; the item lies at its
    // feet, within the reach of its 32-unit-wide hull and its touch.
    FEntry* Best=nullptr; double BestDistance=72.0*72.0;
    for (FEntry& Entry : Entries)
    {
        // Seen gone before the sound is made sense of, it's the same taking
        if (Entry.Item.Pickup.bMegaHealth && Sample!=TEXT("items/r_item2.wav")) continue;
        if (Time<(Entry.MissingSince<0.f ? Entry.LastSeen : Entry.LastPresent) ||
            (!PickupSoundMatches(Sample,Entry.Item.ClassName) && !BotSV_ItemSounds(Entry.Item.Entity,*Sample))) continue;
        const FVector Offset=Origin-(Entry.Item.Position+FVector(0,0,24));
        if (FMath::Abs(Offset.Z)>64.0) continue;
        const double Distance=Offset.SizeSquared2D();
        if (Distance<BestDistance) { Best=&Entry; BestDistance=Distance; }
    }
    if (!Best) return false;
    if (OutItem) *OutItem=Best->Item.Entity;
    const float LastDelay=Best->TakenDelay>0.f ? Best->TakenDelay : Best->Item.RespawnDelay;
    if (Best->MissingSince<0.f || Time>Best->Item.AvailableAt || Time<=Best->MissingSince)
    {
        const int32 Game=Taker>0 ? BotSV_PlayerGame(Taker) : INDEX_NONE;
        const float Theirs=Taker>0 ? BotSV_ItemRespawn(Best->Item.Entity,Game) : 0.f;
        Best->TakenDelay=Theirs>0.f ? Theirs : Taker>0 && Best->Item.QuakeDelay>0.f ? Best->Item.QuakeDelay : Best->Item.RespawnDelay;
        Best->MegaOwner=INDEX_NONE;
        if (Best->Item.Pickup.bMegaHealth && Game==2 && Theirs>0.f)
        {
            Best->TakenDelay+=FullMegaDecay;
            Best->MegaOwner=Taker;
            bTrackingMega=true;
        }
        Best->MissingSince=Time; Best->Item.AvailableAt=Time+Best->TakenDelay;
    }
    // A repeat within a few seconds of the native respawn suggests a
    // deliberate return. A different taker breaks that prediction.
    if (Time-Best->LastRivalPickup>1.f)
    {
        Best->bReturns=Rival>0 && RivalGeneration && Best->Rival==Rival && Best->RivalGeneration==RivalGeneration &&
            FMath::Abs(Time-Best->LastRivalPickup-LastDelay)<=6.f;
        Best->Rival=Rival; Best->RivalGeneration=RivalGeneration;
        Best->LastRivalPickup=Time;
        Best->Approach=Approach.GetSafeNormal2D();
    }
    Best->LastSeen=FMath::Max(Best->LastSeen,Time);
    return true;
}

void FQuakeBotPickups::FItemMemory::ObserveHealth(int32 Client,float Time,float Excess)
{
    if (!bTrackingMega) return;
    bTrackingMega=false;
    for (FEntry& Entry : Entries)
    {
        if (Entry.MegaOwner!=Client || Time<Entry.MissingSince) continue;
        // Only our own health can shorten the estimate. Damage may bring
        // the next check forward by many seconds. Once the clock starts,
        // a later heal no longer postpones the return.
        const float First=Entry.MissingSince+MegaGrace;
        const float Check=First+FMath::Max(0,FMath::CeilToInt(Time-First));
        Entry.Item.AvailableAt=Check+FMath::Max(0.f,Excess)+(Entry.TakenDelay-FullMegaDecay);
        if (Excess<=0.f) Entry.MegaOwner=INDEX_NONE;
        else bTrackingMega=true;
    }
}

bool FQuakeBotPickups::FItemMemory::Contested(int32 Entity,uint64 Generation,float Time,FVector* Watch) const
{
    const FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Entity && E.Item.Generation==Generation; });
    if (!Entry || Entry->Rival<=0 || !Entry->bReturns || Time<Entry->LastRivalPickup ||
        Time>Entry->LastRivalPickup+(Entry->TakenDelay>0.f ? Entry->TakenDelay : Entry->Item.RespawnDelay)+5.f ||
        (Owner && Owner->GetHost().GetEntityGeneration(Entry->Rival)!=Entry->RivalGeneration)) return false;
    if (Watch) *Watch=Entry->Approach;
    return true;
}

bool FQuakeBotPickups::FItemMemory::GetExpectedAvailability(int32 Entity,uint64 Generation,float Time,float& OutAvailableAt) const
{
    OutAvailableAt=0.f;
    if (!FMath::IsFinite(Time) || (LastTime>=0.f && Time<LastTime)) return false;
    const FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Entity && E.Item.Generation==Generation; });
    if (!Entry || Entry->MissingSince<0.f || Time<Entry->MissingSince || Time>Entry->Item.AvailableAt+2.f) return false;
    if (Owner)
    {
        auto& Host=Owner->GetHost(); const auto& Program=Owner->GetProgram();
        FQuakeCDefinition Touch,Think,Class,Origin; uint32 TouchWord=0,ThinkWord=0,ClassWord=0,PositionWords[3]; FString Ignored;
        if (!Host.IsAlive(ClientEntity) || Host.GetEntityGeneration(ClientEntity)!=ClientGeneration ||
            !Host.IsAlive(Entity) || Host.GetEntityGeneration(Entity)!=Generation ||
            !World || World->GetWorldRevision()!=WorldRevision ||
            !Program.FindField(TEXT("touch"),Touch) || !Program.FindField(TEXT("think"),Think) || !Program.FindField(TEXT("classname"),Class) ||
            !Program.FindField(TEXT("origin"),Origin) || !Host.ReadEntityField(Entity,Origin.Offset,3,PositionWords,Ignored) ||
            !Host.ReadEntityField(Entity,Touch.Offset,1,&TouchWord,Ignored) || !Host.ReadEntityField(Entity,Think.Offset,1,&ThinkWord,Ignored) ||
            !Host.ReadEntityField(Entity,Class.Offset,1,&ClassWord,Ignored) || ClassWord>MAX_int32 ||
            TouchWord!=static_cast<uint32>(Entry->Item.TouchFunction) ||
            (!Entry->Item.Pickup.bMegaHealth && ThinkWord!=static_cast<uint32>(Program.FindFunction(TEXT("SUB_regen")))) ||
            Owner->GetRuntime().GetString(static_cast<int32>(ClassWord))!=Entry->Item.ClassName) return false;
        float Position[3]; FMemory::Memcpy(Position,PositionWords,sizeof(Position));
        const FVector Current(Position[0],Position[1],Position[2]);
        if (Current.ContainsNaN() || !Current.Equals(Entry->Item.Position,.01)) return false;
    }
    OutAvailableAt=Entry->Item.AvailableAt; return true;
}

bool FQuakeBotPickups::FItemMemory::GetObservedItem(int32 Entity,uint64 Generation,FObservedItem& Out) const
{
    const FEntry* Entry=Entries.FindByPredicate([&](const FEntry& E) { return E.Item.Entity==Entity && E.Item.Generation==Generation; });
    if (!Entry) return false;
    Out=Entry->Item; return true;
}

void FQuakeBotPickups::FItemMemory::GetPredictions(float Time,TArray<FObservedItem>& Out,float Ahead) const
{
    Out.Reset();
    for (const FEntry& Entry : Entries)
    {
        float Available=0.f;
        if (GetExpectedAvailability(Entry.Item.Entity,Entry.Item.Generation,Time,Available) && Available<=Time+Ahead)
            Out.Add(Entry.Item);
    }
}

bool FQuakeBotPickups::Gather(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,
    const FVector& Origin,const FVector& View,const FVector& Angles,float FieldOfView,float Time,
    FQuakeBotGoals::FAvoidedItems& Avoided,const FQuakeBotGoals::FTourMemory& Tour,
    TArray<FCandidate>& Out,FString& Error,double Radius,FQuakeBotGoals::FInventory* OutInventory,FItemMemory* Memory,float Preference,float TimingScale,float Ahead)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotGatherPickups);
    Out.Reset();
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    auto Number=[&](int32 Entity,const FQuakeCDefinition& Field,float& Value) {
        uint32 Word=0;
        if (!Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error)) return false;
        FMemory::Memcpy(&Value,&Word,sizeof(Value));
        if (FMath::IsFinite(Value)) return true;
        Error=TEXT("Invalid pickup inventory field"); return false;
    };
    auto Optional=[&](int32 Entity,const TCHAR* Name,float& Value) {
        FQuakeCDefinition Field;
        return !Program.FindField(Name,Field) || Number(Entity,Field,Value);
    };
    auto ItemPosition=[&](int32 Entity,const FQuakeCDefinition& Field,FVector& OutPosition) {
        uint32 Words[3]; float Values[3];
        if (!Host.ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); OutPosition=FVector(Values[0],Values[1],Values[2]);
        if (!OutPosition.ContainsNaN() && OutPosition.GetAbsMax()<=MAX_flt) return true;
        Error=TEXT("Invalid bot item position"); return false;
    };
    FQuakeCDefinition Class,Model,OriginField,Solid,Armor,Shells,Nails,Rockets,Cells,Items,Health;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("modelindex"),Model) ||
        !Program.FindField(TEXT("origin"),OriginField) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("armorvalue"),Armor) || !Program.FindField(TEXT("ammo_shells"),Shells) ||
        !Program.FindField(TEXT("ammo_nails"),Nails) || !Program.FindField(TEXT("ammo_rockets"),Rockets) ||
        !Program.FindField(TEXT("ammo_cells"),Cells) || !Program.FindField(TEXT("items"),Items) ||
        !Program.FindField(TEXT("health"),Health))
    { Error=TEXT("Bot pickup fields are unavailable"); return false; }
    FQuakeBotGoals::FInventory Inventory; float ItemBits=0;
    if (!Number(Client,Health,Inventory.Health) || !Number(Client,Armor,Inventory.Armor) ||
        !Number(Client,Shells,Inventory.Shells) || !Number(Client,Nails,Inventory.Nails) ||
        !Number(Client,Rockets,Inventory.Rockets) || !Number(Client,Cells,Inventory.Cells) ||
        !Number(Client,Items,ItemBits) || !Optional(Client,TEXT("max_health"),Inventory.MaxHealth) ||
        !Optional(Client,TEXT("armortype"),Inventory.ArmorType) || !Optional(Client,TEXT("waterlevel"),Inventory.WaterLevel) ||
        ItemBits<0 || ItemBits>=16777216.f)
    { if (Error.IsEmpty()) Error=TEXT("Invalid bot pickup inventory"); return false; }
    Inventory.Items=static_cast<uint32>(ItemBits);
    const FQuakeBotArms Arms=FQuakeBotArms::Of(Client);
    if (OutInventory) *OutInventory=Inventory;
    FQuakeCDefinition Touch,Think;
    const bool bTouch=Program.FindField(TEXT("touch"),Touch),bThink=Program.FindField(TEXT("think"),Think);
    const int32 BackpackTouch=Program.FindFunction(TEXT("BackpackTouch")),Regen=Program.FindFunction(TEXT("SUB_regen"));
    const bool bBackpacks=BackpackTouch>0 && bTouch;
    float Deathmatch=0.f;
    const int32 DeathmatchGlobal=Program.FindGlobal(TEXT("deathmatch"));
    const bool bTiming=Memory && Regen>0 && bTouch && bThink && DeathmatchGlobal>=0 &&
        Server.GetRuntime().GetFloat(DeathmatchGlobal,Deathmatch) && Deathmatch==1.f;
    float Teamplay=0.f; const int32 TeamplayGlobal=Program.FindGlobal(TEXT("teamplay"));
    const bool bContested=DeathmatchGlobal>=0 && Server.GetRuntime().GetFloat(DeathmatchGlobal,Deathmatch) && Deathmatch>0.f &&
        !(TeamplayGlobal>=0 && Server.GetRuntime().GetFloat(TeamplayGlobal,Teamplay) && Teamplay>0.f);
    const auto IsMajor=[](const FString& ClassName,const FQuakeBotGoals::FPickupInfo& Pickup) {
        return ClassName.StartsWith(TEXT("item_armor")) || ClassName.StartsWith(TEXT("item_artifact_")) ||
            ClassName.StartsWith(TEXT("weapon_")) || Pickup.bMegaHealth;
    };
    const auto IsTheirMajor=[](const botitem_t& Item) {
        return Item.kind==BOTITEM_WEAPON || Item.kind==BOTITEM_POWERUP || Item.kind==BOTITEM_HELD ||
            (Item.kind==BOTITEM_ARMOR && Item.gain>=15) || (Item.kind==BOTITEM_HEALTH && Item.gain>=50);
    };
    const uint32 Games=BotSV_GamesInPlay();
    if (Memory)
    {
        const uint64 Generation=Host.GetEntityGeneration(Client),Revision=Trace.GetWorldRevision();
        if ((Memory->Owner && (Memory->Owner!=&Server || Memory->World!=&Trace || Memory->ClientEntity!=Client ||
            Memory->ClientGeneration!=Generation || Memory->WorldRevision!=Revision)) ||
            (Memory->LastTime>=0.f && Time<Memory->LastTime)) Memory->Reset();
        Memory->Owner=&Server; Memory->World=&Trace; Memory->ClientEntity=Client;
        Memory->ClientGeneration=Generation; Memory->WorldRevision=Revision; Memory->LastTime=Time;
        Memory->Entries.RemoveAll([&](const auto& Entry) {
            return !Host.IsAlive(Entry.Item.Entity) || Host.GetEntityGeneration(Entry.Item.Entity)!=Entry.Item.Generation;
        });
        if (!bTiming) Memory->Entries.Reset();
    }
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        const uint64 Generation=Host.GetEntityGeneration(Entity);
        uint32 ClassWord=0; float ModelValue=0,SolidValue=0;
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&ClassWord,Error) || !Number(Entity,Model,ModelValue)) return false;
        if (ClassWord>MAX_int32) continue;
        const FString ClassName=Server.GetRuntime().GetString(static_cast<int32>(ClassWord));
        const bool bNative=IsNative(ClassName);
        const bool bMapItem=bNative ? !Arms.IsQuakes() : IsPickup(ClassName);
        uint32 Callback=0;
        if (bTouch && !Host.ReadEntityField(Entity,Touch.Offset,1,&Callback,Error)) return false;
        const bool bBackpack=bBackpacks && Callback==static_cast<uint32>(BackpackTouch);
        if (!bMapItem && !bBackpack) continue;
        FVector ItemOrigin;
        if (!ItemPosition(Entity,OriginField,ItemOrigin) || !Number(Entity,Solid,SolidValue)) return false;
        const double Distance=FVector::Distance(Origin,ItemOrigin+FVector(0,0,24));
        FQuakeBotGoals::FPickupInfo Pickup; Pickup.bContested=bContested;
        if (ClassName==TEXT("item_health"))
        {
            Pickup.Amount=25.f; float HealType=0.f;
            if (!Optional(Entity,TEXT("healamount"),Pickup.Amount) || !Optional(Entity,TEXT("healtype"),HealType)) return false;
            Pickup.bMegaHealth=HealType==2.f;
        }
        else if (ClassName.StartsWith(TEXT("item_armor")))
        {
            if (ClassName==TEXT("item_armor1")) { Pickup.Armor=100.f; Pickup.ArmorType=.3f; }
            else if (ClassName==TEXT("item_armor2")) { Pickup.Armor=150.f; Pickup.ArmorType=.6f; }
            else if (ClassName==TEXT("item_armorInv")) { Pickup.Armor=200.f; Pickup.ArmorType=.8f; }
        }
        else if (ClassName==TEXT("item_shells") || ClassName==TEXT("item_spikes") ||
            ClassName==TEXT("item_rockets") || ClassName==TEXT("item_cells"))
        {
            Pickup.Amount=ClassName==TEXT("item_shells") ? 20.f : ClassName==TEXT("item_spikes") ? 25.f : ClassName==TEXT("item_rockets") ? 5.f : 6.f;
            if (!Optional(Entity,TEXT("aflag"),Pickup.Amount)) return false;
        }
        bool bVisible=false;
        const bool bPresent=ModelValue>0.f && SolidValue==1.f;
        const float QuakeDelay=bTiming ? NativeRespawnDelay(ClassName,Pickup,static_cast<int32>(Callback),Program) : 0.f;
        if (bNative) Pickup.bMegaHealth=!strcmp(BotSV_ItemName(Entity),"item_health_mega");
        const float RespawnDelay=bTiming && !bBackpack ? LongestRespawn(Entity,ClassName,QuakeDelay,Games,Pickup.bMegaHealth) : 0.f;
        // What it is to a player of another game
        botitem_t Theirs{}; const bool bTheirs=!Arms.IsQuakes() && !bBackpack && BotSV_ItemFor(Entity,Client,&Theirs);
        if (bNative && !bTheirs) continue;
        if (Memory && RespawnDelay<=0.f)
            Memory->Entries.RemoveAll([&](const auto& Entry) { return Entry.Item.Entity==Entity; });
        if (RespawnDelay>0.f || bBackpack)
        {
            const FVector Eye=Origin+View,Target=ItemOrigin+FVector(0,0,16);
            if ((bBackpack || Distance<=1024.0) && FQuakeBotSenses::InViewCone(Angles,Target-Eye,FieldOfView))
            {
                FQuakeCTraceResult Sight;
                if (!Trace.TraceLine(Eye,Target,0,Client,Sight,Error)) return false;
                bVisible=!Sight.bStartSolid && !Sight.bAllSolid && (Sight.Fraction>=1.f || Sight.HitEntity==Entity);
            }
        }
        if (Memory && RespawnDelay>0.f && bVisible)
        {
            FObservedItem Observed; Observed.Entity=Entity; Observed.Generation=Generation; Observed.ClassName=ClassName;
            Observed.Position=ItemOrigin; Observed.Pickup=Pickup; Observed.RespawnDelay=RespawnDelay; Observed.QuakeDelay=QuakeDelay;
            Observed.TouchFunction=static_cast<int32>(Callback);
            if (bNative && bPresent && !Memory->Entries.ContainsByPredicate([&](const auto& Entry) { return Entry.Item.Entity==Entity; }))
                UE_LOG(LogTemp,Verbose,TEXT("Bot %d times %s"),Client,BotSV_ItemName(Entity));
            if (bPresent) Memory->ObservePresent(Observed,Time);
            else
            {
                uint32 ThinkWord=0;
                if (!Host.ReadEntityField(Entity,Think.Offset,1,&ThinkWord,Error)) return false;
                Memory->ObserveMissing(Entity,Generation,Time,ThinkWord==static_cast<uint32>(Regen));
            }
        }
        // Out of sight, a timed item is believed there unless it was seen gone
        // or heard taken, whatever its hidden model says: the live model would
        // tell the bot about pickups behind walls, and when they came back.
        const bool bBelieved=Memory && bTiming && RespawnDelay>0.f && !bVisible ? Memory->BelievedPresent(Entity,Generation,Time) : bPresent;
        if (!bBelieved || Distance>Radius || Avoided.Contains(Entity,Generation,Time) || (bBackpack && !bVisible)) continue;
        double Weight=bTheirs ? Arms.ItemWeight(Theirs,Inventory.Health,Preference,bContested,Inventory.WaterLevel) :
            FQuakeBotGoals::ItemWeight(ClassName,Inventory,Pickup,Preference);
        if (bBackpack)
        {
            FQuakeBotGoals::FInventory Pack; float PackBits=0.f;
            if (!Number(Entity,Shells,Pack.Shells) || !Number(Entity,Nails,Pack.Nails) ||
                !Number(Entity,Rockets,Pack.Rockets) || !Number(Entity,Cells,Pack.Cells) ||
                !Number(Entity,Items,PackBits) || PackBits<0 || PackBits>=16777216.f)
            { if (Error.IsEmpty()) Error=TEXT("Invalid backpack contents"); return false; }
            Pack.Items=static_cast<uint32>(PackBits);
            Weight=FQuakeBotGoals::BackpackWeight(Inventory,Pack,Preference);
        }
        if (Weight<=0.0) continue;
        FCandidate Candidate; Candidate.Position=ItemOrigin; Candidate.Weight=Weight;
        Candidate.bVisibleShard=bVisible && bTheirs && Theirs.shard;
        Candidate.Entity=Entity; Candidate.Generation=Generation;
        Candidate.Score=FQuakeBotGoals::Score(Weight,Distance+Tour.Surcharge(Origin,ItemOrigin,Time));
        Candidate.bWorthwhile=Candidate.Score>=FQuakeBotGoals::MinimumScore();
        Candidate.bRocketGoal=ClassName.StartsWith(TEXT("item_armor")) || ClassName.StartsWith(TEXT("weapon_")) ||
            ClassName.StartsWith(TEXT("item_artifact_")) || (bNative && IsTheirMajor(Theirs));
        Candidate.bMajor=!bBackpack && (bTheirs ? IsTheirMajor(Theirs) : IsMajor(ClassName,Pickup));
        Out.Add(Candidate);
    }
    for (FCandidate& Candidate : Out)
    {
        if (!Candidate.bVisibleShard) continue;
        Candidate.Weight+=ShardBonus(Origin,Candidate,Out);
        const double Distance=FVector::Dist(Origin,Candidate.Position+FVector(0,0,24));
        Candidate.Score=FQuakeBotGoals::Score(Candidate.Weight,Distance+Tour.Surcharge(Origin,Candidate.Position,Time));
        Candidate.bWorthwhile=Candidate.Score>=FQuakeBotGoals::MinimumScore();
    }
    if (Memory && bTiming)
    {
        TArray<FObservedItem> Predictions; Memory->GetPredictions(Time,Predictions,Ahead);
        for (const FObservedItem& Item : Predictions)
        {
            if (Avoided.Contains(Item.Entity,Item.Generation,Time) || Out.ContainsByPredicate([&](const auto& Candidate) { return Candidate.Entity==Item.Entity; })) continue;
            const double Distance=FVector::Dist(Origin,Item.Position+FVector(0,0,24));
            if (Distance>Radius) continue;
            // Only affect remembered respawns, never the value of a pickup in sight.
            botitem_t Theirs{};
            const bool bTheirs=!Arms.IsQuakes() && BotSV_ItemFor(Item.Entity,Client,&Theirs);
            const double Weight=TimingScale*(bTheirs ?
                Arms.ItemWeight(Theirs,Inventory.Health,Preference,bContested,Inventory.WaterLevel,Item.AvailableAt-Time) :
                FQuakeBotGoals::ItemWeight(Item.ClassName,Inventory,Item.Pickup,Preference));
            if (Weight<=0.0) continue;
            FCandidate Candidate; Candidate.Position=Item.Position; Candidate.Weight=Weight;
            Candidate.Entity=Item.Entity; Candidate.Generation=Item.Generation; Candidate.bPredicted=true; Candidate.AvailableAt=Item.AvailableAt;
            const double Travel=FMath::Max(Distance,FMath::Max(0.0,double(Item.AvailableAt-Time))*320.0);
            Candidate.Score=FQuakeBotGoals::Score(Weight,Travel+Tour.Surcharge(Origin,Item.Position,Time));
            Candidate.bWorthwhile=Candidate.Score>=FQuakeBotGoals::MinimumScore(); Candidate.bMajor=bTheirs ? IsTheirMajor(Theirs) : IsMajor(Item.ClassName,Item.Pickup);
            Out.Add(Candidate);
        }
    }
    Out.Sort([](const FCandidate& A,const FCandidate& B) { return A.Score>B.Score; });
    return true;
}

double FQuakeBotPickups::ShardBonus(const FVector& Origin,const FCandidate& Item,TConstArrayView<FCandidate> Candidates)
{
    // Three or more visible shards on one floor can justify a short detour.
    // Favor the far end if a straight approach would collect the others.
    // Leave the route and its safety checks to the regular pickup planner.
    const FVector Way=(Item.Position-Origin).GetSafeNormal2D();
    const double Distance=FVector::Dist2D(Item.Position,Origin);
    int32 Others=0,OnWay=0;
    for (const auto& Nearby : Candidates)
    {
        if (!Nearby.bVisibleShard || Nearby.Entity==Item.Entity || FMath::Abs(Nearby.Position.Z-Item.Position.Z)>24.) continue;
        if (FVector::DistSquared(Nearby.Position,Item.Position)>128.*128.) continue;
        ++Others;
        const double Along=FVector::DotProduct(Nearby.Position-Origin,Way);
        if (Along>0. && Along<Distance && FVector::Dist2D(Origin+Way*Along,Nearby.Position)<=24.) ++OnWay;
        if (OnWay>=3) break;
    }
    return Others>=2 ? 26.+8.*OnWay : 0.;
}

void FQuakeBotPickups::RankRoutes(const FQuakeBotNavigator& Navigator,const FQuakeCHullTrace& Trace,
    const FVector& Origin,const FQuakeBotGoals::FTourMemory& Tour,float Time,TArray<FCandidate>& Candidates,double WaitPrice)
{
    // Keep expensive path checks bounded. Unreachable prizes remain candidates
    // for the existing button, trigger, lift and rocket-jump planners.
    TArray<FQuakeBotNavigator::FGoalQuote,TInlineAllocator<6>> Quotes;
    for (const FCandidate& Candidate : TConstArrayView<FCandidate>(Candidates).Left(6))
    {
        FQuakeBotNavigator::FGoalQuote Quote; Quote.Origin=Origin; Quote.Target=Candidate.Position;
        Quote.bPickupApproach=true; Quotes.Add(MoveTemp(Quote));
    }
    Navigator.QuoteGoalsNear(Quotes,Trace);
    TSet<int32> AcceptedPredictions;
    for (int32 I=0; I<Quotes.Num(); ++I)
    {
        FCandidate& Candidate=Candidates[I];
        Candidate.bVerifiedRoute=Quotes[I].bFound;
        const double TravelSeconds=Quotes[I].bHasTravelEstimate ? Quotes[I].TravelSeconds : Quotes[I].Cost/320.0;
        // A respawn the bot would reach early it waits for there, as a
        // player times an item: the wait is priced as travel.
        if (Candidate.bPredicted && !Candidate.bVerifiedRoute) continue;
        if (Candidate.bPredicted) AcceptedPredictions.Add(Candidate.Entity);
        if (Candidate.bVerifiedRoute)
        {
            // Utility is priced in baseline walking units, while the native
            // route keeps its geometric Cost for movement and safety checks.
            // Lift waits and activation/flight time can justify a longer walk.
            double TravelCost=Quotes[I].bHasTravelEstimate ? TravelSeconds*320.0 : Quotes[I].Cost;
            if (Candidate.bPredicted) TravelCost+=FMath::Max(0.0,double(Candidate.AvailableAt-Time)*320.0-TravelCost)*(Candidate.bMajor ? WaitPrice : 1.0);
            const bool bHeld=Candidate.bPredicted && Candidate.bMajor && WaitPrice<1.0;
            Candidate.Travel=TravelSeconds; Candidate.Surcharge=bHeld ? 0.0 : Tour.Surcharge(Origin,Candidate.Position,Time);
            Candidate.Score=FQuakeBotGoals::Score(Candidate.Weight,TravelCost+Candidate.Surcharge);
            Candidate.bWorthwhile=Candidate.Score>=FQuakeBotGoals::MinimumScore();
        }
    }
    // An unquoted prediction must not escape through the spare
    // pickup fallback or any of the native activation planners.
    Candidates.RemoveAll([&](const FCandidate& Candidate) {
        return Candidate.bPredicted && !AcceptedPredictions.Contains(Candidate.Entity);
    });
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) {
        if (A.bWorthwhile!=B.bWorthwhile) return A.bWorthwhile;
        if (A.bVerifiedRoute!=B.bVerifiedRoute) return A.bVerifiedRoute;
        return A.Score>B.Score;
    });
}

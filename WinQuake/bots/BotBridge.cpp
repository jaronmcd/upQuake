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
// BotBridge.cpp -- the native bots, in upQuake's server
//
// The bots see their world through a QuakeC server, a map and a game world.
// These are those classes, over upQuake's own server (sv_bots.h), and
// the entry points the engine calls.

#include "CoreMinimal.h"
#include "QuakeCProgram.h"
#include "QuakeCHost.h"
#include "QuakeCServer.h"
#include "QuakeCContactMotion.h"
#include "QuakeCHullTrace.h"
#include "QuakeCMapWorld.h"
#include "QuakeCGameWorld.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCvars.h"
#include "QuakeClient.h"
#include "QuakePak.h"
#include "QuakeLevel.h"
#include "QuakeLimits.h"
#include "QuakeBotRoster.h"
#include "QuakeBotCharacters.h"
#include "QuakeBotMatch.h"
#include "QuakeBotRotation.h"
#include "QuakeBotNavMemory.h"
#include "QuakeBotDebug.h"
#include "QuakeBotTraining.h"
#include "QuakeAutoTrainingCoverage.h"
#include "QuakeBotNavMemorySettings.h"
#include "QuakeTrainingTrace.h"
#include "QuakeTrainingActivity.h"
#include "QuakeCUserMove.h"
#include "Misc/SecureHash.h"
#include "../sv_bots.h"
#include "../collide.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>

namespace
{
    FQuakeCServer GServer;
    AQuakeLevel GLevel;
    FQuakeCMapWorld GMap;
    FQuakeCGameWorld GGame;
    TUniquePtr<FQuakeCHullTrace> GTrace;
    TUniquePtr<FQuakeBotRoster> GRoster;

    // A botmatch runs from its command until a map is started some other way.
    struct FMatch
    {
        bool bActive = false;
        bool bPendingMap = false;	// the next map command is botmatch's own
        int32 PreviousSlots = 0; // nonzero while a local match owns the server settings
        FString PreviousDeathmatch, PreviousCoop;
        int32 Bots = 0;
        int32 MixSeed = 0;
        FString Map;
        TArray<float> Skills;		// carried from level to level
        // sv_maprotation: the levels a shuffled match goes round
        FQuakeBotRotation Rotation;
        int32 RotationMode = 0;		// what Rotation was made for
        FString Next;				// chosen at the round's end, once
        bool bRoundOver = false;
        double RoundOverAt = 0.0;
    } GMatch;
    double GLastThink = -1.0;

    // Bot training (bottrain): a botmatch watched, played to a score and then
    // played again, on the same level, the next, or in auto whichever level
    // has the most of its navigation left unproven, each for a time at most.
    struct FTrainingRule
    {
        const char* Name;
        FString Original, Applied;
    };

    struct FTraining
    {
        FQuakeBotTraining Policy;
        FQuakeAutoTrainingCoverage Auto;
        FString Directory;			// auto's session folder; empty for stay and cycle
        float AutoLimit = 480.f;	// game seconds auto gives a level
        FString Map, Next;			// auto: the level measured, and the one chosen after it
        float Started = -1.f;
        bool bMeasured = false, bReported = false;
        int32 Rounds = 0;
        TArray<FTrainingRule> Rules;
    } GTraining;

    // Training's session trace (sv_trainingtrace): the bots sampled twice a
    // second of game time, the frags and pickups, the winners, cameras and
    // marks, beside a summary of every level played (report.txt)
    struct FSessionTrace
    {
        FQuakeTrainingTrace Trace;
        bool bAttempted = false;
        bool bActivity = false;			// frags and pickups are recorded
        FString Partial;				// a broadcast line not yet whole
        int32 ObituaryTarget = 0, ObituaryAttacker = 0;
        double NextSample = 0.0;
        double MarkedAt = -100.0;		// real time
    } GSession;

    float WordFloat(uint32 Word) { float Value; std::memcpy(&Value, &Word, sizeof(Value)); return Value; }

    void Print(const FString& Text) { BotSV_Print(*Text); }

    FQuakeCHullTrace& Trace()
    {
        if (!GTrace) GTrace = MakeUnique<FQuakeCHullTrace>(GServer, GLevel);
        return *GTrace;
    }
}

/*
==============================================================================

THE PROGS

==============================================================================
*/

// Each load of a program gets its own, so nothing found in one is taken for another.
static uint64 NextProgramSerial()
{
    static std::atomic<uint64> Last{0};
    return ++Last;
}

void FQuakeCProgram::Reset()
{
    Statements.Reset(); Functions.Reset(); GlobalDefinitions.Reset(); FieldDefinitions.Reset();
    FunctionIndex.Reset(); GlobalIndex.Reset(); FieldIndex.Reset(); VerifiedOtherEntityGuards.Reset();
    GlobalCount = EntityFields = CRC = 0; bLoaded = false;
    Serial = NextProgramSerial();
}

namespace
{
    // QuakeC keeps an entity in a field as its byte offset into the edicts.
    // The bots name entities by number, so a field of entity type is read
    // as the number of the entity it refers to.
    TArray<bool> GEntityFieldOffsets;
}

bool FQuakeCProgram::Load(FString& OutError)
{
    Reset();
    GEntityFieldOffsets.Reset();
    const int32 NumFunctions = BotPR_NumFunctions(), NumStatements = BotPR_NumStatements();
    if (NumFunctions <= 0 || NumStatements <= 0) { OutError = TEXT("No progs are loaded"); return false; }
    for (int32 I = 0; I < NumStatements; ++I)
    {
        int Op, A, B, C;
        BotPR_Statement(I, &Op, &A, &B, &C);
        FQuakeCStatement& S = Statements.AddDefaulted_GetRef();
        S.Opcode = static_cast<uint16>(Op); S.A = static_cast<int16>(A); S.B = static_cast<int16>(B); S.C = static_cast<int16>(C);
    }
    for (int32 I = 0; I < NumFunctions; ++I)
    {
        int First, Start, Locals, Parms;
        const char* Name = BotPR_Function(I, &First, &Start, &Locals, &Parms);
        FQuakeCFunction& F = Functions.AddDefaulted_GetRef();
        F.FirstStatement = First; F.ParameterStart = Start; F.LocalCount = Locals; F.ParameterCount = Parms;
        F.Name = Name ? Name : "";
        if (!FunctionIndex.Contains(F.Name)) FunctionIndex.Add(F.Name, I);
    }
    for (int32 I = 0; I < BotPR_NumGlobalDefs(); ++I)
    {
        int Type, Offset;
        const char* Name = BotPR_GlobalDef(I, &Type, &Offset);
        FQuakeCDefinition D; D.Type = static_cast<uint16>(Type); D.Offset = static_cast<uint16>(Offset);
        GlobalDefinitions.Add(D);
        const FString Key = Name ? Name : "";
        if (!GlobalIndex.Contains(Key)) GlobalIndex.Add(Key, D.Offset);
    }
    for (int32 I = 0; I < BotPR_NumFieldDefs(); ++I)
    {
        int Type, Offset;
        const char* Name = BotPR_FieldDef(I, &Type, &Offset);
        FQuakeCDefinition D; D.Type = static_cast<uint16>(Type); D.Offset = static_cast<uint16>(Offset);
        FieldDefinitions.Add(D);
        if ((Type & ~(1 << 15)) == 4 && Offset >= 0)
        {
            if (GEntityFieldOffsets.Num() <= Offset) GEntityFieldOffsets.SetNumZeroed(Offset + 1);
            GEntityFieldOffsets[Offset] = true;
        }
        const FString Key = Name ? Name : "";
        if (!FieldIndex.Contains(Key)) FieldIndex.Add(Key, D);
    }
    GlobalCount = BotPR_NumGlobals();
    EntityFields = BotSV_EntityFields();
    CRC = BotPR_CRC();
    bLoaded = true;
    Serial = NextProgramSerial();
    const int32 PathTouch = FindFunction(TEXT("t_movetarget")); int32 GuardField = INDEX_NONE;
    if (PathTouch > 0 && ComputeOtherEntityGuardFieldGlobal(PathTouch, GuardField)) VerifiedOtherEntityGuards.Add(PathTouch, GuardField);
    return true;
}

int32 FQuakeCProgram::FindFunction(const FString& Name) const
{
    const int32* Found = FunctionIndex.Find(Name);
    return Found ? *Found : INDEX_NONE;
}

FString FQuakeCProgram::GetFunctionName(int32 Function) const
{
    return Functions.IsValidIndex(Function) ? Functions[Function].Name : FString();
}

int32 FQuakeCProgram::FindGlobal(const FString& Name) const
{
    const int32* Found = GlobalIndex.Find(Name);
    return Found ? *Found : INDEX_NONE;
}

bool FQuakeCProgram::FindField(const FString& Name, FQuakeCDefinition& OutDefinition) const
{
    const FQuakeCDefinition* Found = FieldIndex.Find(Name);
    if (!Found) return false;
    OutDefinition = *Found;
    return true;
}

/*
The bots ask for the same few fields and functions by name thousands of times
a frame ("solid", "absmin", "touch"), and a lookup by name builds a string on
the heap and hashes and compares it without case. A name passed as text is
remembered where its text sits, with what the text says, for the program as
loaded; a later call with the same text at the same place is answered from
there, and anything else is looked up and remembered in its place. Each
thread keeps its own.
*/
namespace
{
    struct FNamedLookup
    {
        const FQuakeCProgram* Program = nullptr;
        uint64 Serial = 0;
        const TCHAR* Text = nullptr;
        FString Name;
        bool bFound = false;
        FQuakeCDefinition Field;
        int32 Function = INDEX_NONE;
    };
    constexpr int32 NamedLookups = 256;
    thread_local FNamedLookup FieldLookups[NamedLookups], FunctionLookups[NamedLookups];

    FNamedLookup* Remembered(FNamedLookup* Table, const FQuakeCProgram* Program, const TCHAR* Text, bool& bHit)
    {
        FNamedLookup& Slot = Table[(reinterpret_cast<uintptr_t>(Text) >> 2) % NamedLookups];
        bHit = Slot.Program == Program && Slot.Serial == Program->GetSerial() && Slot.Text == Text &&
            FCString::Strcmp(*Slot.Name, Text) == 0;
        if (!bHit) { Slot.Program = Program; Slot.Serial = Program->GetSerial(); Slot.Text = Text; Slot.Name = Text; }
        return &Slot;
    }
}

bool FQuakeCProgram::FindField(const TCHAR* Name, FQuakeCDefinition& OutDefinition) const
{
    if (!Name) return FindField(FString(), OutDefinition);
    bool bHit = false;
    FNamedLookup* Slot = Remembered(FieldLookups, this, Name, bHit);
    if (!bHit) Slot->bFound = FindField(Slot->Name, Slot->Field);
    if (Slot->bFound) OutDefinition = Slot->Field;
    return Slot->bFound;
}

int32 FQuakeCProgram::FindFunction(const TCHAR* Name) const
{
    if (!Name) return FindFunction(FString());
    bool bHit = false;
    FNamedLookup* Slot = Remembered(FunctionLookups, this, Name, bHit);
    if (!bHit) Slot->Function = FindFunction(Slot->Name);
    return Slot->Function;
}

FString FQuakeCProgram::GetString(int32 Offset) const { return FString(BotPR_String(Offset)); }

bool FQuakeCProgram::GetOtherEntityGuardFieldGlobal(int32 Function,int32& OutGlobal) const
{
    if (const int32* Guard=VerifiedOtherEntityGuards.Find(Function)) { OutGlobal=*Guard; return true; }
    return false;
}

// Whether t_movetarget starts by returning when
// other's goal field isn't self, and which global that field lives in.
bool FQuakeCProgram::ComputeOtherEntityGuardFieldGlobal(int32 Function,int32& OutGlobal) const
{
    if (!Functions.IsValidIndex(Function)) return false;
    const int32 First=Functions[Function].FirstStatement,Other=FindGlobal(TEXT("other")),Self=FindGlobal(TEXT("self"));
    if (Other<0 || Self<0 || First<0 || !Statements.IsValidIndex(First+3)) return false;
    const auto& Load=Statements[First]; const auto& Compare=Statements[First+1];
    const auto& Branch=Statements[First+2]; const auto& Return=Statements[First+3];
    const auto& Fn=Functions[Function];
    const int32 Temp=static_cast<uint16>(Load.C),Condition=static_cast<uint16>(Compare.C);
    const auto IsLocal=[&](int32 Index) { return Index>=Fn.ParameterStart && int64(Index)<int64(Fn.ParameterStart)+Fn.LocalCount; };
    if (Load.Opcode!=27 || static_cast<uint16>(Load.A)!=Other || Compare.Opcode!=18 ||
        static_cast<uint16>(Compare.A)!=static_cast<uint16>(Load.C) || static_cast<uint16>(Compare.B)!=Self ||
        Branch.Opcode!=50 || static_cast<uint16>(Branch.A)!=Condition || Branch.B!=2 || Return.Opcode!=43 || Return.A!=0 || Fn.ParameterCount!=0 ||
        Temp<28 || Condition<28 ||
        Temp==Condition || Temp==Self || Temp==Other || Condition==Self || Condition==Other ||
        static_cast<uint16>(Load.B)==Self || static_cast<uint16>(Load.B)==Other ||
        Temp==static_cast<uint16>(Load.B) || Condition==static_cast<uint16>(Load.B) ||
        IsLocal(Self) || IsLocal(Other) || IsLocal(static_cast<uint16>(Load.B)))
        return false;
    int32 End=Statements.Num();
    for (int32 I=0; I<Functions.Num(); ++I)
    {
        if (I==Function) continue;
        const auto& OtherFn=Functions[I];
        if (OtherFn.FirstStatement==First) return false;
        if (OtherFn.FirstStatement>First) End=FMath::Min(End,OtherFn.FirstStatement);
        for (int32 Slot : {Temp,Condition})
            if (!IsLocal(Slot) && Slot>=OtherFn.ParameterStart && int64(Slot)<int64(OtherFn.ParameterStart)+OtherFn.LocalCount) return false;
    }
    if (End<First+4) return false;
    for (const auto& Def : GlobalDefinitions)
    {
        const int32 Width=(Def.Type&0x7fff)==3 ? 3 : 1;
        for (int32 Slot : {Temp,Condition}) if (!IsLocal(Slot) && Slot>=Def.Offset && Slot<int32(Def.Offset)+Width) return false;
    }
    for (int32 I=0; I<Statements.Num(); ++I) if (I<First || I>=End)
    {
        const auto& S=Statements[I];
        const int32 Target=S.Opcode==61 ? I+S.A : (S.Opcode==49 || S.Opcode==50 ? I+S.B : INDEX_NONE);
        if (Target>=First && Target<End) return false;
        for (int32 Slot : {Temp,Condition}) if (!IsLocal(Slot))
            for (int32 Operand : {int32(static_cast<uint16>(S.A)),int32(static_cast<uint16>(S.B)),int32(static_cast<uint16>(S.C))})
                if (Operand<=Slot && Operand>=Slot-2) return false;
    }
    for (int32 I=First+4; I<End; ++I)
    {
        const auto& S=Statements[I];
        const bool bMayUseVector=S.Opcode==0 || S.Opcode==2 || S.Opcode==3 || S.Opcode==4 || S.Opcode==7 || S.Opcode==9 ||
            S.Opcode==11 || S.Opcode==16 || S.Opcode==25 || S.Opcode==32 || S.Opcode==38 || S.Opcode==43 || S.Opcode==45;
        for (int32 Slot : {Temp,Condition}) if (!IsLocal(Slot))
            for (int32 Operand : {int32(static_cast<uint16>(S.A)),int32(static_cast<uint16>(S.B)),int32(static_cast<uint16>(S.C))})
                if (Operand==Slot || (bMayUseVector && Operand<Slot && Operand>=Slot-2)) return false;
    }
    OutGlobal=static_cast<uint16>(Load.B); return OutGlobal>=0 && OutGlobal<GlobalCount;
}

bool FQuakeCRuntime::GetWord(int32 Offset, uint32& OutValue) const
{
    if (Offset < 0 || Offset >= BotPR_NumGlobals()) return false;
    OutValue = BotPR_Globals()[Offset];
    return true;
}

bool FQuakeCRuntime::GetFloat(int32 Offset, float& OutValue) const
{
    uint32 Word = 0;
    if (!GetWord(Offset, Word)) return false;
    OutValue = WordFloat(Word);
    return true;
}

FString FQuakeCRuntime::GetString(int32 Offset) const { return FString(BotPR_String(Offset)); }

/*
==============================================================================

EDICTS

==============================================================================
*/

bool FQuakeCEntityHost::IsAlive(int32 Entity) const { return BotSV_EdictInUse(Entity) != 0; }
uint64 FQuakeCEntityHost::GetEntityGeneration(int32 Entity) const { return BotSV_EdictGeneration(Entity); }
int32 FQuakeCEntityHost::GetEntityCount() const { return BotSV_NumEdicts(); }

bool FQuakeCEntityHost::ReadEntityField(int32 Entity, int32 Field, int32 Count, uint32* Values, FString& Error)
{
    const int32 Fields = BotSV_EntityFields();
    const uint32* Words = BotSV_EdictFields(Entity);
    if (!Words || Field < 0 || Count < 1 || !Values || Field > Fields || Count > Fields - Field)
    { Error = TEXT("Invalid QuakeC entity field read"); return false; }
    for (int32 I = 0; I < Count; ++I)
        Values[I] = GEntityFieldOffsets.IsValidIndex(Field + I) && GEntityFieldOffsets[Field + I] ?
            static_cast<uint32>(BotPR_EntityNumber(static_cast<int>(Words[Field + I]))) : Words[Field + I];
    return true;
}

bool FQuakeCEntityHost::WriteEntityField(int32 Entity, int32 Field, int32 Count, const uint32* Values, FString& Error)
{
    const int32 Fields = BotSV_EntityFields();
    uint32* Words = BotSV_EdictFields(Entity);
    if (!Words || Field < 0 || Count < 1 || !Values || Field > Fields || Count > Fields - Field)
    { Error = TEXT("Invalid QuakeC entity field write"); return false; }
    for (int32 I = 0; I < Count; ++I)
        Words[Field + I] = GEntityFieldOffsets.IsValidIndex(Field + I) && GEntityFieldOffsets[Field + I] ?
            static_cast<uint32>(BotPR_EntityValue(static_cast<int>(Values[I]))) : Values[I];
    return true;
}

TConstArrayView<uint32> FQuakeCEntityHost::ViewLiveEntityFields(int32 Entity) const
{
    return IsAlive(Entity) ? TConstArrayView<uint32>(BotSV_EdictFields(Entity), BotSV_EntityFields()) : TConstArrayView<uint32>();
}

/*
==============================================================================

THE SERVER

==============================================================================
*/

float FQuakeCServer::GetTime() const { return static_cast<float>(BotSV_Time()); }
int32 FQuakeCServer::GetMaxClients() const { return FMath::Min(BotSV_MaxClients(), FQuakeLimits::MaxPlayers); }

void FQuakeCServer::ResetMap()
{
    for (FTriggerReceiptLog& Log : TriggerReceipts) Log = FTriggerReceiptLog();
}

void FQuakeCServer::EnableClientTriggerReceipts(int32 Entity)
{
    if (Entity>=1 && Entity<=GetMaxClients()) TriggerReceipts[Entity].bEnabled=true;
}

bool FQuakeCServer::RecordsClientTrigger(int32 Entity) const
{
    return Entity>=1 && Entity<=GetMaxClients() && TriggerReceipts[Entity].bEnabled;
}

uint64 FQuakeCServer::GetClientTriggerSequence(int32 Entity) const
{
    return Entity>=1 && Entity<=GetMaxClients() ? TriggerReceipts[Entity].Sequence : 0;
}

void FQuakeCServer::RecordClientTrigger(int32 Entity,uint64 EntityGeneration,int32 Trigger,uint64 TriggerGeneration,const FVector& Before,const FVector& After)
{
    if (!RecordsClientTrigger(Entity) || Before.ContainsNaN() || After.ContainsNaN()) return;
    FTriggerReceiptLog& Log=TriggerReceipts[Entity];
    if (Log.Sequence==MAX_uint64) return;
    const uint64 Sequence=++Log.Sequence;
    // A player stays on a jump pad for more frames than there are records:
    // touches that leave it where it is, one after another, share one.
    const FTriggerReceipt& Last=Log.Records[(Log.Used+UE_ARRAY_COUNT(Log.Records)-1)%UE_ARRAY_COUNT(Log.Records)];
    const bool bAgain=Last.Sequence==Sequence-1 && Sequence>1 && Last.Trigger==Trigger && Last.TriggerGeneration==TriggerGeneration &&
        Last.ClientGeneration==EntityGeneration && Before.Equals(After,.01) && Last.Before.Equals(Last.After,.01);
    if (!bAgain) ++Log.Used;
    Log.Records[(Log.Used+UE_ARRAY_COUNT(Log.Records)-1)%UE_ARRAY_COUNT(Log.Records)]={Sequence,EntityGeneration,TriggerGeneration,Trigger,Before,After};
}

bool FQuakeCServer::HasClientTouched(int32 Entity,int32 Trigger,uint64 TriggerGeneration,uint64 Since,uint64* OutSequence) const
{
    FQuakeCEntityHost Edicts;
    if (!RecordsClientTrigger(Entity) || !Edicts.IsAlive(Entity) || !Edicts.IsAlive(Trigger) ||
        Edicts.GetEntityGeneration(Trigger)!=TriggerGeneration) return false;
    const uint64 ClientGeneration=Edicts.GetEntityGeneration(Entity); uint64 Latest=0;
    for (const FTriggerReceipt& Receipt : TriggerReceipts[Entity].Records)
        if (Receipt.Sequence>Since && Receipt.Sequence>Latest && Receipt.ClientGeneration==ClientGeneration && Receipt.Trigger==Trigger &&
            Receipt.TriggerGeneration==TriggerGeneration) Latest=Receipt.Sequence;
    if (OutSequence) *OutSequence=Latest;
    return Latest>0;
}

bool FQuakeCServer::HasClientTriggerReceipt(int32 Entity,int32 Trigger,uint64 TriggerGeneration,uint64 Since,const FVector& Destination,bool bRequireMovement) const
{
    FQuakeCEntityHost Edicts;
    if (!RecordsClientTrigger(Entity) || !Edicts.IsAlive(Entity) || !Edicts.IsAlive(Trigger) ||
        Edicts.GetEntityGeneration(Trigger)!=TriggerGeneration || Destination.ContainsNaN()) return false;
    const FTriggerReceiptLog& Log=TriggerReceipts[Entity]; const uint64 ClientGeneration=Edicts.GetEntityGeneration(Entity);
    for (const FTriggerReceipt& Receipt : Log.Records)
        if (Receipt.Sequence>Since && Receipt.ClientGeneration==ClientGeneration && Receipt.Trigger==Trigger &&
            Receipt.TriggerGeneration==TriggerGeneration && (!bRequireMovement || !Receipt.Before.Equals(Receipt.After,.01)) && FVector::Dist2D(Receipt.After,Destination)<=64 &&
            FMath::Abs(Receipt.After.Z-Destination.Z)<=96) return true;
    return false;
}

/*
==============================================================================

THE MAP'S HULLS

The server's own collision data, held for as long as a worker may trace it,
and its own arithmetic: a bot's prediction meets the wall the server will.

==============================================================================
*/

class FQuakeBspCollision
{
public:
    explicit FQuakeBspCollision(const cworld_t* InWorld) : World(Collide_Retain(InWorld)) {}
    ~FQuakeBspCollision() { Collide_Release(World); }
    FQuakeBspCollision(const FQuakeBspCollision&) = delete;
    FQuakeBspCollision& operator=(const FQuakeBspCollision&) = delete;
    static TSharedPtr<const FQuakeBspCollision, ESPMode::ThreadSafe> Capture(FString& Error);
    bool IsAnotherGames() const { return Collide_Format(World) != COLLIDE_QUAKE; }
    bool HasModel(int32 ModelIndex) const { return ModelIndex >= 0 && ModelIndex < Collide_NumModels(World); }
    bool TraceModel(int32 ModelIndex, const FVector& Origin, const FVector& Start, const FVector& End,
        const FVector& Mins, const FVector& Maxs, FQuakeCTraceResult& Out, FString& Error) const;
    bool PointContents(const FVector& Position, int32& OutContents, FString& Error) const;

private:
    const cworld_t* World;
};

TSharedPtr<const FQuakeBspCollision, ESPMode::ThreadSafe> FQuakeBspCollision::Capture(FString& Error)
{
    const cworld_t* World = BotSV_Collision();
    if (!World) { Error = TEXT("The map has no hulls to trace"); return nullptr; }
    return TSharedPtr<const FQuakeBspCollision, ESPMode::ThreadSafe>(std::make_shared<const FQuakeBspCollision>(World));
}

bool FQuakeBspCollision::TraceModel(int32 ModelIndex, const FVector& Origin, const FVector& Start, const FVector& End,
    const FVector& Mins, const FVector& Maxs, FQuakeCTraceResult& Out, FString& Error) const
{
    Error.Reset();
    if (!HasModel(ModelIndex) || Origin.ContainsNaN() || Start.ContainsNaN() || End.ContainsNaN() ||
        Mins.ContainsNaN() || Maxs.ContainsNaN() || Mins.X > Maxs.X || Mins.Y > Maxs.Y || Mins.Z > Maxs.Z)
    {
        Error = TEXT("Invalid Quake BSP model hull trace");
        return false;
    }
    cquery_t Query{};
    const float Place[3] = {float(Origin.X), float(Origin.Y), float(Origin.Z)};
    for (int32 I = 0; I < 3; ++I)
    {
        Query.start[I] = float(Start[I]); Query.end[I] = float(End[I]);
        Query.mins[I] = float(Mins[I]); Query.maxs[I] = float(Maxs[I]);
    }
    Query.mask = Collide_Mask(Collide_Format(World), CLIP_PLAYER);
    ctrace_t Trace;
    if (!Collide_TraceModel(World, ModelIndex, Place, nullptr, &Query, &Trace))
    { Error = TEXT("The map has no clipping hulls, or a broken one"); return false; }
    FQuakeCTraceResult Result;
    Result.bAllSolid = Trace.allsolid != 0; Result.bStartSolid = Trace.startsolid != 0;
    Result.bInOpen = Trace.inopen != 0; Result.bInWater = Trace.inwater != 0;
    if (Collide_Format(World) != COLLIDE_QUAKE && ModelIndex == 0 && Mins.X < Maxs.X)
    {   // Quake's hulls say what a box went through, brushes only what a line did: where its feet and middle came to rest
        for (const float Height : {Query.mins[2] + 1.f, 4.f})
        {
            const float P[3] = {Trace.endpos[0], Trace.endpos[1], Trace.endpos[2] + Height};
            int Contents = 0;
            if (Collide_WorldContents(World, P, &Contents) && Collide_QuakeContents(Collide_Format(World), Contents) <= -3) Result.bInWater = true;
        }
    }
    Result.Fraction = Trace.fraction;
    Result.EndPosition = FVector(Trace.endpos[0], Trace.endpos[1], Trace.endpos[2]);
    Result.PlaneNormal = FVector(Trace.normal[0], Trace.normal[1], Trace.normal[2]);
    Result.PlaneDistance = Trace.dist;
    Out = Result;
    return true;
}

bool FQuakeBspCollision::PointContents(const FVector& Position, int32& OutContents, FString& Error) const
{
    Error.Reset();
    if (Position.ContainsNaN() || Position.GetAbsMax() > MAX_flt) { Error = TEXT("Invalid static point contents query"); return false; }
    const float P[3] = {float(Position.X), float(Position.Y), float(Position.Z)};
    int Contents;
    if (!Collide_WorldContents(World, P, &Contents))
    { Error = TEXT("Static point contents met a broken hull"); return false; }
    OutContents = AQuakeLevel::NormalizePointContents(Collide_QuakeContents(Collide_Format(World), Contents));
    return true;
}

/*
==============================================================================

TRACES

==============================================================================
*/

namespace
{
    void SelectHit(FQuakeCTraceResult& Closest, FQuakeCTraceResult Hit, int32 Entity)
    {
        if (Hit.bAllSolid || Hit.bStartSolid || Hit.Fraction < Closest.Fraction)
        {
            Hit.HitEntity = Entity;
            Hit.bStartSolid |= Closest.bStartSolid;
            Closest = Hit;
        }
    }

    bool ReadNumber(int32 Entity, const TCHAR* Name, float& Out)
    {
        FQuakeCDefinition Field;
        const uint32* Words = BotSV_EdictFields(Entity);
        if (!Words || !GServer.GetProgram().FindField(Name, Field) || Field.Offset >= BotSV_EntityFields()) return false;
        Out = WordFloat(Words[Field.Offset]);
        return true;
    }

    bool ReadVector(int32 Entity, const TCHAR* Name, FVector& Out)
    {
        FQuakeCDefinition Field;
        const uint32* Words = BotSV_EdictFields(Entity);
        if (!Words || !GServer.GetProgram().FindField(Name, Field) || Field.Offset + 2 >= BotSV_EntityFields()) return false;
        Out = FVector(WordFloat(Words[Field.Offset]), WordFloat(Words[Field.Offset + 1]), WordFloat(Words[Field.Offset + 2]));
        return !Out.ContainsNaN();
    }
}

// What bots learned holds for the same map made into Quake's the same way.
static FString HashMap(const FString& Name, const uint8* Bytes, int32 Length)
{
    const int Revision = BotSV_MapRevision(*Name);
    if (!Revision) return FSHA1::HashBuffer(Bytes, Length).ToString();
    TArray<uint8> All;
    All.Append(Bytes, Length);
    for (int32 I = 0; I < 4; ++I) All.Add(static_cast<uint8>(Revision >> (I * 8)));
    return FSHA1::HashBuffer(All.GetData(), All.Num()).ToString();
}

FQuakeCHullTrace::FQuakeCHullTrace(FQuakeCServer& InServer, AQuakeLevel& InLevel) : Server(InServer), Level(InLevel) {}

AQuakeLevel* FQuakeCHullTrace::GetLevel() const { return Level.bLoaded ? &Level : nullptr; }

bool FQuakeCHullTrace::Initialize(FString& Error)
{
    Error.Reset();
    Geometry.Reset(); BspHash.Reset();
    ++WorldRevision;
    Geometry = FQuakeBspCollision::Capture(Error);
    if (!Geometry) return false;
    int Length = 0;
    const FString Path = FString::Printf(TEXT("maps/%s.bsp"), BotSV_MapName());
    if (void* Bytes = BotSV_LoadFile(*Path, &Length))
    {
        BspHash = HashMap(BotSV_MapName(), static_cast<const uint8*>(Bytes), Length);
        std::free(Bytes);
    }
    if (BspHash.IsEmpty()) { Geometry.Reset(); Error = TEXT("Quake trace could not read the selected BSP"); return false; }
    return true;
}

void FQuakeCHullTrace::Reset() { Geometry.Reset(); BspHash.Reset(); }

bool FQuakeCHullTrace::TraceWorldHull(const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
    FQuakeCTraceResult& Out, FString& Error) const
{
    return TraceModelHull(0, FVector::ZeroVector, Start, End, Mins, Maxs, Out, Error);
}

bool FQuakeCHullTrace::TraceModelHull(int32 ModelIndex, const FVector& Origin, const FVector& Start, const FVector& End,
    const FVector& Mins, const FVector& Maxs, FQuakeCTraceResult& Out, FString& Error) const
{
    if (Geometry) return Geometry->TraceModel(ModelIndex, Origin, Start, End, Mins, Maxs, Out, Error);
    Error = TEXT("Uninitialized Quake BSP trace");
    return false;
}

TUniquePtr<FQuakeCHullTrace::FStaticSnapshot> FQuakeCHullTrace::CaptureStaticSnapshot(FString& Error) const
{
    Error.Reset();
    if (!Geometry) { Error = TEXT("Cannot snapshot an uninitialized Quake BSP trace"); return nullptr; }
    auto Snapshot = MakeUnique<FStaticSnapshot>();
    Snapshot->Geometry = Geometry;
    return Snapshot;
}

bool FQuakeCHullTrace::FStaticSnapshot::TraceWorldHull(const FVector& Start,const FVector& End,const FVector& Mins,const FVector& Maxs,
    FQuakeCTraceResult& Out,FString& Error) const
{
    return TraceModelHull(0,FVector::ZeroVector,Start,End,Mins,Maxs,Out,Error);
}

bool FQuakeCHullTrace::FStaticSnapshot::PointContents(const FVector& Position, int32& OutContents, FString& Error) const
{
    if (Geometry) return Geometry->PointContents(Position, OutContents, Error);
    Error = TEXT("Uninitialized static Quake BSP snapshot");
    return false;
}

bool FQuakeCHullTrace::FStaticSnapshot::IsAnotherGames() const { return Geometry && Geometry->IsAnotherGames(); }

bool FQuakeCHullTrace::FStaticSnapshot::TraceModelHull(int32 ModelIndex, const FVector& Origin, const FVector& Start,
    const FVector& End, const FVector& Mins, const FVector& Maxs, FQuakeCTraceResult& Out, FString& Error) const
{
    if (Geometry) return Geometry->TraceModel(ModelIndex, Origin, Start, End, Mins, Maxs, Out, Error);
    Error = TEXT("Uninitialized static Quake BSP snapshot");
    return false;
}

bool FQuakeCHullTrace::FStaticSnapshot::TraceWorldAndModelHull(int32 ModelIndex,const FVector& Origin,const FVector& Start,const FVector& End,
    const FVector& Mins,const FVector& Maxs,FQuakeCTraceResult& Out,FString& Error) const
{
    FQuakeCTraceResult World,Brush;
    if (ModelIndex <= 0 || !Geometry || !Geometry->HasModel(ModelIndex)) { Error=TEXT("A map brush submodel is required"); return false; }
    if (!TraceWorldHull(Start,End,Mins,Maxs,World,Error)) return false;
    if (World.bAllSolid) { Out=World; return true; }
    if (!TraceModelHull(ModelIndex,Origin,Start,End,Mins,Maxs,Brush,Error)) return false;
    SelectHit(World, Brush, 1);
    Out = World;
    return true;
}

bool FQuakeCHullTrace::Sweep(int32 MoveType, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
    int32 IgnoredEntity, FQuakeCTraceResult& Out, FString& Error) const
{
    Error.Reset();
    if (!Geometry || !Server.GetHost().IsAlive(IgnoredEntity) || MoveType < 0 || MoveType > 2 ||
        Start.ContainsNaN() || End.ContainsNaN() || Mins.ContainsNaN() || Maxs.ContainsNaN())
    { Error = TEXT("Invalid QuakeC entity sweep"); return false; }
    const float S[3] = {float(Start.X), float(Start.Y), float(Start.Z)}, E[3] = {float(End.X), float(End.Y), float(End.Z)};
    const float Lo[3] = {float(Mins.X), float(Mins.Y), float(Mins.Z)}, Hi[3] = {float(Maxs.X), float(Maxs.Y), float(Maxs.Z)};
    bottrace_t T;
    BotSV_Move(S, Lo, Hi, E, MoveType, IgnoredEntity, &T);
    FQuakeCTraceResult Result;
    Result.bAllSolid = T.allsolid != 0; Result.bStartSolid = T.startsolid != 0;
    Result.bInOpen = T.inopen != 0; Result.bInWater = T.inwater != 0;
    Result.Fraction = T.fraction;
    Result.EndPosition = FVector(T.endpos[0], T.endpos[1], T.endpos[2]);
    Result.PlaneNormal = FVector(T.normal[0], T.normal[1], T.normal[2]);
    Result.PlaneDistance = T.dist;
    Result.HitEntity = T.ent;
    Out = Result;
    return true;
}

FQuakeCHullTrace::FPlayerHull FQuakeCHullTrace::StandingHull() const
{
    // Match Quake III's player box, including Quake's fixed-size BSP hulls. A bot
    // beside a wall otherwise starts every route and escape probe in solid.
    if (FQuakeCUserMove::GetGame()==3 && IsAnotherGames())
        return {FVector(-15,-15,-24),FVector(15,15,32)};
    return {};
}

bool FQuakeCHullTrace::TraceEntityHull(const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
    int32 MoveType, int32 IgnoredEntity, FQuakeCTraceResult& Out, FString& Error) const
{
    return Sweep(MoveType, Start, End, Mins, Maxs, IgnoredEntity, Out, Error);
}

bool FQuakeCHullTrace::TraceLine(const FVector& Start, const FVector& End, int32 MoveType, int32 IgnoredEntity,
    FQuakeCTraceResult& Out, FString& Error) const
{
    return Sweep(MoveType, Start, End, FVector::ZeroVector, FVector::ZeroVector, IgnoredEntity, Out, Error);
}

bool FQuakeCHullTrace::PointContents(const FVector& Position,int32& OutContents,FString& Error) const
{
    Error.Reset();
    if (!Level.bLoaded || Position.ContainsNaN() || Position.GetAbsMax()>MAX_flt)
    { Error=TEXT("Invalid QuakeC point contents query"); return false; }
    const float P[3] = {float(Position.X), float(Position.Y), float(Position.Z)};
    OutContents = AQuakeLevel::NormalizePointContents(BotSV_PointContents(P));
    return true;
}

bool FQuakeCHullTrace::IsLineFreeOfHazards(const FVector& Start,const FVector& End,bool& bFree,FString& Error) const
{
    Error.Reset(); bFree=false;
    if (!Level.bLoaded || Start.ContainsNaN() || End.ContainsNaN() || Start.GetAbsMax()>MAX_flt || End.GetAbsMax()>MAX_flt)
    { Error=TEXT("Invalid QuakeC hazard line query"); return false; }
    const float S[3] = {float(Start.X), float(Start.Y), float(Start.Z)}, E[3] = {float(End.X), float(End.Y), float(End.Z)};
    bFree = BotSV_LineFreeOfHazards(S, E) != 0;
    return true;
}

bool FQuakeCHullTrace::IsAnotherGames() const
{
    const cworld_t* World = Level.bLoaded ? BotSV_Collision() : nullptr;
    return World && Collide_Format(World) != COLLIDE_QUAKE;
}

bool FQuakeCHullTrace::IsBurningNear(const FBox& Box,bool& bNear,FString& Error) const
{
    Error.Reset(); bNear=false;
    if (!Level.bLoaded || !Box.IsValid || Box.Min.ContainsNaN() || Box.Max.ContainsNaN() ||
        Box.Min.GetAbsMax()>MAX_flt || Box.Max.GetAbsMax()>MAX_flt)
    { Error=TEXT("Invalid QuakeC liquid box query"); return false; }
    const float Min[3] = {float(Box.Min.X), float(Box.Min.Y), float(Box.Min.Z)}, Max[3] = {float(Box.Max.X), float(Box.Max.Y), float(Box.Max.Z)};
    bNear = BotSV_BurningNear(Min, Max) != 0;
    return true;
}

bool FQuakeCHullTrace::IsBspEntity(int32 Entity,bool& bIsBsp,FString& Error) const
{
    Error.Reset(); bIsBsp=false; float Value=0.f;
    if (!Server.GetHost().IsAlive(Entity) || !ReadNumber(Entity, TEXT("solid"), Value))
    { Error=TEXT("QuakeC ground entity is unavailable"); return false; }
    if (!FMath::IsFinite(Value)) { Error=TEXT("Invalid QuakeC ground solidity"); return false; }
    bIsBsp=Value==4.f; return true;
}

namespace
{
    // Each solid edict but the world and the one ignored, by its absolute bounds.
    template <typename F> bool ForEachSolid(int32 IgnoredEntity, TConstArrayView<int32> IgnoredOthers, FString& Error, F&& Each)
    {
        // Planning asks this of every edict a thousand times a plan, so the
        // fields are found once a call and each edict is reached in one step.
        FQuakeCDefinition SolidField, MinField, MaxField;
        const int32 Fields = BotSV_EntityFields();
        const bool bSolidField = GServer.GetProgram().FindField(TEXT("solid"), SolidField) && SolidField.Offset < Fields;
        const bool bBoundsFields = GServer.GetProgram().FindField(TEXT("absmin"), MinField) && MinField.Offset + 2 < Fields &&
            GServer.GetProgram().FindField(TEXT("absmax"), MaxField) && MaxField.Offset + 2 < Fields;
        const int32 Edicts = BotSV_NumEdicts();
        for (int32 Entity = 1; Entity < Edicts; ++Entity)
        {
            if (Entity == IgnoredEntity || IgnoredOthers.Contains(Entity)) continue;
            const uint32* Words = BotSV_LiveEdictFields(Entity);
            if (!Words) continue;
            if (!bSolidField) { Error=TEXT("QuakeC entity bounds fields are unavailable"); return false; }
            const float Solidity = WordFloat(Words[SolidField.Offset]);
            if (Solidity==0.f || Solidity==1.f) continue;
            if (Solidity!=2.f && Solidity!=3.f && Solidity!=4.f) { Error=TEXT("Invalid QuakeC entity solidity"); return false; }
            if (!bBoundsFields) { Error=TEXT("Invalid QuakeC entity bounds"); return false; }
            const FVector A(WordFloat(Words[MinField.Offset]), WordFloat(Words[MinField.Offset + 1]), WordFloat(Words[MinField.Offset + 2]));
            const FVector B(WordFloat(Words[MaxField.Offset]), WordFloat(Words[MaxField.Offset + 1]), WordFloat(Words[MaxField.Offset + 2]));
            if (A.ContainsNaN() || B.ContainsNaN() || A.X>B.X || A.Y>B.Y || A.Z>B.Z)
            { Error=TEXT("Invalid QuakeC entity bounds"); return false; }
            if (Each(Entity, FBox(A, B))) return true;
        }
        return true;
    }
}

bool FQuakeCHullTrace::CaptureSolidBounds(int32 IgnoredEntity,TArray<FBox>& Out,FString& Error) const
{
    Error.Reset(); TArray<FBox> Boxes;
    if (!Server.GetHost().IsAlive(IgnoredEntity)) { Error=TEXT("QuakeC entity bounds fields are unavailable"); return false; }
    if (!ForEachSolid(IgnoredEntity, {}, Error, [&](int32, const FBox& Box) { Boxes.Add(Box); return false; })) return false;
    Out=MoveTemp(Boxes); return true;
}

bool FQuakeCHullTrace::HasSolidEntityInBox(const FBox& Bounds,int32 IgnoredEntity,bool& bFound,FString& Error,int32 IgnoredOther) const
{
    const int32 Others[]={IgnoredOther};
    return HasSolidEntityInBox(Bounds,IgnoredEntity,bFound,Error,TConstArrayView<int32>(Others,IgnoredOther ? 1 : 0));
}

bool FQuakeCHullTrace::HasSolidEntityInBox(const FBox& Bounds,int32 IgnoredEntity,bool& bFound,FString& Error,TConstArrayView<int32> IgnoredOthers) const
{
    Error.Reset(); bFound=false;
    if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() || !Server.GetHost().IsAlive(IgnoredEntity))
    { Error=TEXT("Invalid QuakeC entity bounds query"); return false; }
    return ForEachSolid(IgnoredEntity, IgnoredOthers, Error, [&](int32, const FBox& Box) {
        if (!Bounds.Intersect(Box)) return false;
        bFound=true; return true;
    });
}

bool FQuakeCHullTrace::CaptureMapBrushes(TArray<FCapturedMapBrush>& Out,FString& Error) const
{
    Error.Reset(); TArray<FCapturedMapBrush> Captured;
    for (int32 Entity = 1; Entity < BotSV_NumEdicts(); ++Entity)
    {
        if (!BotSV_EdictInUse(Entity)) continue;
        const int32 ModelIndex = BotSV_SubmodelOf(Entity);
        if (ModelIndex <= 0) continue;
        float Solidity=0,Movement=0;
        if (!ReadNumber(Entity, TEXT("solid"), Solidity) || !ReadNumber(Entity, TEXT("movetype"), Movement))
        { Error=TEXT("QuakeC brush snapshot fields are unavailable"); return false; }
        if (!FMath::IsFinite(Solidity) || !FMath::IsFinite(Movement)) { Error=TEXT("Invalid QuakeC brush state"); return false; }
        if (Solidity!=4.f) continue;
        if (Movement != 7.f || !Geometry || !Geometry->HasModel(ModelIndex)) { Error=TEXT("Invalid QuakeC brush model binding"); return false; }
        FCapturedMapBrush Brush; FVector A,B;
        if (!ReadVector(Entity, TEXT("origin"), Brush.Origin) || !ReadVector(Entity, TEXT("absmin"), A) || !ReadVector(Entity, TEXT("absmax"), B) ||
            Brush.Origin.GetAbsMax()>MAX_flt || A.X>B.X || A.Y>B.Y || A.Z>B.Z) { Error=TEXT("Invalid QuakeC brush snapshot bounds"); return false; }
        Brush.Entity=Entity; Brush.Generation=BotSV_EdictGeneration(Entity); Brush.ModelIndex=ModelIndex; Brush.Bounds=FBox(A,B);
        Captured.Add(MoveTemp(Brush));
    }
    Out=MoveTemp(Captured); return true;
}

/*
==============================================================================

THE LEVEL

==============================================================================
*/

namespace
{
    // The entity lump's tokens: a brace, or a quoted or bare word.
    bool NextToken(const char*& P, FString& Out)
    {
        for (;;)
        {
            while (*P && (unsigned char)*P <= ' ') ++P;
            if (P[0] != '/' || P[1] != '/') break;
            while (*P && *P != '\n') ++P;
        }
        if (!*P) return false;
        if (*P == '{' || *P == '}') { Out = FString(std::string(1, *P)); ++P; return true; }
        std::string Word;
        if (*P == '"')
        {
            ++P;
            while (*P && *P != '"') Word += *P++;
            if (*P == '"') ++P;
        }
        else while (*P && (unsigned char)*P > ' ' && *P != '{' && *P != '}') Word += *P++;
        Out = FString(Word);
        return true;
    }
}

void AQuakeLevel::Load()
{
    static uint64 Serial = 0;
    Entities.Reset();
    const char* P = BotSV_EntityString();
    FString Token;
    while (P && NextToken(P, Token))
    {
        if (Token != TEXT("{")) break;
        FQuakeEntity Entity;
        while (NextToken(P, Token) && Token != TEXT("}"))
        {
            FString Value;
            if (!NextToken(P, Value)) break;
            Entity.Properties.Add(Token, Value);
        }
        Entities.Add(MoveTemp(Entity));
    }
    const cworld_t* World = BotSV_Collision();
    QuakeCContactMotion::bNudgesOffPlanes = World && Collide_Format(World) == COLLIDE_QUAKE3;
    ObjectSerial = ++Serial;
    bLoaded = true;
}

void AQuakeLevel::Unload() { Entities.Reset(); bLoaded = false; ObjectSerial = 0; }

FVector AQuakeLevel::ParseOrigin(const FString& Text)
{
    TArray<FString> Parts;
    Text.ParseIntoArrayWS(Parts);
    if (Parts.Num() != 3) return FVector::ZeroVector;
    return FVector(std::atof(*Parts[0]), std::atof(*Parts[1]), std::atof(*Parts[2]));
}

bool AQuakeLevel::TryLightPoint(const FVector& WorldPosition,int32& OutLight) const
{
    OutLight=0;
    if (WorldPosition.ContainsNaN()) return false;
    const float P[3] = {float(WorldPosition.X), float(WorldPosition.Y), float(WorldPosition.Z)};
    int Light = 0;
    if (!BotSV_LightPoint(P, &Light)) return false;
    OutLight = Light;
    return true;
}

float AQuakeLevel::SoundReach(const FVector& QuakeEye,const FVector& QuakeSource,float& Walls) const
{
    Walls=0.f;
    if (QuakeEye.ContainsNaN() || QuakeSource.ContainsNaN() || QuakeEye.GetAbsMax()>MAX_flt || QuakeSource.GetAbsMax()>MAX_flt) return 1.f;
    const float E[3] = {float(QuakeEye.X), float(QuakeEye.Y), float(QuakeEye.Z)};
    const float S[3] = {float(QuakeSource.X), float(QuakeSource.Y), float(QuakeSource.Z)};
    const float Reach = BotSV_SoundReach(E, S, &Walls);
    if (!FMath::IsFinite(Reach) || !FMath::IsFinite(Walls)) { Walls=0.f; return 1.f; }
    Walls=FMath::Clamp(Walls,0.f,1.f);
    return FMath::Clamp(Reach,0.f,1.f);
}

EQuakeSurface AQuakeLevel::SurfaceOnLine(const FVector& QuakeStart, const FVector& QuakeEnd) const
{
    const float S[3] = {float(QuakeStart.X), float(QuakeStart.Y), float(QuakeStart.Z)};
    const float E[3] = {float(QuakeEnd.X), float(QuakeEnd.Y), float(QuakeEnd.Z)};
    const char* Name = BotSV_FaceOnLine(S, E);
    return Name ? SurfaceOfTexture(FString(Name)) : EQuakeSurface::Stone;
}

// The word a texture's name starts with says what it is.
EQuakeSurface AQuakeLevel::SurfaceOfTexture(const FString& Name)
{
    if (Name.StartsWith(TEXT("*"))) return EQuakeSurface::None;
    int32 Start = Name.StartsWith(TEXT("+")) ? 2 : 0;
    int32 End = Start;
    while (End < Name.Len() && std::isalpha((unsigned char)Name[End])) ++End;
    const FString Word = Name.Mid(Start, End - Start).ToLower();
    static const TMap<FString, EQuakeSurface> Words = []
    {
        TMap<FString, EQuakeSurface> Result;
        for (const TCHAR* Each : {TEXT("sky"), TEXT("trigger"), TEXT("clip")}) Result.Add(Each, EQuakeSurface::None);
        for (const TCHAR* Each : {TEXT("metal"), TEXT("metalt"), TEXT("mmetal"), TEXT("nmetal"), TEXT("lgmetal"), TEXT("emetal"), TEXT("metflor"), TEXT("wmet"), TEXT("met"),
            TEXT("m"), TEXT("wizmet"), TEXT("cop"), TEXT("ecop"), TEXT("tech"), TEXT("plat"), TEXT("door"), TEXT("adoor"), TEXT("edoor"), TEXT("dr"), TEXT("comp"),
            TEXT("slip"), TEXT("slipside"), TEXT("sliplite"), TEXT("slipbot"), TEXT("sliptop"), TEXT("slipbotsd"), TEXT("sliptopsd"), TEXT("tlight"), TEXT("light"),
            TEXT("button"), TEXT("butn"), TEXT("butnn"), TEXT("basebtn"), TEXT("basebutn"), TEXT("floorsw"), TEXT("mtlsw"), TEXT("switch"), TEXT("swtch"), TEXT("mswtch"),
            TEXT("wswitch"), TEXT("azswitch"), TEXT("shoot"), TEXT("key"), TEXT("wkey"), TEXT("batt"), TEXT("exit"), TEXT("wexit"), TEXT("enter"), TEXT("wenter"),
            TEXT("window"), TEXT("wizwin")}) Result.Add(Each, EQuakeSurface::Metal);
        for (const TCHAR* Each : {TEXT("ground"), TEXT("wgrnd"), TEXT("wgrass"), TEXT("vine")}) Result.Add(Each, EQuakeSurface::Ground);
        for (const TCHAR* Each : {TEXT("wood"), TEXT("wizwood"), TEXT("woodflr"), TEXT("wwood"), TEXT("crate")}) Result.Add(Each, EQuakeSurface::Wood);
        return Result;
    }();
    const EQuakeSurface* Found = Words.Find(Word);
    return Found ? *Found : EQuakeSurface::Stone;
}

/*
==============================================================================

THE MAP WORLD

==============================================================================
*/

FQuakeCServer* FQuakeCMapWorld::GetOwnershipServer() const { return GLevel.bLoaded ? &GServer : nullptr; }
FQuakeCHullTrace* FQuakeCMapWorld::GetTrace() const { return GLevel.bLoaded && GTrace ? GTrace.Get() : nullptr; }
int32 FQuakeCMapWorld::GetClientColors(int32 Entity) const { return BotSV_ClientColors(Entity); }

bool FQuakeCMapWorld::StartDemo(int32 Entity, const FString& Path, float Interval, FString& Error)
{
    char Message[256] = {};
    if (BotSV_StartDemo(Entity, TCHAR_TO_UTF8(*Path), Interval, Message, sizeof(Message))) { Error.Reset(); return true; }
    Error = FString(Message);
    return false;
}

bool FQuakeCMapWorld::StopDemo(int32 Entity, FString& Error)
{
    BotSV_StopDemo(Entity);
    Error.Reset();
    return true;
}

bool FQuakeCMapWorld::GetCvar(const FString& Name, float& Value, FString& Error) const
{
    Value = BotSV_CvarValue(*Name);
    return true;
}

/*
The bots read cvars by name several times a frame each, and the engine finds
a cvar by going down its whole list. A cvar is never freed (a set replaces only
its string), so the cvar a name's text finds is remembered with that text and
read from each time. A name no cvar has yet is looked for again next time.
*/
namespace
{
    struct FCvarLookup
    {
        const TCHAR* Text = nullptr;
        bool bEngineName = false;
        FString Name;
        const void* Cvar = nullptr;
    };
    constexpr int32 CvarLookups = 128;
    thread_local FCvarLookup CvarLookupTable[CvarLookups];

    const void* FindCvarByText(const TCHAR* Text, bool bEngineName)
    {
        FCvarLookup& Slot = CvarLookupTable[((reinterpret_cast<uintptr_t>(Text) >> 2) + bEngineName) % CvarLookups];
        if (Slot.Cvar && Slot.Text == Text && Slot.bEngineName == bEngineName && FCString::Strcmp(*Slot.Name, Text) == 0)
            return Slot.Cvar;
        const void* Cvar = BotSV_FindCvar(bEngineName ? *FQuakeCvars::EngineName(Text) : Text);
        if (Cvar) { Slot.Text = Text; Slot.bEngineName = bEngineName; Slot.Name = Text; Slot.Cvar = Cvar; }
        return Cvar;
    }
}

bool FQuakeCMapWorld::GetCvar(const TCHAR* Name, float& Value, FString& Error) const
{
    if (!Name) return GetCvar(FString(), Value, Error);
    const void* Cvar = FindCvarByText(Name, false);
    Value = Cvar ? BotSV_CvarHandleValue(Cvar) : 0.f;
    return true;
}

void FQuakeCMapWorld::Reset()
{
    Records.Reset(); SourceProperties.Reset(); Sounds.Reset(); Hits.Reset();
    for (FFlash& Flash : Flashes) Flash = FFlash();
    for (FSparks& One : Sparks) One = FSparks();
    PartialLine.Reset(); Lines.Reset();
}

// The bots keep the audible weapon, player and pickup sounds a player slot made,
// where they were made, and never the player's later state.
void FQuakeCMapWorld::HeardSound(int32 Entity, const FString& Sample, float Volume, float Attenuation, const FVector& Origin)
{
    if (Entity < 1 || Entity > GServer.GetMaxClients() || !(Volume > 0.f) || HearingSequence == MAX_uint64 || !BotSV_EdictInUse(Entity)) return;
    if (!Sample.StartsWith(TEXT("weapons/")) && !Sample.StartsWith(TEXT("player/")) && !Sample.StartsWith(TEXT("items/"))) return;
    float Flags = 0.f;
    if (!ReadNumber(Entity, TEXT("flags"), Flags) || !(Flags >= 0.f && Flags < 16777216.f) || (static_cast<int32>(Flags) & 128)) return;
    FVector Position = Origin;
    for (int32 Axis=0; Axis<3; ++Axis)
    {
        const double Coord = Position[Axis] * 8.0;
        if (!FMath::IsFinite(Coord) || Coord < -2147483648.0 || Coord >= 2147483648.0) return;
        const int32 Encoded = static_cast<int32>(Coord) & 65535;
        Position[Axis] = (Encoded < 32768 ? Encoded : Encoded - 65536) * .125;
    }
    if (Sounds.Num()>=64) Sounds.RemoveAt(0,1,EAllowShrinking::No);
    Sounds.Add({++HearingSequence,Entity,Position,GServer.GetTime(),Volume,Attenuation,Sample});
}

void FQuakeCMapWorld::MuzzleFlash(int32 Entity)
{
    if (Entity<=0 || Entity>=static_cast<int32>(UE_ARRAY_COUNT(Flashes)) || !BotSV_EdictInUse(Entity)) return;
    FVector Position;
    if (!ReadVector(Entity, TEXT("origin"), Position) || Position.GetAbsMax()>MAX_flt) return;
    FFlash& Event=Flashes[Entity];
    Event.Generation=BotSV_EdictGeneration(Entity);
    Event.Time=GServer.GetTime(); Event.Origin=Position;
}

bool FQuakeCMapWorld::HasRecentPlayerMuzzleFlash(int32 Entity,const FVector& CurrentOrigin) const
{
    if (Entity<=0 || Entity>=static_cast<int32>(UE_ARRAY_COUNT(Flashes)) || !BotSV_EdictInUse(Entity) ||
        CurrentOrigin.ContainsNaN() || CurrentOrigin.GetAbsMax()>MAX_flt) return false;
    const FFlash& Event=Flashes[Entity]; const float Time=GServer.GetTime();
    return Event.Generation!=0 && Event.Generation==BotSV_EdictGeneration(Entity) &&
        Time>=Event.Time && Time-Event.Time<=.18f && FVector::DistSquared(CurrentOrigin,Event.Origin)<=64.0*64.0;
}

void FQuakeCMapWorld::PowerArmor(int32 Entity,bool bShield)
{
    if (Entity<=0 || Entity>=static_cast<int32>(UE_ARRAY_COUNT(Sparks)) || !BotSV_EdictInUse(Entity)) return;
    Sparks[Entity]={BotSV_EdictGeneration(Entity),GServer.GetTime(),bShield};
}

void FQuakeCMapWorld::Hit(int32 Attacker,int32 Target,int32 Gun,float Damage)
{
    // Every bot looks each frame, so only a frame's worth need be kept.
    if (Hits.Num()>=256) Hits.RemoveAt(0,1,EAllowShrinking::No);
    Hits.Add({++HitSequence,Attacker,Target,Gun,Damage,GServer.GetTime()});
}

bool FQuakeCMapWorld::GetPowerArmorSparks(int32 Entity,float& When,bool& bShield) const
{
    if (Entity<=0 || Entity>=static_cast<int32>(UE_ARRAY_COUNT(Sparks)) || !BotSV_EdictInUse(Entity)) return false;
    const FSparks& Event=Sparks[Entity];
    When=Event.Time; bShield=Event.bShield;
    return Event.Generation!=0 && Event.Generation==BotSV_EdictGeneration(Entity) && GServer.GetTime()>=Event.Time;
}

void FQuakeCMapWorld::Broadcast(const FString& Text)
{
    for (int32 I = 0; I < Text.Len(); ++I)
    {
        const TCHAR C = Text[I];
        if (C != '\n') { PartialLine.AppendChar(C); continue; }
        if (Lines.Num() >= 64) Lines.RemoveAt(0);
        Lines.Add(PartialLine); ++LineSerial;
        PartialLine.Reset();
    }
}

void FQuakeCMapWorld::GetBroadcastLines(uint64& Cursor, TArray<FString>& Out) const
{
    Out.Reset();
    const uint64 First = LineSerial - Lines.Num() + 1;
    for (int32 I = 0; I < Lines.Num(); ++I)
        if (First + I > Cursor) Out.Add(Lines[I]);
    Cursor = LineSerial;
}

/*
==============================================================================

THE GAME WORLD

==============================================================================
*/

bool FQuakeCGameWorld::IsActive() const { return BotSV_Active() && GLevel.bLoaded && GTrace; }
FQuakeCMapWorld* FQuakeCGameWorld::GetMap() const { return GLevel.bLoaded ? &GMap : nullptr; }

bool FQuakeCGameWorld::AddScriptedClient(int32 Entity, const FString& Name, int32 Colors, FString& Error)
{
    Error.Reset();
    if (!IsActive() || Entity < 2 || Entity > GServer.GetMaxClients())
    { Error = TEXT("Scripted clients use reserved slots 2 through 16"); return false; }
    char Message[256] = {};
    if (!BotSV_ConnectBot(Entity, *Name, Colors, Message, sizeof(Message))) { Error = FString(Message); return false; }
    GServer.NoteClientJoined(Entity);
    return true;
}

/*
The bots reckon their moves as Quake's server takes them: on the ground along
the body, which leans a third as far as the view, and each as fast as it says.
The other games' players take keys, so these are the ones that go the same way.
*/
static void AsTheirKeys(int32 Game, bool bSwims, double Pitch, float& Forward, float& Side, float& Up)
{
    if (!bSwims)
    {
        const double Lean = FMath::Cos(FMath::DegreesToRadians(Pitch / 3.0));
        // Quake II goes by the view, up and down as well. Quake III has it on the flat.
        Forward = float(Forward * Lean / (Game == 2 ? FMath::Max(.1, FMath::Cos(FMath::DegreesToRadians(Pitch))) : 1.0));
        Up = 0.f;		// that would crouch, or jump
    }
    if (Game != 3) return;
    // The key pressed furthest has the speed, of 200 (sv_quake3.c), and the others the way.
    const double Speed = FMath::Min(320.0, FMath::Sqrt(double(Forward) * Forward + double(Side) * Side + double(Up) * Up));
    const double Most = FMath::Max3(FMath::Abs(Forward), FMath::Abs(Side), FMath::Abs(Up));
    if (Most <= 0.0) return;
    const double Scale = Speed / 320.0 * 200.0 / Most;
    Forward *= Scale; Side *= Scale; Up *= Scale;
}

bool FQuakeCGameWorld::StageScriptedClientCommand(int32 Entity, const FQuakeCPlayerCommand& Command, FString& Error)
{
    Error.Reset();
    if (!BotSV_ClientIsBot(Entity) || !BotSV_ClientSpawned(Entity) || Command.ViewAngles.ContainsNaN() ||
        Command.ViewAngles.GetAbsMax() > MAX_flt || !FMath::IsFinite(Command.ForwardMove) ||
        !FMath::IsFinite(Command.SideMove) || !FMath::IsFinite(Command.UpMove))
    { Error = TEXT("Cannot stage invalid input or replace input during a client frame"); return false; }
    const float Angles[3] = {float(Command.ViewAngles.X), float(Command.ViewAngles.Y), float(Command.ViewAngles.Z)};
    float Forward = Command.ForwardMove, Side = Command.SideMove, Up = Command.UpMove;
    if (const int32 Game = BotSV_BotGame(Entity))
    {
        const uint32* Words = BotSV_LiveEdictFields(Entity); FQuakeCDefinition Water;
        const bool bSwims = Words && GServer.GetProgram().FindField(TEXT("waterlevel"), Water) && WordFloat(Words[Water.Offset]) >= 2.f;
        AsTheirKeys(Game, bSwims, Command.ViewAngles.X, Forward, Side, Up);
    }
    BotSV_StageCommand(Entity, Angles, Command.bAttack, Command.bJump, Command.Impulse, Forward, Side, Up);
    return true;
}

bool FQuakeCGameWorld::RemoveScriptedClient(int32 Entity, FString& Error)
{
    Error.Reset();
    // A level change takes the client along, as it takes a player's.
    if (bTransition) return true;
    BotSV_DropBot(Entity);
    return true;
}

void FQuakeCGameWorld::Shutdown() { bShutdownRequested = true; }

/*
==============================================================================

CVARS, CONSOLE AND FILES

==============================================================================
*/

FQuakeCvars& FQuakeCvars::Get() { static FQuakeCvars Instance; return Instance; }

FString FQuakeCvars::EngineName(const FString& Name)
{
    return Name;
}

float FQuakeCvars::GetFloat(const FString& Name, float Fallback) const
{
    const FString Engine = EngineName(Name);
    const char* Text = BotSV_CvarString(*Engine);
    if (!Text || !*Text) return Fallback;
    return static_cast<float>(std::atof(Text));
}

float FQuakeCvars::GetFloat(const TCHAR* Name, float Fallback) const
{
    if (!Name) return GetFloat(FString(), Fallback);
    const void* Cvar = FindCvarByText(Name, true);
    const char* Text = Cvar ? BotSV_CvarHandleString(Cvar) : nullptr;
    if (!Text || !*Text) return Fallback;
    return static_cast<float>(std::atof(Text));
}

FString FQuakeCvars::GetString(const FString& Name) const
{
    const char* Text = BotSV_CvarString(*EngineName(Name));
    return Text ? FString(Text) : FString();
}

FQuakeClient& FQuakeClient::Get() { static FQuakeClient Instance; return Instance; }
void FQuakeClient::Print(const FString& Text) { BotSV_Print(*Text); }

FString FQuakePak::GetDataDirectory() { return FString(BotSV_BaseDir()) / TEXT("id1"); }

FString FQuakePak::GetModDirectory()
{
    const FString Game(BotSV_GameDir());
    return FPaths::IsSamePath(Game, GetDataDirectory()) ? FString() : Game;
}

namespace
{
    bool LoadFromSearchPath(const FString& Entry, TArray<uint8>& Out)
    {
        int Length = 0;
        void* Bytes = BotSV_LoadFile(*Entry, &Length);
        if (!Bytes) return false;
        Out.SetNumUninitialized(Length);
        if (Length) std::memcpy(Out.GetData(), Bytes, Length);
        std::free(Bytes);
        return true;
    }
}

bool FQuakePak::ReadEntry(const FString& Directory, const FString& Entry, TArray<uint8>& Out)
{
    if (Directory.IsEmpty() || Entry.IsEmpty()) return false;
    // The game's own directories are read as the game reads them, paks and all.
    if (FPaths::IsSamePath(Directory, GetDataDirectory()) || FPaths::IsSamePath(Directory, FString(BotSV_GameDir())))
        return LoadFromSearchPath(Entry, Out);
    return FFileHelper::LoadFileToArray(Out, *(Directory / Entry));
}

bool FQuakePak::ReadRereleaseEntry(const FString& Entry, TArray<uint8>& Out)
{
    int Length = 0;
    void* Bytes = BotSV_LoadRereleaseFile(*Entry, &Length);
    if (!Bytes) return false;
    Out.SetNumUninitialized(Length);
    if (Length) std::memcpy(Out.GetData(), Bytes, Length);
    std::free(Bytes);
    return true;
}

bool FQuakePak::ReadEntryFromLayers(const FString& DataDirectory, const FString& ModDirectory, const FString& Entry, TArray<uint8>& Out)
{
    return LoadFromSearchPath(Entry, Out);
}

/*
==============================================================================

THE ROSTER, AND THE ENGINE'S CALLS

==============================================================================
*/

namespace
{
    bool PrepareWorld(FString& Error)
    {
        GServer.ResetMap();
        if (!GServer.GetMutableProgram().Load(Error)) return false;
        GLevel.Load();
        GMap.Reset();
        if (!Trace().Initialize(Error)) { GLevel.Unload(); return false; }
        return true;
    }

    void ReleaseWorld()
    {
        Trace().Reset();
        GLevel.Unload();
        GMap.Reset();
    }

    // Bots that came through a level change and have no place in this one.
    void DropCarriedBots(int32 FirstEntity)
    {
        for (int32 Entity = FMath::Max(FirstEntity, 1); Entity <= BotSV_MaxClients(); ++Entity)
            if (BotSV_ClientIsBot(Entity) && !BotSV_ClientSpawned(Entity)) BotSV_DropBot(Entity);
    }

    void BotStatus();

    void StopRoster(bool bTransition)
    {
        if (!GRoster) return;
        // A dedicated server's log is all anyone sees of a match.
        if (BotSV_Dedicated()) BotStatus();
        FString Error;
        GMatch.Skills = GRoster->GetSkills();
        GGame.bTransition = bTransition;
        if (!GRoster->Stop(Error)) Print(FString::Printf(TEXT("Native bots did not stop cleanly: %s\n"), *Error));
        GRoster.Reset();
        GGame.bTransition = false;
        GGame.bShutdownRequested = false;
        CoreLogFlush();
    }

    void StartRoster()
    {
        FString Error;
        if (!PrepareWorld(Error))
        {
            Print(FString::Printf(TEXT("Native bots are unavailable on this map: %s\n"), *Error));
            DropCarriedBots(1);
            return;
        }
        GLastThink = -1.0;
        if (GMatch.Bots <= 0) { DropCarriedBots(1); return; }
        auto Roster = MakeUnique<FQuakeBotRoster>(GGame);
        TArray<float> Skills = GMatch.Skills;
        if (Skills.Num() > GMatch.Bots) Skills.SetNum(GMatch.Bots);
        // auto training measures what the bots prove of the level's navigation
        if (GTraining.Policy.IsActive() && !GTraining.Directory.IsEmpty())
            Roster->EnableAutoTrainingCoverage(GTraining.Auto.PriorForMap(FString(BotSV_MapName()).ToLower()));
        if (!Roster->Start(FString(BotSV_MapName()), GMatch.Bots, Error, Skills))
        {
            Print(FString::Printf(TEXT("Native bots could not start: %s\n"), *Error));
            DropCarriedBots(1);
            CoreLogFlush();
            return;
        }
        GRoster = MoveTemp(Roster);
        DropCarriedBots(GMatch.Bots + 2);
        CoreLogFlush();
    }

    // botmatch's arguments, and bottrain's: a name ending in * is a family of levels
    bool ParseBotMatchArguments(const TArray<FString>& Args, int32& Bots, FString& Choice, bool& bSpectate, bool* OutFamily = nullptr, bool* OutArmed = nullptr)
    {
        if (OutFamily) *OutFamily = false;
        for (int32 I = 1; I < Args.Num(); ++I)
        {
            if (Args[I].Equals(TEXT("--map"), ESearchCase::IgnoreCase))
            {
                if (++I >= Args.Num()) return false;
                Choice = Args[I];
            }
            else if (Args[I].IsNumeric()) Bots = std::atoi(*Args[I]);
            else if (Args[I].Equals(TEXT("spectate"), ESearchCase::IgnoreCase)) bSpectate = true;
            else if (OutArmed && Args[I].Equals(TEXT("armed"), ESearchCase::IgnoreCase)) *OutArmed = bSpectate = true;
            else Choice = Args[I];
        }
        if (Choice.EndsWith(TEXT("*")))
        {
            Choice.LeftChopInline(1);
            if (OutFamily) *OutFamily = !Choice.IsEmpty();
        }
        Bots = FMath::Clamp(Bots, 0, FQuakeBotMatch::MostBots);
        return true;
    }

    // Another game's are only for a choice that asks for them: q2:, or more of a name.
    TArray<FString> ListMaps(const FString& Choice = FString())
    {
        TArray<FString> Maps;
        if (Choice.Contains(TEXT(":")))
        {
            BotSV_ListArenas([](const char* Name, void* Context) {
                static_cast<TArray<FString>*>(Context)->Add(FString(Name));
            }, &Maps);
            // A level of a campaign has to be asked for by all of its name.
            if (!Maps.ContainsByPredicate([&](const FString& Name) { return Name.StartsWith(Choice, ESearchCase::IgnoreCase); }))
                Maps.Add(Choice.ToLower());
            return Maps;
        }
        BotSV_ListFiles("maps/", ".bsp", [](const char* Name, void* Context) {
            FString Map(Name + 5);
            Map.LeftChopInline(4);
            // b_*.bsp files are item models such as health boxes, not levels.
            if (!Map.StartsWith(TEXT("b_")) && !Map.Contains(TEXT("/"))) static_cast<TArray<FString>*>(Context)->Add(Map.ToLower());
        }, &Maps);
        return Maps;
    }

    FString MapTitle(const char* Entities)
    {
        FString Key, Value, Title;
        if (!NextToken(Entities, Key) || Key != TEXT("{")) return Title;
        // The first entity is worldspawn. Its message can contain multiple lines.
        while (NextToken(Entities, Key) && Key != TEXT("}"))
        {
            if (!NextToken(Entities, Value)) break;
            if (Key == TEXT("message")) Title = MoveTemp(Value);
        }
        Title.ReplaceInline(TEXT("\\n"), TEXT("\n"), ESearchCase::CaseSensitive);
        Title.ReplaceInline(TEXT("\t"), TEXT(" "));
        Title.TrimStartInline();
        return Title.Left(std::strcspn(*Title, "\r\n")).TrimEnd();
    }

    bool MapHasDeathmatchStart(const FString& Map, FString* BspHash = nullptr, FString* Title = nullptr)
    {
        const FString Path = FString::Printf(TEXT("maps/%s.bsp"), *Map);
        if (!BspHash)
        {
            char* Entities = BotSV_LoadMapEntities(*Path);
            if (!Entities) return false;
            const bool bHasStart = FQuakeBotMatch::HasDeathmatchStart(FString(Entities));
            if (bHasStart && Title) *Title = MapTitle(Entities);
            std::free(Entities);
            return bHasStart;
        }

        TArray<uint8> Bsp;
        if (!LoadFromSearchPath(Path, Bsp)) return false;
        if (BotSV_MapRevision(*Map))
        {
            if (!MapHasDeathmatchStart(Map)) return false;
            *BspHash = HashMap(Map, Bsp.GetData(), Bsp.Num());
            return true;
        }
        int32 Offset = 0, Size = 0;
        if (!BotSV_MapEntityRange(Bsp.GetData(), Bsp.Num(), &Offset, &Size)) return false;
        if (!FQuakeBotMatch::HasDeathmatchStart(FString(std::string(reinterpret_cast<const char*>(Bsp.GetData() + Offset), Size).c_str()))) return false;
        *BspHash = FQuakeBotNavMemory::HashBytes(Bsp);
        return true;
    }

    struct FMatchMap { FString Name, Title; };

    // Every level a botmatch can be played on, for Bot Match's list and for a
    // shuffled rotation: those with a deathmatch start, and of the other games'
    // those that can be played. Quake's first. What's installed stays as it is
    // while the game runs (another game folder starts it again).
    const TArray<FMatchMap>& MatchMaps()
    {
        static TArray<FMatchMap> Maps;
        static bool bListed = false;
        if (bListed) return Maps;
        bListed = true;
        TArray<FString> Names;
        BotSV_ListFiles("maps/", ".bsp", [](const char* Path, void* Context) {
            FString Map(Path + 5);
            Map.LeftChopInline(4);
            // b_*.bsp files are item models such as health boxes, not levels
            if (Map.IsEmpty() || Map.StartsWith(TEXT("b_"), ESearchCase::IgnoreCase)) return;
            // The botmatch command passes the name on as a single map argument.
            for (const char* C = *Map; *C; ++C) if (*C <= ' ' || *C >= 127 || std::strchr("/\\\";{}()':*", *C)) return;
            static_cast<TArray<FString>*>(Context)->Add(Map.ToLower());
        }, &Names);
        BotSV_ListArenas([](const char* Name, void* Context) { static_cast<TArray<FString>*>(Context)->Add(FString(Name)); }, &Names);
        Names.Sort([](const FString& A, const FString& B) {
            const int32 GameA = FQuakeBotRotation::GameOf(A), GameB = FQuakeBotRotation::GameOf(B);
            return GameA != GameB ? GameA < GameB : std::strcmp(*A, *B) < 0;
        });
        for (int32 I = 0; I < Names.Num(); ++I)
        {
            FMatchMap Map{Names[I], FString()};
            if ((I == 0 || Names[I] != Names[I - 1]) && MapHasDeathmatchStart(Map.Name, nullptr, &Map.Title)) Maps.Add(MoveTemp(Map));
        }
        return Maps;
    }

    void StopTraining();

    FString PickMatchMap(const FString& Choice)
    {
        FRandomStream Random(static_cast<int32>(FPlatformTime::Cycles()));
        return FQuakeBotMatch::PickMap(ListMaps(Choice), Choice, BotSV_Active() ? FString(BotSV_MapName()) : FString(),
            [](const FString& Name) { return MapHasDeathmatchStart(Name); }, Random);
    }

    /*
    ==============================================================================

    MAP ROTATION

    sv_maprotation: normal goes where the level says, random shuffles the levels
    of one game and mashup those of every game installed. Each is a round of its
    own, over at the first limit reached.

    ==============================================================================
    */

    enum { ROTATION_NORMAL, ROTATION_RANDOM, ROTATION_MASHUP };
    const TCHAR* RotationName(int32 Mode) { return Mode == ROTATION_MASHUP ? TEXT("Mash Up") : TEXT("Random"); }

    int32 RotationWanted(bool bSay = false)
    {
        const FString Mode(BotSV_CvarString("sv_maprotation"));
        if (Mode.Equals(TEXT("random"), ESearchCase::IgnoreCase)) return ROTATION_RANDOM;
        if (Mode.Equals(TEXT("mashup"), ESearchCase::IgnoreCase)) return ROTATION_MASHUP;
        if (bSay && !Mode.Equals(TEXT("normal"), ESearchCase::IgnoreCase))
            Print(FString::Printf(TEXT("sv_maprotation %s is none of normal, random and mashup. Playing normal.\n"), *Mode));
        return ROTATION_NORMAL;
    }

    FQuakeBotRotation MakeRotation(int32 Mode, int32 Game)
    {
        TArray<FString> Names;
        for (const FMatchMap& Map : MatchMaps()) Names.Add(Map.Name);
        int32 Seed = FMath::RoundToInt(BotSV_CvarValue("sv_maprotationseed"));
        if (Seed == 0) Seed = static_cast<int32>((FPlatformTime::Cycles64() ^ FPlatformProcess::GetCurrentProcessId()) % 999983) + 1;
        FQuakeBotRotation Rotation;
        Rotation.Start(Names, Seed, Mode == ROTATION_MASHUP ? INDEX_NONE : Game);
        FString Counts;
        for (int32 I = 0; I < FQuakeBotRotation::Games; ++I)
            if (Rotation.Num(I)) Counts += FString::Printf(TEXT("%s%s %d"), Counts.IsEmpty() ? TEXT("") : TEXT(", "), FQuakeBotRotation::GameName(I), Rotation.Num(I));
        Print(FString::Printf(TEXT("%s rotation, seed %d: %d maps%s%s%s\n"), RotationName(Mode), Seed, Rotation.Num(),
            Counts.IsEmpty() ? TEXT("") : TEXT(" ("), *Counts, Counts.IsEmpty() ? TEXT("") : TEXT(")")));
        return Rotation;
    }

    // The next that's still there to be played. Each that isn't goes from the
    // rotation, so this ends; empty once none is left.
    FString ChooseReady(FQuakeBotRotation& Rotation)
    {
        FString Map = Rotation.Choose();
        while (!Map.IsEmpty() && !BotSV_MapReady(*Map))
        {
            Print(FString::Printf(TEXT("Map rotation: %s can't be played, so it's passed over\n"), *Map));
            Rotation.Reject(Map);
            Map = Rotation.Choose();
        }
        return Map;
    }

    void ClearRotation()
    {
        GMatch.Rotation.Stop();
        GMatch.RotationMode = ROTATION_NORMAL;
        GMatch.Next.Reset();
        GMatch.bRoundOver = false;
    }

    // Whether the match goes round a rotation now, which may have been chosen since the level began
    bool RotationActive()
    {
        if (!GMatch.bActive || GTraining.Policy.IsActive()) return false;
        const int32 Mode = RotationWanted();
        if (Mode != GMatch.RotationMode)
        {
            ClearRotation();
            GMatch.RotationMode = Mode;
            if (Mode != ROTATION_NORMAL)
            {
                GMatch.Rotation = MakeRotation(Mode, FQuakeBotRotation::GameOf(FString(BotSV_MapName())));
                GMatch.Rotation.Played(FString(BotSV_MapName()));
            }
        }
        return Mode != ROTATION_NORMAL;
    }

    // How they stand, and why QuakeC ended the level if it was for a limit
    FString RoundStandings(FString& Reason)
    {
        struct FScore { FString Name; int32 Frags; };
        TArray<FScore> Scores;
        int32 Most = 0;		// QuakeC counts a spectator's too, from before they watched
        for (int32 Entity = 1; Entity <= BotSV_MaxClients(); ++Entity)
            if (BotSV_ClientActive(Entity)) Most = FMath::Max(Most, BotSV_ClientFrags(Entity));
        for (int32 Entity = 1; Entity <= BotSV_MaxClients(); ++Entity)
            if (BotSV_ClientPlaying(Entity)) Scores.Add({FString(BotSV_ClientName(Entity)), BotSV_ClientFrags(Entity)});
        std::stable_sort(Scores.begin(), Scores.end(), [](const FScore& A, const FScore& B) { return A.Frags > B.Frags; });
        const float FragLimit = BotSV_CvarValue("fraglimit"), TimeLimit = BotSV_CvarValue("timelimit") * 60.f;
        if (FragLimit > 0.f && Most >= FragLimit) Reason = TEXT("frag limit");
        else if (TimeLimit > 0.f && BotSV_Time() >= TimeLimit) Reason = TEXT("time limit");
        else Reason = TEXT("level exit");
        FString Text;
        for (const FScore& Score : Scores) Text += FString::Printf(TEXT("%s%s %d"), Text.IsEmpty() ? TEXT("") : TEXT(", "), *Score.Name, Score.Frags);
        return Text;
    }

    // The round's over: what comes next is chosen once, and everyone's told.
    void EndRound(const TCHAR* Why = nullptr)
    {
        if (GMatch.bRoundOver) return;
        GMatch.bRoundOver = true;
        GMatch.RoundOverAt = BotSV_Time();
        FString Reason;
        const FString Standings = RoundStandings(Reason);
        if (Why) Reason = Why;
        GMatch.Next = ChooseReady(GMatch.Rotation);
        Print(FString::Printf(TEXT("%s round %d on %s over after %.0f seconds: %s. Next: %s\n"), RotationName(GMatch.RotationMode), GMatch.Rotation.GetRound(),
            BotSV_MapName(), BotSV_Time(), *Reason, GMatch.Next.IsEmpty() ? TEXT("none") : *GMatch.Next));
        if (BotSV_CvarValue("developer") != 0.f) BotStatus();
        if (!Standings.IsEmpty()) Print(TEXT("Standings: ") + Standings + TEXT("\n"));
        if (GMatch.Next.IsEmpty()) { BotSV_CenterPrint(TEXT("No map is left: the match is over")); return; }
        const FMatchMap* Map = MatchMaps().FindByPredicate([](const FMatchMap& Each) { return Each.Name == GMatch.Next; });
        BotSV_CenterPrint(*(TEXT("Next: ") + (Map && !Map->Title.IsEmpty() ? Map->Title.Left(40) + TEXT(" (") + GMatch.Next + TEXT(")") : GMatch.Next)));
    }

    // Every map has been refused, the one that's up with them if it was in the
    // rotation, so there's nothing to go on to or back to, and the match ends.
    void FinishMatch()
    {
        Print(TEXT("Map rotation: no map is left that can be played, so the match is over\n"));
        ClearRotation();
        GMatch.bActive = false;		// nothing asks for another level before it's gone
        BotSV_InsertCommands("disconnect\n");
    }

    void GoToNext()
    {
        if (GMatch.Next.IsEmpty()) FinishMatch();
        else BotSV_ChangeLevel(*GMatch.Next);
    }

    // The bots can't play here. Rather than leave an empty level up till a
    // limit that may never come, the match goes on without it.
    void SkipLevel()
    {
        if (!RotationActive()) return;
        const FString Map(BotSV_MapName());
        Print(FString::Printf(TEXT("Map rotation: the bots can't play %s, so it's passed over\n"), *Map));
        GMatch.Rotation.Reject(Map);
        GMatch.bRoundOver = false;
        EndRound(TEXT("bots couldn't play"));
        GoToNext();
    }

    void UpdateRotation()
    {
        if (!GMatch.bActive || !BotSV_Active() || GTraining.Policy.IsActive()) return;
        if (!GMatch.bRoundOver) { if (BotSV_Intermission() && RotationActive()) EndRound(); }
        // QuakeC waits for someone to press a button. With bots one does; with
        // none, or in a mod they don't know, the next level comes anyway.
        else if (BotSV_Time() > GMatch.RoundOverAt + 15.0) GoToNext();
    }

    void StartMatch(const FString& Map, int32 Bots, bool bSpectate, int32 RotationMode = ROTATION_NORMAL, FQuakeBotRotation Rotation = {}, bool bArmed = false)
    {
        ClearRotation();
        GMatch.RotationMode = RotationMode;
        GMatch.Rotation = MoveTemp(Rotation);
        if (bSpectate && BotSV_Dedicated()) Print(TEXT("A dedicated server has no player of its own to spectate\n"));
        else if (bSpectate) BotSV_SpectateOnJoin(bArmed);
        GMatch.MixSeed = static_cast<int32>(FPlatformTime::Cycles64() ^ FPlatformProcess::GetCurrentProcessId());
        FQuakeBotCharacters::Instance().ResetLineup(GMatch.MixSeed);
        GMatch.bActive = true; GMatch.bPendingMap = true; GMatch.Bots = Bots; GMatch.Map = Map; GMatch.Skills.Reset();
        BotSV_CvarSet("sv_bots", *FString::FromInt(Bots));
        // A dedicated server has no client to disconnect; the map command ends its level.
        FString Commands = BotSV_Active() && !BotSV_Dedicated() ? TEXT("disconnect\n") : TEXT("");
        Commands += FString::Printf(TEXT("_botmatch_setup\nmap %s\n"), *Map);
        BotSV_InsertCommands(*Commands);
    }

    void BotMatch(const TArray<FString>& Args)
    {
        int32 Bots = FMath::RoundToInt(FQuakeCvars::Get().GetFloat(TEXT("sv_bots"), 8.f));
        if (BotSV_CvarValue("teamplay") != 0.f) { Print(TEXT("botmatch currently supports free-for-all only; set teamplay 0\n")); return; }
        FString Choice; bool bSpectate = false, bArmed = false;
        if (!ParseBotMatchArguments(Args, Bots, Choice, bSpectate, nullptr, &bArmed))
        { Print(TEXT("botmatch [bots] [level] [spectate|armed] : local native bots\n")); return; }
        const int32 Mode = RotationWanted(true);
        // No more than a game leaves the first level to the rotation too.
        const bool bGame = Choice == TEXT("q2:") || Choice == TEXT("q3:");
        const bool bShuffled = Mode != ROTATION_NORMAL && (Choice.IsEmpty() || (bGame && Mode == ROTATION_RANDOM));
        FString Map = bShuffled ? FString() : PickMatchMap(Choice);
        if (!bShuffled && Map.IsEmpty() && Choice.Contains(TEXT(":")) && !BotSV_MapReady(*Choice)) return;
        if (!bShuffled && Map.IsEmpty()) { Print(TEXT("No matching level has a deathmatch start\n")); return; }
        if (bSpectate && Bots == 0) { Print(TEXT("Add at least one bot to spectate\n")); return; }
        FQuakeBotRotation Rotation;
        if (Mode != ROTATION_NORMAL) Rotation = MakeRotation(Mode, FQuakeBotRotation::GameOf(bShuffled ? Choice : Map));
        if (bShuffled) Map = ChooseReady(Rotation);
        if (Map.IsEmpty()) { Print(TEXT("No map for this rotation is installed\n")); return; }
        StopTraining();
        StartMatch(Map, Bots, bSpectate, Mode, MoveTemp(Rotation), bArmed);
    }

    /*
    ==============================================================================

    BOT TRAINING

    ==============================================================================
    */

    bool TrainingAuto() { return GTraining.Policy.IsActive() && !GTraining.Directory.IsEmpty(); }

    float TrainingLimit()
    {
        const float Limit = BotSV_CvarValue("sv_trainingfrags");
        return FMath::IsFinite(Limit) && Limit >= 1.f ? FMath::Min(Limit, 10000.f) : 20.f;
    }

    // auto: what the bots proved of the level, told to the coverage it keeps
    void FinishAutoMap(const TCHAR* Reason)
    {
        if (!TrainingAuto() || GTraining.Map.IsEmpty() || GTraining.bReported) return;
        if (!GTraining.bMeasured) GTraining.Auto.BeginMap(GTraining.Map, GTraining.Rounds, {});
        TArray<FQuakeAutoTrainingCoverage::FLink> Links;
        const auto After = GRoster ? GRoster->FinishAutoTrainingCoverage(Links) : FQuakeAutoTrainingCoverage::FStats{};
        GTraining.Auto.FinishMap(GTraining.Map, GTraining.Rounds, After, Links, Reason);
        GTraining.bReported = true;
    }

    void ChooseAutoNext(const TCHAR* Reason)
    {
        if (!TrainingAuto() || GTraining.Map.IsEmpty() || GTraining.bReported) return;
        FinishAutoMap(Reason);
        GTraining.Next = GTraining.Auto.ChooseNext(GTraining.Map);
        if (GTraining.Next.IsEmpty()) Print(FString::Printf(TEXT("Auto-training finished. %s\n"), *GTraining.Auto.GetStopReason()));
        else Print(FString::Printf(TEXT("Auto-training next map: %s\n"), *GTraining.Next));
    }

    // auto: a level ends once it's measured with nothing left to prove, or at its time
    const TCHAR* AutoMapEnd()
    {
        if (GTraining.Map.IsEmpty() || GTraining.bReported || !GRoster || GRoster->IsGenerating()) return nullptr;
        const float Now = static_cast<float>(BotSV_Time());
        if (GTraining.Started < 0.f) GTraining.Started = Now;
        if (!GTraining.bMeasured)
        {
            const auto Before = GRoster->GetAutoTrainingCoverage();
            if (Before.bKnown)
            {
                GTraining.Auto.BeginMap(GTraining.Map, GTraining.Rounds, Before);
                GTraining.bMeasured = true;
                if (Before.Verified == Before.Goals) return TEXT("no coverage gaps");
            }
        }
        return Now - GTraining.Started >= GTraining.AutoLimit ? TEXT("time limit") : nullptr;
    }

    /*
    ==============================================================================

    THE SESSION TRACE

    ==============================================================================
    */

    FString EntityString(int32 Entity, const TCHAR* Name)
    {
        FQuakeCDefinition Field;
        const uint32* Words = BotSV_EdictFields(Entity);
        if (!Words || !BotSV_EdictInUse(Entity) || !GServer.GetProgram().FindField(Name, Field) || Field.Offset >= BotSV_EntityFields()) return {};
        return FString(BotPR_String(static_cast<int>(Words[Field.Offset]))).TrimStartAndEnd();
    }

    FString ClientName(int32 Entity)
    {
        return Entity >= 1 && Entity <= GServer.GetMaxClients() && BotSV_ClientActive(Entity) ? EntityString(Entity, TEXT("netname")) : FString();
    }

    void RecordActivity(const TCHAR* Type, FString Actor, FString Subject)
    {
        if (!GSession.bActivity || Actor.IsEmpty() || Subject.IsEmpty()) return;
        FQuakeTrainingActivity Activity;
        Activity.Type = Type; Activity.Actor = MoveTemp(Actor); Activity.Subject = MoveTemp(Subject);
        Activity.GameTime = GServer.GetTime();
        GSession.Trace.RecordActivity(Activity);
    }

    // a whole broadcast line: a frag if it's an obituary
    void TraceFrag(const FString& Line)
    {
        FString Victim, Killer, Weapon;
        if (FQuakeBotCharacters::ParseObituary(Line, Victim, Killer, Weapon))
        {
            if (Killer != Victim) RecordActivity(TEXT("frag"), MoveTemp(Killer), MoveTemp(Victim));
            return;
        }
        // The mission packs add weapon strings; QuakeC's obituary already
        // has both players before it puts its own words together.
        const int32 Target = GSession.ObituaryTarget, Attacker = GSession.ObituaryAttacker;
        if (Target != Attacker && Target >= 1 && Attacker >= 1)
            RecordActivity(TEXT("frag"), ClientName(Attacker), ClientName(Target));
    }

    // QuakeC builds an obituary from several bprints; a line is whole at its newline
    void TraceBroadcast(const char* Text)
    {
        int Target = 0, Attacker = 0;
        if (BotPR_ObituaryPair(&Target, &Attacker)) { GSession.ObituaryTarget = Target; GSession.ObituaryAttacker = Attacker; }
        for (const char* C = Text; *C; ++C)
        {
            if (*C != '\n') { GSession.Partial.AppendChar(*C); continue; }
            if (!GSession.Partial.IsEmpty()) TraceFrag(GSession.Partial);
            GSession.Partial.Reset();
            GSession.ObituaryTarget = GSession.ObituaryAttacker = 0;
        }
        if (GSession.Partial.Len() > 1024) GSession.Partial.Reset();
    }

    // QuakeC flashes a player's screen ("bf") as an item's touch gives it to them
    void TracePickup(int32 Entity)
    {
        const int32 Item = BotPR_EntityGlobal("self");
        if (Item <= GServer.GetMaxClients() || BotPR_EntityGlobal("other") != Entity || !BotSV_EdictInUse(Item)) return;
        FQuakeCDefinition Field;
        const uint32* Words = BotSV_EdictFields(Item);
        if (!Words || !GServer.GetProgram().FindField(TEXT("touch"), Field) || Field.Offset >= BotSV_EntityFields()) return;
        const int32 Touch = static_cast<int32>(Words[Field.Offset]);
        if (Touch <= 0) return;
        const FString Class = EntityString(Item, TEXT("classname"));
        FString Name;
        if (Touch == GServer.GetProgram().FindFunction(TEXT("BackpackTouch"))) Name = TEXT("backpack");
        else if (Class == TEXT("item_armor1")) Name = TEXT("green armor");
        else if (Class == TEXT("item_armor2")) Name = TEXT("yellow armor");
        else if (Class == TEXT("item_armorInv")) Name = TEXT("red armor");
        else if (Class.StartsWith(TEXT("item_")) || Class.StartsWith(TEXT("weapon_")))
        {
            Name = EntityString(Item, TEXT("netname"));
            if (Name.StartsWith(TEXT("$qc_"))) { Name = Name.Mid(4); Name.ReplaceInline(TEXT("_"), TEXT(" ")); }
            if (Name.IsEmpty()) Name = Class.Mid(Class.Find(TEXT("_")) + 1).Replace(TEXT("_"), TEXT(" "));
        }
        RecordActivity(TEXT("pickup"), ClientName(Entity), MoveTemp(Name));
    }

    void StopSessionTrace(const TCHAR* Reason)
    {
        GSession.bActivity = false;
        GSession.Partial.Reset();
        GSession.Trace.Stop(Reason);
        GSession.bAttempted = false;
    }

    void UpdateSessionTrace()
    {
        if (!GTraining.Policy.IsActive() || BotSV_CvarValue("sv_trainingtrace") == 0.f)
        {
            if (GSession.bAttempted) StopSessionTrace(TEXT("recording disabled"));
            return;
        }
        if (!GRoster || !BotSV_Active()) return;
        if (!GSession.bAttempted)
        {
            GSession.bAttempted = true;
            TMap<FString, FString> Settings;
            for (const char* Name : {"skill", "sv_bots", "sv_botmemory", "sv_botlearning", "sv_trainingfrags", "sv_trainingcycle"})
                Settings.Add(FString(Name), FString(BotSV_CvarString(Name)));
            Settings.Add(TEXT("game"), FPaths::GetCleanFilename(FString(BotSV_GameDir())));
            Settings.Add(TEXT("activity_feed"), TEXT("1"));
            const auto Memory = FQuakeBotNavMemorySettings::Capture();
            Settings.Add(TEXT("effective_memory_at_trace_start"), FString::FromInt(static_cast<int32>(Memory.Mode)));
            Settings.Add(TEXT("effective_learning_at_trace_start"), Memory.bLearning ? TEXT("1") : TEXT("0"));
            FString Directory;
            if (TrainingAuto())
            {	// auto's coverage and the trace share a folder
                Settings.Add(TEXT("training_mode"), TEXT("auto"));
                Settings.Add(TEXT("sv_trainingautoseconds"), FString::SanitizeFloat(GTraining.AutoLimit));
                if (GSession.Trace.GetDirectory() != GTraining.Directory) Directory = GTraining.Directory;
            }
            if (!GSession.Trace.Start(FPaths::ProjectSavedDir() / TEXT("BotTraining"), Settings, Directory))
                Print(TEXT("Training trace unavailable: ") + GSession.Trace.GetError() + TEXT("\n"));
            else Print(TEXT("Training session trace: ") + GSession.Trace.GetDirectory() +
                TEXT("\nF8 marks an observed issue; report.txt there summarises every map.\n"));
        }
        GSession.bActivity = GSession.Trace.IsOpen();
        if (!GSession.Trace.IsOpen()) return;
        int Target = 0;
        const char* Camera = BotSV_SpectatorCamera(&Target);
        const double Now = BotSV_Time();
        GSession.Trace.Context(FString(BotSV_MapName()).ToLower(), GTraining.Rounds, Now, FString(Camera), Target);
        // twice a second of game time, so a server run flat out is sampled as one played
        if (Now < GSession.NextSample - 1.0) GSession.NextSample = Now;	// a new level's clock
        if (Now < GSession.NextSample) return;
        GSession.NextSample = Now + 0.5;
        TArray<FQuakeBotDebugSnapshot> Bots;
        for (int32 Entity = 2; Entity < GRoster->Num() + 2; ++Entity)
        {
            FQuakeBotDebugSnapshot Bot;
            if (GRoster->GetDebugSnapshot(Entity, Bot)) Bots.Add(MoveTemp(Bot));
        }
        // while a level's navigation is built the server runs bot-less frames
        // flat out; none of that is play, and none of it is sampled
        if (Bots.Num()) GSession.Trace.Sample(Bots);
    }

    void MarkSessionTrace(const FString& Note)
    {
        UpdateSessionTrace();
        if (!GSession.Trace.IsOpen()) { Print(TEXT("No trace is recording. Start training with sv_trainingtrace 1.\n")); return; }
        GSession.Trace.Event(TEXT("marker"), Note);
        GSession.MarkedAt = FPlatformTime::Seconds();
        Print(TEXT("Training issue marked: ") + Note.Left(512) + TEXT("\n"));
    }

    void TrainingTraceStatus()
    {
        const FString State = GSession.Trace.IsOpen() ? FString(TEXT("Recording")) :
            !GSession.Trace.GetError().IsEmpty() ? GSession.Trace.GetError() : FString(TEXT("Off"));
        Print(FString::Printf(TEXT("Training trace: %s\n%s\nUse sv_trainingtrace 0|1; training_mark [note] marks an issue; training_report summarises the session.\n"),
            *State, *GSession.Trace.GetDirectory()));
    }

    // The raw segments rotate away; the report covers every map played.
    void TrainingReport()
    {
        UpdateSessionTrace();
        if (!GTraining.Directory.IsEmpty()) Print(TEXT("Auto-training coverage: ") + (GTraining.Directory / TEXT("coverage.json")) + TEXT("\n"));
        if (!GSession.Trace.IsOpen())
        {
            if (GTraining.Directory.IsEmpty()) Print(TEXT("No training session is recording. Start one with bottrain and sv_trainingtrace 1.\n"));
            return;
        }
        if (!GSession.Trace.WriteSummary())
        { Print(TEXT("Training report unavailable: ") + GSession.Trace.GetSummaryError() + TEXT("\n")); return; }
        Print(GSession.Trace.DescribeSummary() + TEXT("\n") + GSession.Trace.GetReportPath() + TEXT("\n"));
    }

    void SetTrainingRule(const char* Name, const char* Value)
    {
        GTraining.Rules.Add(FTrainingRule{Name, FString(BotSV_CvarString(Name)), FString(Value)});
        BotSV_CvarSet(Name, Value);
    }

    void StopTraining()
    {
        FinishAutoMap(TEXT("stopped"));
        StopSessionTrace(TEXT("training ended"));
        GTraining.Auto.Reset();
        GTraining.Directory.Reset(); GTraining.Map.Reset(); GTraining.Next.Reset();
        GTraining.Policy.Stop(); GTraining.Rounds = 0;
        // Camera changes made during training belong to cl_trainingcamera.
        for (const FTrainingRule& Rule : GTraining.Rules)
            if (std::strcmp(Rule.Name, "cl_spectatecamera") == 0 ||
                std::strcmp(BotSV_CvarString(Rule.Name), *Rule.Applied) == 0)
                BotSV_CvarSet(Rule.Name, *Rule.Original);
        GTraining.Rules.Reset();
    }

    // the level after this one: auto's choice, or the playlist's
    FString TrainingNext(const FString& Current, bool bWon)
    {
        if (TrainingAuto()) return GTraining.Next;
        return FQuakeBotTraining::NextMap(GTraining.Policy.GetMaps(), Current, bWon && BotSV_CvarValue("sv_trainingcycle") != 0.f);
    }

    void UpdateTraining()
    {
        UpdateSessionTrace();
        if (!GTraining.Policy.IsActive() || !GRoster || !BotSV_Active()) return;
        const bool bAuto = TrainingAuto();
        const TCHAR* AutoEnd = bAuto ? AutoMapEnd() : nullptr;
        const double Now = BotSV_Time();
        const FString Current = FString(BotSV_MapName()).ToLower();
        FString Error; const int32 Previous = GTraining.Policy.GetWinner();
        if (!GTraining.Policy.Observe(GServer, GMatch.Bots, Now, Error)) { StopTraining(); Print(Error + TEXT("\n")); return; }
        const int32 Winner = GTraining.Policy.GetWinner();
        if (Winner > 0 && Previous == 0)
        {
            if (bAuto) ChooseAutoNext(TEXT("frag limit"));
            FString Next = TrainingNext(Current, true);
            if (bAuto && Next.IsEmpty()) Next = TEXT("training complete");
            Print(FString::Printf(TEXT("Training round won by bot %d. Next: %s\n"), Winner - 1, *Next));
            GSession.Trace.Event(TEXT("winner"), FString::Printf(TEXT("bot %d; next %s"), Winner - 1, *Next));
            BotSV_CenterPrint(*FString::Printf(TEXT("Bot %d wins\nNext: %s"), Winner - 1, *Next));
        }
        if ((AutoEnd && Winner == 0) || GTraining.Policy.Ready(Now))
        {
            if (AutoEnd) ChooseAutoNext(AutoEnd);
            const FString Next = TrainingNext(Current, Winner > 0);
            if (bAuto && Next.IsEmpty()) { StopTraining(); return; }
            GTraining.Policy.Requested();
            BotSV_ChangeLevel(*Next);
        }
    }

    void StartAutoTraining(const TMap<FString, FString>& BspHashes, float Seconds)
    {
        const FString Root = FPaths::ProjectSavedDir() / TEXT("BotTraining");
        GTraining.Directory = FPaths::ConvertRelativePathToFull(Root / (TEXT("session-") +
            FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S-")) + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
        IFileManager::Get().MakeDirectory(*GTraining.Directory, true);
        GTraining.AutoLimit = FMath::IsFinite(Seconds) ? FMath::Clamp(Seconds, 1.f, 3600.f) : 480.f;
        GTraining.Auto.Start(FPaths::GetCleanFilename(FString(BotSV_GameDir())), GTraining.Policy.GetMaps(), GTraining.Directory, {}, Root, BspHashes);
        Print(FString::Printf(TEXT("Auto-training coverage report: %s (%.0f game seconds per map maximum)\n"),
            *(GTraining.Directory / TEXT("coverage.json")), GTraining.AutoLimit));
    }

    // bottrain [2-15 bots] [level|family*] [stay|cycle|auto], or bottrain stop
    void BotTrain(const TArray<FString>& Args)
    {
        if (Args.Num() == 2 && Args[1].Equals(TEXT("stop"), ESearchCase::IgnoreCase))
        { StopTraining(); Print(TEXT("Training stopped; spectate 0 or fire to rejoin.\n")); return; }
        int32 Bots = FMath::RoundToInt(FQuakeCvars::Get().GetFloat(TEXT("sv_bots"), 8.f));
        if (BotSV_CvarValue("teamplay") != 0.f) { Print(TEXT("botmatch currently supports free-for-all only; set teamplay 0\n")); return; }
        TArray<FString> MatchArgs = Args;
        bool bCycle = BotSV_CvarValue("sv_trainingcycle") != 0.f, bAuto = false;
        for (int32 I = 1; I < MatchArgs.Num(); ++I)
        {
            if (MatchArgs[I] == TEXT("--map")) { ++I; continue; }
            if (MatchArgs[I].Equals(TEXT("auto"), ESearchCase::IgnoreCase)) { bAuto = true; MatchArgs.RemoveAt(I--); }
            else if (MatchArgs[I].Equals(TEXT("stay"), ESearchCase::IgnoreCase) || MatchArgs[I].Equals(TEXT("cycle"), ESearchCase::IgnoreCase))
            { bAuto = false; bCycle = MatchArgs[I].Equals(TEXT("cycle"), ESearchCase::IgnoreCase); MatchArgs.RemoveAt(I--); }
        }
        FString Choice; bool bSpectate = true, bFamily = false;
        if (!ParseBotMatchArguments(MatchArgs, Bots, Choice, bSpectate, &bFamily))
        { Print(TEXT("bottrain [2-15 bots] [level|family*] [stay|cycle|auto], or bottrain stop\n")); return; }
        if (Bots < 2) { Print(TEXT("Score-based training needs at least two bots\n")); return; }
        FString Map = PickMatchMap(Choice);
        if (Map.IsEmpty() && Choice.Contains(TEXT(":")) && !BotSV_MapReady(*Choice)) return;
        if (Map.IsEmpty()) { Print(TEXT("No matching level has a deathmatch start\n")); return; }
        StopTraining();
        TArray<FString> Candidates = bAuto && !bFamily && !Choice.IsEmpty() ? TArray<FString>{Map} : ListMaps(Choice);
        if (bFamily) Candidates.RemoveAll([&Choice](const FString& Name) { return !Name.StartsWith(Choice, ESearchCase::IgnoreCase); });
        TMap<FString, FString> BspHashes;
        auto Playlist = FQuakeBotTraining::MakePlaylist(MoveTemp(Candidates), [&](const FString& Name) {
            FString BspHash;
            if (!MapHasDeathmatchStart(Name, bAuto ? &BspHash : nullptr)) return false;
            if (bAuto) BspHashes.Add(Name, MoveTemp(BspHash));
            return true;
        });
        GTraining.Policy.Start(MoveTemp(Playlist), FMath::RoundToInt(TrainingLimit()));
        // played to a score and no further: QuakeC stays on the level, and training says where next
        SetTrainingRule("noexit", "1");
        SetTrainingRule("samelevel", "1");
        SetTrainingRule("fraglimit", *FString::FromInt(GTraining.Policy.GetLimit()));
        SetTrainingRule("timelimit", "0");
        if (!bAuto) BotSV_CvarSet("sv_trainingcycle", bCycle ? "1" : "0");
        if (!BotSV_Dedicated()) SetTrainingRule("cl_spectatecamera", BotSV_CvarString("cl_trainingcamera"));
        if (bAuto)
        {
            StartAutoTraining(BspHashes, BotSV_CvarValue("sv_trainingautoseconds"));
            Map = GTraining.Auto.ChooseNext(FString());
            if (Map.IsEmpty()) { Print(TEXT("Auto-training finished. ") + GTraining.Auto.GetStopReason() + TEXT("\n")); StopTraining(); return; }
        }
        StartMatch(Map, Bots, true);
        Print(FString::Printf(TEXT("Training: %d frags; %s (%d maps). Fire changes camera; jump changes bot. Learning %s, memory mode %.0f.\n"),
            GTraining.Policy.GetLimit(), bAuto ? TEXT("auto") : bCycle ? TEXT("cycle") : TEXT("stay"), GTraining.Policy.GetMaps().Num(),
            BotSV_CvarValue("sv_botlearning") != 0.f ? TEXT("on") : TEXT("off"), BotSV_CvarValue("sv_botmemory")));
    }

    void ChangeBots(bool bAdd)
    {
        if (!GMatch.bActive || !GRoster) { Print(TEXT("Start a native botmatch before changing its roster\n")); return; }
        FString Error;
        if (!(bAdd ? GRoster->Add(Error) : GRoster->RemoveLast(Error)))
        { Print((Error.IsEmpty() ? FString(TEXT("Unable to change the native bot roster")) : Error) + TEXT("\n")); return; }
        GMatch.Bots = GRoster->Num();
        BotSV_CvarSet("sv_bots", *FString::FromInt(GMatch.Bots));
        Print(FString::Printf(TEXT("Native bot roster: %d\n"), GMatch.Bots));
    }

    void BotStatus()
    {
        if (!GRoster) { Print(TEXT("No native bots are playing\n")); return; }
        Print(FString::Printf(TEXT("%s: %d bots, %d in play%s\n"), BotSV_MapName(), GRoster->Num(), GRoster->NumJoined(),
            GRoster->IsGenerating() ? TEXT(", building navigation") : TEXT("")));
        for (int32 Index = 0; Index < GRoster->Num(); ++Index)
        {
            FQuakeBotDebugSnapshot Snapshot;
            if (!GRoster->GetDebugSnapshot(Index + 2, Snapshot)) { Print(FString::Printf(TEXT("  %2d  waiting\n"), Index + 2)); continue; }
            int32 Kills = 0, Deaths = 0; float Seconds = 0.f;
            GRoster->GetRecord(Index, Kills, Deaths, Seconds);
            Print(FString::Printf(TEXT("  %2d %-12s Q%d %3.0f frags %3.0f health  %d/%d  arrived %d, stuck %d, failed plans %d, confined %d  %s, %s  intercepts %d, contests %d, heard shots %d, forecasts %d, shots %d/%d hit, steering %.2f/%.2f reversals %d/%d panic %.2f\n"),
                Index + 2, *Snapshot.Name, FMath::Max(BotSV_BotGame(Index + 2), 1), Snapshot.Frags, Snapshot.Health, Kills, Deaths, Snapshot.GoalArrivals, Snapshot.StuckRoutes,
                Snapshot.FailedPlans, Snapshot.ConfinementFrames, *Snapshot.Activity, *Snapshot.Intent,
                Snapshot.LearnedIntercepts, Snapshot.ContestedPlans, Snapshot.RecognizedShots,
                Snapshot.Forecasts, Snapshot.Hits, Snapshot.Shots, Snapshot.SteeringResponse, Snapshot.SteeringDamping, Snapshot.RequestedReversals, Snapshot.FilteredReversals, Snapshot.Panic));
        }
    }
}

extern "C" int Bot_MapHasDeathmatchStart(const char* Map, char* Title, int TitleSize)
{
    FString Message;
    const bool bHasStart = MapHasDeathmatchStart(FString(Map), nullptr, Title ? &Message : nullptr);
    if (Title && TitleSize > 0) std::snprintf(Title, TitleSize, "%s", *Message);
    return bHasStart ? 1 : 0;
}

// Bot Match's levels, in order
extern "C" void Bot_ListMatchMaps(void (*Found)(const char* Name, const char* Title, void* Context), void* Context)
{
    for (const FMatchMap& Map : MatchMaps()) Found(*Map.Name, *Map.Title, Context);
}

extern "C" void Bot_Init(int argc, const char** argv)
{
    CoreSetEngine(BotSV_WriteDir(), argc, argv);
}

extern "C" void Bot_Shutdown(void)
{
    StopTraining();
    if (GRoster) StopRoster(false);
    FQuakeBotCharacters::Instance().Save();
    CoreLogFlush();
}

extern "C" void Bot_Frame(void)
{
    CoreLogFlush();
    UpdateRotation();
    if (!GRoster) return;
    if (GGame.bShutdownRequested || !BotSV_Active())
    {
        StopRoster(false);
        Print(TEXT("Native bots stopped\n"));
        return;
    }
    // The bots decide at their own rate, 72 times a second, whatever the server's frame rate.
    const double Now = BotSV_Time();
    if (GLastThink >= 0.0 && Now >= GLastThink && Now - GLastThink < 1.0 / 72.0 - 1e-6) return;
    GLastThink = Now;
    FString Error;
    if (!GRoster->Think(Error))
    {
        Print(FString::Printf(TEXT("Native bots failed: %s\n"), *Error));
        StopRoster(false);
        SkipLevel();
    }
    else UpdateTraining();
    CoreLogFlush();
}

extern "C" void Bot_MapSpawned(void)
{
    if (!GMatch.bActive) { DropCarriedBots(1); return; }
    GMatch.bRoundOver = false;
    GMatch.Next.Reset();
    if (GMatch.RotationMode != ROTATION_NORMAL && !GTraining.Policy.IsActive())
    {
        GMatch.Rotation.Played(FString(BotSV_MapName()));
        Print(FString::Printf(TEXT("%s round %d: %s (cycle %d, %d of %d maps left)\n"), RotationName(GMatch.RotationMode), GMatch.Rotation.GetRound(),
            BotSV_MapName(), GMatch.Rotation.GetCycle(), GMatch.Rotation.Left(), GMatch.Rotation.Num()));
    }
    StartRoster();
    if (!GRoster && GMatch.Bots > 0) SkipLevel();
    if (TrainingAuto() && GRoster)
    {
        GTraining.Map = FString(BotSV_MapName()).ToLower(); GTraining.Next.Reset();
        GTraining.Started = -1.f; GTraining.bMeasured = GTraining.bReported = false;
    }
}

extern "C" void Bot_MapEnding(int transition)
{
    if (GTraining.Policy.IsActive())
    {
        if (!transition && !GMatch.bPendingMap) StopTraining();	// the match is over
        else
        {
            FinishAutoMap(TEXT("stopped"));
            GTraining.Map.Reset();
            if (transition)
            {	// a new round, watched
                ++GTraining.Rounds;
                GTraining.Policy.ResetRound();
                if (!BotSV_Dedicated()) BotSV_SpectateOnJoin(false);
            }
        }
    }
    StopRoster(transition != 0);
    ReleaseWorld();
    if (!transition && !GMatch.bPendingMap) ClearRotation();
}

// Restore only after the last client is dropped. Shutdown still needs
// the full slot range, and a changelevel keeps the match running.
extern "C" void Bot_ServerStopped(void)
{
    if (!GMatch.PreviousSlots || GMatch.bPendingMap) return;
    BotSV_SetMaxClients(GMatch.PreviousSlots);
    if (BotSV_CvarValue("deathmatch") == 1.f && BotSV_CvarValue("coop") == 0.f)
    {
        BotSV_CvarSet("deathmatch", *GMatch.PreviousDeathmatch);
        BotSV_CvarSet("coop", *GMatch.PreviousCoop);
    }
    if (GMatch.PreviousSlots == 1) BotSV_InsertCommands("listen 0\n");
    GMatch.PreviousSlots = 0;
}

// Called once the last server is gone: a dedicated server already running a
// map couldn't take a botmatch's players at _botmatch_setup, and takes them here.
extern "C" void Bot_MapCommand(void)
{
    if (GMatch.bPendingMap) { GMatch.bPendingMap = false; BotSV_SetMaxClients(FQuakeLimits::MaxPlayers); return; }
    Bot_ServerStopped(); // also cover a match whose map failed to start
    GMatch.bActive = false;
    ClearRotation();
    StopTraining();
}

// A botmatch waiting for the map is over before it starts.
extern "C" void Bot_MapRejected(void)
{
    if (!GMatch.bPendingMap) return;
    GMatch.bPendingMap = false;
    Bot_MapCommand();
}

// A level change that couldn't be: a rotation goes on to another instead.
extern "C" void Bot_LevelRejected(const char* map)
{
    if (!GMatch.bActive || GMatch.RotationMode == ROTATION_NORMAL || !GMatch.bRoundOver || !map || !GMatch.Next.Equals(FString(map), ESearchCase::IgnoreCase)) return;
    Print(FString::Printf(TEXT("Map rotation: %s can't be played, so it's passed over\n"), map));
    GMatch.Rotation.Reject(GMatch.Next);
    GMatch.Next = ChooseReady(GMatch.Rotation);
    if (!GMatch.Next.IsEmpty()) Print(FString::Printf(TEXT("Next: %s\n"), *GMatch.Next));
    GoToNext();
}

// It looked as if it could be played and then wouldn't load, and the last
// level's gone. What a rotation tries instead, or empty.
extern "C" const char* Bot_LevelFailed(const char* map)
{
    static std::string Level;
    if (!GMatch.bActive || GMatch.RotationMode == ROTATION_NORMAL || GTraining.Policy.IsActive() || !map) return "";
    Print(FString::Printf(TEXT("Map rotation: %s can't be played, so it's passed over\n"), map));
    GMatch.Rotation.Reject(FString(map));
    const FString Next = ChooseReady(GMatch.Rotation);
    if (Next.IsEmpty()) { FinishMatch(); return ""; }
    Print(FString::Printf(TEXT("Next: %s\n"), *Next));
    Level = TCHAR_TO_UTF8(*Next);
    return Level.c_str();
}

// The level QuakeC changes to, or the rotation's next, or in training the one
// training goes to: QuakeC can ask before the winning score has been seen, so
// it's seen here. Empty for none: the match is over.
extern "C" const char* Bot_LevelChange(const char* map)
{
    static std::string Level;
    Level = map ? map : "";
    if (RotationActive())
    {
        EndRound();		// with no intermission before it
        if (GMatch.Next.IsEmpty()) { FinishMatch(); return ""; }
        Level = TCHAR_TO_UTF8(*GMatch.Next);
        return Level.c_str();
    }
    if (!GTraining.Policy.IsActive() || !GRoster) return Level.c_str();
    const FString Current = FString(BotSV_MapName()).ToLower();
    FString Error;
    if (!GTraining.Policy.Observe(GServer, GMatch.Bots, BotSV_Time(), Error)) Print(Error + TEXT("\n"));
    const bool bWon = GTraining.Policy.GetWinner() > 0;
    FString Next;
    if (TrainingAuto())
    {
        ChooseAutoNext(bWon ? TEXT("frag limit") : TEXT("level change requested"));
        Next = GTraining.Next.IsEmpty() ? Current : GTraining.Next;
        if (GTraining.Next.IsEmpty()) StopTraining();
    }
    else Next = TrainingNext(Current, bWon);
    GTraining.Policy.Requested();
    Level = TCHAR_TO_UTF8(*Next);
    return Level.c_str();
}

extern "C" int Bot_TrainingActive(void)
{
    return GTraining.Policy.IsActive();
}

extern "C" void Bot_TrainingStop(void)
{
    StopTraining();
}

// something the watcher did, for the session trace: a camera chosen
extern "C" void Bot_TrainingNote(const char* kind, const char* note)
{
    if (GSession.Trace.IsOpen() && kind && note) GSession.Trace.Event(FString(kind), FString(note));
}

// the session trace, for the banner: 0 off, 1 recording, 2 failed; and the
// seconds since an issue was last marked in it
extern "C" int Bot_TrainingTraceState(float* sincemark)
{
    if (sincemark) *sincemark = static_cast<float>(FPlatformTime::Seconds() - GSession.MarkedAt);
    return GSession.Trace.IsOpen() ? 1 : !GSession.Trace.GetError().IsEmpty() ? 2 : 0;
}

// what the training banner says of it: the score played to, and how it goes on
extern "C" const char* Bot_TrainingMode(int* limit)
{
    if (limit) *limit = GTraining.Policy.GetLimit();
    return TrainingAuto() ? "auto" : BotSV_CvarValue("sv_trainingcycle") != 0.f ? "cycle" : "stay";
}

extern "C" void Bot_Command(int argc, const char** argv)
{
    TArray<FString> Args;
    for (int32 I = 0; I < argc; ++I) Args.Add(FString(argv[I]));
    if (Args.IsEmpty()) return;
    const FString& Name = Args[0];
    if (Name == TEXT("botmatch") || Name == TEXT("nativebotmatch")) BotMatch(Args);
    else if (Name == TEXT("bottrain")) BotTrain(Args);
    else if (Name == TEXT("training_mark"))
    {
        FString Note;
        for (int32 I = 1; I < Args.Num(); ++I) { if (I > 1) Note += TEXT(" "); Note += Args[I]; }
        MarkSessionTrace(Note.IsEmpty() ? FString(TEXT("observed issue")) : Note);
    }
    else if (Name == TEXT("training_trace")) TrainingTraceStatus();
    else if (Name == TEXT("training_report")) TrainingReport();
    else if (Name == TEXT("_botmatch_setup"))
    {
        if (!BotSV_Dedicated() && !GMatch.PreviousSlots)
        {
            GMatch.PreviousSlots = BotSV_MaxClients();
            GMatch.PreviousDeathmatch = FString(BotSV_CvarString("deathmatch"));
            GMatch.PreviousCoop = FString(BotSV_CvarString("coop"));
        }
        BotSV_SetMaxClients(FQuakeLimits::MaxPlayers);
        BotSV_CvarSet("deathmatch", "1");
        BotSV_CvarSet("coop", "0");
        Print(FString::Printf(TEXT("Native deathmatch on %s with %d bots (%d players maximum)\n"), *GMatch.Map, GMatch.Bots, FQuakeLimits::MaxPlayers));
    }
    else if (Name == TEXT("native_addbot") || Name == TEXT("addbot")) ChangeBots(true);
    else if (Name == TEXT("native_removebot") || Name == TEXT("removebot")) ChangeBots(false);
    else if (Name == TEXT("native_botmemory_clear"))
    {
        if (Args.Num() != 2) { Print(TEXT("native_botmemory_clear <map> : forget saved bot navigation, for example native_botmemory_clear dm3\n")); return; }
        FString Error;
        if (!FQuakeBotNavMemory::Clear(Args[1], Error))
        { Print((Error.IsEmpty() ? FString(TEXT("Unable to clear saved bot navigation")) : Error) + TEXT("\n")); return; }
        Print(FString::Printf(TEXT("Cleared your saved bot navigation for %s.\n"), *Args[1]));
    }
    else if (Name == TEXT("native_botprofile_reset"))
    {
        if (Args.Num() != 2) { Print(TEXT("native_botprofile_reset <name|all> : forget a bot character's career\n")); return; }
        if (!FQuakeBotCharacters::Instance().Reset(Args[1]))
        {
            FString Names;
            for (int32 Index=0; Index<FQuakeBotCharacters::Num(); ++Index) Names+=(Index ? TEXT(", ") : TEXT(""))+FString(FQuakeBotCharacters::Get(Index).Name);
            Print(FString::Printf(TEXT("No bot character is called %s. They are: %s\n"),*Args[1],*Names)); return;
        }
        Print(FString::Printf(TEXT("Forgot the career of %s.\n"),*Args[1]));
    }
    else if (Name == TEXT("botstatus")) BotStatus();
    CoreLogFlush();
}

extern "C" void Bot_HeardSound(int entity, const char* sample, float volume, float attenuation, const float origin[3])
{
    if (!GRoster) return;
    GMap.HeardSound(entity, FString(sample), volume, attenuation, FVector(origin[0], origin[1], origin[2]));
}

extern "C" void Bot_MuzzleFlash(int entity)
{
    if (GRoster) GMap.MuzzleFlash(entity);
}

extern "C" void Bot_PowerArmor(int entity, int shield)
{
    if (GRoster) GMap.PowerArmor(entity, shield!=0);
}

extern "C" void Bot_Hit(int attacker, int target, int gun, float damage)
{
    if (GRoster) GMap.Hit(attacker, target, gun, damage);
}

extern "C" void Bot_Broadcast(const char* text)
{
    if (GRoster && text) GMap.Broadcast(FString(text));
    if (GSession.bActivity && text) TraceBroadcast(text);
}

// QuakeC's stuffcmd to a player: a pickup's flash is a training trace's pickup
extern "C" void Bot_ClientCommand(int entity, const char* text)
{
    if (GSession.bActivity && text && !std::strcmp(text, "bf\n")) TracePickup(entity);
}

extern "C" int Bot_WantsTriggerReceipts(int entity)
{
    return GRoster && GServer.RecordsClientTrigger(entity);
}

// The roster's bots take slots 2 onward, one each, in order, and a bot that
// waits for a free spawn point, or for its map's navigation to be made,
// still has its slot; a player who connects is given another.
extern "C" int Bot_ReservesSlot(int entity)
{
    return GRoster && GMatch.bActive && entity >= 2 && entity <= GMatch.Bots + 1;
}

// Before its bots are there too: from the command, over each of its maps' loading.
extern "C" int Bot_MatchWanted(void) { return GMatch.bActive; }

// Replay the same shuffle on changelevel. Deal a complete set before
// repeating a game so even a partly filled match stays balanced.
extern "C" void Bot_MixedOrder(int* Order, int Slots, int Games)
{
    FRandomStream Random(GMatch.MixSeed);
    TArray<int32> Round;
    for (int32 I = 0; I < Games; ++I) Round.Add(I);
    for (int32 I = 0; I < Slots && Games > 0; ++I)
    {
        const int32 Next = I % Games;
        Round.Swap(Next, Random.RandRange(Next, Games - 1));
        Order[I] = Round[Next];
    }
}

extern "C" int Bot_MatchActive(void)
{
    return GRoster && GMatch.bActive;
}

extern "C" int Bot_GetDebugSnapshot(int Entity, int Details, botdebug_t* Out)
{
    FQuakeBotDebugSnapshot Snapshot;
    if (!GRoster || !GRoster->GetDebugSnapshot(Entity, Snapshot, Details != 0)) return 0;

    *Out = {};
    Out->colors = Snapshot.Colors;
    Out->alive = Snapshot.bAlive;
    Out->haswaypoint = Snapshot.bHasWaypoint;
    Out->hasgoal = Snapshot.bHasGoal;
    Out->hasenemy = Snapshot.bHasEnemy;
    std::snprintf(Out->name, sizeof(Out->name), "%s", *Snapshot.Name);
    std::snprintf(Out->activity, sizeof(Out->activity), "%s", *Snapshot.Activity);
    const auto CopyPoint = [](float (&To)[3], const FVector& From)
    {
        To[0] = From.X;
        To[1] = From.Y;
        To[2] = From.Z;
    };
    CopyPoint(Out->origin, Snapshot.Origin);
    CopyPoint(Out->velocity, Snapshot.Velocity);
    CopyPoint(Out->wishmove, Snapshot.WishMove);
    CopyPoint(Out->waypoint, Snapshot.Waypoint);
    CopyPoint(Out->goal, Snapshot.Goal);
    CopyPoint(Out->enemy, Snapshot.Enemy);
    Out->numroute = FMath::Min(Snapshot.Route.Num(), BOT_DEBUG_ROUTE_POINTS);
    for (int I = 0; I < Out->numroute; ++I)
        CopyPoint(Out->route[I], Snapshot.Route[I]);
    Out->numlines = FMath::Min(Snapshot.Lines.Num(), BOT_DEBUG_LINES);
    for (int I = 0; I < Out->numlines; ++I)
        std::snprintf(Out->lines[I], sizeof(Out->lines[I]), "%s", *Snapshot.Lines[I]);
    return 1;
}

extern "C" int Bot_FindDoubleJump(int entity, int which, float start[3])
{
    FVector Start;
    if (!GRoster || !GRoster->FindDoubleJump(entity, which, Start)) return 0;
    start[0] = float(Start.X); start[1] = float(Start.Y); start[2] = float(Start.Z);
    return 1;
}
extern "C" void Bot_TryDoubleJump(int entity, int which) { if (GRoster) GRoster->TryDoubleJump(entity, which); }
extern "C" int Bot_TryRocketJump(int entity) { return GRoster && GRoster->TryRocketJump(entity); }

extern "C" void Bot_TriggerTouched(int entity, int trigger, const float before[3], const float after[3])
{
    if (!GRoster) return;
    GServer.RecordClientTrigger(entity, BotSV_EdictGeneration(entity), trigger, BotSV_EdictGeneration(trigger),
        FVector(before[0], before[1], before[2]), FVector(after[0], after[1], after[2]));
}

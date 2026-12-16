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
#include "QuakeTrainingTrace.h"
#include "QuakeTrainingActivity.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include <cstdlib>

namespace
{
    int32 Recorders=0;
    FString PartName(int32 Part) { return FString::Printf(TEXT("trace-%08d.jsonl"),Part); }
    // What marks a folder as a trace's own, so pruning never touches another.
    const TCHAR* const OwnerName=TEXT("training-trace-v1.txt");
    const TCHAR* const OwnerText=TEXT("Quake training trace v1");
    TArray<TSharedPtr<FJsonValue>> Vector(const FVector& V)
    {
        TArray<TSharedPtr<FJsonValue>> Result;
        for (double Value : {V.X,V.Y,V.Z}) Result.Add(MakeShared<FJsonValueNumber>(FMath::IsFinite(Value) ? FMath::RoundToDouble(Value*10)/10 : 0));
        return Result;
    }
    FString Json(const TSharedRef<FJsonObject>& Value)
    {
        FString Text;
        FJsonSerializer::Serialize(Value,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text));
        return Text+TEXT("\n");
    }
}

FQuakeTrainingTrace::~FQuakeTrainingTrace() { Stop(TEXT("shutdown")); }
bool FQuakeTrainingTrace::IsRecording() { return Recorders>0; }
void FQuakeTrainingTrace::Close() { if (File) { File->Close(); File.Reset(); --Recorders; } }
void FQuakeTrainingTrace::Fail(const FString& Message)
{
    Error=Message; Close();
    if (!Directory.IsEmpty()) IFileManager::Get().Delete(*(Directory/TEXT("active.pid")),false,true,true);
    UE_LOG(LogTemp,Warning,TEXT("Training trace stopped: %s (%s)"),*Error,*Directory);
}

FString FQuakeTrainingTrace::NewSessionDirectory(const FString& Root)
{
    const FString Name=TEXT("session-")+FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S-"))+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    return FPaths::ConvertRelativePathToFull(Root/Name);
}

bool FQuakeTrainingTrace::Start(const FString& Root,const TMap<FString,FString>& Settings,const FString& SessionDirectory)
{
    Stop(TEXT("new session")); Error.Reset(); Part=0; Round=-1; Map.Reset(); NextSample=0;
    Started=FPlatformTime::Seconds();
    Directory=SessionDirectory.IsEmpty() ? NewSessionDirectory(Root) : SessionDirectory;
    Session=FPaths::GetCleanFilename(Directory);
    auto& Files=IFileManager::Get();
    if (!Files.MakeDirectory(*Directory,true)) { Fail(TEXT("cannot create session directory")); return false; }
    auto Header=MakeShared<FJsonObject>(); Header->SetNumberField(TEXT("schema"),1); Header->SetStringField(TEXT("session"),Session);
    Header->SetStringField(TEXT("started_utc"),FDateTime::UtcNow().ToIso8601()); Header->SetStringField(TEXT("engine"),FString(TEXT("upQuake, built "))+TEXT(__DATE__));
    Header->SetNumberField(TEXT("sample_seconds"),.5); Header->SetNumberField(TEXT("retained_parts"),RetainedParts);
    Header->SetStringField(TEXT("coordinates"),TEXT("Quake map units; sampled diagnostics, not a gameplay replay"));
    auto Options=MakeShared<FJsonObject>(); for (const auto& Pair : Settings) Options->SetStringField(Pair.Key,Pair.Value);
    Header->SetObjectField(TEXT("settings"),Options);
    if (!FFileHelper::SaveStringToFile(Json(Header),*(Directory/TEXT("session.json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        !FFileHelper::SaveStringToFile(OwnerText,*(Directory/OwnerName)) ||
        !FFileHelper::SaveStringToFile(FString::Printf(TEXT("%u"),FPlatformProcess::GetCurrentProcessId()),*(Directory/TEXT("active.pid"))))
    { Fail(TEXT("cannot write session metadata")); return false; }
    if (!OpenPart()) return false;
    Summary.Start(Directory,Session,Settings);
    Event(TEXT("start"),TEXT("automatic training trace"));
    // Only prune recorder-owned files in recognized session directories. User
    // reports and unrelated directories are never recursively deleted.
    TArray<FString> Sessions; Files.FindFiles(Sessions,*(Root/TEXT("session-*")),false,true);
    Sessions.RemoveAll([&](const FString& Name) { FString Owner;
        return !FFileHelper::LoadFileToString(Owner,*(Root/Name/OwnerName)) || Owner!=OwnerText; });
    Sessions.Sort();
    int32 Remaining=Sessions.Num();
    for (const FString& Name : Sessions)
    {
        if (Remaining<=RetainedSessions) break;
        if (Name==Session) continue;
        const FString Old=Root/Name; FString Owner;
        if (!FFileHelper::LoadFileToString(Owner,*(Old/OwnerName)) || Owner!=OwnerText) continue;
        FString Process; uint32 Pid=0;
        if (FFileHelper::LoadFileToString(Process,*(Old/TEXT("active.pid"))) && (Pid=static_cast<uint32>(std::strtoul(*Process,nullptr,10)))>0 &&
            FPlatformProcess::IsApplicationRunning(Pid)) continue;
        TArray<FString> Parts; Files.FindFiles(Parts,*(Old/TEXT("trace-????????.jsonl")),true,false);
        Parts.Sort([](const FString& A,const FString& B) { return A>B; });
        bool Removed=true;
        for (const FString& NamePart : Parts) if (!Files.Delete(*(Old/NamePart),false,true,true)) { Removed=false; break; }
        if (!Removed) continue; // Another instance may still own an open file.
        Files.Delete(*(Old/TEXT("session.json")),false,true,true);
        Files.Delete(*(Old/FQuakeTrainingSummary::SummaryName()),false,true,true);
        Files.Delete(*(Old/FQuakeTrainingSummary::ReportName()),false,true,true);
        Files.Delete(*(Old/OwnerName),false,true,true);
        Files.Delete(*(Old/TEXT("active.pid")),false,true,true);
        Files.DeleteDirectory(*Old,false,false); --Remaining;
    }
    return IsOpen();
}

bool FQuakeTrainingTrace::OpenPart()
{
    Close();
    File.Reset(IFileManager::Get().CreateFileWriter(*(Directory/PartName(Part)),FILEWRITE_AllowRead));
    if (!File) { Fail(TEXT("cannot open trace segment")); return false; }
    ++Recorders; PartBytes=0;
    if (Part>=RetainedParts && !IFileManager::Get().Delete(*(Directory/PartName(Part-RetainedParts)),false,true,true))
    { Fail(TEXT("cannot rotate old trace segment")); return false; }
    return true;
}

TSharedRef<FJsonObject> FQuakeTrainingTrace::Record(const FString& Kind) const
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetNumberField(TEXT("schema"),1); Value->SetStringField(TEXT("type"),Kind);
    Value->SetNumberField(TEXT("t"),FPlatformTime::Seconds()-Started); Value->SetNumberField(TEXT("game_time"),GameTime);
    Value->SetStringField(TEXT("map"),Map); Value->SetNumberField(TEXT("round"),Round);
    Value->SetStringField(TEXT("camera"),Camera); Value->SetNumberField(TEXT("target"),Target);
    return Value;
}

bool FQuakeTrainingTrace::Write(const TSharedRef<FJsonObject>& Value)
{
    if (!File) return false;
    const FString Text=Json(Value); FTCHARToUTF8 Bytes(*Text);
    if (PartBytes+Bytes.Length()>PartLimit) { ++Part; if (!OpenPart()) return false; }
    File->Serialize(const_cast<ANSICHAR*>(Bytes.Get()),Bytes.Length()); File->Flush(); PartBytes+=Bytes.Length();
    if (File->IsError()) { Fail(TEXT("write failed (disk may be full)")); return false; }
    return true;
}

void FQuakeTrainingTrace::Context(const FString& InMap,int32 InRound,double InGameTime,const FString& InCamera,int32 InTarget)
{
    const bool Changed=Map!=InMap || Round!=InRound;
    Map=InMap; Round=InRound; GameTime=FMath::IsFinite(InGameTime) ? InGameTime : 0; Camera=InCamera; Target=InTarget;
    Summary.Context(Map,Round,GameTime);
    if (Changed) Event(TEXT("round"),TEXT("map entered"));
}
void FQuakeTrainingTrace::Event(const FString& Kind,const FString& Note)
{
    Summary.Event(Kind,Note);
    if (!File) return;
    auto Value=Record(Kind); Value->SetStringField(TEXT("note"),Note.Left(512)); Write(Value);
}

void FQuakeTrainingTrace::RecordActivity(const FQuakeTrainingActivity& Activity)
{
    if (!File || Map.IsEmpty()) return;
    auto Value=Record(Activity.Type);
    Value->SetNumberField(TEXT("game_time"),Activity.GameTime);
    Value->SetStringField(TEXT("actor"),Activity.Actor);
    Value->SetStringField(TEXT("subject"),Activity.Subject);
    Write(Value);
}

void FQuakeTrainingTrace::Stop(const FString& Reason)
{
    // The summary writes its own closing note, so it stops before the raw
    // record does and no reason is recorded twice.
    Summary.Stop(Reason);
    Event(TEXT("stop"),Reason); Close();
    if (!Directory.IsEmpty()) IFileManager::Get().Delete(*(Directory/TEXT("active.pid")),false,true,true);
}

void FQuakeTrainingTrace::Sample(const TArray<FQuakeBotDebugSnapshot>& Bots)
{
    Summary.Sample(Bots);
    if (!File) return;
    auto Frame=Record(TEXT("sample")); TArray<TSharedPtr<FJsonValue>> Values;
    for (const auto& Bot : Bots)
    {
        auto Value=MakeShared<FJsonObject>(); Value->SetNumberField(TEXT("entity"),Bot.Entity); Value->SetStringField(TEXT("name"),Bot.Name);
        Value->SetBoolField(TEXT("alive"),Bot.bAlive); Value->SetNumberField(TEXT("health"),Bot.Health);
        Value->SetStringField(TEXT("recovery"),Bot.Recovery);
        Value->SetNumberField(TEXT("armor"),Bot.Armor); Value->SetNumberField(TEXT("frags"),Bot.Frags);
        Value->SetNumberField(TEXT("water"),Bot.Water); Value->SetNumberField(TEXT("weapon"),Bot.Weapon);
        Value->SetArrayField(TEXT("origin"),Vector(Bot.Origin)); Value->SetArrayField(TEXT("velocity"),Vector(Bot.Velocity));
        Value->SetArrayField(TEXT("wish"),Vector(Bot.WishMove));
        if (Bot.bHasGoal) Value->SetArrayField(TEXT("goal"),Vector(Bot.Goal));
        if (Bot.bHasWaypoint) Value->SetArrayField(TEXT("waypoint"),Vector(Bot.Waypoint));
        if (Bot.bHasEnemy) Value->SetArrayField(TEXT("enemy"),Vector(Bot.Enemy));
        TArray<TSharedPtr<FJsonValue>> Route,Lines;
        for (const auto& Point : Bot.Route) Route.Add(MakeShared<FJsonValueArray>(Vector(Point)));
        for (const auto& Line : Bot.Lines) Lines.Add(MakeShared<FJsonValueString>(Line));
        Value->SetArrayField(TEXT("route"),Route); Value->SetArrayField(TEXT("lines"),Lines);
        Values.Add(MakeShared<FJsonValueObject>(Value));
    }
    Frame->SetArrayField(TEXT("bots"),Values); Write(Frame);
}

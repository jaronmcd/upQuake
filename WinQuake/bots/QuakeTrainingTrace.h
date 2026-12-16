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
#include "Serialization/Archive.h"
#include "QuakeBotDebug.h"
#include "QuakeTrainingSummary.h"

class FJsonObject;
struct FQuakeTrainingActivity;

// A bounded flight recorder, independent of the screen overlay and bot learning.
// Kept by the bots' bridge, so a level change doesn't end a training session.
class FQuakeTrainingTrace
{
public:
    ~FQuakeTrainingTrace();
    static FString NewSessionDirectory(const FString& Root);
    bool Start(const FString& Root, const TMap<FString,FString>& Settings, const FString& SessionDirectory = {});
    void Stop(const FString& Reason);
    bool IsOpen() const { return File.IsValid(); }
    static bool IsRecording();
    const FString& GetDirectory() const { return Directory; }
    const FString& GetError() const { return Error; }
    void Context(const FString& Map, int32 Round, double GameTime, const FString& Camera, int32 Target);
    void Event(const FString& Kind, const FString& Note);
    void RecordActivity(const FQuakeTrainingActivity& Activity);
    void Sample(const TArray<FQuakeBotDebugSnapshot>& Bots);
    bool SampleDue(double Now) { if (Now<NextSample) return false; NextSample=Now+.5; return true; }
    // The rolling totals written beside the segments. They outlive rotation,
    // so a long unattended cycle still describes every map it played.
    bool WriteSummary() { return Summary.Write(); }
    FString DescribeSummary() const { return Summary.Describe(); }
    const FString& GetSummaryError() const { return Summary.GetError(); }
    FString GetReportPath() const { return Directory.IsEmpty() ? Directory : Directory/FQuakeTrainingSummary::ReportName(); }
private:
    TSharedRef<FJsonObject> Record(const FString& Kind) const;
    bool Write(const TSharedRef<FJsonObject>& Record);
    bool OpenPart();
    void Fail(const FString& Message);
    void Close();
    TUniquePtr<FArchive> File;
    FQuakeTrainingSummary Summary;
    FString Directory,Error,Session,Map,Camera;
    int32 Part=0,Round=-1,Target=0;
    double Started=0,GameTime=0,NextSample=0;
    int64 PartBytes=0;
    static constexpr int64 PartLimit=16*1024*1024;
    static constexpr int32 RetainedParts=8;
    static constexpr int32 RetainedSessions=10;
};

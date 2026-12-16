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
#include "QuakeBotNavMemorySettings.h"
#include "QuakeCvars.h"
#include "CoreGlobals.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

FQuakeBotNavMemorySettings FQuakeBotNavMemorySettings::Capture()
{
    return Resolve(FCommandLine::Get(),FQuakeCvars::Get(),GIsAutomationTesting);
}

FQuakeBotNavMemorySettings FQuakeBotNavMemorySettings::Resolve(const TCHAR* CommandLine,const FQuakeCvars& Cvars,bool bAutomation)
{
    FQuakeBotNavMemorySettings Out;
    if (!bAutomation)
    {
        const float Memory=Cvars.GetFloat(TEXT("sv_botmemory"));
        Out.Mode=Memory==2.f ? EMode::LearnSave : Memory==1.f ? EMode::ReadOnly : EMode::Off;
        Out.bLearning=Cvars.GetFloat(TEXT("sv_botlearning"))==1.f;
    }
    // Automation cannot inherit disk writes or learned topology from config
    // files or earlier tests. Each facility needs its own explicit opt-in.
    // Parse complete tokens so similarly named flags and values inside an
    // ExecCmds argument cannot accidentally grant persistence permission.
    const TCHAR* Cursor=CommandLine ? CommandLine : TEXT(""); FString Token;
    const FString MemoryPrefix(TEXT("-QuakeBotMemory=")),LearningPrefix(TEXT("-QuakeBotLearning="));
    const auto ValueAfter=[&](int32 PrefixLength) {
        FString Value=Token.Mid(PrefixLength);
        if (Value.Len()>=2 && Value[0]==TEXT('"') && Value[Value.Len()-1]==TEXT('"')) Value=Value.Mid(1,Value.Len()-2);
        return Value;
    };
    while (FParse::Token(Cursor,Token,true))
    {
        if (Token.StartsWith(MemoryPrefix,ESearchCase::IgnoreCase))
        {
            const FString Value=ValueAfter(MemoryPrefix.Len());
            Out.Mode=Value==TEXT("2") ? EMode::LearnSave : Value==TEXT("1") ? EMode::ReadOnly : EMode::Off;
        }
        else if (Token.StartsWith(LearningPrefix,ESearchCase::IgnoreCase))
            Out.bLearning=ValueAfter(LearningPrefix.Len())==TEXT("1");
    }
    return Out;
}

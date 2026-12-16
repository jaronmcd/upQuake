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
#include "QuakeBotBrain.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeBotSkill.h"
#include "QuakeCvars.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"

void FQuakeBotBrain::RememberMechanismDestination(const FVector& Floor,int32 Item,uint64 Generation,float Time,bool bPursuit,bool bCamp)
{
    const bool Same=MechanismDestination && MechanismDestination->Floor.Equals(Floor,24.0) &&
        MechanismDestination->Item==Item && MechanismDestination->Generation==Generation;
    if (!Same)
    {
        FMechanismDestination Destination;
        Destination.Floor=Floor; Destination.Item=Item; Destination.Generation=Generation;
        Destination.Started=Time; Destination.Deadline=Time+90.f;
        Destination.bPursuit=bPursuit; Destination.bCamp=bCamp;
        if (bPursuit)
        {
            Destination.ObservationTime=LastSeenTime;
            Destination.Threat=ObservedEnemy; Destination.ThreatGeneration=ObservedEnemyGeneration;
        }
        MechanismDestination=Destination;
    }
    MechanismDestination->bWaitingAction=true;
    MechanismDestination->bTrigger=TriggerAction.IsActive();
    if (!bPursuit && !bCamp)
    {
        LongTermGoal=Floor; LongTermItem=Item; LongTermItemGeneration=Generation;
        LongTermUntil=MechanismDestination->Deadline; bHasLongTermGoal=true;
    }
    PendingItem=Item; PendingItemGeneration=Generation;
    bHasRoute=false; bPursuitRoute=false; bCampRoute=false; CurrentItem=INDEX_NONE;
}

void FQuakeBotBrain::ReleaseMechanismDestination(float Time,bool bFailed)
{
    if (!MechanismDestination) return;
    const auto Destination=*MechanismDestination;
    if (bFailed)
    {
        ++MechanismFailures;
        if (Destination.Item!=INDEX_NONE) AvoidedItems.Mark(Destination.Item,Destination.Generation,Time);
        if (bHasLongTermGoal && LongTermItem==Destination.Item && LongTermItemGeneration==Destination.Generation &&
            LongTermGoal.Equals(Destination.Floor,24.0)) bHasLongTermGoal=false;
    }
    MechanismDestination.Reset(); PendingItem=INDEX_NONE;
}

bool FQuakeBotBrain::FinishControlOutcome(FQuakeCServer& Server,FQuakeBotControlGoals::EOutcome Outcome,float Time,FString& Error)
{
    if (!ActiveControlGoal) return true;
    if (!ControlGoals.RecordOutcome(Server,*ActiveControlGoal,Outcome,Time,Error)) return false;
    if (Outcome==FQuakeBotControlGoals::EOutcome::Completed && ActiveControlGoal->Purpose!=FQuakeBotControlGoals::EPurpose::Lighting)
    {
        // Opening access changes which reversals are useful. Returning from a
        // newly operated gate must not inherit the old route's loop penalty.
        Navigator.ClearRouteIntentMemory();
    }
    ActiveControlGoal.Reset();
    return true;
}

bool FQuakeBotBrain::PlanRequiredMechanism(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
    const FVector& Origin,int32 Device,float Time,bool& Found,FString& Error,const FVector* Boarding,bool* OutDeferred)
{
    Found=false;
    if (OutDeferred) *OutDeferred=false;
    FQuakeBotControlGoals::FGoal Goal;
    Goal.Observer=Entity; Goal.Device=Device; Goal.DeviceGeneration=Server.GetHost().GetEntityGeneration(Device);
    Goal.Purpose=Boarding ? FQuakeBotControlGoals::EPurpose::Lift : FQuakeBotControlGoals::EPurpose::Passage;
    bool Suppressed=false;
    if (!ControlGoals.IsSuppressed(Server,Goal,Time,Suppressed,Error)) return false;
    if (Suppressed) { if (OutDeferred) *OutDeferred=true; return true; }
    if (Boarding)
    {
        if (!Buttons.PlanPlatform(Server,Trace,Navigator,Device,Entity,Origin,*Boarding,Time,Found,Error)) return false;
    }
    else if (!Buttons.Plan(Server,Trace,Navigator,Device,Entity,Origin,Time,Found,Error)) return false;
    if (Found)
    {
        Goal.Source=Buttons.GetSourceEntity(); Goal.Generation=Buttons.GetSourceGeneration();
        if (!ControlGoals.RecordOutcome(Server,Goal,FQuakeBotControlGoals::EOutcome::Started,Time,Error)) return false;
        ActiveControlGoal=Goal; bActiveControlTrigger=false;
    }
    else if (!ControlGoals.RecordOutcome(Server,Goal,FQuakeBotControlGoals::EOutcome::PlanRefused,Time,Error)) return false;
    return true;
}

bool FQuakeBotBrain::UpdateMechanismDestination(FQuakeCServer& Server,float Time,FString& Error)
{
    if (!MechanismDestination) return true;
    const auto& Destination=*MechanismDestination;
    bool Valid=Time>=Destination.Started && Time<=Destination.Deadline;
    if (Destination.bPursuit)
    {
        const float Skill=SkillOverride>=0.f ? SkillOverride : FQuakeCvars::Get().GetFloat(TEXT("skill"));
        const float BaseMemory=FQuakeBotSkill::FromValue(Skill).Memory;
        const float Memory=FQuakeBotStyle::Blend(BaseMemory,FMath::Max(BaseMemory,8.f),Style.Pursuit());
        Valid&=Time>=Destination.ObservationTime && Time-Destination.ObservationTime<=Memory;
        if (Destination.Threat!=INDEX_NONE)
        {
            const bool Identity=Server.GetHost().IsAlive(Destination.Threat) &&
                Server.GetHost().GetEntityGeneration(Destination.Threat)==Destination.ThreatGeneration;
            Valid&=Identity;
            if (Valid)
            {
                FQuakeCDefinition Health,Flags; uint32 Words[2]={}; float Values[2]={};
                if (!Server.GetProgram().FindField(TEXT("health"),Health) || !Server.GetProgram().FindField(TEXT("flags"),Flags) ||
                    !Server.GetHost().ReadEntityField(Destination.Threat,Health.Offset,1,&Words[0],Error) ||
                    !Server.GetHost().ReadEntityField(Destination.Threat,Flags.Offset,1,&Words[1],Error)) return false;
                FMemory::Memcpy(Values,Words,sizeof(Values));
                if (!FMath::IsFinite(Values[0]) || !FMath::IsFinite(Values[1])) { Error=TEXT("Invalid retained pursuit identity"); return false; }
                Valid=Values[0]>0.f && Values[1]>=0.f && Values[1]<16777216.f && (int32(Values[1])&128)==0;
            }
        }
        // A fresh sight/sound belongs to the current tactical decision. It
        // cannot prolong or redirect this frozen, older pursuit destination.
        if (LastSeenTime>Destination.ObservationTime+.001f)
        { ReleaseMechanismDestination(Time,false); return true; }
    }
    if (Valid && Destination.Item!=INDEX_NONE)
    {
        auto& Host=Server.GetHost();
        Valid=Host.IsAlive(Destination.Item) && Host.GetEntityGeneration(Destination.Item)==Destination.Generation;
        if (Valid)
        {
            FQuakeCDefinition Model,Solid; uint32 Words[2]={}; float Values[2]={};
            if (!Server.GetProgram().FindField(TEXT("modelindex"),Model) || !Server.GetProgram().FindField(TEXT("solid"),Solid) ||
                !Host.ReadEntityField(Destination.Item,Model.Offset,1,&Words[0],Error) ||
                !Host.ReadEntityField(Destination.Item,Solid.Offset,1,&Words[1],Error)) return false;
            FMemory::Memcpy(Values,Words,sizeof(Values));
            if (!FMath::IsFinite(Values[0]) || !FMath::IsFinite(Values[1])) { Error=TEXT("Invalid mechanism destination item"); return false; }
            float Available=0.f;
            Valid=(Values[0]>0.f && Values[1]==1.f) || ItemMemory.GetExpectedAvailability(Destination.Item,Destination.Generation,Time,Available);
        }
    }
    if (!Valid) { ReleaseMechanismDestination(Time,true); return true; }
    if (Destination.bWaitingAction && !Buttons.IsActive() && !TriggerAction.IsActive())
    {
        const bool Success=Destination.bTrigger ? TriggerAction.Succeeded() : Buttons.Succeeded();
        if (!Success) ReleaseMechanismDestination(Time,true);
        else { MechanismDestination->bWaitingAction=false; NextPlanTime=Time; }
    }
    return true;
}

bool FQuakeBotBrain::ResumeMechanismDestination(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
    const FVector& Origin,float Time,FString& Error)
{
    if (!MechanismDestination || MechanismDestination->bWaitingAction || Time<NextPlanTime) return true;
    auto& Destination=*MechanismDestination;
    NextPlanTime=Time+1.f;
    FString Reason;
    if (Navigator.SetGoalNear(Origin,Destination.Floor,Trace,Reason,Destination.Item!=INDEX_NONE))
    {
        bHasRoute=true; bPursuitRoute=Destination.bPursuit; bCampRoute=Destination.bCamp;
        CurrentItem=Destination.Item; CurrentItemGeneration=Destination.Generation;
        ProgressOrigin=GroundProgressOrigin=Origin; ProgressTime=Time; GroundProgressSince=Time;
        LastPlanError=TEXT("resuming destination after verified mechanism"); ++MechanismResumes;
        ReleaseMechanismDestination(Time,false);
        return true;
    }
    bool Started=false,Deferred=false; int32 Door=INDEX_NONE; bool Found=false;
    if (!Navigator.FindDoorAction(Origin,Destination.Floor,Trace,Door,Found,Error)) return false;
    if (Found && !PlanRequiredMechanism(Server,Trace,Origin,Door,Time,Started,Error,nullptr,&Deferred)) return false;
    if (!Started && !TriggerAction.Plan(Server,Trace,Navigator,Graph,Fit,Entity,Origin,Destination.Floor,Time,Started,Error)) return false;
    if (Started)
    {
        Destination.bWaitingAction=true; Destination.bTrigger=TriggerAction.IsActive();
        LastPlanError=TEXT("solving next prerequisite for retained destination");
        return true;
    }
    if (SharedKnowledge && Time>=NextObjectiveScout)
    {
        SharedKnowledge->RequestGoalScout(Origin-FVector(0,0,24),Destination.Floor,Time);
        NextObjectiveScout=Time+8.f;
    }
    // Rechecking an unchanged cooldown is not a new failed plan. The overall
    // objective deadline still bounds waiting for state changes or scouting.
    if (!Deferred && ++Destination.Attempts>=3) ReleaseMechanismDestination(Time,true);
    LastPlanError=Reason;
    return true;
}

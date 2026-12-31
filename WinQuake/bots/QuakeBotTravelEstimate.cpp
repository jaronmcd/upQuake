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
#include "QuakeBotNavigator.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"

bool FQuakeBotNavigator::EstimateTravelSeconds(const FVector& Origin,const FQuakeCHullTrace& Trace,double& Out,FString& Error) const
{
    Out=0.0; Error.Reset();
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    if (Origin.ContainsNaN() || bRouteBlocked || NextNode==INDEX_NONE || Path.Nodes.IsEmpty() ||
        (RouteTrace && RouteTrace!=&Trace))
    { Error=TEXT("Cannot estimate an inactive or foreign navigation route"); return false; }
    const double Speed=FQuakeCUserMove::GetGame() ? FQuakeCUserMove::RunSpeed() : FQuakeCvars::Get().GetFloat(TEXT("sv_maxspeed"),320.f);
    const double Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f);
    if (!FMath::IsFinite(Speed) || Speed<=0.0 || Speed>10000.0 || !FMath::IsFinite(Gravity) || Gravity<0.0 || Gravity>4000.0)
    { Error=TEXT("Invalid movement settings for route timing"); return false; }
    auto& Server=Trace.GetServer();
    auto Read=[&](int32 Entity,const TCHAR* Name,int32 Count,float* Values) {
        FQuakeCDefinition Field; uint32 Words[3]={};
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,Count,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,Count*sizeof(float));
        for (int32 I=0; I<Count; ++I) if (!FMath::IsFinite(Values[I])) { Error=TEXT("Invalid device state for route timing"); return false; }
        return true;
    };
    const FVector Height(0,0,24); FVector From=Origin;
    // A small startup allowance represents acceleration/settling. Device and
    // flight estimates below are costs, never permission to execute an action.
    double Seconds=.1;
    for (int32 Step=FMath::Max(0,NextNode); Step<Path.Nodes.Num(); ++Step)
    {
        if (!Nodes.IsValidIndex(Path.Nodes[Step])) { Error=TEXT("Invalid route timing node"); return false; }
        const FVector To=Nodes[Path.Nodes[Step]].Origin+Height;
        const double Distance=FVector::Distance(From,To);
        if (Step==0)
        {
            Seconds+=Distance/(bActiveSwimRecovery ? Speed*.7 : Speed); From=To; continue;
        }
        if (!Path.Links.IsValidIndex(Step-1)) { Error=TEXT("Invalid route timing edge"); return false; }
        const int32 Edge=Path.Links[Step-1];
        if (Edge<-1 && Edge!=MIN_int32 && SharedNavigation)
        {
            const auto& Walks=SharedNavigation->GetScoutedWalks(Graph);
            if (!Walks.IsValidIndex(-Edge-2)) { Error=TEXT("Missing scouted route timing edge"); return false; }
            Seconds+=Distance/(Walks[-Edge-2].Kind==EQuakeBotNavTraversal::Swim ? Speed*.7 : Speed);
        }
        else
        {
            if (!Links.IsValidIndex(Edge)) { Error=TEXT("Missing route timing edge"); return false; }
            const auto& Link=Links[Edge];
            if (Link.Type==2 && !Graph.FindPadLink(Edge)) Seconds+=.1;
            else if (Link.Type==6)
            {
                int32 Entity=INDEX_NONE; FBox Deck;
                if (!Platforms || !Platforms->GetPlatform(Edge,Entity,Deck))
                { Error=TEXT("A route timing lift is no longer available"); return false; }
                float DeviceSpeed=0.f,Wait=0.f,Motion[3]={};
                if (!Read(Entity,TEXT("speed"),1,&DeviceSpeed) || !Read(Entity,TEXT("wait"),1,&Wait) ||
                    !Read(Entity,TEXT("velocity"),3,Motion)) return false;
                if (DeviceSpeed<=0.f) { Error=TEXT("A route timing lift has no travel speed"); return false; }
                const double BoardingZ=Nodes[Path.Nodes[Step-1]].Origin.Z;
                const double Approach=FMath::Abs(Deck.Max.Z-BoardingZ);
                const bool Waiting=FVector(Motion[0],Motion[1],Motion[2]).IsNearlyZero(.01);
                // Account for the deck's current displacement and a declared
                // dwell only while it is away and stationary. Movement can
                // change after quoting, so live lift ownership still decides.
                const double CallTime=Approach<=16.0 ? 0.0 : Approach/DeviceSpeed+(Waiting ? FMath::Max(0.f,Wait) : 0.0);
                Seconds+=.25+CallTime+FMath::Abs(To.Z-From.Z)/DeviceSpeed;
            }
            else if (Link.Type==3)
            {
                const double Fall=Gravity>0.0 ? FMath::Sqrt(2.0*FMath::Max(0.0,From.Z-To.Z)/Gravity) : 0.0;
                Seconds+=.1+FMath::Max(Distance/Speed,Fall);
            }
            else if (FQuakeBotNavigation::IsJumpLink(Link.Type))
            {
                const double Disc=270.0*270.0-2.0*Gravity*(To.Z-From.Z);
                const double Flight=Gravity>0.0 && Disc>=0.0 ? (270.0+FMath::Sqrt(Disc))/Gravity : 0.0;
                const bool bDouble=Fit.SimulatedJumps.IsValidIndex(Edge) && Fit.SimulatedJumps[Edge].bDouble;
                Seconds+=.2+FMath::Max(Distance/Speed,bDouble ? 1.2 : Flight);	// both of its flights
            }
            else
            {
                const bool Swim=Fit.TolerantWalkCandidate.IsValidIndex(Edge) && Fit.TolerantWalkCandidate[Edge]==5;
                Seconds+=Distance/(Swim ? Speed*.7 : Speed);
                if (Fit.SecretDoors.IsValidIndex(Edge) && Fit.SecretDoors[Edge].Entity>0)
                {
                    const int32 Entity=Fit.SecretDoors[Edge].Entity; float DeviceSpeed=0.f,Position[3]={},End[3]={};
                    if (!Read(Entity,TEXT("speed"),1,&DeviceSpeed) || !Read(Entity,TEXT("origin"),3,Position) ||
                        !Read(Entity,TEXT("pos2"),3,End)) return false;
                    if (DeviceSpeed<=0.f) { Error=TEXT("A route timing secret door has no travel speed"); return false; }
                    Seconds+=.35+FVector::Distance(FVector(Position[0],Position[1],Position[2]),FVector(End[0],End[1],End[2]))/DeviceSpeed;
                }
            }
        }
        From=To;
    }
    if (bHasFinalPoint) Seconds+=FVector::Distance(From,FinalPoint)/Speed;
    if (!FMath::IsFinite(Seconds) || Seconds<0.0 || Seconds>3600.0)
    { Error=TEXT("Route timing exceeds the supported horizon"); return false; }
    Out=Seconds<=.1+UE_DOUBLE_SMALL_NUMBER ? 0.0 : Seconds;
    return true;
}

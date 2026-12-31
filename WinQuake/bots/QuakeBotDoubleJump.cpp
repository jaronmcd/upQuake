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
#include "QuakeBotDoubleJump.h"
#include "QuakeBotSteerFall.h"
extern "C" {
#include "../q2_pmove.h"
}

FQuakeBotDoubleJump::FKeys FQuakeBotDoubleJump::Press(const FVector& Origin,const FVector& Velocity,bool bGrounded)
{
    FKeys Keys;
    const FVector Way=(Plan.Step-Plan.Runup).GetSafeNormal2D();
    if (Stage==EStage::Running)
    {
        Keys.Wish=(Plan.Step-Origin).GetSafeNormal2D()*320.0;
        if ((Origin.X-Plan.Takeoff.X)*Way.X+(Origin.Y-Plan.Takeoff.Y)*Way.Y<0.0) return Keys;
        // As it was reckoned, or not at all.
        if (!bGrounded || Velocity.X*Way.X+Velocity.Y*Way.Y<240.0) { Stage=EStage::Missed; return {}; }
        Stage=EStage::Rising; Before=0.0; Decisions=Stood=0; Keys.bJump=true;
        return Keys;
    }
    if (Stage==EStage::Rising)
    {
        ++Decisions; Stood=bGrounded ? Stood+1 : 0;
        // Falling takes 27 between two decisions, or 80 at ten a second: up again is the second jump.
        if (Decisions>1 && Velocity.Z>Before+60.0) Stage=EStage::Again;
        else if (Decisions>1 && (Stood>=4 || Decisions>144)) { Stage=EStage::Missed; return {}; }
        else
        {
            Before=Velocity.Z;
            Keys.Wish=(Plan.Step-Origin).GetSafeNormal2D()*320.0;
            // Let go once, then held: in the air that does nothing, and on the
            // very frame it's on the step it jumps (PMF_JUMP_HELD is only for
            // a jump that was made). Not held on the way back to the floor.
            Keys.bJump=Decisions>1 && Velocity.Z>-150.0;
            return Keys;
        }
    }
    if (Stage==EStage::Again)
    {
        if (bGrounded) { Stage=EStage::Landed; return {}; }
        // Pressed to a ledge's side it goes on pushing, and is over the lip as soon as it's up there.
        Keys.Wish=QuakeBotSteerFall(Origin,Velocity,Plan.End,800.0,true);
    }
    return Keys;
}

static void SweepWorld (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out);
static int WorldContents (void *context, const float point[3]);

namespace { struct FAsked { const FQuakeBotDoubleJump::FWorld& World; bool bFailed=false; }; }

static void SweepWorld (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out)
{
    FAsked& Asked=*static_cast<FAsked*>(context); FQuakeBotDoubleJump::FHit Hit;
    *out={}; out->ent=-1;
    if (!Asked.World.Sweep(FVector(start[0],start[1],start[2]),FVector(end[0],end[1],end[2]),FVector(mins[0],mins[1],mins[2]),FVector(maxs[0],maxs[1],maxs[2]),Hit))
    { Asked.bFailed=true; Hit={}; Hit.bStartSolid=Hit.bAllSolid=true; Hit.Fraction=0.f; Hit.End=FVector(start[0],start[1],start[2]); }
    out->allsolid=Hit.bAllSolid; out->startsolid=Hit.bStartSolid; out->fraction=Hit.Fraction;
    out->endpos[0]=float(Hit.End.X); out->endpos[1]=float(Hit.End.Y); out->endpos[2]=float(Hit.End.Z);
    out->normal[0]=float(Hit.Normal.X); out->normal[1]=float(Hit.Normal.Y); out->normal[2]=float(Hit.Normal.Z);
    if (Hit.Fraction<1.f || Hit.bStartSolid) { out->ent=0; out->contents=Q2_CONTENTS_SOLID; }
}

static int WorldContents (void *context, const float point[3])
{
    FAsked& Asked=*static_cast<FAsked*>(context); bool bEmpty=false;
    if (!Asked.World.Open(FVector(point[0],point[1],point[2]),bEmpty)) Asked.bFailed=true;
    return bEmpty ? 0 : Q2_CONTENTS_SLIME;	// in anything at all, it's not a jump to make
}

bool FQuakeBotDoubleJump::Fly(const FWorld& World,const FPlan& Plan,const FVector& From,float Frame,bool& bLands,FBox* OutBounds)
{
    bLands=false;
    constexpr double Think=1.0/72.0-1e-6;
    FAsked Asked{World}; FQuakeBotDoubleJump Jump; Jump.Begin(Plan);
    pmove_t Move={};
    Move.origin[0]=int(From.X*8); Move.origin[1]=int(From.Y*8); Move.origin[2]=int(From.Z*8);
    Move.frametime=Frame; Move.gravity=800; Move.groundentity=0; Move.pm_flags=PMF_ON_GROUND;
    Move.context=&Asked; Move.trace=SweepWorld; Move.pointcontents=WorldContents;
    double Thought=-1.0; FKeys Keys; FVector At=From;
    for (int32 I=0; I*Frame<5.0; ++I)
    {
        if (I*Frame-Thought>=Think)
        {
            Thought=I*Frame;
            const bool bGrounded=Move.groundentity>=0;
            if (Jump.Stage==EStage::Landed || (Jump.Stage==EStage::Again && bGrounded))
            {	// up there: the rest is walked
                Jump.Stage=EStage::Landed;
                const double Left=FVector::Dist2D(At,Plan.End);
                if (FMath::Abs(At.Z-Plan.End.Z)>8.0 || Left>64.0 || !bGrounded) return !Asked.bFailed;
                if (Left<=16.0) { bLands=!Asked.bFailed; return !Asked.bFailed; }
                Keys={}; Keys.Wish=(Plan.End-At).GetSafeNormal2D()*320.0;
            }
            else Keys=Jump.Press(At,FVector(Move.velocity[0]*.125,Move.velocity[1]*.125,Move.velocity[2]*.125),bGrounded);
            if (Jump.Stage==EStage::Missed) return !Asked.bFailed;
        }
        Move.viewangles[1]=float(FMath::RadiansToDegrees(FMath::Atan2(Keys.Wish.Y,Keys.Wish.X)));
        Move.forwardmove=float(Keys.Wish.Size2D()); Move.upmove=Keys.bJump ? 200.f : 0.f;
        Quake2_Pmove(&Move);
        At=FVector(Move.origin[0]*.125,Move.origin[1]*.125,Move.origin[2]*.125);
        if (Asked.bFailed) return false;
        if (OutBounds) { *OutBounds+=At+FVector(-16,-16,-24); *OutBounds+=At+FVector(16,16,32); }
        if (Move.waterlevel || At.Z<Plan.Runup.Z-32.0) return true;
    }
    return true;
}

bool FQuakeBotDoubleJump::Check(const FWorld& World,const FPlan& Plan,bool& bLands,FBox& OutBounds,int32& Runs)
{
    bLands=false; OutBounds=FBox(ForceInit);
    const FVector Way=(Plan.Step-Plan.Runup).GetSafeNormal2D(),Side(-Way.Y,Way.X,0);
    // A bot settles within four units of the run-up, and its frames fall anywhere along the run.
    struct FFrom { float Frame; double Along,Aside; };
    // Most that fail do so at once, so it's the ones that work that are flown them all.
    static constexpr FFrom All[]={
        {1.f/72.f,0,0},{1.f/30.f,0,0},{.008f,0,0},{1.f/72.f,2,4},{1.f/72.f,4,-4},{1.f/72.f,-2,0},{1.f/30.f,3,-4},{1.f/30.f,6,4},{1.f/30.f,-3,0},
        {.008f,2,4},{.008f,-2,-4},{1.f/60.f,0,0},{1.f/60.f,3,3},{1.f/40.f,2,-3},{.004f,0,0},{.002f,1,2},
        {.008f,-3,2},{.008f,-1,-2},{.008f,.5,3},{.008f,1,-3},{.008f,1.5,0},{.008f,3,-1},{.008f,4,1},{.008f,5,-3},
        {1.f/72.f,-3,-3},{1.f/72.f,-1,2},{1.f/72.f,1,-1},{1.f/72.f,3,1},{1.f/72.f,5,3},{.004f,-2,3},{.004f,2,-3},{.004f,4,2},
        {1.f/30.f,-1,3},{1.f/30.f,1,-2},{1.f/60.f,-2,-3},{1.f/60.f,1,2}};
    for (const FFrom& One : All)
    {
        bool bOne=false; ++Runs;
        if (!Fly(World,Plan,Plan.Runup+Way*One.Along+Side*One.Aside,One.Frame,bOne,&OutBounds)) return false;
        if (!bOne) return true;
    }
    bLands=true; return true;
}

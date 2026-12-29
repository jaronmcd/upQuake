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
#include "QuakeBotLedgeGuard.h"
#include "QuakeCPlayerWalk.h"
#include "QuakeCUserMove.h"
#include "QuakeCHullTrace.h"
#include "QuakeCServer.h"
#include "QuakeCvars.h"

namespace
{
    constexpr int32 OnGround=512;
    constexpr float Frame=1.f/72.f;
    // Two seconds see where a fall of fifteen hundred units comes down; a
    // bot stopped on floor ends the play sooner.
    constexpr int32 MostFrames=144;
    // The void under Quake III's arenas is further down than that.
    constexpr int32 VoidFrames=230;

    // A brush on the move, a train or a door, isn't where a forecast would
    // meet it: dm2's two trains over the lava swing a gap between their
    // decks from 2 units to 98 and back in a little over a second. The one
    // the bot stands on carries it along; any other the forecast plays as
    // gone, so a bot running free stops at its own deck's edge.
    struct FMovers
    {
        FQuakeCServer* Server=nullptr;
        int32 Ground=0;
        int32 MoveTypeOffset=-1,VelocityOffset=-1,ClassOffset=-1;
        bool IsMoving(int32 Hit,bool& bMoving,FString& Error) const
        {
            bMoving=false;
            if (!Server || Hit<=0 || Hit==Ground || MoveTypeOffset<0) return true;
            auto& Host=Server->GetHost(); uint32 Words[3]; float Values[3];
            if (!Host.ReadEntityField(Hit,MoveTypeOffset,1,Words,Error)) return false;
            FMemory::Memcpy(Values,Words,sizeof(float));
            if (Values[0]!=7.f) return true; // MOVETYPE_PUSH
            if (!Host.ReadEntityField(Hit,VelocityOffset,3,Words,Error)) return false;
            FMemory::Memcpy(Values,Words,sizeof(Values));
            if (Values[0]!=0.f || Values[1]!=0.f || Values[2]!=0.f) { bMoving=true; return true; }
            // A train waiting at a corner is about to move again.
            if (!Host.ReadEntityField(Hit,ClassOffset,1,Words,Error)) return false;
            bMoving=Words[0]<=MAX_int32 && Server->GetRuntime().GetString(static_cast<int32>(Words[0]))==TEXT("func_train");
            return true;
        }
    };

    struct FWorld : IQuakeCPlayerWalkWorld
    {
        FWorld(const FQuakeCHullTrace& InTrace,int32 InEntity,const FMovers& InMovers) : Trace(InTrace),Entity(InEntity),Movers(InMovers) {}
        bool Sweep(const FQuakeCPlayerWalkState& State,const FVector& End,int32 MoveType,FQuakeCTraceResult& Out,FString& Error) override
        {
            if (!Trace.TraceEntityHull(State.Origin,End,State.Mins,State.Maxs,MoveType,Entity,Out,Error)) return false;
            bool bMoving=false;
            if (!Movers.IsMoving(Out.HitEntity,bMoving,Error)) return false;
            return !bMoving || Trace.TraceWorldHull(State.Origin,End,State.Mins,State.Maxs,Out,Error);
        }
        bool Impact(FQuakeCPlayerWalkState&,int32,FString&) override { return true; }
        bool Relink(FQuakeCPlayerWalkState&,FString&) override { return true; }
        bool IsBsp(int32 Hit,bool& Out,FString& Error) override { return Trace.IsBspEntity(Hit,Out,Error); }
        const FQuakeCHullTrace& Trace;
        int32 Entity;
        const FMovers& Movers;
    };

    // Teleporters whose exit, as things stand, sets a player down in a
    // burning pool: dm2's lava bridge while its floor is open. A walk into
    // one burns as surely as a walk off an edge. Taken again a tenth of a
    // second on, as the doors under an exit move.
    struct FBurningExits
    {
        const FQuakeCServer* Server=nullptr;
        float Time=-1.f;
        TArray<FBox> Triggers;
    };

    bool BurningExits(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const TArray<FBox>*& Out,FString& Error)
    {
        // Bots decide on the server's thread, one after another.
        static FBurningExits Cache;
        const float Time=Server.GetTime();
        Out=&Cache.Triggers;
        if (Cache.Server==&Server && Time>=Cache.Time && Time<Cache.Time+.1f) return true;
        Cache.Server=&Server; Cache.Time=Time; Cache.Triggers.Reset();
        const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
        FQuakeCDefinition Class,Target,Name,Origin,Min,Max,Solid,Touch;
        if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("target"),Target) ||
            !Program.FindField(TEXT("targetname"),Name) || !Program.FindField(TEXT("origin"),Origin) ||
            !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) ||
            !Program.FindField(TEXT("solid"),Solid) || !Program.FindField(TEXT("touch"),Touch)) return true;
        const auto Text=[&](int32 Of,const FQuakeCDefinition& Field,FString& Value) {
            uint32 Word=0; if (!Host.ReadEntityField(Of,Field.Offset,1,&Word,Error)) return false;
            Value=Word<=MAX_int32 ? Server.GetRuntime().GetString(static_cast<int32>(Word)) : FString(); return true;
        };
        const auto Vector=[&](int32 Of,const FQuakeCDefinition& Field,FVector& Value) {
            uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(Of,Field.Offset,3,Words,Error)) return false;
            FMemory::Memcpy(V,Words,sizeof(V)); Value=FVector(V[0],V[1],V[2]); return true;
        };
        TArray<TPair<FString,FBox>> Teleports; TMap<FString,FVector> Exits;
        for (int32 Other=Server.GetMaxClients()+1; Other<Host.GetEntityCount(); ++Other)
        {
            if (!Host.IsAlive(Other)) continue;
            FString Kind; if (!Text(Other,Class,Kind)) return false;
            // The void under another game's map, where a player dies as surely as
            // in lava. It's off for a moment after each death: that doesn't matter.
            if (Kind==TEXT("trigger_hurt") && Trace.IsAnotherGames())
            {
                uint32 Word=0; FVector A,B;
                if (!Host.ReadEntityField(Other,Touch.Offset,1,&Word,Error) || !Vector(Other,Min,A) || !Vector(Other,Max,B)) return false;
                if (Word!=0 && !A.ContainsNaN() && !B.ContainsNaN()) Cache.Triggers.Add(FBox(A,B));
            }
            else if (Kind==TEXT("trigger_teleport"))
            {
                uint32 Words[2]={}; float Solidity=0; FString To; FVector A,B;
                if (!Host.ReadEntityField(Other,Solid.Offset,1,&Words[0],Error) || !Host.ReadEntityField(Other,Touch.Offset,1,&Words[1],Error) ||
                    !Text(Other,Target,To) || !Vector(Other,Min,A) || !Vector(Other,Max,B)) return false;
                FMemory::Memcpy(&Solidity,&Words[0],sizeof(Solidity));
                if (Solidity==1.f && Words[1]!=0 && !To.IsEmpty() && !A.ContainsNaN() && !B.ContainsNaN()) Teleports.Add({To,FBox(A,B)});
            }
            else if (Kind==TEXT("info_teleport_destination"))
            {
                FString Called; FVector At;
                if (!Text(Other,Name,Called) || !Vector(Other,Origin,At)) return false;
                if (!Called.IsEmpty() && !At.ContainsNaN()) Exits.Add(Called,At);
            }
        }
        for (const auto& Teleport : Teleports)
        {
            const FVector* Exit=Exits.Find(Teleport.Key);
            if (!Exit) continue;
            // Down from where the player is set, through any liquid, to what
            // holds it up: the pit's floor under a pool.
            FQuakeCTraceResult Floor; int32 Contents=0;
            if (!Trace.TraceEntityHull(*Exit,*Exit-FVector(0,0,512),FVector(-16,-16,-24),FVector(16,16,32),0,Entity,Floor,Error)) return false;
            if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f) continue;
            if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,23),Contents,Error)) return false;
            if (Contents==-4 || Contents==-5) Cache.Triggers.Add(Teleport.Value);
        }
        return true;
    }

    struct FPlay
    {
        bool bBurns=false;
        // Where the walk first left its floor: the edge it went over.
        FVector Edge=FVector::ZeroVector;
        bool bLeftFloor=false;
    };

    // Wish held for Hold frames, or in the air until it lands with
    // bAirHold, then a hard stop against whatever speed is left, until the
    // bot stands still, lands, or meets a liquid.
    bool Play(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Velocity,bool bGrounded,const FVector& Wish,int32 Hold,
        const FQuakeCUserMoveConfig& Settings,float Gravity,const TArray<FBox>& BurningTeleports,const FMovers& Movers,FPlay& Out,FString& Error,bool bAirHold=false)
    {
        Out=FPlay();
        FWorld World(Trace,Entity,Movers);
        FQuakeCPlayerWalkState State; State.Entity=Entity; State.Origin=Origin; State.Velocity=Velocity; State.Flags=bGrounded ? OnGround : 0;
        // Quake III's player is a unit narrower each way than Quake's where the
        // map isn't hollowed for one size, and one more is for the server's
        // frames being longer than these.
        if (FQuakeCUserMove::GetGame()==3 && Trace.IsAnotherGames())
        { State.Mins.X=State.Mins.Y=-14.0; State.Maxs.X=State.Maxs.Y=14.0; }
        const int32 Frames=Trace.IsAnotherGames() ? VoidFrames : MostFrames;
        for (int32 Index=0; Index<Frames; ++Index)
        {
            int32 Contents=0;
            if (!Trace.PointContents(State.Origin+FVector(0,0,-23),Contents,Error)) return false;
            if (Contents==-4 || Contents==-5) { Out.bBurns=true; return true; }
            const FBox Hull(State.Origin+FVector(-16,-16,-24),State.Origin+FVector(16,16,32));
            if (BurningTeleports.ContainsByPredicate([&](const FBox& Trigger) { return Trigger.Intersect(Hull); }))
            { Out.bBurns=true; return true; }
            // Water, sky or solid: nothing a stop on this walk is guarding against.
            if (Contents!=-1) return true;
            const bool bOnFloor=(State.Flags&OnGround)!=0;
            if (!bOnFloor && !Out.bLeftFloor) { Out.bLeftFloor=true; Out.Edge=State.Origin; }
            const double Speed=State.Velocity.Size2D();
            if (bOnFloor && Index>=Hold && Speed<5.0) return true;
            const FVector Move=Index<Hold || (bAirHold && !bOnFloor) ? Wish : FQuakeBotLedgeGuard::Brake(State.Velocity);
            FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.bOnGround=bOnFloor;
            const double Yaw=FMath::RadiansToDegrees(FMath::Atan2(Move.Y,Move.X));
            Input.BodyAngles=Input.ViewAngles=FVector(0,Yaw,0); Input.ForwardMove=static_cast<float>(FMath::Min(Move.Size2D(),320.0));
            if (bOnFloor && Speed>0.0)
            {
                const FVector Ahead=State.Origin+FVector(State.Velocity.X/Speed*16,State.Velocity.Y/Speed*16,State.Mins.Z);
                FQuakeCTraceResult Floor;
                if (!Trace.TraceEntityHull(Ahead,Ahead-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Entity,Floor,Error)) return false;
                Input.bEdgeDrop=Floor.Fraction==1.f;
            }
            FQuakeCUserMoveConfig Config=Settings; Config.FrameTime=Frame; FVector Next;
            if (!FQuakeCUserMove::Accelerate(Input,Config,Next,Error)) return false;
            State.Velocity=Next; State.Velocity.Z-=Gravity*Frame;
            State.ViewAngles=Input.ViewAngles;
            if (!FQuakeCPlayerWalk::WalkMove(State,Frame,false,World,Error)) return false;
        }
        return true;
    }
}

bool FQuakeBotLedgeGuard::IsTeleportBurning(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FBox& Trigger,
    bool& bBurns,FString& Error)
{
    bBurns=false;
    const TArray<FBox>* Teleports=nullptr;
    if (!BurningExits(Server,Trace,Entity,Teleports,Error)) return false;
    bBurns=Teleports->ContainsByPredicate([&](const FBox& Box) { return Box.Min.Equals(Trigger.Min,1.0) && Box.Max.Equals(Trigger.Max,1.0); });
    return true;
}

FVector FQuakeBotLedgeGuard::Brake(const FVector& Velocity)
{
    // Quake's walk pushes a seventh of the wish speed a frame, on the floor
    // or in the air: a wish six times the speed takes most of it off without
    // passing through zero and back, where a full one would rock to and fro.
    const FVector Flat(Velocity.X,Velocity.Y,0);
    const double Speed=Flat.Size();
    return Speed>1.0 ? -Flat/Speed*FMath::Min(320.0,Speed*6.0) : FVector::ZeroVector;
}

bool FQuakeBotLedgeGuard::Check(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& Velocity,bool bGrounded,const FVector& Wish,int32 Hold,FVector& OutWish,bool& bStopping,FString& Error)
{
    Error.Reset(); OutWish=Wish; bStopping=false;
    if (!Trace.IsOwnedBy(Server) || Entity<1 || Origin.ContainsNaN() || Velocity.ContainsNaN() || Wish.ContainsNaN() || Hold<0 || Hold>MostFrames)
    { Error=TEXT("Invalid ledge guard input"); return false; }
    // The other games' players turn slowly in the air, so a stop is begun sooner.
    if (FQuakeCUserMove::GetGame()) Hold=FMath::Min(Hold+2,MostFrames);
    // Standing still with no move asked for goes nowhere.
    if (Velocity.SizeSquared2D()<5.0*5.0 && Wish.SizeSquared2D()<1.0) return true;
    const TArray<FBox>* Teleports=nullptr;
    // Nor can a move reach a burning pool further off than the run until
    // the next decision and a hard stop from there, both generously taken;
    // most of the time there is none, and nothing need be played out.
    {
        const double Speed=Velocity.Size2D(),Run=FMath::Max(Speed,320.0);
        const double Reach=32.0+Run*(Hold+1)/72.0+Speed*Speed/2000.0;
        const FBox Box(Origin-FVector(Reach,Reach,Trace.IsAnotherGames() ? 4000.0 : 2000.0),Origin+FVector(Reach,Reach,64.0));
        bool bNear=false;
        if (!Trace.IsBurningNear(Box,bNear,Error) || !BurningExits(Server,Trace,Entity,Teleports,Error)) return false;
        if (!bNear && !Teleports->ContainsByPredicate([&](const FBox& Trigger) { return Trigger.Intersect(Box); })) return true;
    }
    const auto& Cvars=FQuakeCvars::Get();
    FQuakeCUserMoveConfig Settings;
    Settings.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed"),320.f); Settings.Friction=Cvars.GetFloat(TEXT("sv_friction"),4.f);
    Settings.EdgeFriction=Cvars.GetFloat(TEXT("edgefriction"),2.f); Settings.StopSpeed=Cvars.GetFloat(TEXT("sv_stopspeed"),100.f);
    Settings.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"),10.f);
    const float Gravity=Cvars.GetFloat(TEXT("sv_gravity"),800.f);
    for (float Value : {Settings.MaxSpeed,Settings.Friction,Settings.EdgeFriction,Settings.StopSpeed,Settings.Accelerate,Gravity})
        if (!FMath::IsFinite(Value) || Value<0.f) return true;
    FMovers Movers;
    {
        const auto& Program=Server.GetProgram(); FQuakeCDefinition MoveType,MoverVelocity,Class,Ground;
        if (Program.FindField(TEXT("movetype"),MoveType) && Program.FindField(TEXT("velocity"),MoverVelocity) &&
            Program.FindField(TEXT("classname"),Class) && Program.FindField(TEXT("groundentity"),Ground))
        {
            uint32 Word=0;
            if (!Server.GetHost().ReadEntityField(Entity,Ground.Offset,1,&Word,Error)) return false;
            // QuakeC keeps the last floor here after a jump leaves it.
            Movers.Server=&Server; Movers.Ground=Word<=MAX_int32 ? static_cast<int32>(Word) : 0;
            Movers.MoveTypeOffset=MoveType.Offset; Movers.VelocityOffset=MoverVelocity.Offset; Movers.ClassOffset=Class.Offset;
        }
    }
    FPlay Asked;
    if (!Play(Trace,Entity,Origin,Velocity,bGrounded,Wish,Hold,Settings,Gravity,*Teleports,Movers,Asked,Error)) return false;
    if (!Asked.bBurns) return true;
    bStopping=true;
    OutWish=Brake(Velocity);
    FPlay Stop;
    if (!Play(Trace,Entity,Origin,Velocity,bGrounded,OutWish,0,Settings,Gravity,*Teleports,Movers,Stop,Error)) return false;
    if (!Stop.bBurns || !Stop.bLeftFloor) return true;
    if (!bGrounded)
    {
        // Already over the edge, a stop only takes the speed off and drops
        // the bot where it hangs. In the air it can still turn back, as far
        // as Quake's air control lets it, or carry on to a floor beyond:
        // whichever of those comes down clear of the pool. With none, it
        // turns back, toward the floor it left.
        const FVector Flat(Velocity.X,Velocity.Y,0);
        const FVector Back=Flat.SizeSquared()>1.0 ? -Flat.GetSafeNormal()*320.0 : FVector::ZeroVector;
        TArray<FVector,TInlineAllocator<11>> Tries;
        if (!Back.IsZero()) Tries.Add(Back);
        Tries.Add(FVector::ZeroVector); Tries.Add(Wish);
        // With so little to steer by, any way that comes down on a floor will do.
        if (FQuakeCUserMove::GetGame())
            for (int32 Turn=0; Turn<8; ++Turn)
                Tries.Add(FVector(FMath::Cos(Turn*UE_PI/4.0),FMath::Sin(Turn*UE_PI/4.0),0)*320.0);
        for (const FVector& Try : Tries)
        {
            FPlay Air;
            if (!Play(Trace,Entity,Origin,Velocity,bGrounded,Try,0,Settings,Gravity,*Teleports,Movers,Air,Error,true)) return false;
            if (!Air.bBurns) { OutWish=Try; return true; }
        }
        if (!Back.IsZero()) OutWish=Back;
        return true;
    }
    // Too fast to stop straight back: drift along the edge is carrying the
    // bot over it. Push away from where the walk would leave the floor.
    const FVector Away=FVector(Origin.X-Stop.Edge.X,Origin.Y-Stop.Edge.Y,0).GetSafeNormal()*320.0;
    if (Away.IsNearlyZero()) return true;
    FPlay Clear;
    if (!Play(Trace,Entity,Origin,Velocity,bGrounded,Away,6,Settings,Gravity,*Teleports,Movers,Clear,Error)) return false;
    if (!Clear.bBurns) OutWish=Away;
    return true;
}

// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
// What a bot makes of its guns from what it's landed with them, which way it
// runs from several missiles at once, and where it looks for someone who's
// gone out of sight.
#include "QuakeBotGunnery.h"
#include "QuakeBotEvasion.h"
#include "QuakeBotForecast.h"
#include "QuakeBotOpponent.h"
#include <cassert>
#include <cmath>
#include <cstdio>

using FGunnery=FQuakeBotGunnery;
using FEvasion=FQuakeBotEvasion;

static void Learning()
{
    // Quake III's rockets: as expected until something's been seen
    constexpr int32 Rocket=5;
    FGunnery Good,Bad;
    assert(Good.Form(Rocket,500,0)==1.0);
    float Time=10.f;
    for (int32 I=0; I<20; ++I,Time+=.8f)
    {
        Good.Fired(3,Rocket,1,500,0,Time); Bad.Fired(3,Rocket,1,500,0,Time);
        Good.Hit(3,Rocket,100,Time+.55f);
    }
    assert(Good.GetShots()==20 && Good.GetHits()==20 && Bad.GetHits()==0);
    assert(Good.Form(Rocket,500,0)>1.3 && Bad.Form(Rocket,500,0)<.7);
    // What's learned at one range says something of the others, but less
    FGunnery Few; for (int32 I=0; I<3; ++I) Few.Fired(3,Rocket,1,500,0,10.f+I);
    assert(Few.Form(Rocket,150,0)<1.0 && Few.Form(Rocket,150,0)>Few.Form(Rocket,500,0));
    // and the same of a height
    assert(Few.Form(Rocket,500,200)>Few.Form(Rocket,500,0));
    // and nothing of another gun.
    assert(Bad.Form(7,500,0)==1.0);
    // One bot's good with it there, so hopes for more.
    assert(Good.Expected(3,Rocket,500,0,2,0,10)>1.5*Bad.Expected(3,Rocket,500,0,2,0,10));

    // A hit nothing was fired for, another game's, or nonsense teaches nothing.
    FGunnery Odd;
    Odd.Hit(3,Rocket,100,5); Odd.Fired(3,Rocket,1,500,0,5); Odd.Hit(3,Rocket,100,9); Odd.Hit(2,Rocket,100,5.5f); Odd.Hit(3,Rocket,NAN,5.5f);
    Odd.Hit(3,99,10,5.5f); Odd.Fired(3,99,1,500,0,5); Odd.Fired(3,Rocket,1,NAN,0,5);
    assert(Odd.GetShots()==1 && Odd.GetHits()==0);
    // A quad's no better aim: one rocket lands once.
    Odd.Hit(3,Rocket,400,5.5f); Odd.Hit(3,Rocket,400,5.5f);
    assert(Odd.GetHits()==1);
    // A new match, or another game, starts afresh.
    Bad.Fired(2,7,1,500,0,Time); assert(Bad.GetShots()==1 && Bad.Form(7,500,0)>.7);
}

static void Counting()
{
    // A railgun's shot kills, so there's no one in view by the time it's counted.
    constexpr int32 Rail=7;
    const FVector Off(500,0,100);
    FGunnery Kill;
    Kill.Count(3,Rail,10,false,0.95f,1.f); Kill.Target(Off,1.f);
    Kill.Count(3,Rail,9,true,1.f,1.05f); Kill.Hit(3,Rail,100,1.02f);
    assert(Kill.GetShots()==1 && Kill.GetHits()==1 && Kill.Form(Rail,500,100)>1.0);
    // It went at the one shot, not at whoever's next.
    FGunnery Next,Alone;
    Next.Count(3,Rail,10,false,0.95f,1.f); Next.Target(Off,1.f);
    Next.Count(3,Rail,9,true,1.f,1.05f); Next.Target(FVector(2000,0,0),1.05f);
    Alone.Fired(3,Rail,1,Off.Size(),100,1.05f);
    assert(Next.GetShots()==1 && Next.Form(Rail,Off.Size(),100)==Alone.Form(Rail,Off.Size(),100) && Next.Form(Rail,2000,0)==Alone.Form(Rail,2000,0));
    // Fired a moment after the trigger's let go, it still counts.
    FGunnery Late;
    Late.Count(3,Rail,10,false,0.95f,1.f); Late.Target(Off,1.f);
    Late.Count(3,Rail,10,true,1.f,1.05f); Late.Count(3,Rail,9,false,1.05f,1.1f);
    assert(Late.GetShots()==1);
    // Blind fire, rounds gone with no trigger, a pickup and another gun aren't shots at anyone.
    FGunnery None;
    None.Count(3,Rail,10,false,0.95f,1.f); None.Target(Off,1.f);
    None.Count(3,Rail,10,false,1.f,1.05f); None.Count(3,Rail,9,true,1.05f,1.1f+.05f);
    None.Count(3,Rail,8,true,1.15f,1.2f); None.Target(Off,1.2f);
    None.Count(3,Rail,18,true,1.2f,1.25f); None.Target(Off,1.25f);
    None.Count(3,5,7,true,1.25f,1.3f); None.Count(3,INDEX_NONE,-1,true,1.3f,1.35f); None.Count(3,5,5,false,2.3f,2.35f);
    assert(None.GetShots()==0);
}

static void Estimates()
{
    FGunnery New;
    // No time, no harm; more time, more; but no more than there is to fire.
    assert(New.Expected(3,5,300,0,.4,.5,10)==0.0);
    const double One=New.Expected(3,5,300,0,2,.5,1),Few=New.Expected(3,5,300,0,2,.5,2),Many=New.Expected(3,5,300,0,2,.5,50);
    assert(One>0 && std::abs(Few-2*One)<1e-9 && Many>Few && Many<4*One);
    assert(New.Expected(3,5,300,0,2,0,0)==0.0 && New.Expected(0,0,60,0,1,0,-1)>0.0);
    assert(New.Expected(3,5,1000,0,2,0,9)<New.Expected(3,5,300,0,2,0,9));

    // A rocket launcher in hand, about to be out of sight: no time to bring up the lightning gun
    const uint32 Have=1u<<5|1u<<6; int32 Left[16]={}; Left[5]=10; Left[6]=100;
    float Long[16],Brief[16];
    New.Judge(3,Have,Left,5,0,400,0,2,Long); New.Judge(3,Have,Left,5,0,400,0,.5,Brief);
    assert(Brief[6]/Brief[5]<.5f*Long[6]/Long[5]);
    // and nothing to be had from any: keep hold of what's there.
    New.Judge(3,Have,Left,5,1.5,400,0,.5,Brief); assert(Brief[5]==1.f && Brief[6]<1.f);
    // Two cells left aren't worth changing to.
    Left[6]=2; float Dry[16]; New.Judge(3,Have,Left,5,0,400,0,2,Dry); assert(Dry[6]<.3f*Long[6]);
    // but six of the BFG's are as good as sixty, as they'd kill.
    Left[9]=6; float Six[16],Sixty[16]; New.Judge(3,1u<<9|1u<<5,Left,5,0,400,0,2.2,Six);
    Left[9]=60; New.Judge(3,1u<<9|1u<<5,Left,5,0,400,0,2.2,Sixty); assert(Six[9]>.9f*Sixty[9] && Sixty[9]>.9f);
    // What isn't carried is left alone.
    assert(Long[7]==1.f);

    // How long they're in sight: standing, as long as it ever reckons on
    const auto Open=[](const FVector&,const FVector&) { return 1.0; };
    const auto Seen=[](const FVector&) { return true; };
    const auto Corner=[](const FVector& At) { return At.X<150; };
    const FVector Here(0,0,0),Run(400,0,0);
    assert(FGunnery::Window(Here,FVector(0,0,0),0,Open,Corner)==FGunnery::Longest);
    assert(FGunnery::Window(Here,Run,0,Open,Seen)==FGunnery::Longest);
    const double Short=FGunnery::Window(Here,Run,0,Open,Corner);
    assert(Short<FGunnery::Longest && Short>=FGunnery::Shortest);
    assert(FGunnery::Window(Here,Run,0,Open,[](const FVector&) { return false; })==FGunnery::Shortest);
    // Someone weaving may not get there, and a wall may stop them short.
    assert(FGunnery::Window(Here,Run,1,Open,Corner)>Short);
    assert(FGunnery::Window(Here,Run,0,[](const FVector&,const FVector&) { return .3; },Corner)==FGunnery::Longest);
}

static void Dodging()
{
    const auto Any=[](const FVector&) { return true; };
    const FVector Me(0,0,0),Still(0,0,0);
    FEvasion::FMissile Left; Left.Position=FVector(400,0,0); Left.Velocity=FVector(-900,0,0); Left.Damage=100;
    // Straight at it: to one side. Well wide of it: no need.
    TArray<FEvasion::FMissile> Coming{Left};
    FVector Way=FEvasion::Choose(Me,Still,Still,Still,320,Coming,Any);
    assert(FMath::Abs(Way.Y)>.6);
    assert(FEvasion::Harm(Me,Still,Way*320,Coming)<.3*FEvasion::Harm(Me,Still,Still,Coming));
    TArray<FEvasion::FMissile> Wide{Left}; Wide[0].Position.Y=200;
    assert(FEvasion::Choose(Me,Still,Still,Still,320,Wide,Any).IsNearlyZero());
    assert(FEvasion::Choose(Me,Still,Still,Still,320,{},Any).IsNearlyZero());
    // A second going by on either side: not into that one
    for (const double Side : {-1.0,1.0})
    {
        FEvasion::FMissile Other=Left; Other.Position.Y=Side*90;
        TArray<FEvasion::FMissile> Both{Left,Other};
        Way=FEvasion::Choose(Me,Still,Still,Still,320,Both,Any);
        assert(Way.Y*Side<-.3);
        // nor over a drop on the other, however good
        const FVector Kept=FEvasion::Choose(Me,Still,Still,Still,320,Both,[&](const FVector& W) { return W.Y*Side>-.1; });
        assert(Kept.Y*Side>=-.1);
    }
    assert(FEvasion::Choose(Me,Still,Still,Still,320,Coming,[](const FVector&) { return false; }).IsNearlyZero());
    // Running clear already, it's left to
    const FVector Clear(0,320,0);
    assert(FEvasion::Harm(Me,Clear,Clear,Coming)<5.0 || FEvasion::Choose(Me,Clear,Clear,Still,320,Coming,Any).Y>-.1);
}

static void Following()
{
    // A corridor along x from 0 to 384 that bends to go along y, places 64 apart
    const auto At=[](int32 I) { return I<=6 ? FVector(I*64,0,0) : FVector(384,(I-6)*64,0); };
    const auto Ways=[&](int32 I,TArray<FQuakeBotForecast::FStep>& To) {
        if (I>0) To.Add({I-1,At(I-1)});
        if (I<12) To.Add({I+1,At(I+1)});
    };
    FVector Out;
    assert(FQuakeBotForecast::Along(1,At(1),FVector(300,0,0),256,Ways,Out) && FVector::Dist(Out,At(5))<1.0);
    // Round the bend, not through its wall
    assert(FQuakeBotForecast::Along(4,At(4),FVector(300,0,0),320,Ways,Out));
    assert(Out.X<400 && Out.Y>120);
    // The other way, where it's going that way
    assert(FQuakeBotForecast::Along(5,At(5),FVector(-300,0,0),192,Ways,Out) && Out.X<200 && Out.Y==0);
    // The end stops them; and no heading or nowhere known is no guess.
    assert(FQuakeBotForecast::Along(11,At(11),FVector(0,300,0),300,Ways,Out));
    assert(!FQuakeBotForecast::Along(4,At(4),FVector(20,0,0),320,Ways,Out));
    assert(!FQuakeBotForecast::Along(INDEX_NONE,At(4),FVector(300,0,0),320,Ways,Out));

    // Someone strafing as they go along is going along.
    FQuakeBotOpponent Them; FVector Here(0,0,0);
    for (int32 I=0; I<40; ++I)
    {
        Here+=FVector(6,I%8<4 ? 14 : -14,0);
        Them.Observe(Here,FVector(-500,0,0),I*.05f,0);
    }
    assert(FMath::Abs(Them.Going().X-120.0)<15.0 && FMath::Abs(Them.Going().Y)<50.0);
    // Seen again elsewhere, that's not how they got there.
    Them.Observe(Here+FVector(900,0,0),FVector(-500,0,0),4.f,0);
    assert(Them.Going().IsNearlyZero());
}

int main()
{
    Learning(); Counting(); Estimates(); Dodging(); Following();
    std::puts("bot gunnery, dodging and forecasts: ok");
}

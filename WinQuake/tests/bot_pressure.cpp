// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
// Where Quake II's and III's bots expect someone in the air to come down,
// when they fire at that, and where a rocket goes beside a deadly drop.
#include "QuakeBotPressure.h"
#include <cassert>
#include <cmath>
#include <cstdio>

using FPressure=FQuakeBotPressure;

// A floor at z 0, from x -1000 to Edge, and a wall across it at x Wall
static double Edge=1.e9,Wall=1.e9,Ceiling=1.e9;
static double Sweep(const FVector& From,const FVector& To,FVector& Normal)
{
    double Met=1.;
    const auto Meet=[&](double A,double B,double At,const FVector& Facing) {
        if (A>=At-1.e-9 && B<At) { const double Part=(A-At)/(A-B); if (Part<Met) { Met=FMath::Max(0.,Part); Normal=Facing; } }
    };
    if (From.X+(To.X-From.X)*.5<Edge) Meet(From.Z-24.,To.Z-24.,0.,FVector(0,0,1));
    Meet(-From.X-16.,-To.X-16.,-Wall,FVector(-1,0,0));
    Meet(-From.Z-32.,-To.Z-32.,-Ceiling,FVector(0,0,-1));
    return Met;
}

static void Landings()
{
    // Straight down, and along a jump's whole arc
    auto Fall=FPressure::Land(FVector(0,0,124),FVector(0,0,0),800.,Sweep);
    assert(Fall.bFound && FMath::Abs(Fall.Time-.5)<.02 && FMath::Abs(Fall.Origin.Z-24.)<.01);
    Fall=FPressure::Land(FVector(0,0,24),FVector(300,-100,270),800.,Sweep);
    assert(Fall.bFound && FMath::Abs(Fall.Time-.675)<.02 && FMath::Abs(Fall.Origin.X-202.5)<8. && FMath::Abs(Fall.Origin.Y+67.5)<4.);
    // A jump pad's flight takes longer than a second.
    Fall=FPressure::Land(FVector(0,0,24),FVector(500,0,900),800.,Sweep);
    assert(Fall.bFound && FMath::Abs(Fall.Time-2.25)<.03 && FMath::Abs(Fall.Origin.X-1125.)<15.);
    // Into a wall, and down it; off a ceiling, sooner
    Wall=100.;
    Fall=FPressure::Land(FVector(0,0,24),FVector(300,0,270),800.,Sweep);
    assert(Fall.bFound && FMath::Abs(Fall.Origin.X-84.)<1. && FMath::Abs(Fall.Time-.675)<.03);
    Wall=1.e9; Ceiling=70.;
    Fall=FPressure::Land(FVector(0,0,24),FVector(0,0,270),800.,Sweep);
    assert(Fall.bFound && Fall.Time<.3);
    Ceiling=1.e9;
    // Past the edge there's nowhere to come down.
    Edge=100.;
    assert(!FPressure::Land(FVector(0,0,24),FVector(300,0,270),800.,Sweep).bFound);
    Edge=1.e9;
    assert(!FPressure::Land(FVector(0,0,124),FVector(0,0,0),0.,Sweep).bFound);
    assert(!FPressure::Land(FVector(0,0,124),FVector(NAN,0,0),800.,Sweep).bFound);
    assert(!FPressure::Land(FVector(0,0,124),FVector(0,0,0),800.,[](const FVector&,const FVector&,FVector&) { return double(NAN); }).bFound);
}

static void Timing()
{
    using EShot=FPressure::EShot;
    // Kept till it gets there as they do; and not once they're long down
    assert(FPressure::Time(.9,.4)==EShot::Wait && FPressure::Time(.41,.4)==EShot::Catch && FPressure::Time(.3,.4)==EShot::Catch);
    assert(FPressure::Time(.1,.4)==EShot::Ordinary);
    // With time for another before they land, one goes now.
    assert(FPressure::Time(.4+FPressure::Reload,.4)==EShot::Ordinary);
    assert(FPressure::Time(NAN,.4)==EShot::Ordinary && FPressure::Time(.5,-1.)==EShot::Ordinary);
}

static void Drops()
{
    const FVector At(100,200,24),Shot(1,0,-.1);
    FVector Burst;
    // The drop to one side: on the floor to the other, clear of the body
    assert(FPressure::Burst(At,Shot,FVector(0,1,0),Burst));
    assert(FMath::Abs(Burst.X-100.)<.01 && Burst.Y<At.Y-32. && Burst.Y>At.Y-60. && FMath::Abs(Burst.Z)<.01);
    assert(FPressure::Burst(At,Shot,FVector(0,-1,0),Burst) && Burst.Y>At.Y+32.);
    // Behind them any hit does it; in front, no shot can.
    assert(!FPressure::Burst(At,Shot,FVector(1,0,0),Burst) && FPressure::Pushes(Shot,FVector(1,0,0)));
    assert(!FPressure::Burst(At,Shot,FVector(-1,0,0),Burst) && !FPressure::Pushes(Shot,FVector(-1,0,0)));
    assert(!FPressure::Pushes(Shot,FVector(0,1,0)) && !FPressure::Burst(At,Shot,FVector::ZeroVector,Burst));
}

int main()
{
    Landings(); Timing(); Drops();
    std::puts("Bot position tests passed");
}

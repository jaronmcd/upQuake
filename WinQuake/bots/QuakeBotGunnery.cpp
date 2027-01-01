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
#include "QuakeBotGunnery.h"

namespace
{
    using FGun=FQuakeBotGunnery::FGun;
    // Near and Fall were fitted to what skill 3 bots landed in 42 matches on
    // nine maps (the thrown ones, the axe and the BFGs, seldom used, are guesses).
    // Quake's, by impulse less one
    constexpr FGun Quake[]={
        {20,.5f,0,.5f,60,0},
        {24,.5f,0,.85f,260},
        {56,.7f,0,.7f,320,2},
        {9,.1f,1000,.6f,270},
        {18,.1f,1000,.5f,270,2},
        {120,.6f,632,.35f,250},
        {110,.8f,1000,.7f,390},
        {30,.1f,0,.7f,330}};
    // By q2weapon_t
    constexpr FGun Quake2[]={{},
        {15,.4f,1000,.5f,270,0},
        {48,1.1f,0,.6f,280},
        {120,1.1f,0,.5f,300},
        {8,.1f,0,.75f,370},
        {18,.1f,0,.4f,650,3},           // the chaingun's, at speed
        {120,1.1f,632,.35f,250},
        {110,.9f,650,.4f,420},
        {15,.1f,1000,.6f,290},
        {100,1.6f,0,.6f,700},
        {300,2.8f,400,.5f,800}};
    // By q3weapon_t
    constexpr FGun Quake3[]={{},
        {50,.4f,0,.4f,60,0},
        {7,.1f,0,.68f,430},
        {110,1.f,0,.5f,320},
        {100,.8f,700,.35f,250},
        {100,.8f,900,.55f,330},
        {8,.05f,0,.6f,1800},
        {100,1.5f,0,.65f,3000},
        {20,.1f,2000,.7f,300},
        {100,.2f,2000,.6f,700}};

    void Steady(float* Out,int32 InHand)
    { for (int32 Which=0; Which<FQuakeBotGunnery::Most; ++Which) Out[Which]=Which==InHand ? 1.f : .5f; }

    // How much it should have done before that counts for as much as what was
    // expected of it. A few misses from far off are only luck.
    double Doubt(const FGun& Gun) { return FMath::Max(150.0,2.5*Gun.Damage); }
    constexpr double LongMemory=1500.0;
    // How much being the best or worst for the moment counts for, beside what
    // the bot likes and is wary of anyway
    constexpr double Say=.6;
    // Enough to kill most who have armor on. Six shots that'd do it are as good as sixty.
    constexpr double Plenty=200.0;

    void Add(float& Expected,float& Dealt,double Amount)
    {
        Expected+=static_cast<float>(Amount);
        // What it did long ago says less
        if (Expected>LongMemory) { Expected*=.5f; Dealt*=.5f; }
    }
}

const FQuakeBotGunnery::FGun* FQuakeBotGunnery::Gun(int32 Game,int32 Which)
{
    const auto From=[&](const auto& Guns) -> const FGun* {
        return Which>=0 && Which<static_cast<int32>(std::size(Guns)) && Guns[Which].Damage>0.f ? &Guns[Which] : nullptr; };
    return Game==2 ? From(Quake2) : Game==3 ? From(Quake3) : From(Quake);
}

double FQuakeBotGunnery::Share(const FGun& Gun,double Distance)
{
    return Gun.Near*FMath::Exp(-FMath::Max(0.0,Distance-150.0)/Gun.Fall);
}

int32 FQuakeBotGunnery::Place(double Distance,double Height)
{
    const int32 Range=Distance<220.0 ? 0 : Distance<450.0 ? 1 : Distance<850.0 ? 2 : 3;
    return Range*Heights+(Height<-56.0 ? 0 : Height>56.0 ? 2 : 1);
}

void FQuakeBotGunnery::Fired(int32 Game,int32 Which,int32 Rounds,double Distance,double Height,float Time)
{
    if (Plays!=Game || (!Away.IsEmpty() && Time<Away.Last().Time)) { Reset(); Plays=Game; }
    const FGun* One=Gun(Game,Which);
    if (!One || Rounds<=0 || One->Uses<=0 || !FMath::IsFinite(Distance) || Distance<0 || !FMath::IsFinite(Height) || !FMath::IsFinite(Time)) return;
    Away.RemoveAll([&](const FShot& Shot) { return Time-Shot.Time>Shot.Flight+2.5f; });
    if (Away.Num()>=48) Away.RemoveAt(0);
    const int32 Where=Place(Distance,Height);
    const float Sent=One->Damage*Rounds/One->Uses;
    Away.Add({Which,Where,Time,One->Speed>0.f ? static_cast<float>(Distance/One->Speed) : 0.f,Sent});
    const double Hoped=Share(*One,Distance)*Sent;
    Add(Guns[Which].Expected,Guns[Which].Dealt,Hoped);
    Add(Places[Which][Where].Expected,Places[Which][Where].Dealt,Hoped);
    ++Shots;
}

void FQuakeBotGunnery::Count(int32 Game,int32 Which,int32 Rounds,bool bTrigger,float LastThink,float Time)
{
    if (bTrigger)
    {
        LastTrigger=LastThink;
        // With no one in view that very frame it was only firing at where they might be.
        bTriggerAimed=FMath::Abs(LastThink-AimedTime)<=.002f; TriggerOff=Aimed;
    }
    const int32 Used=Which==CountedGun && CountedRounds>=0 && Rounds>=0 ? CountedRounds-Rounds : 0;
    if (Used>0 && Used<=12 && bTriggerAimed && FMath::Abs(Time-LastTrigger)<=.35f)
        Fired(Game,Which,Used,TriggerOff.Size(),TriggerOff.Z,Time);
    CountedGun=Which; CountedRounds=Rounds;
}

void FQuakeBotGunnery::Hit(int32 Game,int32 Which,float Damage,float Time)
{
    if (Game!=Plays || Which<0 || Which>=Most || !FMath::IsFinite(Damage) || Damage<=0.f || !FMath::IsFinite(Time)) return;
    // The one of that gun's that was due about now. A shot is only known of at
    // the bot's next frame, so one that hits at once comes a little before it.
    FShot* From=nullptr; float Nearest=1.5f;
    for (FShot& Shot : Away)
    {
        if (Shot.Which!=Which || Shot.Left<=0.f || Time<Shot.Time-.15f) continue;
        const float Off=FMath::Abs(Time-Shot.Time-Shot.Flight);
        if (Off<Nearest) { Nearest=Off; From=&Shot; }
    }
    if (!From) return;
    // A quad is no better aim.
    const float Landed=FMath::Min(Damage,From->Left);
    if (!From->bHit) { From->bHit=true; ++Hits; }
    From->Left-=Landed;
    Guns[Which].Dealt+=Landed; Places[Which][From->Place].Dealt+=Landed;
}

double FQuakeBotGunnery::Form(int32 Which,double Distance,double Height) const
{
    const FGun* One=Plays<0 || Which<0 || Which>=Most ? nullptr : Gun(Plays,Which);
    if (!One) return 1.0;
    // How it does there, starting from how it does with that gun anywhere
    const double Trust=Doubt(*One);
    const FRecord &All=Guns[Which],&Here=Places[Which][Place(Distance,Height)];
    const double Overall=(Trust+All.Dealt)/(Trust+All.Expected);
    return FMath::Clamp((Trust*Overall+Here.Dealt)/(Trust+Here.Expected),.4,1.6);
}

double FQuakeBotGunnery::Expected(int32 Game,int32 Which,double Distance,double Height,double Window,double Ready,int32 Left) const
{
    const FGun* One=Gun(Game,Which);
    if (!One || Window<=Ready) return 0.0;
    double Count=1.0+(Window-Ready)/One->Refire;
    if (Left>=0 && One->Uses>0) Count=FMath::Min(Count,double(Left)/One->Uses);
    return Count*One->Damage*Share(*One,Distance)*(Game==Plays ? Form(Which,Distance,Height) : 1.0);
}

void FQuakeBotGunnery::Judge(int32 Game,uint32 Have,const int32* Left,int32 InHand,double Refire,double Distance,double Height,double Window,float* Out) const
{
    double Hope[Most]={},Best=0.0;
    for (int32 Which=0; Which<Most; ++Which)
    {
        Out[Which]=1.f;
        if (!(Have&(1u<<Which)) || !Gun(Game,Which)) continue;
        // What's in hand finishes its shot before it's put away.
        Hope[Which]=Expected(Game,Which,Distance,Height,Window,FMath::Max(0.0,Refire)+(Which==InHand ? 0.0 : Draw(Game)),Left[Which]);
        Hope[Which]=FMath::Min(Hope[Which],Plenty); Best=FMath::Max(Best,Hope[Which]);
    }
    // Out of sight before anything could be fired, it's no time to change.
    if (Best<=0.0) { Steady(Out,InHand); return; }
    for (int32 Which=0; Which<Most; ++Which)
    {
        const FGun* One=Gun(Game,Which);
        if (!(Have&(1u<<Which)) || !One) continue;
        // Against the same gun up already, with plenty to fire, in usual form
        const double Full=FMath::Min(Plenty,(1.0+Window/One->Refire)*One->Damage*Share(*One,Distance));
        const double Part=Full>0.0 ? Hope[Which]/Full : 1.0;
        Out[Which]=static_cast<float>(FMath::Clamp(Part,.1,1.6)*(1.0-Say*.5+Say*Hope[Which]/Best));
    }
}

double FQuakeBotGunnery::Window(const FVector& Origin,const FVector& Velocity,float Weave,
    TFunctionRef<double(const FVector& From,const FVector& To)> Sweep,TFunctionRef<bool(const FVector& At)> Clear)
{
    const FVector Run(Velocity.X,Velocity.Y,0);
    if (Run.ContainsNaN() || Run.Size2D()<80.0) return Longest;
    static constexpr double Ahead[]={.2,.45,.8,1.3,Longest};
    double Seen=0.0,Hidden=Longest; FVector At=Origin;
    for (const double When : Ahead)
    {
        const FVector Next=At+Run*(When-Seen);
        const double Part=FMath::Clamp(Sweep(At,Next),0.0,1.0);
        At=At+(Next-At)*Part;
        if (!Clear(At)) { Hidden=(Seen+When)*.5; break; }
        if (Part<.95) break;    // against a wall, in plain sight
        Seen=When;
    }
    // Someone weaving may well not go on that way.
    Hidden=FMath::Clamp(Hidden,Shortest,Longest);
    return FMath::Lerp(Hidden,Longest,FMath::Clamp(double(Weave),0.0,1.0)*.7);
}

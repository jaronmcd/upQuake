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

enum class EQuakeBotPersonality : uint8;

// Fixed habits measured from each recorder's own NetQuake demos. These
// travel with the seed, independent of the four saved career knobs.
struct FQuakeBotHabits
{
    float HoldScale = 1.f;
    float HopScale = 1.f;
    float PressOffset = 0.f;
    float RocketScale = 1.f;
    float AmbushScale = 1.f;
    float TimingScale = 1.f;
    float QuickHopChance = .06f;
    float DetourScale = 1.f;
    bool operator==(const FQuakeBotHabits&) const = default;
};

/**
 * A bot's style: how it prefers to fight, separate from its skill. Each knob
 * runs from 0 to 1.
 *
 * - Aggression: from backing off to pressing a fight. It weighs combat
 *   confidence and item preference, and past 0.5 the bot pursues opponents it
 *   lost sight of and remembers them longer.
 * - Patience: from roaming to holding a vantage. Above 0.25 a bot looks for
 *   places to camp; past 0.5 it looks sooner, further and stays longer, and
 *   at 0.75 or more it fights from its vantage rather than leaving it.
 * - Range: from fighting close to keeping its distance; scales the weapon
 *   spacing bands from 0.8 to 1.2.
 * - RocketTaste: from the lightning gun to the rocket launcher; scales the
 *   launcher's utility from 0.8 to 1.25 and the lightning gun's inversely.
 *
 * Every scale is exactly 1 at 0.5.
 *
 * The roster's old personalities are presets on these knobs, placed so each
 * reproduces what the personality did exactly.
 */
struct FQuakeBotStyle
{
    float Aggression = .5f;
    float Patience = .5f;
    float Range = .5f;
    float RocketTaste = .5f;
    FQuakeBotHabits Habits;
    // Character presets independent of the four saved career knobs.
    float SteeringResponse = .5f;
    float SteeringDamping = .5f;
    float Composure = .5f;
    float PanicRecovery = .5f;

    static FQuakeBotStyle FromPersonality(EQuakeBotPersonality Personality);
    // The knobs by number, for evolution: Aggression, Patience, Range, RocketTaste.
    static constexpr int32 KnobCount = 4;
    float GetKnob(int32 Index) const { return Index == 0 ? Aggression : Index == 1 ? Patience : Index == 2 ? Range : RocketTaste; }
    void SetKnob(int32 Index, float Value)
    {
        const float V = FMath::Clamp(Value, 0.f, 1.f);
        if (Index == 0) Aggression = V; else if (Index == 1) Patience = V; else if (Index == 2) Range = V; else RocketTaste = V;
    }
    bool operator==(const FQuakeBotStyle& Other) const
    {
        return Aggression == Other.Aggression && Patience == Other.Patience && Range == Other.Range &&
            RocketTaste == Other.RocketTaste && Habits == Other.Habits &&
            SteeringResponse == Other.SteeringResponse && SteeringDamping == Other.SteeringDamping &&
            Composure == Other.Composure && PanicRecovery == Other.PanicRecovery;
    }

    // How far the bot leans toward pursuit, 0 at Aggression 0.5 or less, 1 at 0.8 or more.
    float Pursuit() const { return FMath::Clamp((Aggression - .5f) / .3f, 0.f, 1.f); }
    // How far the bot leans toward camping, 0 at Patience 0.5 or less, 1 at Patience 1.
    float CampBias() const { return FMath::Clamp((Patience - .5f) / .5f, 0.f, 1.f); }
    bool Pursues() const { return Pursuit() >= .5f; }
    bool Camps() const { return Patience > .25f; }
    bool HoldsVantage() const { return CampBias() >= .5f; }
    float RangeScale() const { return Scale(Range, .8f, 1.2f); }
    float RocketScale() const { return FMath::Clamp(Scale(RocketTaste, .8f, 1.25f) * Habits.RocketScale, .8f, 1.25f); }

    // From Low at 0 through exactly 1 at 0.5 to High at 1.
    static float Scale(float Knob, float Low, float High)
    {
        const float T = FMath::Clamp(Knob, 0.f, 1.f);
        return T == .5f ? 1.f : T < .5f ? FMath::Lerp(Low, 1.f, T / .5f) : FMath::Lerp(1.f, High, (T - .5f) / .5f);
    }

    // A blend that returns its ends exactly, so a preset at a knob's end
    // reproduces the old constant bit for bit.
    static float Blend(float From, float To, float T) { return T <= 0.f ? From : T >= 1.f ? To : FMath::Lerp(From, To, T); }
};

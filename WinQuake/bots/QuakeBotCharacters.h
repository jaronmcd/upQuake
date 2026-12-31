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

#include "QuakeBotStyle.h"

class FQuakeCvars;

/**
 * Each game fields its own characters with their own persistent careers.
 *
 * Quake has 16 client slots and the human, or the spectator, holds one, so a
 * match fields at most fifteen of them. The lineup, which character sits in
 * which bot slot, holds for a whole match, level changes included, and is
 * chosen again when a new match starts: the characters who have played least
 * come first. With profiles off, each game draws in roster order.
 */
class FQuakeBotCharacters
{
public:
    static constexpr int32 Quake2Start=16, ArenaStart=32, Capacity=64;
    static int32 Num() { LoadArenaCharacters(); return Count; }
    static int32 GameOf(int32 Index) { return Index<ArenaStart ? (Index<Quake2Start ? 0 : 2) : 3; }
    struct FCharacter
    {
        FString Name;
        // The seed stays with the character as its career evolves.
        FQuakeBotStyle Seed;
    };
    static const FCharacter& Get(int32 Character);
    static int32 Find(const FString& Name);
    /** The shirt and pants a character wears, as Quake's colour byte. */
    static int32 ColorsFor(int32 Character);

    struct FRecord { int32 Matches = 0, Deciseconds = 0, Frags = 0, Deaths = 0; };
    struct FRivalry { int32 Kills = 0, Deaths = 0; };
    /**
     * How a character's style moves over its career: a small (1+1) evolution
     * strategy. Play is cut into periods. A plain period plays the current
     * style and updates a running baseline of its result and of how far
     * results stray from it. Once two plain periods have set the baseline,
     * each plain period starts a trial at TrialChance: the next TrialLength
     * periods play with one knob nudged. A trial is kept only if its mean result beats the baseline
     * by the larger of TrialMargin and TrialSpreads times that spread, and
     * every kept change is pulled a little back toward the seed, so the
     * character stays recognisable. Nudges shrink with age. Knobs stay within
     * 0-1, and skill is never part of it. Values are kept in thousandths so the
     * profile's checksum is exact.
     */
    struct FEvolution
    {
        int32 Current[FQuakeBotStyle::KnobCount] = {-1, -1, -1, -1};  // -1: the seed's value
        int32 Baseline = 0;         // the current style's result, kills minus deaths a minute against the match
        int32 BaselinePeriods = 0, Periods = 0, Accepted = 0;
        int32 TrialKnob = -1, TrialDelta = 0;
        int32 TrialPeriods = 0, TrialSum = 0;  // the trial so far
        int32 Spread = 0;           // how far plain results stray from the baseline, on average
    };
    // One period's result swings too much to judge a nudge on. With no real
    // effect, four periods and 1.5 spreads keep about 3% of trials on noise
    // alone, 4% if results have heavy tails; two periods and 0.9 spreads kept
    // 14%. Tools/evolution_accept_sim.py is the simulation.
    static constexpr int32 TrialLength = 4;
    static constexpr float TrialSpreads = 1.5f;
    // A trial starts at random, not straight after each plain period. One
    // plain and four trial periods are five, exactly a fifteen-minute match,
    // so every baseline would come from a match's opening and every trial from
    // later play: a character that does better later would have its nudges
    // kept for that. In the simulation, an opening effect of one period's
    // deviation took false keeps from 3% to 8%, all to characters with weak
    // openings; at a half chance they stay at 3% with no bias, for 41 trials
    // a night instead of 50.
    static constexpr float TrialChance = .5f;
    // A result must beat the baseline by at least this much, in frags minus deaths a minute.
    static constexpr float TrialMargin = .15f;
    static constexpr float PeriodSeconds = 180.f;
    /** The style a character plays now: its evolved style, or its seed, with any trial nudge. */
    static FQuakeBotStyle StyleOf(const FCharacter& Character, const FEvolution& Evolution, bool bWithTrial = true);
    /** One period's result into the evolution, and the next period chosen. Random is the period's draw. */
    static void Step(FEvolution& Evolution, const FQuakeBotStyle& Seed, float Score, uint32 Random);

    struct FCareer
    {
        int32 Matches = 0, Deciseconds = 0, Frags = 0, Deaths = 0, Suicides = 0;
        FEvolution Evolution;
        TMap<FString, int32> Kills;         // by weapon: axe, sg, ssg, ng, sng, gl, rl, lg, tele
        TMap<FString, FRecord> Maps;
        TMap<FString, FRivalry> Opponents;  // by the opponent's name
        float Seconds() const { return Deciseconds * .1f; }
    };

    /** 0 off, 1 read profiles without saving, 2 read and save: sv_botprofiles,
     * or -QuakeBotProfiles=<0|1|2>. Automation touches disk only when given
     * both that and a -QuakeBotProfileDir of its own, so a test can never read
     * or write the player's careers. */
    struct FSettings
    {
        int32 Mode = 0;
        bool CanLoad() const { return Mode >= 1; }
        bool CanSave() const { return Mode == 2; }
        static FSettings Capture();
        static FSettings Resolve(const TCHAR* CommandLine, const FQuakeCvars& Cvars, bool bAutomation);
    };

    static FQuakeBotCharacters& Instance();

    /** The character for a bot slot (0 is the first bot), choosing one for a
     * slot that has none in this match yet. INDEX_NONE when the pool has no
     * character left for it: a lineup never borrows from outside its pool. */
    int32 CharacterFor(int32 Slot,int32 Game);
    /** A new match chooses its lineup afresh. */
    void ResetLineup(int32 Seed);
    /** A new match with this lineup, slot by slot, as a fixed schedule wants. */
    void SetLineup(TConstArrayView<int32> InLineup);
    const TArray<int32>& GetLineup() const { return Lineup; }
    /** -QuakeBotCharacterPool=<first>-<last>: the characters lineups draw from. */
    static TPair<int32, int32> GetPool();

    FCareer& Career(int32 Character);
    void Joined(int32 Character, const FString& Map);
    void Played(int32 Character, const FString& Map, float Seconds);
    void Fragged(int32 Character, const FString& Map, int32 Frags);
    void Died(int32 Character, const FString& Map);
    void Penalized(int32 Character);
    /** Credits an obituary's kill and death to the characters in play, as the roster that saw it holds them. */
    void Obituary(const FString& Line, TConstArrayView<int32> InPlay);
    /** The style this character plays now; without its trial, the style it has settled on. */
    FQuakeBotStyle StyleOf(int32 Character, bool bWithTrial = true);
    /** Styles evolve only while profiles are saved. */
    bool CanEvolve() const { return CurrentSettings().CanSave(); }
    /** The end of a period of play for this character. */
    void EndPeriod(int32 Character, float Score);
    /** Writes the careers that changed, each whole or not at all. One that
     * fails is logged and kept for the next save; a profile is a record, not a
     * reason to stop play. False if any failed. */
    bool Save();
    /** Forget a character's career, or every one with "all", on disk too. False for an unknown name. */
    bool Reset(const FString& Name);

    /** id's obituaries from client.qc, on their wording. Weapon is empty for a
     * death with no killer. False for a line that is not an obituary. */
    static bool ParseObituary(const FString& Line, FString& OutVictim, FString& OutKiller, FString& OutWeapon);

    static bool Serialize(const FString& Name, const FCareer& Career, FString& OutText);
    // The checksum a profile of that format version carries.
    static FString ChecksumOf(const FCareer& Career, int32 Version);
    static bool Deserialize(const FString& Text, const FString& Name, FCareer& OutCareer, FString& Error);
    static FString ProfileDirectory();

#if WITH_DEV_AUTOMATION_TESTS
    void SetTestSettings(TOptional<FSettings> Settings, const FString& Directory = FString(), TOptional<TPair<int32, int32>> Pool = {});
#endif

private:
    FSettings CurrentSettings() const;
    FString CurrentDirectory() const;
    TPair<int32, int32> CurrentPool() const;
    static inline int32 Count=ArenaStart;
    static void LoadArenaCharacters();
    void LoadAll();
    int32 Pick(int32 Game) const;
    void Touch(int32 Character) { Dirty.Add(Character); }

    TArray<int32> Lineup;
    FRandomStream LineupRandom;
    FCareer Careers[Capacity];
    TSet<int32> Dirty;
    bool bLoaded = false;
    int32 LoadedMode = -1;
#if WITH_DEV_AUTOMATION_TESTS
    TOptional<FSettings> TestSettings;
    FString TestDirectory;
    TOptional<TPair<int32, int32>> TestPool;
#endif
};

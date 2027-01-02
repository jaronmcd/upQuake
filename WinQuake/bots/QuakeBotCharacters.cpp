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
#include "QuakeBotCharacters.h"
#include "../sv_bots.h"
extern "C" {
#include "../gamedata.h"
}
#include "QuakeAtomicFile.h"
#include "QuakeBotRoster.h"
#include "QuakeCvars.h"
#include "CoreGlobals.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
#include "QuakeBotHabits.inl"
#include "QuakeBotLearnedStyles.inl"

    // Players who recorded the archive's NetQuake deathmatch demos from their
    // own view, in the order the plan lists them. Each seed is {Aggression,
    // Patience, Range, RocketTaste}: the player's rank among the 20 measured,
    // mapped to 0-1, on health plus armour while backing away
    // (inverted), time nearly still, lightning range and the rocket share of
    // kills. A measure the player's demos lack
    // starts at 0.5. Time nearly still doesn't separate players in the demos;
    // it is the only measure behind camping, so Patience uses it anyway.
    // After the measured habits, steering response, damping, composure and panic recovery.
    FQuakeBotCharacters::FCharacter Characters[FQuakeBotCharacters::Capacity] = {
        {TEXT("Thresh"), {.53f, .53f, .73f, .63f, ThreshHabits, .75f, .65f, .85f, .75f}},
        {TEXT("Unholy"), {.1f, .63f, .87f, 0.f, UnholyHabits, .35f, .75f, .65f, .45f}},
        {TEXT("Reload"), {.26f, .47f, .67f, .44f, ReloadHabits, .55f, .45f, .50f, .70f}},
        {TEXT("Sujoy"), {.69f, .69f, 0.f, .69f, SujoyHabits, .70f, .50f, .65f, .80f}},
        {TEXT("Romero"), {.06f, .9f, .5f, .97f, RomeroHabits, .40f, .80f, .80f, .55f}},
        {TEXT("Reptile"), {0.f, .84f, .4f, .37f, ReptileHabits, .35f, .60f, .45f, .55f}},
        {TEXT("MikeJ"), {.63f, .1f, .33f, .06f, MikeJHabits, .80f, .40f, .35f, .70f}},
        {TEXT("Zombie"), {.16f, .37f, .27f, .87f, ZombieHabits, .60f, .45f, .40f, .65f}},
        {TEXT("Danold"), {.21f, 0.f, .07f, .19f, DanoldHabits, .55f, .40f, .25f, .45f}},
        {TEXT("Tophy"), {.74f, .26f, 1.f, .81f, TophyHabits, .85f, .35f, .30f, .85f}},
        {TEXT("Hattifnatt"), {.37f, .21f, .2f, .13f, HattifnattHabits, .45f, .65f, .60f, .40f}},
        {TEXT("Honus"), {.59f, .94f, .5f, .97f, HonusHabits, .50f, .80f, .75f, .65f}},
        {TEXT("sCary"), {.79f, .74f, .47f, .56f, sCaryHabits, .70f, .55f, .70f, .55f}},
        {TEXT("Gollum"), {.47f, .59f, .53f, .5f, GollumHabits, .50f, .60f, .50f, .35f}},
        {TEXT("Rix"), {.84f, .16f, .8f, .24f, RixHabits, .85f, .45f, .40f, .75f}},
        {TEXT("Lord Vader"), {.41f, .31f, .5f, .5f, LordVaderHabits, .40f, .65f, .70f, .40f}},
        // Original Quake II handles and play styles, with the shared Q2 tactics.
        {TEXT("RailJunkie"), {.43f, .68f, .94f, .12f, {}, .66f, .72f, .75f, .60f}},
        {TEXT("FragModem"), {.78f, .21f, .28f, .75f, {}, .80f, .48f, .35f, .75f}},
        {TEXT("NullRoute"), {.38f, .72f, .64f, .35f, {}, .55f, .84f, .81f, .45f}},
        {TEXT("GibSocket"), {.85f, .15f, .18f, .82f, {}, .86f, .40f, .42f, .80f}},
        {TEXT("VoodooRush"), {.65f, .38f, .45f, .54f, {}, .77f, .62f, .63f, .66f}},
        {TEXT("LagSpiker"), {.54f, .47f, .73f, .42f, {}, .53f, .57f, .25f, .40f}},
        {TEXT("RustByte"), {.31f, .82f, .85f, .25f, {}, .42f, .79f, .70f, .48f}},
        {TEXT("QuadFiend"), {.90f, .20f, .21f, .90f, {}, .85f, .50f, .38f, .90f}},
        {TEXT("ShellShock"), {.73f, .28f, .16f, .18f, {}, .72f, .53f, .34f, .55f}},
        {TEXT("ZBuffer"), {.49f, .57f, .58f, .52f, {}, .60f, .66f, .57f, .55f}},
        {TEXT("NoCarrier"), {.34f, .75f, .75f, .32f, {}, .45f, .77f, .66f, .50f}},
        {TEXT("ScudWire"), {.66f, .35f, .68f, .95f, {}, .64f, .52f, .58f, .62f}},
        {TEXT("BitRot"), {.50f, .55f, .43f, .48f, {}, .61f, .69f, .50f, .47f}},
        {TEXT("FlakRat"), {.77f, .31f, .23f, .62f, {}, .81f, .45f, .30f, .70f}},
        {TEXT("IRQCrash"), {.62f, .48f, .36f, .68f, {}, .73f, .51f, .27f, .75f}},
        {TEXT("CinderLAN"), {.57f, .40f, .50f, .51f, {}, .70f, .65f, .62f, .58f}},
    };
    const TCHAR* const Weapons[] = {TEXT("axe"), TEXT("sg"), TEXT("ssg"), TEXT("ng"), TEXT("sng"), TEXT("gl"), TEXT("rl"), TEXT("lg"), TEXT("tele")};
    constexpr int32 FormatVersion = 3;
    constexpr int32 MostMaps = 256, MostOpponents = 64, LongestName = 64, Largest = 1000000000;
    float Fraction[FQuakeBotCharacters::Capacity] = {};

    // client.qc's ClientObituary: what comes between the victim's name and the
    // killer's, what follows the killer's, and the weapon it means.
    struct FKill { const TCHAR* Between; const TCHAR* After; const TCHAR* Weapon; };
    const FKill Kills[] = {
        {TEXT(" rides "), TEXT("'s rocket"), TEXT("rl")}, {TEXT(" was gibbed by "), TEXT("'s rocket"), TEXT("rl")},
        {TEXT(" was blown to chunks by "), TEXT("'s rocket"), TEXT("rl")}, {TEXT(" is shish-kebabed by "), TEXT("'s rocket"), TEXT("rl")},
        {TEXT(" was gibbed by "), TEXT("'s grenade"), TEXT("gl")}, {TEXT(" eats "), TEXT("'s pineapple"), TEXT("gl")},
        {TEXT(" accepts "), TEXT("'s shaft"), TEXT("lg")}, {TEXT(" accepts "), TEXT("'s discharge"), TEXT("lg")},
        {TEXT(" chewed on "), TEXT("'s boomstick"), TEXT("sg")}, {TEXT(" ate 2 loads of "), TEXT("'s buckshot"), TEXT("ssg")},
        {TEXT(" was nailed by "), TEXT(""), TEXT("ng")}, {TEXT(" was punctured by "), TEXT(""), TEXT("sng")},
        {TEXT(" was ax-murdered by "), TEXT(""), TEXT("axe")}, {TEXT(" was telefragged by "), TEXT(""), TEXT("tele")},
    };
    const TCHAR* const SelfDeaths[] = {
        TEXT(" becomes bored with life"), TEXT(" died"), TEXT(" fell to his death"), TEXT(" visits the Volcano God"),
        TEXT(" turned into hot slag"), TEXT(" burst into flames"), TEXT(" discharges into the water."), TEXT(" suicides"),
        TEXT(" can't exist on slime alone"), TEXT(" gulped a load of slime"), TEXT(" sleeps with the fishes"),
        TEXT(" sucks it down"), TEXT(" tries to put the pin back in"), TEXT(" was squished"), TEXT(" blew himself up"),
        TEXT(" was spiked"), TEXT(" was zapped"),
    };

    // These are data files in the player's installation. Read the middle
    // skill preset for personality only. Aim and reaction still follow skill.
    FString ArenaText(gamedata_t* Data,const char* Path)
    {
        int Size=0;
        char* Text=static_cast<char*>(GameData_Load(Data,Path,&Size));
        FString Result;
        if (Text && Size>0 && Size<=256*1024) Result=FString(Size,Text);
        free(Text);
        return Result;
    }

    FQuakeBotStyle ArenaStyle(const FString& Text)
    {
        FQuakeBotStyle S;
        TArray<FString> Lines;
        Text.ParseIntoArrayLines(Lines);
        bool Active=false;
        for (const FString& Line : Lines)
        {
            const TCHAR* Cursor=*Line;
            FString Key,Value;
            if (!FParse::Token(Cursor,Key,false)) continue;
            if (Key==TEXT("}")) Active=false;
            if (!FParse::Token(Cursor,Value,false)) continue;
            if (Key==TEXT("skill")) { Active=Value==TEXT("4"); continue; }
            float V;
            if (!Active || !FDefaultValueHelper::ParseFloat(Value,V) || !FMath::IsFinite(V) || V<0.f || V>1.f) continue;
            if (Key==TEXT("CHARACTERISTIC_AGGRESSION")) S.Aggression=V;
            else if (Key==TEXT("CHARACTERISTIC_CAMPER")) S.Patience=V;
            else if (Key==TEXT("CHARACTERISTIC_JUMPER")) S.Habits.HopScale=.7f+.6f*V;
            else if (Key==TEXT("CHARACTERISTIC_WEAPONJUMPING")) S.Habits.DetourScale=1.2f-.4f*V;
            else if (Key==TEXT("CHARACTERISTIC_SELFPRESERVATION")) S.Range=V;
            else if (Key==TEXT("CHARACTERISTIC_ATTACK_SKILL")) S.Composure=V;
            else if (Key==TEXT("CHARACTERISTIC_VIEW_FACTOR")) S.SteeringResponse=V;
        }
        return S;
    }

    // MurmurHash3's finalizer: every bit of the result depends on every bit of X.
    uint32 MixSeed(uint32 X)
    {
        X ^= X >> 16; X *= 0x85ebca6bu;
        X ^= X >> 13; X *= 0xc2b2ae35u;
        return X ^ (X >> 16);
    }

    bool KnownWeapon(const FString& Weapon)
    {
        for (const TCHAR* Known : Weapons) if (Weapon == Known) return true;
        return false;
    }

    // A text form with sorted keys and whole numbers only, so the checksum of
    // what was read can be compared with the checksum that was written.
    // Each format's checksum covers what that format stored.
    FString Canonical(const FQuakeBotCharacters::FCareer& Career, int32 Version = FormatVersion)
    {
        FString Text = FString::Printf(TEXT("m=%d;s=%d;f=%d;d=%d;x=%d;k:"), Career.Matches, Career.Deciseconds,
            Career.Frags, Career.Deaths, Career.Suicides);
        TArray<FString> Keys;
        Career.Kills.GetKeys(Keys); Keys.Sort();
        for (const FString& Key : Keys) Text += FString::Printf(TEXT("%s=%d,"), *Key, Career.Kills[Key]);
        Text += TEXT(";maps:");
        Career.Maps.GetKeys(Keys); Keys.Sort();
        for (const FString& Key : Keys)
        {
            const FQuakeBotCharacters::FRecord& R = Career.Maps[Key];
            Text += FString::Printf(TEXT("%s=%d/%d/%d/%d,"), *Key, R.Matches, R.Deciseconds, R.Frags, R.Deaths);
        }
        Text += TEXT(";opp:");
        Career.Opponents.GetKeys(Keys); Keys.Sort();
        for (const FString& Key : Keys)
            Text += FString::Printf(TEXT("%s=%d/%d,"), *Key, Career.Opponents[Key].Kills, Career.Opponents[Key].Deaths);
        if (Version < 2) return Text;
        const FQuakeBotCharacters::FEvolution& E = Career.Evolution;
        Text += FString::Printf(TEXT(";e:%d,%d,%d,%d/%d/%d/%d/%d/%d/%d"), E.Current[0], E.Current[1], E.Current[2], E.Current[3],
            E.Baseline, E.BaselinePeriods, E.Periods, E.Accepted, E.TrialKnob, E.TrialDelta);
        if (Version >= 3) Text += FString::Printf(TEXT("/%d/%d/%d"), E.TrialPeriods, E.TrialSum, E.Spread);
        return Text;
    }

    bool ReadCount(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, int32& Out)
    {
        double Value = 0;
        if (!Object->TryGetNumberField(Field, Value) || Value < 0 || Value > Largest || Value != FMath::FloorToDouble(Value)) return false;
        Out = static_cast<int32>(Value);
        return true;
    }

    TSharedRef<FJsonObject> Counts(const TMap<FString, int32>& Map)
    {
        TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
        TArray<FString> Keys; Map.GetKeys(Keys); Keys.Sort();
        for (const FString& Key : Keys) Object->SetNumberField(Key, Map[Key]);
        return Object;
    }
}

void FQuakeBotCharacters::LoadArenaCharacters()
{
    if (Count>ArenaStart) return;
    const char* Root=BotSV_Quake3Root();
    if (gamedata_t* Data=*Root ? GameData_Mount(GAME_QUAKE3,Root,nullptr) : nullptr)
    {
        TArray<FString> Lines;
        ArenaText(Data,"scripts/bots.txt").ParseIntoArrayLines(Lines);
        FString Name,File;
        bool InBot=false;
        for (const FString& Line : Lines)
        {
            const TCHAR* Cursor=*Line;
            FString Key;
            if (!FParse::Token(Cursor,Key,false)) continue;
            if (Key==TEXT("{")) { Name.Reset(); File.Reset(); InBot=true; continue; }
            if (!InBot) continue;
            if (Key==TEXT("name")) FParse::Token(Cursor,Name,false);
            if (Key==TEXT("aifile")) FParse::Token(Cursor,File,false);
            if (Key!=TEXT("}")) continue;
            InBot=false;
            // Names also become profile filenames and console arguments.
            if (Name.IsEmpty() || Name.Len()>15 || Name.Equals(TEXT("all"),ESearchCase::IgnoreCase) ||
                Find(Name)!=INDEX_NONE) continue;
            bool Safe=true;
            for (TCHAR C : Name)
                if (!FChar::IsAlnum(C) && C!='_') Safe=false;
            if (!Safe || File!=TEXT("bots/")+Name.ToLower()+TEXT("_c.c")) continue;
            Characters[Count++]={Name,ArenaStyle(ArenaText(Data,*(TEXT("botfiles/")+File)))};
            if (Count==Capacity) break;
        }
        GameData_Unmount(Data);
    }
    // Keep a full game playable even with absent or partial data.
    for (int I=1; Count<ArenaStart+16; ++I)
    {
        FString Name=FString::Printf(TEXT("Orbit%02d"),I);
        if (Find(Name)==INDEX_NONE) Characters[Count++]={Name,{}};
    }
    for (const auto& Learned : LearnedStyles)
    {
        const int32 Index=Find(Learned.Name); // One of Quake III's is absent without its data.
        if (Index==INDEX_NONE) continue;
        for (int32 Knob=0; Knob<FQuakeBotStyle::KnobCount; ++Knob) Characters[Index].Seed.SetKnob(Knob,Learned.Knobs[Knob]);
    }
}

const FQuakeBotCharacters::FCharacter& FQuakeBotCharacters::Get(int32 Character)
{
    return Characters[FMath::Clamp(Character, 0, Count - 1)];
}

int32 FQuakeBotCharacters::Find(const FString& Name)
{
    for (int32 Index = 0; Index < Count; ++Index) if (Name.Equals(Characters[Index].Name, ESearchCase::IgnoreCase)) return Index;
    return INDEX_NONE;
}

int32 FQuakeBotCharacters::ColorsFor(int32 Character) { return FQuakeBotRoster::ColorsFor(Character); }

FQuakeBotCharacters::FSettings FQuakeBotCharacters::FSettings::Capture()
{
    return Resolve(FCommandLine::Get(), FQuakeCvars::Get(), GIsAutomationTesting);
}

FQuakeBotCharacters::FSettings FQuakeBotCharacters::FSettings::Resolve(const TCHAR* CommandLine, const FQuakeCvars& Cvars, bool bAutomation)
{
    FSettings Out;
    // Automation never inherits a user's careers, nor writes over them, unless asked.
    if (!bAutomation) Out.Mode = FMath::Clamp(FMath::RoundToInt(Cvars.GetFloat(TEXT("sv_botprofiles"))), 0, 2);
    // The careers ask for these settings for every bot every frame, and the
    // command line seldom changes: what it says is kept until it does.
    struct FCommandLineSays { bool bRead = false; FString Line; int32 Mode = INDEX_NONE; bool bOwnDirectory = false; };
    thread_local FCommandLineSays Said;
    const TCHAR* Line = CommandLine ? CommandLine : TEXT("");
    if (!Said.bRead || FCString::Strcmp(*Said.Line, Line) != 0)
    {
        Said = FCommandLineSays(); Said.bRead = true; Said.Line = Line;
        const TCHAR* Cursor = Line;
        FString Token;
        const FString Prefix(TEXT("-QuakeBotProfiles=")), DirectoryPrefix(TEXT("-QuakeBotProfileDir="));
        while (FParse::Token(Cursor, Token, true))
            if (Token.StartsWith(Prefix, ESearchCase::IgnoreCase))
            {
                const FString Value = Token.Mid(Prefix.Len()).TrimQuotes();
                Said.Mode = Value == TEXT("2") ? 2 : Value == TEXT("1") ? 1 : 0;
            }
            else if (Token.StartsWith(DirectoryPrefix, ESearchCase::IgnoreCase))
                Said.bOwnDirectory = !Token.Mid(DirectoryPrefix.Len()).TrimQuotes().IsEmpty();
    }
    if (Said.Mode != INDEX_NONE) Out.Mode = Said.Mode;
    const bool bOwnDirectory = Said.bOwnDirectory;
    // ...and asking takes a directory of its own: the default is the player's.
    if (bAutomation && !bOwnDirectory) Out.Mode = 0;
    return Out;
}

FQuakeBotCharacters& FQuakeBotCharacters::Instance()
{
    static FQuakeBotCharacters Registry;
    return Registry;
}

FQuakeBotCharacters::FSettings FQuakeBotCharacters::CurrentSettings() const
{
#if WITH_DEV_AUTOMATION_TESTS
    if (TestSettings) return *TestSettings;
#endif
    return FSettings::Capture();
}

FString FQuakeBotCharacters::ProfileDirectory()
{
    // -QuakeBotProfileDir=<directory> keeps a run's careers apart from the
    // player's own; a relative directory is under Saved.
    FString Directory;
    if (FParse::Value(FCommandLine::Get(), TEXT("QuakeBotProfileDir="), Directory) && !Directory.IsEmpty())
        return FPaths::IsRelative(Directory) ? FPaths::ProjectSavedDir() / Directory : Directory;
    return FPaths::ProjectSavedDir() / TEXT("BotProfiles");
}

FString FQuakeBotCharacters::CurrentDirectory() const
{
#if WITH_DEV_AUTOMATION_TESTS
    if (!TestDirectory.IsEmpty()) return TestDirectory;
#endif
    return ProfileDirectory();
}

#if WITH_DEV_AUTOMATION_TESTS
void FQuakeBotCharacters::SetTestSettings(TOptional<FSettings> Settings, const FString& Directory, TOptional<TPair<int32, int32>> Pool)
{
    TestSettings = Settings; TestDirectory = Directory; TestPool = Pool;
    bLoaded = false; LoadedMode = -1; Lineup.Reset(); Dirty.Reset();
    for (int32 Index = 0; Index < Count; ++Index) { Careers[Index] = FCareer(); Fraction[Index] = 0.f; }
}
#endif

TPair<int32, int32> FQuakeBotCharacters::GetPool()
{
    // -QuakeBotCharacterPool=<first>-<last> draws only from those characters,
    // so runs sharing a profile directory never write the same profile.
    LoadArenaCharacters();
    static const TPair<int32, int32> Pool = [] {
        FString Text, First, Last;
        if (FParse::Value(FCommandLine::Get(), TEXT("QuakeBotCharacterPool="), Text) && Text.Split(TEXT("-"), &First, &Last))
        {
            const int32 Low = FMath::Clamp(FCString::Atoi(*First), 0, Count - 1), High = FMath::Clamp(FCString::Atoi(*Last), 0, Count - 1);
            return TPair<int32, int32>(FMath::Min(Low, High), FMath::Max(Low, High));
        }
        return TPair<int32, int32>(0, Count - 1);
    }();
    return Pool;
}

TPair<int32, int32> FQuakeBotCharacters::CurrentPool() const
{
#if WITH_DEV_AUTOMATION_TESTS
    if (TestPool) return *TestPool;
#endif
    return GetPool();
}

void FQuakeBotCharacters::LoadAll()
{
    LoadArenaCharacters();
    const FSettings Settings = CurrentSettings();
    if (bLoaded && LoadedMode == Settings.Mode) return;
    bLoaded = true; LoadedMode = Settings.Mode;
    if (!Settings.CanLoad()) return;
    const FString Directory = CurrentDirectory();
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FString Path = Directory / FString(Characters[Index].Name) + TEXT(".json");
        FString Text, Error;
        if (!FPaths::FileExists(Path)) continue;
        FCareer Loaded;
        if (FFileHelper::LoadFileToString(Text, *Path) && Deserialize(Text, Characters[Index].Name, Loaded, Error))
        { Careers[Index] = MoveTemp(Loaded); continue; }
        // Kept aside rather than overwritten by the next save.
        UE_LOG(LogTemp, Warning, TEXT("Bot profile %s was not loaded (%s); kept as %s.bad"), *Path, *Error, *Path);
        if (Settings.CanSave()) IFileManager::Get().Move(*(Path + TEXT(".bad")), *Path, true);
    }
}

int32 FQuakeBotCharacters::Pick(int32 Game) const
{
    const bool bRotate = CurrentSettings().CanLoad();
    const TPair<int32, int32> Pool = CurrentPool();
    // A named lineup is a preference within each game, in list order.
    FString Names;
    if (FParse::Value(FCommandLine::Get(), TEXT("QuakeBotCharacters="), Names, false))
    {
        TArray<FString> List;
        Names.ParseIntoArray(List, TEXT(","));
        for (const FString& Name : List)
        {
            const int32 Index=Find(Name.TrimStartAndEnd());
            if (Index>=Pool.Key && Index<=Pool.Value && GameOf(Index)==Game && !Lineup.Contains(Index)) return Index;
        }
    }
    // In a mixed match draw uniformly among those with the fewest matches.
    // Profiles off still gives the fixed order used by training and tests.
    const bool bMix = FString(BotSV_CvarString("sv_botgameplay")).Equals(TEXT("mixed"), ESearchCase::IgnoreCase);
    int32 Best = INDEX_NONE, Ties = 1;
    for (int32 Index = 0; Index < Count; ++Index)
    {
        if (GameOf(Index)!=Game || Lineup.Contains(Index) || Index < Pool.Key || Index > Pool.Value) continue;
        if (Best == INDEX_NONE) { Best = Index; if (!bRotate) break; continue; }
        const FCareer& A = Careers[Index]; const FCareer& B = Careers[Best];
        if (A.Matches < B.Matches) { Best = Index; Ties = 1; }
        else if (A.Matches == B.Matches && (bMix ? LineupRandom.RandHelper(++Ties) == 0 : A.Deciseconds < B.Deciseconds))
            Best = Index;
    }
    return Best;
}

int32 FQuakeBotCharacters::CharacterFor(int32 Slot,int32 Game)
{
    LoadAll();
    if (Slot < 0 || Slot > Lineup.Num()) return INDEX_NONE;
    // A map change can also change the slot's rules. Keep earlier matching
    // slots and rebuild the suffix in order from the appropriate rosters.
    if (Lineup.IsValidIndex(Slot) && GameOf(Lineup[Slot])!=Game) Lineup.SetNum(Slot);
    if (Slot==Lineup.Num())
    {
        const int32 Next=Pick(Game);
        if (Next==INDEX_NONE) return INDEX_NONE;
        Lineup.Add(Next);
    }
    return Lineup[Slot];
}

void FQuakeBotCharacters::ResetLineup(int32 Seed)
{
    Lineup.Reset();
    LineupRandom.Initialize(Seed);
}

void FQuakeBotCharacters::SetLineup(TConstArrayView<int32> InLineup)
{
    Lineup.Reset();
    for (const int32 Character : InLineup)
        if (Character >= 0 && Character < Count && !Lineup.Contains(Character)) Lineup.Add(Character);
}

FQuakeBotCharacters::FCareer& FQuakeBotCharacters::Career(int32 Character)
{
    LoadAll();
    return Careers[FMath::Clamp(Character, 0, Count - 1)];
}

void FQuakeBotCharacters::Joined(int32 Character, const FString& Map)
{
    FCareer& C = Career(Character);
    if (!C.Maps.Contains(Map) && C.Maps.Num() >= MostMaps) return;
    ++C.Matches; ++C.Maps.FindOrAdd(Map).Matches; Touch(Character);
}

void FQuakeBotCharacters::Played(int32 Character, const FString& Map, float Seconds)
{
    if (!FMath::IsFinite(Seconds) || Seconds <= 0.f || Character < 0 || Character >= Count) return;
    FCareer& C = Career(Character);
    float& Carry = Fraction[Character];
    Carry += Seconds * 10.f;
    const int32 Whole = FMath::FloorToInt(Carry);
    if (Whole <= 0) return;
    Carry -= Whole;
    C.Deciseconds = FMath::Min(Largest, C.Deciseconds + Whole);
    if (FRecord* Record = C.Maps.Find(Map)) Record->Deciseconds = FMath::Min(Largest, Record->Deciseconds + Whole);
    Touch(Character);
}

void FQuakeBotCharacters::Fragged(int32 Character, const FString& Map, int32 Frags)
{
    if (Frags <= 0) return;
    FCareer& C = Career(Character);
    C.Frags += Frags;
    if (FRecord* Record = C.Maps.Find(Map)) Record->Frags += Frags;
    Touch(Character);
}

void FQuakeBotCharacters::Died(int32 Character, const FString& Map)
{
    FCareer& C = Career(Character);
    ++C.Deaths;
    if (FRecord* Record = C.Maps.Find(Map)) ++Record->Deaths;
    Touch(Character);
}

void FQuakeBotCharacters::Penalized(int32 Character) { ++Career(Character).Suicides; Touch(Character); }

FQuakeBotStyle FQuakeBotCharacters::StyleOf(const FCharacter& Character, const FEvolution& E, bool bWithTrial)
{
    FQuakeBotStyle Style = Character.Seed;
    for (int32 Index = 0; Index < FQuakeBotStyle::KnobCount; ++Index)
        if (E.Current[Index] >= 0) Style.SetKnob(Index, E.Current[Index] / 1000.f);
    if (bWithTrial && E.TrialKnob >= 0 && E.TrialKnob < FQuakeBotStyle::KnobCount)
        Style.SetKnob(E.TrialKnob, Style.GetKnob(E.TrialKnob) + E.TrialDelta / 1000.f);
    return Style;
}

void FQuakeBotCharacters::Step(FEvolution& E, const FQuakeBotStyle& Seed, float Score, uint32 Random)
{
    if (!FMath::IsFinite(Score)) return;
    Score = FMath::Clamp(Score, -100.f, 100.f);
    float Knobs[FQuakeBotStyle::KnobCount];
    for (int32 Index = 0; Index < FQuakeBotStyle::KnobCount; ++Index)
        Knobs[Index] = E.Current[Index] >= 0 ? E.Current[Index] / 1000.f : Seed.GetKnob(Index);
    float Baseline = E.Baseline / 1000.f;
    const auto Remember = [&](float Result) { Baseline = E.BaselinePeriods == 0 ? Result : FMath::Lerp(Baseline, Result, .25f); };
    float Spread = E.Spread / 1000.f;
    if (E.TrialKnob >= 0 && E.TrialKnob < FQuakeBotStyle::KnobCount)
    {
        E.TrialSum += FMath::RoundToInt(Score * 1000.f);
        ++E.TrialPeriods;
        if (E.TrialPeriods < TrialLength) { ++E.Periods; return; }
        // Kept only against an established baseline, by more than the
        // margin and more than this character's results usually stray.
        const float Mean = E.TrialSum / 1000.f / E.TrialPeriods;
        if (E.BaselinePeriods >= 2 && Mean > Baseline + FMath::Max(TrialMargin, TrialSpreads * Spread))
        {
            Knobs[E.TrialKnob] = FMath::Clamp(Knobs[E.TrialKnob] + E.TrialDelta / 1000.f, 0.f, 1.f);
            for (int32 Index = 0; Index < FQuakeBotStyle::KnobCount; ++Index)
                Knobs[Index] = FMath::Lerp(Knobs[Index], Seed.GetKnob(Index), .05f);
            Remember(Mean);
            ++E.Accepted;
        }
        E.TrialKnob = -1; E.TrialDelta = 0; E.TrialPeriods = 0; E.TrialSum = 0;
    }
    else
    {
        if (E.BaselinePeriods >= 1)
        {
            const float Stray = FMath::Abs(Score - Baseline);
            Spread = E.BaselinePeriods == 1 ? Stray : FMath::Lerp(Spread, Stray, .25f);
        }
        Remember(Score);
        ++E.BaselinePeriods;
        // Once a trial could be kept, the next period may start one, at
        // random so trials never keep step with matches. It nudges one knob,
        // by less as the character ages. FRandomStream's first draw is a
        // linear function of its seed, and the callers' seeds step evenly, so
        // the draw would follow a pattern: unmixed, the half chance fired 18%
        // of the time. The seed is hashed first.
        FRandomStream Draw(static_cast<int32>(MixSeed(Random) & 0x7fffffff));
        if (E.BaselinePeriods >= 2 && Draw.FRand() < TrialChance)
        {
            const int32 Knob = Draw.RandRange(0, FQuakeBotStyle::KnobCount - 1);
            const float Size = FMath::Max(.04f, .2f / FMath::Sqrt(1.f + E.Periods / 8.f));
            float Delta = Draw.FRand() < .5f ? -Size : Size;
            if (Knobs[Knob] + Delta > 1.f || Knobs[Knob] + Delta < 0.f) Delta = -Delta;
            E.TrialKnob = Knob; E.TrialDelta = FMath::RoundToInt(Delta * 1000.f);
        }
    }
    ++E.Periods;
    for (int32 Index = 0; Index < FQuakeBotStyle::KnobCount; ++Index) E.Current[Index] = FMath::RoundToInt(Knobs[Index] * 1000.f);
    E.Baseline = FMath::RoundToInt(Baseline * 1000.f);
    E.Spread = FMath::RoundToInt(Spread * 1000.f);
}

FQuakeBotStyle FQuakeBotCharacters::StyleOf(int32 Character, bool bWithTrial)
{
    return StyleOf(Get(Character), Career(Character).Evolution, bWithTrial);
}

void FQuakeBotCharacters::EndPeriod(int32 Character, float Score)
{
    if (Character < 0 || Character >= Count || !CanEvolve()) return;
    FEvolution& E = Career(Character).Evolution;
    Step(E, Get(Character).Seed, Score, static_cast<uint32>(Character * 7919 + E.Periods * 104729 + 1));
    Touch(Character);
}

bool FQuakeBotCharacters::ParseObituary(const FString& InLine, FString& OutVictim, FString& OutKiller, FString& OutWeapon)
{
    const FString Line = InLine.TrimStartAndEnd();
    OutVictim.Reset(); OutKiller.Reset(); OutWeapon.Reset();
    for (const FKill& Kill : Kills)
    {
        // EndsWith refuses an empty suffix, and some obituaries end with the killer's name.
        if (*Kill.After && !Line.EndsWith(Kill.After, ESearchCase::CaseSensitive)) continue;
        const int32 At = Line.Find(Kill.Between, ESearchCase::CaseSensitive);
        if (At <= 0) continue;
        const int32 Start = At + FCString::Strlen(Kill.Between), End = Line.Len() - FCString::Strlen(Kill.After);
        if (End <= Start) continue;
        OutVictim = Line.Left(At); OutKiller = Line.Mid(Start, End - Start); OutWeapon = Kill.Weapon;
        return true;
    }
    for (const TCHAR* Death : SelfDeaths)
        if (Line.EndsWith(Death, ESearchCase::CaseSensitive) && Line.Len() > FCString::Strlen(Death))
        { OutVictim = Line.LeftChop(FCString::Strlen(Death)); return true; }
    return false;
}

void FQuakeBotCharacters::Obituary(const FString& Line, TConstArrayView<int32> InPlay)
{
    FString Victim, Killer, Weapon;
    if (!ParseObituary(Line, Victim, Killer, Weapon) || Killer.IsEmpty() || Killer == Victim) return;
    if (const int32 Character = Find(Killer); Character != INDEX_NONE && InPlay.Contains(Character))
    {
        FCareer& C = Career(Character);
        ++C.Kills.FindOrAdd(Weapon);
        if (C.Opponents.Contains(Victim) || C.Opponents.Num() < MostOpponents) ++C.Opponents.FindOrAdd(Victim).Kills;
        Touch(Character);
    }
    if (const int32 Character = Find(Victim); Character != INDEX_NONE && InPlay.Contains(Character))
    {
        FCareer& C = Career(Character);
        if (C.Opponents.Contains(Killer) || C.Opponents.Num() < MostOpponents) ++C.Opponents.FindOrAdd(Killer).Deaths;
        Touch(Character);
    }
}

FString FQuakeBotCharacters::ChecksumOf(const FCareer& Career, int32 Version)
{
    return FString::Printf(TEXT("%08x"), FCrc::StrCrc32(*Canonical(Career, Version)));
}

bool FQuakeBotCharacters::Serialize(const FString& Name, const FCareer& Career, FString& OutText)
{
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("format"), TEXT("quake-bot-profile"));
    Root->SetNumberField(TEXT("version"), FormatVersion);
    Root->SetStringField(TEXT("name"), Name);
    TSharedRef<FJsonObject> C = MakeShared<FJsonObject>();
    C->SetNumberField(TEXT("matches"), Career.Matches);
    C->SetNumberField(TEXT("deciseconds"), Career.Deciseconds);
    C->SetNumberField(TEXT("frags"), Career.Frags);
    C->SetNumberField(TEXT("deaths"), Career.Deaths);
    C->SetNumberField(TEXT("suicides"), Career.Suicides);
    C->SetObjectField(TEXT("kills"), Counts(Career.Kills));
    TSharedRef<FJsonObject> Maps = MakeShared<FJsonObject>();
    TArray<FString> Keys; Career.Maps.GetKeys(Keys); Keys.Sort();
    for (const FString& Key : Keys)
    {
        const FRecord& R = Career.Maps[Key];
        TSharedRef<FJsonObject> M = MakeShared<FJsonObject>();
        M->SetNumberField(TEXT("matches"), R.Matches); M->SetNumberField(TEXT("deciseconds"), R.Deciseconds);
        M->SetNumberField(TEXT("frags"), R.Frags); M->SetNumberField(TEXT("deaths"), R.Deaths);
        Maps->SetObjectField(Key, M);
    }
    C->SetObjectField(TEXT("maps"), Maps);
    TSharedRef<FJsonObject> Opponents = MakeShared<FJsonObject>();
    Career.Opponents.GetKeys(Keys); Keys.Sort();
    for (const FString& Key : Keys)
    {
        TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
        O->SetNumberField(TEXT("kills"), Career.Opponents[Key].Kills); O->SetNumberField(TEXT("deaths"), Career.Opponents[Key].Deaths);
        Opponents->SetObjectField(Key, O);
    }
    C->SetObjectField(TEXT("opponents"), Opponents);
    {
        const FEvolution& E = Career.Evolution;
        TSharedRef<FJsonObject> Evo = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Knobs;
        for (const int32 Knob : E.Current) Knobs.Add(MakeShared<FJsonValueNumber>(Knob));
        Evo->SetArrayField(TEXT("style"), Knobs);
        Evo->SetNumberField(TEXT("baseline"), E.Baseline); Evo->SetNumberField(TEXT("baselinePeriods"), E.BaselinePeriods);
        Evo->SetNumberField(TEXT("periods"), E.Periods); Evo->SetNumberField(TEXT("accepted"), E.Accepted);
        Evo->SetNumberField(TEXT("trialKnob"), E.TrialKnob); Evo->SetNumberField(TEXT("trialDelta"), E.TrialDelta);
        Evo->SetNumberField(TEXT("trialPeriods"), E.TrialPeriods); Evo->SetNumberField(TEXT("trialSum"), E.TrialSum);
        Evo->SetNumberField(TEXT("spread"), E.Spread);
        C->SetObjectField(TEXT("evolution"), Evo);
    }
    Root->SetObjectField(TEXT("career"), C);
    Root->SetStringField(TEXT("checksum"), FString::Printf(TEXT("%08x"), FCrc::StrCrc32(*Canonical(Career))));
    OutText.Reset();
    TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutText);
    return FJsonSerializer::Serialize(Root, Writer);
}

bool FQuakeBotCharacters::Deserialize(const FString& Text, const FString& Name, FCareer& Out, FString& Error)
{
    Out = FCareer();
    TSharedPtr<FJsonObject> Root;
    TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
    FString Format, Stored, Checksum;
    double Version = 0;
    const TSharedPtr<FJsonObject>* CareerObject = nullptr;
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) { Error = TEXT("not JSON"); return false; }
    if (!Root->TryGetStringField(TEXT("format"), Format) || !Format.EndsWith(TEXT("quake-bot-profile")) ||
        !Root->TryGetNumberField(TEXT("version"), Version) || (Version != 1 && Version != 2 && Version != FormatVersion))
    { Error = TEXT("not a version 1, 2 or 3 bot profile"); return false; }
    if (!Root->TryGetStringField(TEXT("name"), Stored) || Stored != Name) { Error = TEXT("profile of another character"); return false; }
    if (!Root->TryGetObjectField(TEXT("career"), CareerObject) || !Root->TryGetStringField(TEXT("checksum"), Checksum))
    { Error = TEXT("no career"); return false; }
    const TSharedPtr<FJsonObject>& C = *CareerObject;
    FCareer Career;
    if (!ReadCount(C, TEXT("matches"), Career.Matches) || !ReadCount(C, TEXT("deciseconds"), Career.Deciseconds) ||
        !ReadCount(C, TEXT("frags"), Career.Frags) || !ReadCount(C, TEXT("deaths"), Career.Deaths) || !ReadCount(C, TEXT("suicides"), Career.Suicides))
    { Error = TEXT("a career total is missing or out of range"); return false; }
    const TSharedPtr<FJsonObject>* Section = nullptr;
    if (!C->TryGetObjectField(TEXT("kills"), Section)) { Error = TEXT("no kills"); return false; }
    for (const auto& Pair : (*Section)->Values)
    {
        const FString Key(Pair.Key);
        int32 Value = 0;
        if (!KnownWeapon(Key) || !ReadCount(*Section, *Key, Value)) { Error = TEXT("unknown weapon or bad count"); return false; }
        Career.Kills.Add(Key, Value);
    }
    if (!C->TryGetObjectField(TEXT("maps"), Section) || (*Section)->Values.Num() > MostMaps) { Error = TEXT("bad maps"); return false; }
    for (const auto& Pair : (*Section)->Values)
    {
        const FString Key(Pair.Key);
        const TSharedPtr<FJsonObject>* Map = nullptr;
        FRecord R;
        if (Key.IsEmpty() || Key.Len() > LongestName || !(*Section)->TryGetObjectField(Key, Map) ||
            !ReadCount(*Map, TEXT("matches"), R.Matches) || !ReadCount(*Map, TEXT("deciseconds"), R.Deciseconds) ||
            !ReadCount(*Map, TEXT("frags"), R.Frags) || !ReadCount(*Map, TEXT("deaths"), R.Deaths)) { Error = TEXT("bad map record"); return false; }
        Career.Maps.Add(Key, R);
    }
    if (!C->TryGetObjectField(TEXT("opponents"), Section) || (*Section)->Values.Num() > MostOpponents) { Error = TEXT("bad opponents"); return false; }
    for (const auto& Pair : (*Section)->Values)
    {
        const FString Key(Pair.Key);
        const TSharedPtr<FJsonObject>* Opponent = nullptr;
        FRivalry R;
        if (Key.IsEmpty() || Key.Len() > LongestName || !(*Section)->TryGetObjectField(Key, Opponent) ||
            !ReadCount(*Opponent, TEXT("kills"), R.Kills) || !ReadCount(*Opponent, TEXT("deaths"), R.Deaths)) { Error = TEXT("bad opponent record"); return false; }
        Career.Opponents.Add(Key, R);
    }
    // Version 1 profiles came before evolution, version 2 before trials of
    // several periods; each checksum covers only what its version stored.
    const TSharedPtr<FJsonObject>* Evo = nullptr;
    const int32 FileVersion = static_cast<int32>(Version);
    if (FileVersion >= 2)
    {
        const TArray<TSharedPtr<FJsonValue>>* Knobs = nullptr;
        FEvolution& E = Career.Evolution;
        double Number = 0;
        const auto Signed = [&](const TCHAR* Field, int32& Out, int32 Low, int32 High) {
            if (!(*Evo)->TryGetNumberField(Field, Number) || Number < Low || Number > High || Number != FMath::FloorToDouble(Number)) return false;
            Out = static_cast<int32>(Number); return true;
        };
        if (!C->TryGetObjectField(TEXT("evolution"), Evo) || !(*Evo)->TryGetArrayField(TEXT("style"), Knobs) ||
            Knobs->Num() != FQuakeBotStyle::KnobCount) { Error = TEXT("no evolution"); return false; }
        for (int32 Index = 0; Index < FQuakeBotStyle::KnobCount; ++Index)
        {
            Number = (*Knobs)[Index].IsValid() ? (*Knobs)[Index]->AsNumber() : -2;
            if (Number < -1 || Number > 1000 || Number != FMath::FloorToDouble(Number)) { Error = TEXT("bad evolved style"); return false; }
            E.Current[Index] = static_cast<int32>(Number);
        }
        if (!Signed(TEXT("baseline"), E.Baseline, -100000, 100000) || !Signed(TEXT("baselinePeriods"), E.BaselinePeriods, 0, Largest) ||
            !Signed(TEXT("periods"), E.Periods, 0, Largest) || !Signed(TEXT("accepted"), E.Accepted, 0, Largest) ||
            !Signed(TEXT("trialKnob"), E.TrialKnob, -1, FQuakeBotStyle::KnobCount - 1) || !Signed(TEXT("trialDelta"), E.TrialDelta, -1000, 1000))
        { Error = TEXT("bad evolution record"); return false; }
        if (FileVersion >= 3 && (!Signed(TEXT("trialPeriods"), E.TrialPeriods, 0, TrialLength) ||
            !Signed(TEXT("trialSum"), E.TrialSum, -1000000, 1000000) || !Signed(TEXT("spread"), E.Spread, 0, 100000)))
        { Error = TEXT("bad trial record"); return false; }
    }
    if (Checksum != FString::Printf(TEXT("%08x"), FCrc::StrCrc32(*Canonical(Career, FileVersion)))) { Error = TEXT("checksum mismatch"); return false; }
    Out = MoveTemp(Career);
    return true;
}

bool FQuakeBotCharacters::Save()
{
    const FSettings Settings = CurrentSettings();
    if (!Settings.CanSave()) { Dirty.Reset(); return true; }
    const FString Directory = CurrentDirectory();
    TSet<int32> Failed;
    for (const int32 Index : Dirty)
    {
        FString Text, Error;
        const FString Path = Directory / FString(Characters[Index].Name) + TEXT(".json");
        if (!Serialize(Characters[Index].Name, Careers[Index], Text)) Error = TEXT("it did not serialize");
        else if (QuakeAtomicFile::WriteText(Path, Text, Error)) continue;
        UE_LOG(LogTemp, Warning, TEXT("Bot profile %s was not saved (%s); the next save tries again"), *Path, *Error);
        Failed.Add(Index);
    }
    Dirty = MoveTemp(Failed);
    return Dirty.IsEmpty();
}

bool FQuakeBotCharacters::Reset(const FString& Name)
{
    LoadArenaCharacters();
    TArray<int32> Targets;
    if (Name.Equals(TEXT("all"), ESearchCase::IgnoreCase)) for (int32 Index = 0; Index < Count; ++Index) Targets.Add(Index);
    else if (const int32 Index = Find(Name); Index != INDEX_NONE) Targets.Add(Index);
    else return false;
    LoadAll();
    const FString Directory = CurrentDirectory();
    // Read-only profiles are forgotten for this session but stay on disk.
    const bool bOnDisk = CurrentSettings().CanSave();
    for (const int32 Index : Targets)
    {
        Careers[Index] = FCareer(); Fraction[Index] = 0.f; Dirty.Remove(Index);
        if (bOnDisk) IFileManager::Get().Delete(*(Directory / FString(Characters[Index].Name) + TEXT(".json")), false, false, true);
    }
    return true;
}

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
#include "QuakeBotMatch.h"
#include <string_view>

namespace
{
    bool TakeEntityToken(std::string_view& Input, std::string_view& Token)
    {
        constexpr char Separators[] = "{}()':";
        for (;;)
        {
            while (!Input.empty() && static_cast<unsigned char>(Input.front()) <= ' ')
                Input.remove_prefix(1);
            if (!Input.starts_with("//")) break;
            Input.remove_prefix(std::min(Input.find('\n'), Input.size()));
        }

        size_t Length = Input.empty() ? 0 : 1;
        if (Input.starts_with('"'))
        {
            const size_t End = Input.find('"', 1);
            if (End == std::string_view::npos) return false;
            Length = End + 1;
        }
        else if (!Input.empty() && !std::strchr(Separators, Input.front()))
        {
            while (Length < Input.size() && static_cast<unsigned char>(Input[Length]) > ' '
                && !std::strchr(Separators, Input[Length]))
                ++Length;
        }

        Token = Input.substr(0, Length);
        Input.remove_prefix(Length);
        return true;
    }

    std::string_view EntityTokenText(std::string_view Token)
    {
        return Token.starts_with('"') ? Token.substr(1, Token.size() - 2) : Token;
    }
}

bool FQuakeBotMatch::HasDeathmatchStart(const FString& Entities)
{
    std::string_view Input(*Entities), Key, Value;
    bool bHasStart = false;
    while (TakeEntityToken(Input, Key))
    {
        if (Key.empty()) return bHasStart;
        if (Key != "{") return false;

        bool bDeathmatchClass = false;
        for (;;)
        {
            if (!TakeEntityToken(Input, Key) || Key.empty()) return false;
            if (Key == "}") break;
            if (Key == "{" || !TakeEntityToken(Input, Value) || Value.empty() || Value == "{") return false;
            Key = EntityTokenText(Key);
            Value = EntityTokenText(Value);
            // Match the limits and key trimming in COM_Parse and ED_ParseEdict.
            if (Key.size() >= 256 || Value.size() >= 1024 || Key.starts_with('}') || Value.starts_with('}')) return false;
            while (Key.ends_with(' ')) Key.remove_suffix(1);
            if (Key == "classname") bDeathmatchClass = Value == "info_player_deathmatch";
        }
        bHasStart |= bDeathmatchClass;
    }
    return false;
}

FString FQuakeBotMatch::PickMap(const TArray<FString>& Maps, const FString& Choice, const FString& Current, TFunctionRef<bool(const FString&)> HasStart, FRandomStream& Random)
{
    TArray<FString> Candidates;
    for (const FString& Map : Maps)
    {
        if (Map.Equals(Choice, ESearchCase::IgnoreCase)) { Candidates = {Map}; break; }
        // StartsWith is false for an empty string, so an empty choice takes every map here.
        if (Choice.IsEmpty() || Map.StartsWith(Choice, ESearchCase::IgnoreCase)) Candidates.Add(Map);
    }
    for (int32 I = Candidates.Num() - 1; I > 0; --I) Candidates.Swap(I, Random.RandRange(0, I));
    // Last of all, if it's there.
    const int32 Now = Candidates.IndexOfByPredicate([&Current](const FString& Map) { return Map.Equals(Current, ESearchCase::IgnoreCase); });
    if (Now != INDEX_NONE) Candidates.Swap(Now, Candidates.Num() - 1);
    for (const FString& Map : Candidates)
        if (HasStart(Map)) return Map;
    return FString();
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQuakeBotMatchTest, "Quake.Client.BotMatch", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FQuakeBotMatchTest::RunTest(const FString& Parameters)
{
    TestTrue(TEXT("a deathmatch start is one"), FQuakeBotMatch::HasDeathmatchStart(TEXT("{\n\"classname\" \"info_player_deathmatch\"\n}")));
    TestFalse(TEXT("a single player's isn't"), FQuakeBotMatch::HasDeathmatchStart(TEXT("{\n\"classname\" \"info_player_start\"\n}")));
    TestTrue(TEXT("comments and braces in values keep entity boundaries"),
        FQuakeBotMatch::HasDeathmatchStart(TEXT("{ \"classname\" \"worldspawn\" \"message\" \"{map}\" }\n// start\n{ \"classname \" info_player_deathmatch }")));
    TestFalse(TEXT("a mention in a comment or an unrelated value is not a spawn"),
        FQuakeBotMatch::HasDeathmatchStart(TEXT("// { classname info_player_deathmatch }\n{ \"message\" \"info_player_deathmatch\" }")));
    TestFalse(TEXT("a different classname is not a spawn"),
        FQuakeBotMatch::HasDeathmatchStart(TEXT("{ classname info_player_deathmatch_extra }")));
    TestFalse(TEXT("an overwritten classname is not a spawn"),
        FQuakeBotMatch::HasDeathmatchStart(TEXT("{ classname info_player_deathmatch classname info_player_start }")));
    TestFalse(TEXT("an incomplete entity makes the map unusable"),
        FQuakeBotMatch::HasDeathmatchStart(TEXT("{ classname info_player_deathmatch } { \"message\" \"unfinished")));
    const TArray<FString> Maps = {TEXT("dm1"), TEXT("dm2"), TEXT("dm3"), TEXT("e1m1"), TEXT("e1m2"), TEXT("start")};
    const auto Any = [](const FString&) { return true; };
    FRandomStream Random(1);
    TSet<FString> Seen;
    for (int32 I = 0; I < 200; ++I)
    {
        const FString Map = FQuakeBotMatch::PickMap(Maps, FString(), TEXT("dm2"), Any, Random);
        TestNotEqual(TEXT("it isn't the level you're on"), Map, FString(TEXT("dm2")));
        Seen.Add(Map);
    }
    TestEqual(TEXT("and it's any of the others"), Seen.Num(), Maps.Num() - 1);
    Seen.Reset();
    for (int32 I = 0; I < 100; ++I) Seen.Add(FQuakeBotMatch::PickMap(Maps, TEXT("DM"), FString(), Any, Random));
    TestEqual(TEXT("the start of a name narrows it down, in any case"), Seen.Num(), 3);
    TestFalse(TEXT("to those"), Seen.Contains(TEXT("e1m1")));
    TestEqual(TEXT("all of a name is that level"), FQuakeBotMatch::PickMap(Maps, TEXT("e1m1"), FString(), Any, Random), FString(TEXT("e1m1")));
    const TArray<FString> Overlapping = {TEXT("dm3"), TEXT("dm3extra")};
    TestTrue(TEXT("an exact selected map without a deathmatch spawn never falls back to a longer name"),
        FQuakeBotMatch::PickMap(Overlapping, TEXT("dm3"), FString(), [](const FString& Map) { return Map == TEXT("dm3extra"); }, Random).IsEmpty());
    TestEqual(TEXT("even the one you're on, if it's all there is"), FQuakeBotMatch::PickMap(Maps, TEXT("e1m1"), TEXT("e1m1"), Any, Random), FString(TEXT("e1m1")));
    TestEqual(TEXT("a level with nowhere to start won't do"), FQuakeBotMatch::PickMap(Maps, FString(), FString(), [](const FString& Map) { return Map == TEXT("start"); }, Random), FString(TEXT("start")));
    TestTrue(TEXT("nor will nothing"), FQuakeBotMatch::PickMap(Maps, TEXT("nope"), FString(), Any, Random).IsEmpty());
    TestTrue(TEXT("or no level with one"), FQuakeBotMatch::PickMap(Maps, FString(), FString(), [](const FString&) { return false; }, Random).IsEmpty());
    return true;
}
#endif

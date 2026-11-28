// QUEST_TURNIN_PRIO_20261027 / QUEST_TURNIN_DIAG_20261027 / QUEST_TURNIN_RETRIP_20261027:
// standalone tests for the pure rules. Relevances are the RpgStrategy.cpp
// values (unchanged); entries/ids below are TEST DATA only (Hazu 3091/3059,
// Ignac 363/1569 from the live db); the production code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestTurnInPrioTest.cpp
#include "playerbot/TurnInReliable.h"
#include "playerbot/QuestTravelRecovery.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

struct Cand { const char* name; float relevance; };
// RpgStrategy.cpp relevances (not edited by this change).
static const std::vector<Cand> kVendorNpc = {
    {"rpg end quest", 1.090f}, {"rpg start quest", 1.080f}, {"rpg sell", 1.100f}, {"rpg ah sell", 1.110f},
    {"rpg discover", 1.110f}, {"rpg repair", 1.095f}, {"rpg train", 1.080f}, {"rpg buy", 1.030f},
    {"rpg home bind", 1.060f}, {"rpg get mail", 1.070f}, {"rpg queue bg", 1.085f}, {"rpg stay", 1.001f},
    {"rpg cancel", 1.001f}, {"rpg emote", 1.001f}, {"rpg heal", 1.025f}};

// Engine: highest relevance * multiplier wins. roll: the urand(0,2) of the
// native multiplier (0 -> 1.0, 1 -> 0.9, 2 -> 0.8), questRoll for the quest actions.
static std::string Winner(bool prio, std::string const& next, int otherRoll, int questRoll, bool organicEndQuestFixed)
{
    float best = -1.f; std::string win;
    for (auto const& c : kVendorNpc)
    {
        std::string const name = c.name;
        bool const quest = organic_turnin::IsQuestRpgAction(name);
        int const roll = quest ? questRoll : otherRoll;
        float native;
        if (!next.empty() && name != next) native = 0.1f;
        else if (next.empty() && name == "rpg cancel") native = 0.1f;
        else if (next.empty() && name == "rpg end quest" && organicEndQuestFixed) native = 1.0f;
        else native = 1.0f - 0.1f * roll;
        bool const named = !next.empty() && name == next;
        float const base = next.empty() ? 1.0f : 0.1f;
        float const m = organic_turnin::QuestPrioMultiplier(prio, quest, named, base, native);
        float const r = c.relevance * m;
        if (r > best) { best = r; win = name; }
    }
    return win;
}

int main()
{
    using namespace organic_turnin;

    // ---- PRIO: names
    CHECK(IsQuestRpgAction("rpg end quest"));
    CHECK(IsQuestRpgAction("rpg start quest"));
    CHECK(!IsQuestRpgAction("rpg sell"));
    CHECK(!IsQuestRpgAction("rpg repair"));
    CHECK(!IsQuestRpgAction("talk to quest giver"));

    // ---- PRIO: own quest target match (signed entries, game objects < 0)
    CHECK(IsOwnQuestRpgTarget(3059, 3059, true, true));
    CHECK(IsOwnQuestRpgTarget(-1234, -1234, true, true));
    CHECK(!IsOwnQuestRpgTarget(3059, -3059, true, true));    // creature vs game object
    CHECK(!IsOwnQuestRpgTarget(3059, 3060, true, true));     // other npc
    CHECK(!IsOwnQuestRpgTarget(3059, 3059, false, true));    // trip is not a giver/taker trip
    CHECK(!IsOwnQuestRpgTarget(3059, 3059, true, false));    // trip not TRAVEL/WORK
    CHECK(!IsOwnQuestRpgTarget(0, 0, true, true));

    // ---- PRIO: multiplier
    CHECK(QuestPrioMultiplier(false, true, false, 1.0f, 0.8f) == 0.8f);   // off: native (RNDBOT path)
    CHECK(QuestPrioMultiplier(false, false, false, 1.0f, 0.9f) == 0.9f);
    CHECK(QuestPrioMultiplier(true, true, false, 1.0f, 0.8f) == 1.0f);    // quest: no random penalty
    CHECK(QuestPrioMultiplier(true, true, false, 0.1f, 0.1f) == 0.1f);
    CHECK(QuestPrioMultiplier(true, false, false, 1.0f, 1.0f) == 0.5f);   // others halved
    CHECK(QuestPrioMultiplier(true, false, true, 1.0f, 1.0f) == 1.0f);    // explicitly named next: unchanged

    // ---- PRIO: the proven old order. After any generic rpg sub action "next
    // rpg action" is "rpg": every RpgEnabled action gets 0.1, so the plain
    // relevances decide and a vendor action beats the hand-in every time.
    CHECK(Winner(false, "rpg", 0, 0, true) != "rpg end quest");
    CHECK(Winner(false, "rpg", 0, 0, true) == "rpg ah sell" || Winner(false, "rpg", 0, 0, true) == "rpg discover");
    // ... and with an empty next action the vendor side still wins a roll.
    CHECK(Winner(false, "", 0, 0, true) != "rpg end quest");

    // ---- PRIO: new order at the own quest target, every roll combination.
    bool allEnd = true;
    for (std::string const next : {"", "rpg"})
        for (int o = 0; o < 3; ++o)
            for (int q = 0; q < 3; ++q)
                allEnd = allEnd && Winner(true, next, o, q, true) == "rpg end quest";
    CHECK(allEnd);
    // N1 keep exhausted is handled by the caller (KeepActive): still bounded.
    CHECK(!KeepActive(MAX_KEEP));

    // ---- DIAG: reasons (first match)
    CHECK(std::strcmp(NoQuestStepReason(false, true, true, false, true, false, false, 2.f, 7.5f, true), "target_mismatch") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, false, false, true, true, false, 2.f, 7.5f, true), "already_rewarded") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, false, false, false, false, false, 2.f, 7.5f, true), "quest_not_complete") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, false, false, true, false, false, 2.f, 7.5f, true), "dialog_status_no_step") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, false, false, false, false, false, false, 2.f, 7.5f, true), "dialog_status_no_step") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, true, false, true, false, true, 2.f, 7.5f, true), "combat") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, true, false, true, false, false, 9.1f, 7.5f, true), "out_of_range") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, true, false, true, false, false, 2.f, 7.5f, false), "other_action_chosen") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, true, true, false, true, false, false, 2.f, 7.5f, true), "none") == 0);
    CHECK(std::strcmp(NoQuestStepReason(true, false, false, true, false, false, false, 2.f, 7.5f, true), "none") == 0);

    // ---- DIAG: throttle (getMSTime wraps)
    CHECK(TurnInDiagDue(1000, 0, TURNIN_DIAG_INTERVAL_MS));
    CHECK(!TurnInDiagDue(30000, 1000, TURNIN_DIAG_INTERVAL_MS));
    CHECK(TurnInDiagDue(61000, 1000, TURNIN_DIAG_INTERVAL_MS));
    CHECK(TurnInDiagDue(50000u, 0xFFFF0000u, TURNIN_DIAG_INTERVAL_MS));   // across the wrap

    // ---- RETRIP: who counts
    {
        using namespace quest_travel_recovery;
        CHECK(IsRetripMiss(true, true, true, true, true));
        CHECK(!IsRetripMiss(false, true, true, true, true));   // RNDBOT / real master / group copy
        CHECK(!IsRetripMiss(true, false, true, true, true));   // not a giver/taker trip
        CHECK(!IsRetripMiss(true, true, false, true, true));   // other destination: N2 rule, not this
        CHECK(!IsRetripMiss(true, true, true, false, true));   // step done: never a miss
        CHECK(!IsRetripMiss(true, true, true, true, false));   // trip still running
        CHECK(IsRetripSuccess(true, true, false));
        CHECK(!IsRetripSuccess(true, true, true));
        CHECK(!IsRetripSuccess(false, true, false));
        // the old N2 rule ignores the same destination (the gap this fixes)
        CHECK(!IsTakerMiss(true, true, true, true, false, true));

        Settings const s = RetripSettings();
        CHECK(s.failuresBeforeSuppress == 2);
        Memory m;
        Key const k{ 3091u, 3059, Kind::Taker };
        Key const other{ 363u, 1569, Kind::Taker };
        std::uint32_t t = 1000;
        CHECK(m.Note(k, Failure::Stalled, t, s) == 0);                 // 1st failed visit: no skip
        CHECK(!m.IsSuppressed(k, t));
        CHECK(m.Failures(k) == 1);
        CHECK(m.Note(k, Failure::Stalled, t + 1000, s) == 10u * 60u * 1000u); // 2nd: 10 min
        CHECK(m.IsSuppressed(k, t + 2000));
        CHECK(m.AnySuppressed(3091u, Kind::Taker, t + 2000));
        CHECK(!m.AnySuppressed(3091u, Kind::Giver, t + 2000));
        CHECK(!m.IsSuppressed(other, t + 2000));                       // per (bot, quest, npc)
        CHECK(!m.IsSuppressed(k, t + 1000 + 10u * 60u * 1000u + 1));    // expires
        t += 20u * 60u * 1000u;
        m.Note(k, Failure::Stalled, t, s);
        CHECK(m.Note(k, Failure::Stalled, t + 1, s) == 20u * 60u * 1000u);   // doubling
        for (int i = 0; i < 10; ++i) { t += 3u * 60u * 60u * 1000u / 4u; m.Note(k, Failure::Stalled, t, s); m.Note(k, Failure::Stalled, t + 1, s); }
        m.Note(k, Failure::Stalled, t + 3, s);
        CHECK(m.Suppressions(k) > 0);
        m.Arrived(k);                                                   // success reset
        CHECK(m.Suppressions(k) == 0 && m.Failures(k) == 0 && !m.IsSuppressed(k, t + 4));

        // cap 60 min
        Memory c; std::uint32_t u = 5;
        std::uint32_t last = 0;
        for (int i = 0; i < 12; ++i) { c.Note(k, Failure::Stalled, u, s); last = c.Note(k, Failure::Stalled, u + 1, s); u += 2u * 60u * 60u * 1000u - 10u; }
        CHECK(last == 60u * 60u * 1000u);

        // the separate State member exists
        State st;
        CHECK(st.retrips.Size() == 0);
    }

    std::printf("%s QuestTurnInPrioTest failures=%d\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}

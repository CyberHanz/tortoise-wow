// CLASS_SPELL_GREY_PICKUP_20261121 and QUEST_RITUAL_SUMMON_20261121.
// Standalone tests for the pure rules. Quest, spell, item and gameobject
// numbers below are TEST DATA from tw_world (quest_template, spell_template,
// event_scripts, spell_script_target, gameobject). The rules themselves have
// no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/VoidwalkerClassQuestTest.cpp
#include "playerbot/ClassQuestSpellChain.h"
#include "playerbot/QuestRitualSummon.h"
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

using uint32 = std::uint32_t;
using uint8 = std::uint8_t;
using int32 = std::int32_t;

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

static void Taught(uint32 rew, uint32 cast, uint32 const* castEff, uint32 const* castTrig,
    uint32 const* rewEff, uint32 const* rewTrig, std::vector<uint32> const& expect)
{
    uint32 taught[class_quest_spell::kMaxTaught] = {};
    uint8 count = 0;
    class_quest_spell::QuestTaughtSpells(rew, cast, castEff, castTrig, rewEff, rewTrig, taught, &count);
    CHECK(count == expect.size());
    for (uint8 i = 0; i < count && i < expect.size(); ++i)
        CHECK(taught[i] == expect[i]);
}

static std::vector<uint32> Forward(std::map<uint32, class_quest_spell::ChainNode> const& nodes, uint32 start)
{
    uint32 spells[class_quest_spell::kMaxTaught] = {};
    uint8 count = 0;
    class_quest_spell::ForwardSpellsIndexed(start, [&nodes](uint32 id) -> class_quest_spell::ChainNode const*
    {
        auto const found = nodes.find(id);
        return found == nodes.end() ? nullptr : &found->second;
    }, spells, &count);
    return std::vector<uint32>(spells, spells + count);
}

static class_quest_spell::ChainNode Node(uint32 id, std::vector<uint32> const& taught, std::vector<uint32> const& next)
{
    class_quest_spell::ChainNode node;
    node.id = id;
    for (uint32 spell : taught)
        if (node.taughtCount < class_quest_spell::kMaxTaught)
            node.taught[node.taughtCount++] = spell;
    for (uint32 follower : next)
        class_quest_spell::AddFollower(&node, follower);
    return node;
}

int main()
{
    // Teach Summon Voidwalker: cast spell 11520 effect 36 trigger 697.
    // Display RewSpell 697 is summon-pet effect 56, not a learn effect.
    uint32 const castEff[] = { 36, 0, 0 };
    uint32 const castTrig[] = { 697, 0, 0 };
    uint32 const rewEff[] = { 56, 0, 0 };
    uint32 const rewTrig[] = { 0, 0, 0 };
    Taught(697, 11520, castEff, castTrig, rewEff, rewTrig, { 697 });

    // A quest that grants the spell directly (no cast spell) keeps RewSpell.
    uint32 const none[] = { 0, 0, 0 };
    Taught(688, 0, nullptr, nullptr, none, none, { 688 });

    // No reward spell.
    Taught(0, 0, nullptr, nullptr, nullptr, nullptr, {});

    // A learn effect is not invented from a send-event or a create-item effect.
    uint32 const send[] = { 61, 86, 0 };
    uint32 const sendTrig[] = { 0, 0, 0 };
    Taught(0, 7728, send, sendTrig, nullptr, nullptr, {});

    // TEST DATA chains. Followers are NextQuestInChain / positive NextQuestId /
    // positive PrevQuestId, the same edges the registry walks.
    // 1685 -> 1688 -> 1689 teaches 697. 1715 has no forward link.
    // 1506 -> 1501 -> 1504 teaches 697. 1478 -> 1473 -> 1471 teaches 697.
    std::map<uint32, class_quest_spell::ChainNode> chain;
    chain[1685] = Node(1685, {}, { 1688 });
    chain[1688] = Node(1688, {}, { 1689 });
    chain[1689] = Node(1689, { 697 }, {});
    chain[1715] = Node(1715, {}, {});
    chain[1506] = Node(1506, {}, { 1501 });
    chain[1501] = Node(1501, {}, { 1504 });
    chain[1504] = Node(1504, { 697 }, {});
    chain[1478] = Node(1478, {}, { 1473 });
    chain[1473] = Node(1473, {}, { 1471 });
    chain[1471] = Node(1471, { 697 }, {});

    auto has = [](std::vector<uint32> const& spells, uint32 id)
    {
        for (uint32 spell : spells)
            if (spell == id)
                return true;
        return false;
    };
    CHECK(has(Forward(chain, 1685), 697));
    CHECK(has(Forward(chain, 1688), 697));
    CHECK(has(Forward(chain, 1689), 697));
    CHECK(Forward(chain, 1715).empty());
    CHECK(has(Forward(chain, 1506), 697));
    CHECK(has(Forward(chain, 1478), 697));
    CHECK(has(Forward(chain, 1471), 697));

    // A cycle stops.
    std::map<uint32, class_quest_spell::ChainNode> loop;
    loop[1] = Node(1, {}, { 2 });
    loop[2] = Node(2, { 697 }, { 1 });
    CHECK(has(Forward(loop, 1), 697));

    // isGrey, this bot's class quest, player order, log full, teaches, missing.
    CHECK(class_quest_spell::GreyClassSpellPickupAllowed(true, true, false, false, true, true));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(true, true, false, false, true, false));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(true, true, false, false, false, true));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(true, false, false, false, true, true));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(false, true, false, false, true, true));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(true, true, true, false, true, true));
    CHECK(!class_quest_spell::GreyClassSpellPickupAllowed(true, true, false, true, true, true));

    // ---- ritual. Live coordinates -----------------------------------------
    CHECK(quest_ritual::kUseRangeYards > 0.f && quest_ritual::kUseRangeYards < 10.f);
    CHECK(quest_ritual::kCircleMatchYards == 25.f);
    CHECK(quest_ritual::kPointMatchYards == 5.f);
    CHECK(quest_ritual::kSendEvent == 61 && quest_ritual::kTempSummon == 10);

    uint32 eventId = 0;
    uint32 const focusEffects[] = { 61, 86, 0 };
    int32 const focusMisc[] = { 1131, 0, 0 };
    CHECK(quest_ritual::SendEventId(83, focusEffects, focusMisc, 3, &eventId) && eventId == 1131);
    CHECK(!quest_ritual::SendEventId(0, focusEffects, focusMisc, 3, &eventId));
    uint32 const createEffects[] = { 24, 0, 0 };
    int32 const createMisc[] = { 6810, 0, 0 };
    CHECK(!quest_ritual::SendEventId(83, createEffects, createMisc, 3, &eventId));
    CHECK(quest_ritual::OnUseSpell(0, 7728));
    CHECK(!quest_ritual::OnUseSpell(1, 7728));
    CHECK(!quest_ritual::OnUseSpell(0, 0));

    quest_ritual::SummonAt summon;
    CHECK(quest_ritual::TempSummon(10, 5676, -8973.05f, 1043.72f, 52.8631f, &summon));
    CHECK(summon.creature == 5676);
    CHECK(!quest_ritual::TempSummon(9, 5676, 0.f, 0.f, 0.f, &summon));
    CHECK(quest_ritual::KillObjective(5676, 1, 5676));
    CHECK(!quest_ritual::KillObjective(-92015, 1, 5676));
    CHECK(!quest_ritual::KillObjective(5676, 0, 5676));
    CHECK(!quest_ritual::KillObjective(5677, 1, 5676));

    // Alliance: event 1131 summons at the Stormwind circle. One spawn, entry 92015.
    quest_ritual::Spawn const alliance[] = {
        { 92015, 0, -8973.05f, 1043.72f, 52.8631f },
        { 1, 0, -8973.05f, 1043.72f, 52.8631f },
    };
    uint32 const allianceAllowed[] = { 92015 };
    quest_ritual::Spawn chosen;
    CHECK(quest_ritual::ChooseCircle(alliance, 2, allianceAllowed, 1, -8973.05f, 1043.72f, 52.8631f, quest_ritual::kCircleMatchYards, &chosen));
    CHECK(chosen.entry == 92015 && chosen.mapId == 0);
    CHECK(quest_ritual::PointIsCircle(0, chosen.x, chosen.y, chosen.z, chosen.mapId, chosen.x, chosen.y, chosen.z));
    CHECK(!quest_ritual::PointIsCircle(1, chosen.x, chosen.y, chosen.z, chosen.mapId, chosen.x, chosen.y, chosen.z));

    // Orc: event 1787 at 1806.13, -4372.67, -17.4888. Circle 105576 is about a yard away.
    quest_ritual::Spawn const orc[] = {
        { 105576, 1, 1805.83f, -4373.97f, -16.4956f },
        { 105576, 1, 1806.13f + 30.f, -4372.67f, -17.4888f },
    };
    uint32 const orcAllowed[] = { 105576 };
    CHECK(quest_ritual::ChooseCircle(orc, 2, orcAllowed, 1, 1806.13f, -4372.67f, -17.4888f, quest_ritual::kCircleMatchYards, &chosen));
    CHECK(chosen.entry == 105576 && chosen.mapId == 1);
    CHECK(chosen.x == 1805.83f);
    CHECK(!quest_ritual::ChooseCircle(orc + 1, 1, orcAllowed, 1, 1806.13f, -4372.67f, -17.4888f, quest_ritual::kCircleMatchYards, &chosen));

    // Undead: event 1785. Many objects share focus 43 / entry 37097. The circle
    // is the spawn at the event, not a closer object of another entry and not
    // a far 37097. A same-entry spawn on another map at the same point loses
    // when it is not closer; a different map never matches the stored point.
    quest_ritual::Spawn const undead[] = {
        { 99999, 0, 1704.61f, 41.9147f, -63.8433f },
        { 37097, 0, 1704.79f, 42.2205f, -63.7808f },
        { 37097, 0, 2330.f, 200.f, 0.f },
        { 37097, 1, 1704.79f, 42.2205f, -63.7808f },
    };
    uint32 const undeadAllowed[] = { 37097 };
    CHECK(quest_ritual::ChooseCircle(undead, 4, undeadAllowed, 1, 1704.61f, 41.9147f, -63.8433f, quest_ritual::kCircleMatchYards, &chosen));
    CHECK(chosen.entry == 37097 && chosen.mapId == 0);
    CHECK(chosen.x == 1704.79f && chosen.y == 42.2205f);
    CHECK(quest_ritual::PointIsCircle(0, 1704.79f, 42.2205f, -63.7808f, chosen.mapId, chosen.x, chosen.y, chosen.z));
    CHECK(!quest_ritual::PointIsCircle(0, 2330.f, 200.f, 0.f, chosen.mapId, chosen.x, chosen.y, chosen.z));
    CHECK(!quest_ritual::PointIsCircle(1, 1704.79f, 42.2205f, -63.7808f, chosen.mapId, chosen.x, chosen.y, chosen.z));

    // No allowed list: the closest focus spawn within 25 yards, including its map.
    quest_ritual::Spawn const anyFocus[] = {
        { 37097, 0, 2330.f, 200.f, 0.f },
        { 37097, 0, 1704.79f, 42.2205f, -63.7808f },
    };
    CHECK(quest_ritual::ChooseCircle(anyFocus, 2, nullptr, 0, 1704.61f, 41.9147f, -63.8433f, quest_ritual::kCircleMatchYards, &chosen));
    CHECK(chosen.x == 1704.79f);

    CHECK(quest_ritual::ShouldUse(true, 1, 0, 1, true));
    CHECK(!quest_ritual::ShouldUse(true, 0, 0, 1, true));
    CHECK(!quest_ritual::ShouldUse(true, 1, 1, 1, true));
    CHECK(!quest_ritual::ShouldUse(false, 1, 0, 1, true));
    CHECK(!quest_ritual::ShouldUse(true, 1, 0, 1, false));
    CHECK(!quest_ritual::ShouldUse(true, 1, 0, 0, true));

    if (failures)
    {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("all passed\n");
    return 0;
}

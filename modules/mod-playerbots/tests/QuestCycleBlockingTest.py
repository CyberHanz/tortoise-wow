#!/usr/bin/env python3
"""Focused native-body checks for travel recovery and loot availability.

No realm, database, terrain or AI scheduler is simulated. Run with --out DIR.
--source-dir permits verifying the saved pre-fix bodies with the same cases.
"""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def function(text, signature):
    start = text.index(signature)
    brace = text.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--source-dir', type=Path,
                        default=ROOT / 'modules/mod-playerbots/src/playerbot')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    travel = function((args.source_dir / 'TravelMgr.cpp').read_text(),
                      'bool TravelTarget::NeedsLeashedRelease()')
    loot = function((args.source_dir / 'LootObjectStack.cpp').read_text(),
                    'std::vector<LootObject> LootObjectStack::OrderByDistance(')
    loot += '\n' + function((args.source_dir / 'LootObjectStack.cpp').read_text(),
                            'bool LootObjectStack::CanLoot(')
    fixture = r'''
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "TravelWorkRecovery.h"
using namespace ai;
using uint32 = unsigned;
using ObjectGuid = int;
enum class BotState { BOT_STATE_NON_COMBAT };
enum class TravelStatus { TRAVEL_STATUS_READY, TRAVEL_STATUS_TRAVEL, TRAVEL_STATUS_WORK };
struct Group { bool leader = false; bool IsLeader(int) { return leader; } };
struct Creature { float x = 0; int state = 1; };
constexpr int CORPSE = 1, LOOT_TARGET_TIMEOUT_SECONDS = 120;
struct Player {
    float x = 0; Group* group = nullptr;
    Group* GetGroup() { return group; } int GetObjectGuid() { return 1; }
    float GetMaxLootDistance(Creature*) { return 5; }
    float GetDistance(Creature* c) { return std::abs(x - c->x); }
    const char* GetName() { return "fixture"; }
};
struct PlayerbotAI {
    Player* master = nullptr; bool realMaster = false;
    std::set<std::string> strategies;
    Player* GetMaster() { return master; }
    bool HasRealPlayerMaster() { return realMaster; }
    bool HasStrategy(const char* s, BotState) { return strategies.count(s); }
    Creature* GetCreature(int);
} aiFixture;
PlayerbotAI* GetBotAI(Player*) { return &aiFixture; }
struct RandomMgr { bool free = true; bool IsFreeBot(Player*) { return free; } } sRandomPlayerbotMgr;
struct CanFreeMoveValue {
    static bool allowed; static int calls;
    static bool CanFreeMoveTo(PlayerbotAI*, int) { ++calls; return allowed; }
};
bool CanFreeMoveValue::allowed = true; int CanFreeMoveValue::calls = 0;
struct TravelTarget {
    TravelStatus m_status = TravelStatus::TRAVEL_STATUS_READY;
    Player* bot = nullptr; PlayerbotAI* ai = &aiFixture;
    bool forced = false, copy = false, trainer = false, retries = false;
    int point = 1; int* wPosition = &point;
    bool IsClassTrainerTravel() { return trainer; }
    bool IsGroupCopy() { return copy; } bool IsMaxRetry(bool) { return retries; }
    bool NeedsLeashedRelease();
};
std::map<int, Creature> creatures;
Creature* PlayerbotAI::GetCreature(int guid) {
    auto i = creatures.find(guid); return i == creatures.end() ? nullptr : &i->second;
}
struct LootTarget {
    int guid; bool operator<(LootTarget const& r) const { return guid < r.guid; }
};
struct LootTargetList : std::set<LootTarget> { void shrink(time_t) {} };
struct LootObject {
    int guid = 0;
    LootObject() = default; LootObject(Player*, int g) : guid(g) {}
    bool IsLootPossible(Player*) { return creatures.count(guid); }
    Creature* GetWorldObject(Player*) { return &creatures.at(guid); }
};
struct LootObjectStack {
    Player* bot; LootTargetList availableLoot; bool pending = false;
    bool IsPendingActive() { return pending; }
    std::vector<LootObject> OrderByDistance(float maxDistance = 0);
    bool CanLoot(float maxDistance);
};
struct Config { float followDistance = 10; } sPlayerbotAIConfig;
struct Facade {
    int GetDeathState(Creature* c) { return c->state; }
    float GetDistance2d(Player* p, Creature* c) { return std::abs(p->x - c->x); }
} sServerFacade;
struct Log { template<class... T> void outDebug(T...) {} } sLog;
int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::cerr << "line " << __LINE__ << ": " #x "\n"; } } while(0)
'''
    cases = r'''
int main() {
    Player bot, master; Group group; TravelTarget target; target.bot = &bot;
    target.m_status = TravelStatus::TRAVEL_STATUS_TRAVEL;
    target.retries = true; CanFreeMoveValue::allowed = false;
    CHECK(target.NeedsLeashedRelease()); // spent retries, movement now forbidden
    CHECK(target.NeedsLeashedRelease()); // repeated query keeps the same verdict
    target.retries = false;
    CHECK(!target.NeedsLeashedRelease()); // let ordinary route retries continue
    target.retries = true; CanFreeMoveValue::allowed = true;
    CHECK(!target.NeedsLeashedRelease()); // viable trip is retained
    bot.group = &group;
    for (const char* strategy : {"follow", "wander", "stay", "guard"}) {
        aiFixture.strategies = {strategy};
        CHECK(target.NeedsLeashedRelease());
        target.m_status = TravelStatus::TRAVEL_STATUS_READY;
        CHECK(target.NeedsLeashedRelease());
        target.m_status = TravelStatus::TRAVEL_STATUS_TRAVEL;
    }
    group.leader = true; CHECK(!target.NeedsLeashedRelease());
    group.leader = false;
    target.forced = true; CHECK(!target.NeedsLeashedRelease()); target.forced = false;
    target.copy = true; CHECK(!target.NeedsLeashedRelease()); target.copy = false;
    target.trainer = true; CHECK(!target.NeedsLeashedRelease());
    target.trainer = false; aiFixture.strategies.clear(); bot.group = nullptr;
    target.m_status = TravelStatus::TRAVEL_STATUS_WORK;
    CanFreeMoveValue::calls = 0; CHECK(!target.NeedsLeashedRelease());
    CHECK(CanFreeMoveValue::calls == 0); // no new WORK evaluation cost

    LootObjectStack stack{&bot, {}, false}; creatures[1] = {20, CORPSE};
    stack.availableLoot.insert({1}); aiFixture.master = &master;
    // Bot is near the corpse but the master's existing selection leash refuses it.
    bot.x = 18; master.x = 0;
    CHECK(!stack.CanLoot(100)); // must not keep travel yielded
    master.x = 5; // inclusive native selection boundary: 10 + 5 yards
    CHECK(stack.CanLoot(100));
    master.x = 5.01f; CHECK(stack.CanLoot(100));
    master.x = 0; CHECK(!stack.CanLoot(100)); // master walked away again
    creatures[2] = {10, CORPSE}; stack.availableLoot.insert({2});
    CHECK(stack.CanLoot(100)); // farther eligible corpse still allows looting
    aiFixture.master = nullptr; CHECK(stack.CanLoot(100));
    aiFixture.master = &bot; CHECK(stack.CanLoot(100));
    stack.pending = true; CHECK(!stack.CanLoot(100));
    stack.pending = false; CHECK(!stack.CanLoot(1));
    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
'''
    source = args.out / 'QuestCycleBlockingTest.cpp'
    source.write_text(fixture + '\n' + travel + '\n' + loot + '\n' + cases)
    binary = args.out / 'QuestCycleBlockingTest'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra',
                    '-I' + str(ROOT / 'modules/mod-playerbots/src/playerbot'),
                    str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary.resolve())], check=True)


if __name__ == '__main__':
    main()

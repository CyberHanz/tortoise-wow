"""Compile/run native eligibility boundaries with deterministic services.

Run: python3 tests/DeadPartyFollowRegressionTest.py
Requires a C++17 compiler (CXX, or c++). This does not simulate pathfinding,
native resurrection packets, or live engine scheduling.
"""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOT = ROOT / "modules/mod-playerbots/src/playerbot"


def read(relative):
    return (BOT / relative).read_text(encoding="utf-8")


def section(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first + len(start))]


movement = read("strategy/actions/MovementActions.cpp")
follow = read("strategy/actions/FollowActions.cpp")
come = read("strategy/actions/ComeToPlayerAction.cpp")
corpse = read("strategy/actions/ReviveFromCorpseAction.cpp")
stay = read("strategy/generic/StayStrategy.cpp")

# Keep complete native predicate bodies; only downstream services are mocked.
fragments = [
    section(movement, "bool MovementAction::isUseful()", "bool MovementAction::MoveNear("),
    section(movement, "bool MovementAction::CanFollow()", "bool MovementAction::Follow(Unit* target, float distance, float angle)"),
    section(movement, "bool MovementAction::Follow(Unit* target, float distance)\n", "void MovementAction::UpdateMovementState()"),
    section(corpse, "bool ReviveFromCorpseAction::isUseful()", "bool ReviveFromCorpseAction::Execute("),
    section(stay, "void StayStrategy::OnStrategyAdded(", "void StayStrategy::InitNonCombatTriggers("),
]

# Execute the actual entry guards. Count entry to the unchanged downstream body
# instead of reproducing the terrain, formation, command and transport systems.
for source, start, end in [
    (movement, "bool MovementAction::Follow(Unit* target, float distance, float angle)", "    auto traceExit ="),
    (follow, "bool FollowAction::isUseful()", "    float distance ="),
    (follow, "bool FleeToMasterAction::isUseful()", "    if (!ai->GetGroupMaster())"),
]:
    fragments.append(section(source, start, end) + "    ++downstream; return true;\n}\n")

find = corpse[corpse.index("bool FindCorpseAction::Execute("):]
wait = section(find, "    Player* master = ai->GetGroupMaster();", "    WorldPosition botPos(bot)")
fragments.append("bool FindCorpseAction::PassMasterWait(bool manualCorpseRun)\n{\n" + wait + "    ++downstream; return true;\n}\n")

harness = r'''
#include <cassert>
#include <iostream>
constexpr int PLAYER_FLAGS = 1, PLAYER_FLAGS_GHOST = 2, IDLE_MOTION_TYPE = 0;
enum class BotState { BOT_STATE_DEAD, BOT_STATE_NON_COMBAT };
struct Unit {};
struct Motion { int type = 1; int GetCurrentMovementGeneratorType() { return type; } };
struct Player : Unit {
    bool alive = true, ghost = false, botAI = false;
    Motion motion;
    bool IsAlive() { return alive; }
    bool HasFlag(int, int) { return ghost; }
    Motion* GetMotionMaster() { return &motion; }
    const char* GetName() { return "bot"; }
};
struct AI {
    Player* bot; Player* master = nullptr;
    BotState state = BotState::BOT_STATE_DEAD;
    bool stay = false, canMove = true; int stops = 0, moveChecks = 0;
    Player* GetBot() { return bot; }
    Player* GetGroupMaster() { return master; }
    BotState GetState() { return state; }
    bool HasStrategy(const char*, BotState) { return stay; }
    bool CanMove() { ++moveChecks; return canMove; }
    void StopMoving() { ++stops; }
    float GetRange(const char*) { return 5; }
};
struct MovementAction {
    Player* bot; AI* ai; int downstream = 0;
    bool isUseful(); bool CanFollow();
    float GetFollowAngle() { return 0; }
    bool Follow(Unit*, float distance = 0); bool Follow(Unit*, float, float);
};
struct FollowAction : MovementAction { bool isUseful(); };
struct FleeToMasterAction : FollowAction { bool isUseful(); };
struct ComeToPlayerAction : FollowAction { bool isUseful(); };
struct ReviveFromCorpseAction : MovementAction { bool isUseful(); };
struct FindCorpseAction : MovementAction { bool PassMasterWait(bool); };
struct StayStrategy { AI* ai; void OnStrategyAdded(BotState); };
struct { float farDistance = 20; } sPlayerbotAIConfig;
struct { bool IsDistanceLessThan(float a, float b) { return a < b; } } sServerFacade;
struct { template<class... T> void outDetail(T...) {} } sLog;
bool GetBotAI(Player* p) { return p->botAI; }
float masterDistance = 0;
#define AI_VALUE2(type, name, qualifier) masterDistance
'''

checks = r'''
int main() {
    Player bot, master;
    AI ai{&bot}; ai.master = &master;
    FollowAction follow{{&bot, &ai}};
    FleeToMasterAction flee; flee.bot = &bot; flee.ai = &ai;
    ReviveFromCorpseAction revive{{&bot, &ai}};
    FindCorpseAction find{{&bot, &ai}};
    StayStrategy stay{&ai};

    // Both before release and as a ghost, every follow entry rejects before
    // target lookup, movement/transport dispatch or pending-command mutation.
    // Target/master state cannot reopen the gate; the null formation case
    // also has no target to consult. No account/population service is needed.
    for (bool alive : {false, true}) for (bool ghost : {false, true}) {
        bot.alive = alive; bot.ghost = ghost;
        bool allowed = alive && !ghost;
        for (bool masterAlive : {false, true}) for (bool masterGhost : {false, true}) {
            master.alive = masterAlive; master.ghost = masterGhost;
            assert(follow.CanFollow() == allowed);
            for (Unit* target : {static_cast<Unit*>(&master), static_cast<Unit*>(nullptr)}) {
                int before = follow.downstream;
                assert(follow.Follow(target) == allowed);
                assert(follow.Follow(target, 3, 1) == allowed);
                assert(follow.downstream == before + (allowed ? 2 : 0));
            }
            for (bool movable : {false, true}) {
                ai.canMove = movable;
                int before = follow.downstream + flee.downstream;
                int moves = ai.moveChecks;
                assert(follow.isUseful() == (allowed && movable));
                assert(flee.isUseful() == (allowed && movable));
                assert(follow.downstream + flee.downstream ==
                    before + (allowed && movable ? 2 : 0));
                assert(ai.moveChecks == moves + (allowed ? 2 : 0));
            }
        }
        for (bool staying : {false, true}) {
            ai.stay = staying;
            assert(revive.isUseful() == (ghost || !staying));
        }
        for (BotState state : {BotState::BOT_STATE_DEAD, BotState::BOT_STATE_NON_COMBAT}) {
            int before = ai.stops;
            stay.OnStrategyAdded(state);
            assert(ai.stops == before + (allowed && state == ai.state ? 1 : 0));
        }
    }

    // The nearby real master can still wait with an unreleased body. A ghost
    // proceeds into its existing corpse route for all master states/distances.
    bot.alive = false;
    for (bool ghost : {false, true}) for (bool manual : {false, true})
        for (bool masterBot : {false, true}) for (float distance : {0.0f, 100.0f}) {
            bot.ghost = ghost; master.botAI = masterBot; masterDistance = distance;
            assert(find.PassMasterWait(manual) ==
                (ghost || manual || masterBot || distance >= sPlayerbotAIConfig.farDistance));
        }
    ai.master = nullptr;
    assert(find.PassMasterWait(false));

    // Repeated requests remain blocked until native resurrection clears ghost
    // and restores life; no strategy mutation/reset is needed to resume follow.
    bot.ghost = true;
    for (int i = 0; i < 5; ++i) assert(!follow.Follow(&master));
    bot.alive = true;
    assert(!follow.Follow(&master));
    bot.ghost = false;
    assert(follow.Follow(&master));
    std::cout << "DeadPartyFollowRegressionTest passed\n";
}
'''

with tempfile.TemporaryDirectory(prefix="dead-party-follow-") as output:
    source = Path(output) / "test.cpp"
    binary = Path(output) / "test"
    source.write_text(harness + "\n".join(fragments) + checks, encoding="utf-8")
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                    "-Wno-unused-parameter", str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

# Also run the instance/command integration boundaries under the same CTest.
subprocess.run([__import__("sys").executable, str(ROOT / "tests/DeadPartyRecoveryRegressionTest.py")], check=True)

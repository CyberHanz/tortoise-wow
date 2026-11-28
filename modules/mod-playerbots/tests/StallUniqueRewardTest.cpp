// STALL_UNIQUE_REWARD_20261123: pure rules of QuestRewardUnique.h and FollowLeaderPath.h.
// g++ -std=c++17 -I modules/mod-playerbots/src tests/StallUniqueRewardTest.cpp
#define QUEST_REWARD_UNIQUE_STANDALONE
#include "playerbot/QuestRewardUnique.h"
#include "playerbot/FollowLeaderPath.h"
#include <cmath>
#include <cstdio>

using namespace ai;
static int checks = 0, fails = 0;
static void expect(bool c, char const* n) { ++checks; if (!c) { ++fails; std::printf("FAIL %s\n", n); } }

// 2D follower simulation: each tick the follower walks up to `step` yards
// toward the goal Follow() picks. Returns ticks until within followRange of
// the leader, or -1 when it never gets there in maxTicks.
static int SimFollow(bool newRule, float bx, float by, float lx, float ly, float px, float py,
    float followRange, float sight, float step, int maxTicks)
{
    for (int t = 0; t < maxTicks; ++t)
    {
        float const dl = std::hypot(lx - bx, ly - by);
        if (dl <= followRange)
            return t;
        float gx = lx, gy = ly;
        if (dl > sight)
        {
            float const dp = std::hypot(px - bx, py - by);
            float const pl = std::hypot(lx - px, ly - py);
            bool const usePath = newRule ? follow_leader_path::UseLeaderPathEnd(dp, pl, dl, followRange) : true;
            if (usePath) { gx = px; gy = py; }
        }
        float const dg = std::hypot(gx - bx, gy - by);
        if (dg < 0.5f)
            continue; // MoveTo to the spot it already stands on: no movement
        float const k = std::fmin(1.0f, step / dg);
        bx += (gx - bx) * k; by += (gy - by) * k;
    }
    return -1;
}

int main()
{
    // --- unique reward rule ---
    expect(quest_reward_unique::RewardBlocked(1, 0, 0), "fixed unique reward already carried: blocked");
    expect(!quest_reward_unique::RewardBlocked(0, 0, 0), "item used up / gone: eligible again");
    expect(!quest_reward_unique::RewardBlocked(0, 0, 0), "no reward items: never blocked");
    expect(!quest_reward_unique::RewardBlocked(0, 3, 1), "one of three choices unique-refused: still rewardable");
    expect(!quest_reward_unique::RewardBlocked(0, 3, 2), "two of three choices refused: still rewardable");
    expect(quest_reward_unique::RewardBlocked(0, 3, 3), "every choice refused: blocked");
    expect(quest_reward_unique::RewardBlocked(1, 3, 0), "fixed refused with free choices: blocked");
    // repeated selection: blocked while carried, eligible the tick it is gone
    {
        int picks = 0;
        for (int tick = 0; tick < 10; ++tick)
        {
            uint32_t const carried = tick < 6 ? 1u : 0u; // item used at tick 6
            if (!quest_reward_unique::RewardBlocked(carried, 0, 0))
                ++picks;
        }
        expect(picks == 4, "no turn-in pick while carried, picks resume after the item is gone");
    }

    // --- follow toward the leader ---
    float const followRange = 5.0f, sight = 75.0f;
    // stale path end where the follower stands, leader 184 yd away (Elsea)
    expect(!follow_leader_path::UseLeaderPathEnd(1.0f, 184.0f, 184.0f, followRange), "stale path end under the follower: go to leader");
    // path end behind the follower (farther from the leader)
    expect(!follow_leader_path::UseLeaderPathEnd(40.0f, 220.0f, 184.0f, followRange), "path end farther from the leader: go to leader");
    // leader walking on, path end ahead between follower and leader's goal, nearer the leader
    expect(follow_leader_path::UseLeaderPathEnd(150.0f, 60.0f, 184.0f, followRange), "fresh path end nearer the leader: use it");
    expect(!follow_leader_path::UseLeaderPathEnd(4.0f, 10.0f, 184.0f, followRange), "already at path end: go to leader");
    // simulation: stale end at the follower's own spot
    int const oldTicks = SimFollow(false, 0, 0, 184, 0, 0, 0, followRange, sight, 7.0f, 200);
    int const newTicks = SimFollow(true, 0, 0, 184, 0, 0, 0, followRange, sight, 7.0f, 200);
    expect(oldTicks == -1, "old rule: follower never closes on the leader (standstill)");
    expect(newTicks > 0 && newTicks < 40, "new rule: follower reaches the leader");
    // simulation: leader travelling, fresh path end ahead: still reaches the leader
    expect(SimFollow(true, 0, 0, 184, 0, 300, 0, followRange, sight, 7.0f, 200) > 0, "fresh leader path: follower arrives");

    // --- free move center shift ---
    expect(!follow_leader_path::ShiftCenterToPathEnd(true, false), "standing leader: no shift to a stale path end");
    expect(follow_leader_path::ShiftCenterToPathEnd(true, true), "moving leader: shift kept");
    expect(!follow_leader_path::ShiftCenterToPathEnd(false, true), "no path end: no shift");

    std::printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}

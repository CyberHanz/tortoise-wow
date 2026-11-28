#pragma once
// STALL_UNIQUE_REWARD_20261123 (follow/wander). Pure rules, standalone.
//  - A follower far from a bot leader (beyond sight distance) walked to the
//    leader's "last long move" (the end of the leader's last path) without the
//    check its comment promises ("if it is closer and in the same direction").
//    A stale path end - the leader has since stopped, grinds or fights
//    elsewhere - is where the follower already stands, so "wander far"/
//    "follow" (ACTION_HIGH) ran every tick without ever closing on the leader
//    and crowded out the travel status checks. The path end is used only when
//    the follower is not already there and it lies nearer the leader than the
//    follower does; otherwise the follower moves to the leader itself.
//  - The free move center is shifted to that path end only while the leader
//    is actually moving; a standing leader keeps its plain formation spot, so
//    a stale path end no longer puts the follower "out of free move range"
//    (which refused rpg, loot and travel moves next to the leader).
namespace ai
{
namespace follow_leader_path
{
    inline bool UseLeaderPathEnd(float botToPathEnd, float pathEndToLeader, float botToLeader, float followRange)
    {
        return botToPathEnd > followRange && pathEndToLeader < botToLeader;
    }

    inline bool ShiftCenterToPathEnd(bool hasPathEnd, bool leaderMoving)
    {
        return hasPathEnd && leaderMoving;
    }
}
}

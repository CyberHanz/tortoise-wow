#pragma once

#include "FollowActions.h"

namespace ai
{
    // "kom naar mij toe" -- Execute() is a thin call into the inherited
    // Follow() (walk/mount/taxi/boat/zeppelin as needed, via MoveTo() for
    // far targets -- never teleport; see MovementAction::Follow()/MoveTo()
    // in MovementActions.cpp). All of the command's own safety gates
    // (nothing pending, timeout, speaker offline, dead/ghost, faction/area,
    // battleground/arena, instance, arrival, unreachable-route) live in
    // isUseful(), which the engine already calls every tick before
    // Execute() -- see playerbot/ComeToSpeakerChecks.h and
    // playerbot/ComeToSpeakerState.h for the actual logic this action wires
    // together. This class deliberately holds none of that logic itself,
    // and never stores a Player* -- both `speaker` locals below are
    // resolved fresh, every call, from the raw GUID in ComeToSpeakerState.
    class ComeToPlayerAction : public FollowAction
    {
    public:
        ComeToPlayerAction(PlayerbotAI* ai) : FollowAction(ai, "come to player") {}

        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        // Ends the pending command: clears ComeToSpeakerState and detaches
        // the "come to once" strategy via a *correctly formed* removal
        // string. NOTE for future maintainers: TravelMgr.cpp:1019 calls
        // ai->ChangeStrategy("nc -travel once", ...) to clean up its own
        // "travel once" strategy, and that call is actually a no-op --
        // Engine::ChangeStrategy() only inspects the FIRST character of
        // each comma-separated token, and "nc -travel once" starts with
        // 'n', matching none of its +/-/~ cases. Do not copy that pattern;
        // this must stay a bare "-come to once".
        void Stop();

        void Tell(Player* speaker, const std::string& text);
    };
}

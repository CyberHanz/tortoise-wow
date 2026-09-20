#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    // "kom naar mij toe" -- own one-shot NON_COMBAT strategy, modeled
    // directly on TravelOnceStrategy (strategy/generic/TravelStrategy.h): a
    // single unconditional trigger keeps offering "come to player" every so
    // often while this strategy is attached. All of the actual gating
    // (nothing pending, timeout, offline, dead/ghost, faction/area,
    // battleground/arena, instance, arrival, unreachable-route) lives in
    // ComeToPlayerAction::isUseful() (strategy/actions/ComeToPlayerAction.h)
    // and in playerbot/ComeToSpeakerChecks.h -- this class is pure wiring,
    // exactly like its TravelOnceStrategy counterpart.
    //
    // Attached via ai->ChangeStrategy("+come to once", BOT_STATE_NON_COMBAT)
    // and detached via ai->ChangeStrategy("-come to once",
    // BOT_STATE_NON_COMBAT) -- see ComeToPlayerAction::Stop() for the one
    // place that does the detach, and its comment about the "nc -travel
    // once" no-op bug this must not repeat.
    class ComeToOnceStrategy : public Strategy
    {
    public:
        ComeToOnceStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        std::string getName() override { return "come to once"; }
    };
}

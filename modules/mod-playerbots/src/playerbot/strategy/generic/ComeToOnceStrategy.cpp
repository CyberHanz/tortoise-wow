#include "playerbot/playerbot.h"
#include "ComeToOnceStrategy.h"

using namespace ai;

void ComeToOnceStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Unconditional, like TravelStrategy's own "often" trigger for "travel"
    // (TravelStrategy.cpp) -- ComeToPlayerAction::isUseful() is what
    // actually decides whether there is anything to do this tick.
    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("come to player", 1.0f), NULL)));
}

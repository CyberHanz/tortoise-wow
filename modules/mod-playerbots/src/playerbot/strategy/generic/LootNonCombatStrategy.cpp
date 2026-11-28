
#include "playerbot/playerbot.h"
#include "LootNonCombatStrategy.h"
#include "playerbot/TravelMovePolicy.h" // LOOT_SELECT_PRIORITY_20261108

using namespace ai;

void LootNonCombatStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    // LOOT_SELECT_PRIORITY_20261108: above every travel action, below
    // "move to loot" (7.0) and "open loot" (8.0). Trigger and LootAction unchanged.
    triggers.push_back(new TriggerNode(
        "loot available",
        NextAction::array(0, new NextAction("loot", LootSelectRelevance), NULL)));

    triggers.push_back(new TriggerNode(
        "far from loot target",
        NextAction::array(0, new NextAction("move to loot", 7.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "can loot",
        NextAction::array(0, new NextAction("open loot", 8.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("add all loot", 1.0f), NULL)));

    // "add all loot" stays at 1.0, so it never runs while "move to travel
    // target" (5.5) and its mount check (5.6) are active. Quest objects were
    // walked past. This sits above that mount check and below food (6.0) and
    // the real loot actions (6.5+). The trigger itself is what limits how
    // often the short visit runs.
    triggers.push_back(new TriggerNode(
        "nearby quest object",
        NextAction::array(0, new NextAction("add quest object loot", 5.8f), NULL)));
}

void GatherStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "timer",
        NextAction::array(0, new NextAction("add gathering loot", 2.0f), NULL)));
}

void RevealStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("reveal gathering item", 50.0f), NULL)));
}

void RollStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("auto loot roll", 100.0f), NULL)));
}

void RollStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    RollStrategy::InitNonCombatTriggers(triggers);
}

void DelayedRollStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "loot roll",
        NextAction::array(0, new NextAction("loot roll", 100.0f), NULL)));
}

void DelayedRollStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    DelayedRollStrategy::InitNonCombatTriggers(triggers);
}
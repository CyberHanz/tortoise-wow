#include "../../modules/mod-playerbots/src/playerbot/QuestGoTravel.h"

#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace ai::quest_go_travel;

// The four investigated quests, expressed as the data the rules read.
// Production code does not name these ids.

int main()
{
    // Lazy Peons: blackjack spell, creature 10556, five wakes still open.
    CHECK(SpellItemInsteadOfAttack(true, 10556, 10556, 0, 5, true));
    CHECK(SpellItemInsteadOfAttack(true, 10556, 10556, 4, 5, true));
    CHECK(!SpellItemInsteadOfAttack(true, 10556, 10556, 0, 5, false)); // awake, out of range, or the spell rejects it
    CHECK(!SpellItemInsteadOfAttack(true, 10556, 10556, 5, 5, true));
    CHECK(!SpellItemInsteadOfAttack(true, 10556, 3099, 0, 5, true)); // a different creature is still a kill
    CHECK(!SpellItemInsteadOfAttack(false, 10556, 10556, 0, 5, true)); // mornbrew has no spell

    // Lucky Coin: the item spell reports fountain 1000220 and targets the caster.
    CHECK(SelfCastItemTargetsObject(true, 1000220, 1000220));
    CHECK(!SelfCastItemTargetsObject(true, 1000220, 3000227));
    CHECK(!SelfCastItemTargetsObject(false, 1000220, 1000220));
    CHECK(!SelfCastItemTargetsObject(true, 0, 1000220));
    CHECK(ObjectUseInRange(2.5f, 3.0f));
    CHECK(!ObjectUseInRange(5.0f, 3.0f));
    // Approach stays inside the 3 yard spell and inside the 5 yard arrival radius.
    CHECK(ApproachDistance(5.0f, 3.0f, 0.6f) * 0.95f <= 3.0f);
    CHECK(ApproachDistance(5.0f, 0.0f, 0.6f) == 5.0f);
    CHECK(WithinUseRange(2.5f, 3.0f, 5.0f));
    CHECK(!WithinUseRange(4.5f, 3.0f, 5.0f));
    CHECK(HoldPointWhileClosing(5.0f, 3.0f, 5.0f, false));
    CHECK(!HoldPointWhileClosing(2.5f, 3.0f, 5.0f, false));
    CHECK(!HoldPointWhileClosing(5.0f, 3.0f, 5.0f, true));
    CHECK(RememberInterruptedObjective(true, false, true, false));
    CHECK(!RememberInterruptedObjective(true, true, true, false));
    CHECK(!RememberInterruptedObjective(true, false, true, true));
    CHECK(ResumeInterruptedObjective(true, true, false, false));
    CHECK(!ResumeInterruptedObjective(true, true, true, false));
    CHECK(!ResumeInterruptedObjective(true, false, false, false));
    CHECK(WithinUseRange(4.5f, 0.0f, 5.0f));
    CHECK(TimedDeliveryReachable(300, 100.0f, 7.0f, 1.5f));
    CHECK(!TimedDeliveryReachable(300, 2000.0f, 7.0f, 1.5f));
    CHECK(RetryFailedTimedQuest(300, true, false));
    CHECK(!RetryFailedTimedQuest(300, false, false));
    CHECK(!RetryFailedTimedQuest(0, true, false));

    // Garbage Man: an empty or busy chest does not cool every spawn of that object.
    // Reaching one and gaining no credit, or never arriving, still does.
    CHECK(!SuppressWholeEntry(true, false, true));
    CHECK(SuppressWholeEntry(true, false, false));
    CHECK(SuppressWholeEntry(true, true, true));
    CHECK(SuppressWholeEntry(false, false, false));

    // Scalding Mornbrew: LimitTime 300 and the mug is already deliverable.
    CHECK(TimedTurnInFirst(300, true));
    CHECK(!TimedTurnInFirst(300, false));
    CHECK(!TimedTurnInFirst(0, true));

    // A partial objective stays. A finished count does not.
    CHECK(KeepPartialObjective(true, 1, 8));
    CHECK(KeepPartialObjective(true, 0, 5));
    CHECK(!KeepPartialObjective(true, 8, 8));
    CHECK(!KeepPartialObjective(false, 1, 8));

    std::cout << "QuestObjectiveUseTest passed\n";
    return 0;
}

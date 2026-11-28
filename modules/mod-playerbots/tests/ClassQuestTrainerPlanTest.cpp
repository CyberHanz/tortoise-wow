// Standalone C++17 test. Add modules/mod-playerbots/src to the include path.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/ClassQuestTrainerPlanTest.cpp -o ClassQuestTrainerPlanTest
#include "playerbot/ClassQuestTrainerPlan.h"

#include <cassert>

int main()
{
    using namespace ai::class_quest_trainer;

    assert(ActivityOf(kPurposeGrind, false) == Activity::Grind);
    assert(ActivityOf(kPurposeExplore, false) == Activity::Explore);
    assert(ActivityOf(kPurposeRpg, false) == Activity::Rpg);
    assert(ActivityOf(kPurposeQuestTaker, false) == Activity::QuestTaker);
    assert(ActivityOf(kPurposeQuestObjective, false) == Activity::QuestObjective);
    assert(ActivityOf(kPurposeTrainer, false) == Activity::Trainer);
    assert(ActivityOf(kPurposeGrind, true) == Activity::Trainer);

    assert(ClassPickupBeats(Activity::Grind, false));
    assert(ClassPickupBeats(Activity::Explore, false));
    assert(ClassPickupBeats(Activity::Rpg, false));
    assert(!ClassPickupBeats(Activity::Grind, true));
    assert(!ClassPickupBeats(Activity::QuestTaker, false));
    assert(!ClassPickupBeats(Activity::QuestObjective, false));
    assert(!ClassPickupBeats(Activity::QuestGiver, false));
    assert(!ClassPickupBeats(Activity::Trainer, false));
    assert(!ClassPickupBeats(Activity::Service, false));

    assert(MayInterruptForClassPickup(false, false, false, Activity::Grind, true, 120, 1000, 0));
    assert(!MayInterruptForClassPickup(true, false, false, Activity::Grind, true, 120, 1000, 0));
    assert(!MayInterruptForClassPickup(false, true, false, Activity::Grind, true, 120, 1000, 0));
    assert(!MayInterruptForClassPickup(false, false, true, Activity::Grind, true, 120, 1000, 0));
    assert(!MayInterruptForClassPickup(false, false, false, Activity::Grind, false, 120, 1000, 0));
    assert(!MayInterruptForClassPickup(false, false, false, Activity::Grind, true, 119, 1000, 0));
    assert(!MayInterruptForClassPickup(false, false, false, Activity::QuestTaker, true, 500, 1000, 0));
    assert(MayInterruptForClassPickup(false, false, false, Activity::Grind, true, 120, 1000, 400));
    assert(!MayInterruptForClassPickup(false, false, false, Activity::Grind, true, 120, 1000, 401));

    assert(MayInterruptForTrainer(false, false, false, Activity::Explore, true, true, 180, 2000, 1000));
    assert(!MayInterruptForTrainer(false, false, true, Activity::Explore, true, true, 180, 2000, 1000));
    assert(!MayInterruptForTrainer(false, false, false, Activity::Explore, true, false, 180, 2000, 1000));
    assert(!MayInterruptForTrainer(false, false, false, Activity::Trainer, true, true, 180, 2000, 1000));

    assert(CanAffordPartialTraining(50, 50, 1));
    assert(CanAffordPartialTraining(50, 10, 1));
    assert(!CanAffordPartialTraining(49, 50, 1));
    assert(!CanAffordPartialTraining(1000, 10, 0));
    assert(CanAffordPartialTraining(0, 0, 1));

    uint32 count = 0;
    uint32 cheapest = 0;
    NoteSpellCost(500, 400, count, cheapest);
    NoteSpellCost(100, 400, count, cheapest);
    NoteSpellCost(0, 400, count, cheapest);
    NoteSpellCost(900, 400, count, cheapest);
    assert(count == 2);
    assert(cheapest == 0);
    assert(CanAffordPartialTraining(400, cheapest, count));

    assert(TrainerSearchYards(0, 0) == 0.f);
    assert(TrainerSearchYards(1, 50) == kTrainerNearbyYards);
    assert(TrainerSearchYards(1, 0) == kTrainerNearbyYards);
    assert(TrainerSearchYards(1, kCheapSpellCopper) == kTrainerUsefulYards);
    assert(TrainerSearchYards(2, 50) == kTrainerUsefulYards);
    assert(kTrainerUsefulYards < 10000.f);

    assert(GateTravelRequest(false, "request travel target::4096", true, true) == RequestGate::Unchanged);
    assert(GateTravelRequest(true, "request travel target::4096", true, true) == RequestGate::Block);
    assert(GateTravelRequest(true, "request named travel target::trainer mount", true, true) == RequestGate::Block);
    assert(GateTravelRequest(true, "request quest travel target", true, false) == RequestGate::AllowClassInterrupt);
    assert(GateTravelRequest(true, "request quest travel target", false, false) == RequestGate::Block);
    assert(GateTravelRequest(true, "request named travel target::trainer class", false, true) == RequestGate::AllowTrainerInterrupt);
    assert(GateTravelRequest(true, "request named travel target::guild meeting", false, false) == RequestGate::Allow);
    assert(GateTravelRequest(true, "request named travel target::reagent vendor", false, false) == RequestGate::Allow);
    assert(GateTravelRequest(true, "request named travel target::guild order", false, false) == RequestGate::Allow);

    return 0;
}

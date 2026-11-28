#include "playerbot/playerbot.h"
#include "playerbot/ClassQuestTrainerPlan.h"
#include "playerbot/TravelMgr.h"

#include <ctime>

using namespace ai;

static_assert((uint32)TravelDestinationPurpose::QuestGiver == class_quest_trainer::kPurposeQuestGiver, "quest giver bit");
static_assert(((uint32)TravelDestinationPurpose::QuestAllObjective) == class_quest_trainer::kPurposeQuestObjective, "quest objective bits");
static_assert((uint32)TravelDestinationPurpose::QuestTaker == class_quest_trainer::kPurposeQuestTaker, "quest taker bit");
static_assert((uint32)TravelDestinationPurpose::GenericRpg == class_quest_trainer::kPurposeRpg, "rpg bit");
static_assert((uint32)TravelDestinationPurpose::Trainer == class_quest_trainer::kPurposeTrainer, "trainer bit");
static_assert((uint32)TravelDestinationPurpose::Grind == class_quest_trainer::kPurposeGrind, "grind bit");
static_assert((uint32)TravelDestinationPurpose::Explore == class_quest_trainer::kPurposeExplore, "explore bit");

class_quest_trainer::TravelInterruptSnapshot class_quest_trainer::ReadTravelInterrupt(::PlayerbotAI* ai)
{
    using namespace class_quest_trainer;
    TravelInterruptSnapshot snap;
    if (!ai || !ai->GetAiObjectContext())
        return snap;

    AiObjectContext* context = ai->GetAiObjectContext();
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target)
        return snap;

    uint8 const status = uint8(target->GetStatus());
    bool const canYield = status == uint8(TravelStatus::TRAVEL_STATUS_READY) || status == uint8(TravelStatus::TRAVEL_STATUS_TRAVEL);
    if (!canYield)
        return snap;

    uint32 purpose = 0;
    if (target->GetDestination())
        purpose = uint32(target->GetDestination()->GetPurpose());

    int32 const expiredMs = target->GetExpiredTime();
    uint32 const ageSeconds = expiredMs < 0 ? kMinTargetAgeSeconds : uint32(expiredMs / 1000);
    uint32 const nowSec = uint32(time(nullptr));
    int32 const classAt = AI_VALUE2(int32, "manual int", "class quest interrupt at");
    int32 const trainerAt = AI_VALUE2(int32, "manual int", "trainer interrupt at");
    Activity const activity = ActivityOf(purpose, target->IsClassTrainerTravel());
    bool const nearbyTurnIn = AI_VALUE(bool, "has nearby quest taker");
    bool const nearbyGiver = AI_VALUE(bool, "nearby class quest giver");
    bool const nearbyTrainer = AI_VALUE(bool, "nearby class trainer");

    snap.mayClass = MayInterruptForClassPickup(target->IsForced(), target->IsGroupCopy(), nearbyTurnIn, activity,
        nearbyGiver, ageSeconds, nowSec, classAt > 0 ? uint32(classAt) : 0u);
    snap.mayTrainer = MayInterruptForTrainer(target->IsForced(), target->IsGroupCopy(), nearbyTurnIn, activity,
        nearbyTrainer, true, ageSeconds, nowSec, trainerAt > 0 ? uint32(trainerAt) : 0u);
    return snap;
}

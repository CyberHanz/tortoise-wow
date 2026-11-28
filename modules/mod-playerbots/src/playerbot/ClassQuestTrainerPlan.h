#pragma once

// CLASS_QUEST_TRAINER_PLAN_20261121
//
// Class-quest pickups and class-trainer visits. No Player, Quest or map
// dependency, so the rules can be checked without the server.
//
// A pickup beats grind, explore and aimless RPG. It does not beat a nearby
// turn-in, a quest the bot is already walking, a vendor/repair/mail trip,
// a trainer trip, a forced order or a group copy. An active trip is only
// dropped once it has been underway for two minutes, and the same kind of
// interrupt then waits ten minutes, so the bot does not walk back and forth.
//
// Trainer search distance is the caller's concern: one cheap spell stays
// close; several spells, or one that costs at least ten silver, may use the
// longer useful range. An existing facility cap is applied by the caller and
// is never widened here. Spells are still bought one by one at the trainer.

#include <cstdint>
#include <string>

// The real class lives in the global namespace (PlayerbotAI.h). A forward
// declaration inside namespace ai would be a different, incomplete type.
class PlayerbotAI;

namespace ai
{
    namespace class_quest_trainer
    {
        constexpr uint32_t kInterruptCooldownSeconds = 600;
        constexpr uint32_t kMinTargetAgeSeconds = 120;
        constexpr float kTrainerNearbyYards = 800.f;
        constexpr float kTrainerUsefulYards = 2000.f;
        constexpr uint32_t kCheapSpellCopper = 1000;

        constexpr uint32_t kPurposeQuestGiver = 1u << 0;
        constexpr uint32_t kPurposeQuestObjective = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);
        constexpr uint32_t kPurposeQuestTaker = 1u << 5;
        constexpr uint32_t kPurposeRpg = 1u << 6;
        constexpr uint32_t kPurposeTrainer = 1u << 7;
        constexpr uint32_t kPurposeService = (1u << 8) | (1u << 9) | (1u << 10) | (1u << 11);
        constexpr uint32_t kPurposeGrind = 1u << 12;
        constexpr uint32_t kPurposeExplore = 1u << 18;

        enum class Activity : uint8_t
        {
            None = 0,
            Grind,
            Explore,
            Rpg,
            QuestGiver,
            QuestObjective,
            QuestTaker,
            Trainer,
            Service,
            Other
        };

        enum class RequestGate : uint8_t
        {
            Unchanged = 0,
            Allow,
            Block,
            AllowClassInterrupt,
            AllowTrainerInterrupt
        };

        struct TravelInterruptSnapshot
        {
            bool mayClass = false;
            bool mayTrainer = false;
        };

        inline Activity ActivityOf(uint32_t purpose, bool classTrainer)
        {
            if (classTrainer || (purpose & kPurposeTrainer))
                return Activity::Trainer;
            if (purpose & kPurposeQuestTaker)
                return Activity::QuestTaker;
            if (purpose & kPurposeQuestObjective)
                return Activity::QuestObjective;
            if (purpose & kPurposeQuestGiver)
                return Activity::QuestGiver;
            if (purpose & kPurposeService)
                return Activity::Service;
            if (purpose & kPurposeGrind)
                return Activity::Grind;
            if (purpose & kPurposeExplore)
                return Activity::Explore;
            if (purpose & kPurposeRpg)
                return Activity::Rpg;
            return purpose ? Activity::Other : Activity::None;
        }

        inline bool InterruptibleActivity(Activity activity)
        {
            return activity == Activity::Grind || activity == Activity::Explore || activity == Activity::Rpg;
        }

        inline bool CooldownReady(uint32_t nowSec, uint32_t lastSec)
        {
            if (lastSec == 0 || nowSec < lastSec)
                return true;
            return nowSec - lastSec >= kInterruptCooldownSeconds;
        }

        inline bool TargetOldEnough(uint32_t ageSeconds)
        {
            return ageSeconds >= kMinTargetAgeSeconds;
        }

        inline bool ClassPickupBeats(Activity current, bool nearbyTurnIn)
        {
            if (nearbyTurnIn)
                return false;
            return InterruptibleActivity(current);
        }

        inline bool MayInterruptForClassPickup(bool forced, bool groupCopy, bool nearbyTurnIn, Activity current,
            bool giverNearby, uint32_t ageSeconds, uint32_t nowSec, uint32_t lastSec)
        {
            if (forced || groupCopy || !giverNearby)
                return false;
            if (!ClassPickupBeats(current, nearbyTurnIn))
                return false;
            if (!TargetOldEnough(ageSeconds))
                return false;
            return CooldownReady(nowSec, lastSec);
        }

        inline bool MayInterruptForTrainer(bool forced, bool groupCopy, bool nearbyTurnIn, Activity current,
            bool trainerNearby, bool canAffordPartial, uint32_t ageSeconds, uint32_t nowSec, uint32_t lastSec)
        {
            if (forced || groupCopy || nearbyTurnIn || !trainerNearby || !canAffordPartial)
                return false;
            if (!InterruptibleActivity(current))
                return false;
            if (!TargetOldEnough(ageSeconds))
                return false;
            return CooldownReady(nowSec, lastSec);
        }

        // moneyAfterReserves is what FreeMoneyFor spells already leaves after
        // the other reserves. cheapestCost 0 is a trainer spell the game lists
        // at no charge; it may start a short visit, and Learn() still applies
        // the real price.
        inline bool CanAffordPartialTraining(uint32_t moneyAfterReserves, uint32_t cheapestCost, uint32_t affordableCount)
        {
            return affordableCount > 0 && moneyAfterReserves >= cheapestCost;
        }

        inline void NoteSpellCost(uint32_t cost, uint32_t moneyAfterReserves, uint32_t& count, uint32_t& cheapest)
        {
            if (cost > moneyAfterReserves)
                return;
            ++count;
            if (count == 1 || cost < cheapest)
                cheapest = cost;
        }

        // 0 when nothing can be paid for. One spell under ten silver stays
        // inside the nearby range. The caller mins this with a facility cap.
        inline float TrainerSearchYards(uint32_t affordableCount, uint32_t cheapestCost)
        {
            if (affordableCount == 0)
                return 0.f;
            bool const onlyCheap = affordableCount == 1 && cheapestCost < kCheapSpellCopper;
            return onlyCheap ? kTrainerNearbyYards : kTrainerUsefulYards;
        }

        inline bool IsQuestTravelRequest(std::string const& key)
        {
            return key == "request quest travel target";
        }

        inline bool IsClassTrainerRequest(std::string const& key)
        {
            return key == "request named travel target::trainer class";
        }

        // hasTarget: an active trip blocks a new request, except the three
        // named trips that already had an exception, and a class-quest or
        // class-trainer interrupt the snapshot allowed.
        inline RequestGate GateTravelRequest(bool hasTarget, std::string const& key, bool mayClass, bool mayTrainer)
        {
            if (!hasTarget)
                return RequestGate::Unchanged;
            if (key.find("guild meeting") != std::string::npos)
                return RequestGate::Allow;
            if (key.find("reagent vendor") != std::string::npos)
                return RequestGate::Allow;
            if (key.find("guild order") != std::string::npos)
                return RequestGate::Allow;
            if (mayClass && IsQuestTravelRequest(key))
                return RequestGate::AllowClassInterrupt;
            if (mayTrainer && IsClassTrainerRequest(key))
                return RequestGate::AllowTrainerInterrupt;
            return RequestGate::Block;
        }

        TravelInterruptSnapshot ReadTravelInterrupt(PlayerbotAI* ai);
    }
}

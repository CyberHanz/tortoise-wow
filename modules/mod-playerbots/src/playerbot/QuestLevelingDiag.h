#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class Player;
class Quest;

namespace ai
{
    class TravelDestination;
    class TravelTarget;
    class PlayerTravelInfo;
    class WorldPosition;

    // Diagnostics only. They do not change travel, quest, relocation, or XP.
    // Grep: [TravelPick] [TravelApply] [TravelMove] [QuestTurnIn] [Relocate] [TurnInResult] [FactoryLevel] [XpGate]
    // Ravanne guid 970 and Malurith guid 2190 are logged on a shorter interval.
    namespace QuestLevelingDiag
    {
        struct PartitionStats
        {
            uint32 impossible = 0;
            uint32 unreachable = 0;
            uint32 destRange = 0;
            uint32 noPartition = 0;
            uint32 rejectLevel = 0;
            uint32 rejectLevelUnknown = 0;
            uint32 rejectDistance = 0;
            uint32 rejectUnsafe = 0; // DRT_REQ_DIAG_20261127
            uint32 destinations = 0; // DRT_REQ_DIAG_20261127
            uint32 kept = 0;
            float nearestKept = -1.f;
            uint32 nearestKeptMap = 0;
            float nearestKeptX = 0.f;
            float nearestKeptY = 0.f;
            float nearestKeptZ = 0.f;
            float nearestReject = -1.f;
            uint32 nearestRejectMap = 0;
            char const* firstImpossible = "none";
        };

        struct BotPlace
        {
            std::string name;
            std::string zone;
            uint32 guid = 0;
            uint32 level = 0;
            uint32 map = 0;
            uint32 zoneId = 0;
            uint32 active = 0;
            uint32 finished = 0;
            uint32 xp = 0;
            uint32 levelTime = 0;
            bool turnInOnly = false;
            bool xpOn = false;
            bool hardcore = false;
        };

        struct TurnInMeta
        {
            uint32 questId = 0;
            std::string title;
            char const* reason = "ok";
            int32 zoneOrSort = 0;
            float range = 0.f;
            bool fetched = false;
        };

        bool IsFocusBot(uint32 guid);
        bool Allow(uint32 guid, uint32 channel, uint32 intervalMs);

        char const* RewardBlockReason(Player* bot, Quest const* quest);
        BotPlace MakePlace(Player* bot, bool turnInOnly);
        void CountQuests(Player* bot, uint32& active, uint32& finished);

        void LogTravelPick(Player* bot, std::string const& winner, float winnerRelevance,
            std::vector<std::pair<std::string, float>> const& triggered);
        void LogTurnIn(char const* source, BotPlace const& place, TurnInMeta const& meta, PartitionStats const* stats);
        void LogRelocate(Player* bot, char const* reason, uint32 newMap, float x, float y, float z, bool rpgCooldown);
        void LogTurnInResult(Player* bot, Quest const* quest, bool rewarded, int32 rewardIndex, char const* detail);
        void LogFactoryLevel(Player* bot, char const* path, uint32 newLevel, uint32 oldXp, bool resetXp);
        void LogTakerInactive(Player* bot, TravelDestination* dest);

        // First rejection of one quest-travel search. Later points do not overwrite it.
        struct TravelApplyNote
        {
            bool set = false;
            bool active = false;
            char const* reason = nullptr;
            uint32 questId = 0;
            int32 entry = 0;
            float dist = -1.f;

            void Note(bool isActive, char const* nextReason, uint32 quest, int32 destEntry, float distance)
            {
                if (set)
                    return;
                set = true;
                active = isActive;
                reason = nextReason;
                questId = quest;
                entry = destEntry;
                dist = distance;
            }
        };

        char const* TakerInactiveClause(Player* bot, TravelDestination* dest);
        void LogTravelApply(Player* bot, uint32 questId, int32 entry, bool active, char const* reason, float dist);
        void LogTravelMove(Player* bot, uint32 questId, int32 entry, char const* reason, float dist, float cutoff = -1.f);
        void LogTravelMoveTarget(Player* bot, char const* reason, float dist, float cutoff = -1.f, WorldPosition const* end = nullptr);
        void MaybeProbeFocusBot(Player* bot);

        // TRAVEL_STEP_DIAG_20261015 - focus bots only (IsFocusBot), logging only.
        // [TravelStep]   non-combat tick summary, at most once per 10 s per bot:
        //                winning actions + relevance, what happened to
        //                "move to travel target", MoveTo results + retry counter.
        // [TravelStatus] every status change of the bot's own travel target,
        //                never throttled, with source and exact reason.
        enum class MttOutcome : uint8
        {
            Absent = 0,      // not in the queue this tick
            NotReached,      // queued, but another action ended the tick first
            Useless,         // isUseful() == false (reason via NoteMttUseless)
            Impossible,      // isPossible() == false
            MultiplierZero,  // a multiplier set its relevance to 0
            Requeued,        // multiplier lowered it below the next basket
            Prereq,          // prerequisites pushed first
            Backoff,         // failed-action backoff suppressed it
            ExecutedOk,
            ExecutedFailed,
            Count
        };

        struct TravelTickNote
        {
            bool executed = false;
            std::string winner;
            float winnerRelevance = 0.f;
            bool mttSeen = false;
            MttOutcome mtt = MttOutcome::Absent;
            float mttRelevance = 0.f;

            void Mtt(MttOutcome outcome, float relevance)
            {
                mttSeen = true;
                mtt = outcome;
                mttRelevance = relevance;
            }
        };

        // Called once at the end of every non-combat DoNextAction of a focus bot.
        void EndTravelTick(Player* bot, TravelTickNote const& note);
        // Last reason MoveToTravelTargetAction::isUseful returned false.
        void NoteMttUseless(Player* bot, char const* reason);
        // Result of one MoveToTravelTargetAction::Execute.
        void NoteTravelMove(Player* bot, char const* result, float dist, uint32 moveRetry);
        // Hook from TravelTarget::SetStatus (focus bots only, own target only).
        void OnTravelStatusSet(Player* bot, TravelTarget const* target, uint8 oldStatus, uint8 newStatus);

        // JARVEN_DIAG_20261102 - focus bots only, logging only.
        // NoteMoveTo2: the return point of MovementAction::MoveTo2 (same
        // thread; reason nullptr clears). LogTravelMoveResult: one
        // [TravelMoveResult] line per failed "move to travel target" (max
        // 1/s), per OK without a new move (max 1/5 s) and per group wait
        // (max 1/5 s), with the MoveTo2 reason, approach point, LOS and a
        // native PathFinder probe to the approach point and the destination.
        void NoteMoveTo2(Player* bot, char const* reason, char const* detail = nullptr);
        void LogTravelMoveResult(Player* bot, TravelTarget* target, bool moved, char const* reasonOverride,
            std::string const& detailOverride, float px, float py, float pz, bool losChosen, bool losAtNpc);

        // Names the reason for status changes made while it is alive (same
        // thread). Does nothing when `active` is false. Nested guards restore
        // the outer reason.
        class TravelStatusReason
        {
        public:
            TravelStatusReason(bool active, char const* source, char const* reason, std::string detail = std::string());
            ~TravelStatusReason();
            TravelStatusReason(TravelStatusReason const&) = delete;
            TravelStatusReason& operator=(TravelStatusReason const&) = delete;
        private:
            bool m_active;
            char const* m_prevSource = nullptr;
            char const* m_prevReason = nullptr;
            std::string m_prevDetail;
        };

        bool PartitionProbeArmed();
        void ArmPartitionProbe();
        PartitionStats ConsumePartitionProbe();
        void DisarmPartitionProbe();

        // Arms the thread-local probe for one GetPartitions call and always
        // disarms it, even if the search throws. std::async may run on a
        // reused pool thread, so an armed flag left behind would make later,
        // unrelated searches on that thread count into a stale probe.
        struct PartitionProbeScope
        {
            explicit PartitionProbeScope(bool arm) : armed(arm) { if (armed) ArmPartitionProbe(); }
            ~PartitionProbeScope() { if (armed) DisarmPartitionProbe(); }
            PartitionProbeScope(PartitionProbeScope const&) = delete;
            PartitionProbeScope& operator=(PartitionProbeScope const&) = delete;
            bool armed;
        };
        void NoteImpossible(TravelDestination* dest, PlayerTravelInfo const& info);
        void NoteUnreachable();
        void NoteDestRange(float distance);
        void NoteNoPartition();
        void NoteLevel(WorldPosition const* pos, float distance);
        void NoteDistance(WorldPosition const* pos, float distance);
        void NoteKept(WorldPosition const* pos, float distance);
        // DRT_REQ_DIAG_20261127 (TEMP): counters and reason read-out for DeeprunRequestDiag.h.
        void NoteUnsafe();
        void NoteDestinations(uint32 count);
        char const* CurrentStatusSource();
        char const* CurrentStatusReason();
    }
}

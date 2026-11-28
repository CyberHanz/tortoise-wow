#include "playerbot/playerbot.h"
#include "LlmBehaviorDirector.h"
#include "playerbot/ExplorationQuestTravel.h" // NEED_QUEST_OBJECTIVE_SPLIT_20261106

#include "PlayerbotAIConfig.h"
#include "PlayerbotLLMInterface.h"
#include "LlmBehaviorTransport.h"
#include "PlayerbotTextMgr.h"
#include "RandomPlayerbotMgr.h"
#include "TravelMgr.h"
#include "QuestLevelingDiag.h" // TRAVEL_STEP_DIAG_20261015
#include "DeathLoopGuard.h"
#include "strategy/values/TravelValues.h"
#include "Formulas.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstring>
#include <locale>
#include <sstream>
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include <unordered_map>
#include <vector>

using namespace ai;

namespace
{
    enum LlmBehaviorEvent : uint32
    {
        LLM_EVENT_TARGET_ENDED   = 1 << 0,
        LLM_EVENT_TARGET_FAILING = 1 << 1,
        LLM_EVENT_IDLE           = 1 << 2,
        LLM_EVENT_QUEST_COMPLETE = 1 << 3,
        LLM_EVENT_LEVEL_UP       = 1 << 4,
        LLM_EVENT_BAGS_FULL      = 1 << 5,
        LLM_EVENT_DURABILITY_LOW = 1 << 6,
        LLM_EVENT_DIED           = 1 << 7,
        LLM_EVENT_NEW_ZONE       = 1 << 8,
        LLM_EVENT_GROUP_CHANGE   = 1 << 9,
        // Quest plan only (AiPlayerbot.LlmBehavior.QuestPlan.Enable).
        LLM_EVENT_QUEST_LOG_CHANGED = 1 << 10,  // a quest was taken, handed in or dropped
        LLM_EVENT_MAP_CHANGE     = 1 << 11,
        LLM_EVENT_PLAN_EXHAUSTED = 1 << 12,     // no step of the plan is valid any more
        LLM_EVENT_COUNT          = 13
    };

    const char* const llmEventNames[LLM_EVENT_COUNT] =
    {
        "target_ended",
        "target_failing",
        "idle",
        "quest_complete",
        "level_up",
        "bags_full",
        "durability_low",
        "died",
        "new_zone",
        "group_change",
        "quest_log_changed",
        "map_change",
        "plan_exhausted"
    };

    // An event that could not be turned into a request for this long (bot in
    // combat, dead, endpoint in backoff) is no longer worth a decision.
    const uint32 LLM_EVENT_MAX_AGE_MS = 120 * IN_MILLISECONDS;

    // Moving at least this far counts as progress for the idle check.
    const float LLM_PROGRESS_DISTANCE = 20.0f;

    const uint32 LLM_MIN_DECISION_TTL = 10;

    // Cooldown put on a travel target the director gives up on. SetStatus()
    // alone uses the destination's own cooldown delay. That is a minute for
    // most destinations, exactly as long as a default decision lives, so the
    // "avoid" would be over by the time the bot chooses again. This is the
    // second the tree uses wherever a target has to be chosen again right
    // away (reset, repop, a changed focus-quest list); the travel status check
    // runs every 5 seconds, so that is when it takes effect.
    const uint32 LLM_AVOID_COOLDOWN_MS = 1 * IN_MILLISECONDS;
    const uint32 LLM_MAX_PROMPT_QUESTS = 10;

    std::string LlmEventNames(uint32 events)
    {
        std::string names;
        for (uint32 i = 0; i < LLM_EVENT_COUNT; ++i)
        {
            if (!(events & (1u << i)))
                continue;

            if (!names.empty())
                names += ",";

            names += llmEventNames[i];
        }

        return names;
    }

    const char* LlmClassName(uint8 classId)
    {
        switch (classId)
        {
            case CLASS_WARRIOR: return "warrior";
            case CLASS_PALADIN: return "paladin";
            case CLASS_HUNTER:  return "hunter";
            case CLASS_ROGUE:   return "rogue";
            case CLASS_PRIEST:  return "priest";
            case CLASS_SHAMAN:  return "shaman";
            case CLASS_MAGE:    return "mage";
            case CLASS_WARLOCK: return "warlock";
            case CLASS_DRUID:   return "druid";
            default:            return "unknown";
        }
    }

    const char* LlmTravelStatusName(TravelStatus status)
    {
        switch (status)
        {
            case TravelStatus::TRAVEL_STATUS_PREPARE:  return "searching";
            case TravelStatus::TRAVEL_STATUS_READY:    return "ready";
            case TravelStatus::TRAVEL_STATUS_TRAVEL:   return "traveling";
            case TravelStatus::TRAVEL_STATUS_WORK:     return "working";
            case TravelStatus::TRAVEL_STATUS_COOLDOWN: return "cooldown";
            case TravelStatus::TRAVEL_STATUS_EXPIRED:  return "expired";
            default:                                   return "none";
        }
    }

    bool LlmIsTravelActive(TravelStatus status)
    {
        return status == TravelStatus::TRAVEL_STATUS_READY
            || status == TravelStatus::TRAVEL_STATUS_TRAVEL
            || status == TravelStatus::TRAVEL_STATUS_WORK;
    }

    // "timeout" / "http_error" / "unreachable" for the log line.
    const char* LlmTransportResultName(const char* reason)
    {
        if (strstr(reason, "timeout"))
            return "timeout";

        if (strstr(reason, "HTTP"))
            return "http_error";

        return "unreachable";
    }

    uint32 LlmMinIntervalMs()
    {
        return std::max<uint32>(1, sPlayerbotAIConfig.llmBehaviorMinDecisionInterval) * IN_MILLISECONDS;
    }

    const char* const llmSkipReasonNames[] =
    {
        "queue_full",
        "rate_limit"
    };

    // After a failed request the bot waits longer before it asks again:
    // the minimum interval doubled per consecutive failure, capped.
    void LlmRegisterFailure(LlmBehaviorBotState& state)
    {
        if (state.failureCount < 8)
            ++state.failureCount;

        uint64 const cooldown = uint64(LlmMinIntervalMs()) << state.failureCount;
        uint64 const cap = uint64(std::max<uint32>(sPlayerbotAIConfig.llmBehaviorFailureBackoffMax, sPlayerbotAIConfig.llmBehaviorMinDecisionInterval)) * IN_MILLISECONDS;

        state.cooldownMs = uint32(std::min<uint64>(cooldown, cap));
    }

    // Machine-driven bots only. A bot that answers to a real player follows
    // that player, not a director.
    bool LlmIsMachineDriven(PlayerbotAI* botAI)
    {
        // AiPlayerbot.LlmBehavior.FocusGuid: when set, only that bot asks;
        // every other bot is treated as not machine-driven and stays native.
        if (sPlayerbotAIConfig.llmBehaviorFocusGuid && botAI->GetBot()->GetGUIDLow() != sPlayerbotAIConfig.llmBehaviorFocusGuid)
            return false;

        return sRandomPlayerbotMgr.IsFreeBot(botAI->GetBot()) && !botAI->IsRealPlayer() && !botAI->HasRealPlayerMaster();
    }

    // ---- Quest plan (AiPlayerbot.LlmBehavior.QuestPlan.*) ----

    // Distances taken from ChooseTravelTargetAction::travelPartitions
    // (100, 250, 500, ...): "on the way" is the second band, "same cluster"
    // the third.
    const float LLM_PLAN_DETOUR_RANGE = 250.0f;
    const float LLM_PLAN_CLUSTER_RANGE = 500.0f;

    struct LlmQuestCandidate
    {
        LlmPlanStep step;
        Quest const* quest = nullptr;
        bool classQuest = false;
        MaNGOS::XP::XPColorChar color = MaNGOS::XP::GRAY;
        uint32 level = 0;
        int32 score = 0;
        float distance = 0.0f;
        WorldPosition point;
        char cluster = 'A';
    };

    const char* LlmColorName(MaNGOS::XP::XPColorChar color)
    {
        switch (color)
        {
            case MaNGOS::XP::RED:    return "red";
            case MaNGOS::XP::ORANGE: return "orange";
            case MaNGOS::XP::YELLOW: return "yellow";
            case MaNGOS::XP::GREEN:  return "green";
            default:                 return "gray";
        }
    }

    // Native validity of one step; see LlmBehaviorDirector::CheckQuestStep.
    bool LlmCheckQuestStep(PlayerbotAI* botAI, const PlayerTravelInfo& info, const LlmPlanStep& step, float* distanceOut, WorldPosition* pointOut)
    {
        Player* bot = botAI->GetBot();
        AiObjectContext* context = botAI->GetAiObjectContext();
        Quest const* quest = sObjectMgr.GetQuestTemplate(step.questId);

        if (!quest)
            return false;

        uint32 const level = bot->GetLevel();
        bool const inLog = bot->FindQuestSlot(step.questId) < MAX_QUEST_LOG_SIZE;
        std::vector<TravelDestinationPurpose> purposes;
        float range = 0.0f;

        switch (step.kind)
        {
            case LlmPlanStepKind::TURN_IN:
                if (!inLog || !bot->CanRewardQuest(quest, false))
                    return false;

                purposes.push_back(TravelDestinationPurpose::QuestTaker);
                range = ActiveQuestSearchRange(level);
                break;

            case LlmPlanStepKind::OBJECTIVE:
                if (!inLog || bot->GetQuestStatus(step.questId) != QUEST_STATUS_INCOMPLETE || bot->CanRewardQuest(quest, false))
                    return false;

                // The objectives RequestQuestTravelTargetAction would search for.
                for (uint32 objective = 0; objective < 4; ++objective)
                {
                    std::vector<std::string> qualifier = { std::to_string(step.questId), std::to_string(objective) };

                    if (AI_VALUE2(bool, "group or", "following party,need quest objective::" + Qualified::MultiQualify(qualifier, ",")))
                        purposes.push_back(TravelDestinationPurpose(1 << (objective + 1)));
                }
                // NEED_QUEST_OBJECTIVE_SPLIT_20261106
                {
                    auto const st = bot->getQuestStatusMap().find(step.questId);
                    if (st != bot->getQuestStatusMap().end() &&
                        exploration_quest_travel::FetchQuestObjective1ForExplore(
                            exploration_quest_travel::NeedsExploreObjective(
                                quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
                                st->second.m_status == QUEST_STATUS_INCOMPLETE,
                                st->second.m_explored)))
                        purposes.push_back(TravelDestinationPurpose::QuestObjective1);
                }

                range = ActiveQuestSearchRange(level);
                break;

            case LlmPlanStepKind::PICKUP:
                // Class quests only, and never red.
                if (inLog || !quest->GetRequiredClasses() || bot->GetQuestStatus(step.questId) != QUEST_STATUS_NONE)
                    return false;

                if (MaNGOS::XP::GetColorCode(level, bot->GetQuestLevelForPlayer(quest)) == MaNGOS::XP::RED)
                    return false;

                // Prerequisites, chains, class, race, level, reputation: the core decides.
                if (!bot->SatisfyQuestLog(false) || !bot->CanTakeQuest(quest, false))
                    return false;

                purposes.push_back(TravelDestinationPurpose::QuestGiver);
                range = QuestGiverSearchRange(level);
                break;

            default:
                return false;
        }

        WorldPosition const botPos(bot);
        float best = FLT_MAX;
        WorldPosition* bestPoint = nullptr;

        // TEMPLATE_RANGE_C1_20261025: organic TESTBOTs also consider destinations
        // from templates above the legacy RNDBOT range.
        bool const seesExtension = template_range::SeesTemplateExtension(bot);
        for (TravelDestinationPurpose purpose : purposes)
        for (int pass = 0; pass < (seesExtension ? 2 : 1); ++pass)
        {
            const DestinationList* destinations = pass == 0 ? sTravelMgr.GetQuestDestinations(purpose, step.questId)
                                                            : sTravelMgr.GetOrganicOnlyQuestDestinations(purpose, step.questId);

            if (!destinations)
                continue;

            for (TravelDestination* destination : *destinations)
            {
                // The destination's own rules, as the native search and
                // SetBestTarget apply them.
                if (!destination->IsPossible(info) || !destination->IsActive(bot, info))
                    continue;

                WorldPosition* point = destination->GetClosestPoint(botPos);

                if (!point || point->getMapId() != bot->GetMapId())
                    continue;

                float const distance = point->distance(botPos);

                if (distance > range || distance >= best)
                    continue;

                if (!TravelMgr::IsLocationLevelValid(*point, info, (uint32)purpose) || TravelMgr::IsLocationClearlyTooHigh(*point, level))
                    continue;

                // Death loop guard: no plan step toward a spot the bot keeps
                // dying at. SetBestTarget applies the full check (route included)
                // to whatever the step's search returns; this only keeps such a
                // step out of the plan.
                if (sPlayerbotAIConfig.deathLoop.enabled)
                {
                    DeathLoopState* deathLoop = AI_VALUE(DeathLoopState*, "death loop");
                    time_t const now = time(nullptr);
                    if (deathLoop->IsDestinationAvoided(destination, now) ||
                        deathLoop->ZoneAt(point->getMapId(), point->getX(), point->getY(), now, sPlayerbotAIConfig.deathLoop.avoidRadius))
                        continue;
                }

                best = distance;
                bestPoint = point;
            }
        }

        if (!bestPoint)
            return false;

        if (distanceOut)
            *distanceOut = best;

        if (pointOut)
            *pointOut = *bestPoint;

        return true;
    }

    // Class quests per class mask bit, built once from the quest templates.
    const std::vector<uint32>& LlmClassQuests(uint32 classMask)
    {
        static const std::unordered_map<uint32, std::vector<uint32>> classQuests = []()
        {
            std::unordered_map<uint32, std::vector<uint32>> result;

            for (auto const& entry : sObjectMgr.GetQuestTemplates())
            {
                Quest const* quest = entry.second.get();

                if (!quest || !quest->GetRequiredClasses())
                    continue;

                for (uint32 bit = 0; bit < 32; ++bit)
                    if (quest->GetRequiredClasses() & (1u << bit))
                        result[1u << bit].push_back(quest->GetQuestId());
            }

            for (auto& classEntry : result)
                std::sort(classEntry.second.begin(), classEntry.second.end());

            return result;
        }();

        static const std::vector<uint32> none;

        auto const it = classQuests.find(classMask);
        return it != classQuests.end() ? it->second : none;
    }

    // All native valid quest candidates, ranked, at most
    // LLM_MAX_OFFERED_QUESTS. turnInMode: something can be handed in, so the
    // native quest travel hands in first.
    void LlmCollectQuestCandidates(PlayerbotAI* botAI, std::vector<LlmQuestCandidate>& out, bool& turnInMode)
    {
        Player* bot = botAI->GetBot();
        PlayerTravelInfo const info(bot);
        uint32 const level = bot->GetLevel();
        std::vector<LlmQuestCandidate> all;

        auto consider = [&](uint32 questId, LlmPlanStepKind kind)
        {
            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

            if (!quest)
                return;

            LlmQuestCandidate candidate;
            candidate.step.questId = questId;
            candidate.step.kind = kind;
            candidate.quest = quest;

            if (!LlmCheckQuestStep(botAI, info, candidate.step, &candidate.distance, &candidate.point))
                return;

            candidate.classQuest = quest->GetRequiredClasses() != 0;
            candidate.level = bot->GetQuestLevelForPlayer(quest);
            candidate.color = MaNGOS::XP::GetColorCode(level, candidate.level);

            // Red only as a turn-in: the work is done.
            if (candidate.color == MaNGOS::XP::RED && kind != LlmPlanStepKind::TURN_IN)
                return;

            all.push_back(candidate);
        };

        // The whole quest log.
        for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 const questId = bot->GetQuestSlotQuestId(slot);

            if (!questId)
                continue;

            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

            if (!quest)
                continue;

            if (bot->CanRewardQuest(quest, false))
                consider(questId, LlmPlanStepKind::TURN_IN);
            else if (bot->GetQuestStatus(questId) == QUEST_STATUS_INCOMPLETE)
                consider(questId, LlmPlanStepKind::OBJECTIVE);
        }

        // Class quests not taken yet. Cheap checks first; CheckQuestStep
        // does the rest.
        if (bot->SatisfyQuestLog(false))
        {
            for (uint32 questId : LlmClassQuests(bot->GetClassMask()))
            {
                if (bot->GetQuestStatus(questId) != QUEST_STATUS_NONE)
                    continue;

                Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

                if (!quest || quest->GetMinLevel() > level)
                    continue;

                if (!sTravelMgr.GetQuestDestinations(TravelDestinationPurpose::QuestGiver, questId))
                    continue;

                consider(questId, LlmPlanStepKind::PICKUP);
            }
        }

        turnInMode = std::any_of(all.begin(), all.end(), [](const LlmQuestCandidate& c) { return c.step.kind == LlmPlanStepKind::TURN_IN; });

        // Hand-in mode: turn-ins, plus objectives and pickups on the way,
        // within LLM_PLAN_DETOUR_RANGE of the bot or of a turn-in.
        if (turnInMode)
        {
            std::vector<LlmQuestCandidate> kept;

            for (const LlmQuestCandidate& candidate : all)
            {
                bool onTheWay = candidate.step.kind == LlmPlanStepKind::TURN_IN || candidate.distance <= LLM_PLAN_DETOUR_RANGE;

                for (const LlmQuestCandidate& turnIn : all)
                {
                    if (onTheWay)
                        break;

                    if (turnIn.step.kind == LlmPlanStepKind::TURN_IN && candidate.point.distance(turnIn.point) <= LLM_PLAN_DETOUR_RANGE)
                        onTheWay = true;
                }

                if (onTheWay)
                    kept.push_back(candidate);
            }

            all.swap(kept);
        }

        // Ranking: kind, class quest, then the core's level colour.
        uint32 const grayLevel = MaNGOS::XP::GetGrayLevel(level);

        for (LlmQuestCandidate& candidate : all)
        {
            int32 score = candidate.step.kind == LlmPlanStepKind::TURN_IN ? 2000 : (candidate.step.kind == LlmPlanStepKind::OBJECTIVE ? 500 : 450);

            if (candidate.classQuest)
                score += 300;

            switch (candidate.color)
            {
                case MaNGOS::XP::YELLOW: score += 200; break;
                case MaNGOS::XP::GREEN:  score += 180; break;
                case MaNGOS::XP::ORANGE: score += 40;  break;
                case MaNGOS::XP::GRAY:
                    // Lower the further it lies below the gray level.
                    score += std::max<int32>(-200, 100 - 25 * (int32(grayLevel) - int32(candidate.level)));
                    break;
                default: break;
            }

            candidate.score = score;
        }

        auto const byRank = [](const LlmQuestCandidate& a, const LlmQuestCandidate& b)
        {
            if (a.score != b.score)
                return a.score > b.score;

            if (a.level != b.level)
                return a.level > b.level;

            return a.step.questId < b.step.questId;
        };

        std::sort(all.begin(), all.end(), byRank);

        // Tie-break: close to a better ranked candidate.
        for (size_t i = 1; i < all.size(); ++i)
            for (size_t j = 0; j < i; ++j)
                if (all[i].point.distance(all[j].point) <= LLM_PLAN_DETOUR_RANGE)
                {
                    all[i].score += 50;
                    break;
                }

        std::stable_sort(all.begin(), all.end(), byRank);

        if (all.size() > LLM_MAX_OFFERED_QUESTS)
            all.resize(LLM_MAX_OFFERED_QUESTS);

        // Clusters: joined to the first better ranked candidate in range.
        char nextCluster = 'A';
        for (size_t i = 0; i < all.size(); ++i)
        {
            all[i].cluster = 0;

            for (size_t j = 0; j < i; ++j)
                if (all[i].point.distance(all[j].point) <= LLM_PLAN_CLUSTER_RANGE)
                {
                    all[i].cluster = all[j].cluster;
                    break;
                }

            if (!all[i].cluster)
                all[i].cluster = nextCluster++;
        }

        out.swap(all);
    }

    std::string LlmQuestZoneName(Quest const* quest)
    {
        // Positive: a zone. Negative: a quest sort (class, profession, ...),
        // which names no place.
        if (quest->GetZoneOrSort() > 0)
            if (AreaTableEntry const* area = GetAreaEntryByAreaID(uint32(quest->GetZoneOrSort())))
                return area->area_name ? area->area_name : "";

        return "";
    }

    // Lets go of a request in flight without applying anything: no decision,
    // no travel target change, no failure counted. The worker may still write
    // to the mailbox it shares; that answer goes away with the mailbox.
    void LlmDiscardPending(PlayerbotAI* botAI, LlmBehaviorBotState& state)
    {
        state.pending.reset();
        state.pendingDestination = nullptr;
        state.pendingTargetFailing = false;

        if (sPlayerbotAIConfig.llmBehaviorLog)
            sLog.outString("[LLM_BEHAVIOR] bot=%s result=discarded fallback=native (no longer machine-driven)", botAI->GetBot()->GetName());
    }
}

LlmBehaviorDirector& LlmBehaviorDirector::Instance()
{
    static LlmBehaviorDirector instance;
    return instance;
}

LlmBehaviorDirector::LlmBehaviorDirector()
{
    for (std::atomic<uint32_t>& count : skippedCount)
        count.store(0, std::memory_order_relaxed);
}

LlmBehaviorDirector::~LlmBehaviorDirector()
{
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        stopping = true;

        // Do not delay shutdown for decisions nobody will apply.
        queue.clear();
        queuedCount.store(0, std::memory_order_relaxed);
    }

    queueCv.notify_all();

    for (std::thread& worker : workers)
        if (worker.joinable())
            worker.join();
}

bool LlmBehaviorDirector::HasLiveDecision(LlmBehaviorBotState& state, uint32_t now) const
{
    return state.hasDecision
        && WorldTimer::getMSTimeDiff(state.decisionSinceMs, now) < state.decisionTtlMs
        && LlmBehaviorTransport::IsAvailable();
}

LlmBehaviorGoal LlmBehaviorDirector::GetActiveGoal(PlayerbotAI* botAI)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();

    if (!state.hasDecision || !sPlayerbotAIConfig.llmBehaviorEnabled)
        return LlmBehaviorGoal::NONE;

    return HasLiveDecision(state, WorldTimer::getMSTime()) ? state.decision.goal : LlmBehaviorGoal::NONE;
}

uint32_t LlmBehaviorDirector::GetPreferredQuest(PlayerbotAI* botAI)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();

    if (!state.hasDecision || !state.decision.preferredQuest || !sPlayerbotAIConfig.llmBehaviorEnabled)
        return 0;

    return HasLiveDecision(state, WorldTimer::getMSTime()) ? state.decision.preferredQuest : 0;
}

bool LlmBehaviorDirector::IsDestinationAvoided(PlayerbotAI* botAI, const void* destination)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();

    if (!state.avoidDestination || state.avoidDestination != destination || !sPlayerbotAIConfig.llmBehaviorEnabled)
        return false;

    return WorldTimer::getMSTimeDiff(state.avoidSinceMs, WorldTimer::getMSTime()) < state.avoidTtlMs
        && LlmBehaviorTransport::IsAvailable();
}

bool LlmBehaviorDirector::CheckQuestStep(PlayerbotAI* botAI, const PlayerTravelInfo& info, const LlmPlanStep& step, float* distance)
{
    return LlmCheckQuestStep(botAI, info, step, distance, nullptr);
}

bool LlmBehaviorDirector::GetCurrentPlanStep(PlayerbotAI* botAI, const PlayerTravelInfo& info, LlmPlanStep& step)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();
    state.plannedQuest = 0;

    if (!sPlayerbotAIConfig.llmBehaviorEnabled || !sPlayerbotAIConfig.llmQuestPlanEnabled)
        return false;

    if (!state.hasDecision || !state.decision.planCount || !HasLiveDecision(state, WorldTimer::getMSTime()))
        return false;

    for (uint32 i = 0; i < state.decision.planCount; ++i)
    {
        if (CheckQuestStep(botAI, info, state.decision.plan[i]))
        {
            step = state.decision.plan[i];
            state.plannedQuest = step.questId;
            return true;
        }
    }

    // Nothing of the plan is left to do. Drop it and ask for a new one.
    state.decision.planCount = 0;
    state.hasDecision = state.decision.goal != LlmBehaviorGoal::NONE || state.decision.preferredQuest;
    state.planExhausted = true;

    if (sPlayerbotAIConfig.llmBehaviorLog)
        sLog.outString("[LLM_BEHAVIOR] bot=%s plan=exhausted fallback=native", botAI->GetBot()->GetName());

    return false;
}

uint32_t LlmBehaviorDirector::TakePlannedQuest(PlayerbotAI* botAI)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();
    uint32 const questId = state.plannedQuest;
    state.plannedQuest = 0;
    return questId;
}

void LlmBehaviorDirector::Update(PlayerbotAI* botAI)
{
    LlmBehaviorBotState& state = botAI->GetLlmBehaviorState();
    uint32 const now = WorldTimer::getMSTime();

    // A request in flight: one atomic load per update until it is answered.
    if (state.pending)
    {
        if (state.pending->done.load(std::memory_order_acquire))
        {
            // The request went out while this bot was machine-driven. That
            // can have changed while the answer was on its way (a real player
            // became its master, or it stopped being a free bot), and the
            // check further down only runs once per evaluation interval. So
            // check again here, before anything is applied.
            if (LlmIsMachineDriven(botAI))
                ConsumeResult(botAI, state, now);
            else
                LlmDiscardPending(botAI, state);
        }
        else
        {
            uint32 const limitMs = (sPlayerbotAIConfig.llmBehaviorMaxQueueWait + sPlayerbotAIConfig.llmBehaviorConnectTimeout + 10) * IN_MILLISECONDS + sPlayerbotAIConfig.llmBehaviorTimeoutMs;

            if (WorldTimer::getMSTimeDiff(state.pendingSinceMs, now) > limitMs)
            {
                // The worker did not report back in time. Let go of the
                // mailbox; an answer that still arrives is discarded with it.
                state.pending.reset();
                LlmRegisterFailure(state);

                if (sPlayerbotAIConfig.llmBehaviorLog)
                    sLog.outString("[LLM_BEHAVIOR] bot=%s result=timeout fallback=native", botAI->GetBot()->GetName());
            }
        }
    }

    uint32 const evalMs = std::max<uint32>(1, sPlayerbotAIConfig.llmBehaviorEvalInterval) * IN_MILLISECONDS;

    if (state.evaluated && WorldTimer::getMSTimeDiff(state.lastEvalMs, now) < evalMs)
        return;

    state.evaluated = true;
    state.lastEvalMs = now;

    if (state.hasDecision && WorldTimer::getMSTimeDiff(state.decisionSinceMs, now) >= state.decisionTtlMs)
        state.hasDecision = false;

    if (state.avoidDestination && WorldTimer::getMSTimeDiff(state.avoidSinceMs, now) >= state.avoidTtlMs)
        state.avoidDestination = nullptr;

    if (!LlmIsMachineDriven(botAI))
    {
        // An answer still on its way is not waited for either.
        if (state.pending)
            LlmDiscardPending(botAI, state);

        state.hasDecision = false;
        state.avoidDestination = nullptr;
        state.events = 0;
        state.snapshotValid = false;
        return;
    }

    uint32 const events = DetectEvents(botAI, state, now);

    if (events)
    {
        if (!state.events)
            state.eventsSinceMs = now;

        state.events |= events;
    }

    if (!state.events)
        return;

    if (WorldTimer::getMSTimeDiff(state.eventsSinceMs, now) > LLM_EVENT_MAX_AGE_MS)
    {
        state.events = 0;
        return;
    }

    if (!state.pending)
        TryRequest(botAI, state, now);
}

uint32_t LlmBehaviorDirector::DetectEvents(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now)
{
    Player* bot = botAI->GetBot();
    AiObjectContext* context = botAI->GetAiObjectContext();

    uint32 const level = bot->GetLevel();
    uint32 const zone = bot->GetZoneId();
    uint32 const groupSize = bot->GetGroup() ? bot->GetGroup()->GetMembersCount() : 0;
    uint32 const xp = bot->GetUInt32Value(PLAYER_XP);
    bool const alive = bot->IsAlive();

    // The quest log's own slots, not the status map: that one also holds every
    // quest the bot ever handed in.
    uint32 completeQuests = 0;
    uint32 questLogHash = 2166136261u;  // FNV-1a over the slot quest ids
    for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = bot->GetQuestSlotQuestId(slot);
        if (questId && bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE)
            ++completeQuests;

        questLogHash = (questLogHash ^ questId) * 16777619u;
    }

    uint32 const mapId = bot->GetMapId();

    bool travelActive = false;
    const void* destination = nullptr;
    uint32 moveRetries = 0;

    if (TravelTarget* target = AI_VALUE(TravelTarget*, "travel target"))
    {
        travelActive = LlmIsTravelActive(target->GetStatus());
        destination = target->GetDestination();
        moveRetries = target->GetRetryCount(true);
    }

    bool const bagsFull = AI_VALUE(uint8, "bag space") >= sPlayerbotAIConfig.llmBehaviorBagFullPercent;
    bool const durabilityLow = AI_VALUE(uint8, "durability") <= sPlayerbotAIConfig.llmBehaviorDurabilityLowPercent;

    float const dx = bot->GetPositionX() - state.x;
    float const dy = bot->GetPositionY() - state.y;
    bool const moved = !state.snapshotValid || (dx * dx + dy * dy) > LLM_PROGRESS_DISTANCE * LLM_PROGRESS_DISTANCE;

    uint32 events = 0;

    if (state.snapshotValid)
    {
        if (level > state.level)
            events |= LLM_EVENT_LEVEL_UP;

        if (zone && state.zone && zone != state.zone)
            events |= LLM_EVENT_NEW_ZONE;

        if (groupSize != state.groupSize)
            events |= LLM_EVENT_GROUP_CHANGE;

        if (completeQuests > state.completeQuests)
            events |= LLM_EVENT_QUEST_COMPLETE;

        if (state.travelActive && !travelActive)
            events |= LLM_EVENT_TARGET_ENDED;

        if (bagsFull && !state.bagsFull)
            events |= LLM_EVENT_BAGS_FULL;

        if (durabilityLow && !state.durabilityLow)
            events |= LLM_EVENT_DURABILITY_LOW;

        if (!alive && state.alive)
            events |= LLM_EVENT_DIED;

        if (sPlayerbotAIConfig.llmQuestPlanEnabled)
        {
            if (questLogHash != state.questLogHash)
                events |= LLM_EVENT_QUEST_LOG_CHANGED;

            if (mapId != state.mapId)
                events |= LLM_EVENT_MAP_CHANGE;
        }

        bool const progress = events
            || moved
            || xp != state.xp
            || completeQuests != state.completeQuests
            || travelActive != state.travelActive
            || destination != state.destination;

        uint32 const idleMs = sPlayerbotAIConfig.llmBehaviorIdleTriggerSeconds * IN_MILLISECONDS;

        if (progress)
        {
            state.lastProgressMs = now;
        }
        else if (idleMs && WorldTimer::getMSTimeDiff(state.lastProgressMs, now) >= idleMs)
        {
            events |= LLM_EVENT_IDLE;
            state.lastProgressMs = now;
        }
    }
    else
    {
        state.lastProgressMs = now;
    }

    // Set by GetCurrentPlanStep when no plan step was valid any more.
    if (state.planExhausted)
    {
        if (sPlayerbotAIConfig.llmQuestPlanEnabled)
            events |= LLM_EVENT_PLAN_EXHAUSTED;

        state.planExhausted = false;
    }

    // Once per destination: the native AI keeps failing to move towards it.
    if (travelActive && destination && sPlayerbotAIConfig.llmBehaviorTargetFailRetries
        && moveRetries >= sPlayerbotAIConfig.llmBehaviorTargetFailRetries
        && state.failReportedDestination != destination)
    {
        events |= LLM_EVENT_TARGET_FAILING;
        state.failReportedDestination = destination;
    }

    state.level = level;
    state.zone = zone;
    state.groupSize = groupSize;
    state.completeQuests = completeQuests;
    state.questLogHash = questLogHash;
    state.mapId = mapId;
    state.xp = xp;
    state.travelActive = travelActive;
    state.destination = destination;
    state.bagsFull = bagsFull;
    state.durabilityLow = durabilityLow;
    state.alive = alive;

    // Only moved on when the bot really moved, so slow drift still adds up.
    if (moved)
    {
        state.x = bot->GetPositionX();
        state.y = bot->GetPositionY();
    }

    state.snapshotValid = true;

    return events;
}

uint32_t LlmBehaviorDirector::OfferedGoals(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    AiObjectContext* context = botAI->GetAiObjectContext();

    // Only goals the native AI can act on for this bot right now. REST and
    // TRAVEL have no target selection to bias and are never offered.
    uint32 goals = LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::GRIND);

    if (botAI->HasStrategy("rpg quest", BotState::BOT_STATE_NON_COMBAT))
        goals |= LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::QUEST);

    if (botAI->HasStrategy("rpg", BotState::BOT_STATE_NON_COMBAT))
        goals |= LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::RPG);

    if (bot->HasSkill(SKILL_MINING) || bot->HasSkill(SKILL_HERBALISM) || bot->HasSkill(SKILL_SKINNING))
        goals |= LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::GATHER);

    if (AI_VALUE(bool, "should sell") && AI_VALUE(bool, "can sell"))
        goals |= LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::VENDOR);

    if (AI_VALUE(bool, "should repair") && AI_VALUE(bool, "can repair"))
        goals |= LlmBehaviorProtocol::GoalBit(LlmBehaviorGoal::REPAIR);

    return goals;
}

std::string LlmBehaviorDirector::BuildStateJson(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t events, uint32_t offeredGoals)
{
    Player* bot = botAI->GetBot();
    AiObjectContext* context = botAI->GetAiObjectContext();

    std::ostringstream out;
    out.imbue(std::locale::classic());

    out << "{\"event\":\"" << LlmEventNames(events) << "\""
        << ",\"level\":" << bot->GetLevel()
        << ",\"class\":\"" << LlmClassName(bot->getClass()) << "\""
        << ",\"zone\":\"" << PlayerbotLLMInterface::SanitizeForJson(WorldPosition(bot).getAreaName(true, true)) << "\""
        << ",\"hp_pct\":" << uint32(bot->GetHealthPercent());

    if (bot->GetMaxPower(POWER_MANA))
        out << ",\"mana_pct\":" << uint32(bot->GetPowerPercent(POWER_MANA));

    out << ",\"bags_used_pct\":" << uint32(AI_VALUE(uint8, "bag space"))
        << ",\"durability_pct\":" << uint32(AI_VALUE(uint8, "durability"))
        << ",\"money_silver\":" << (bot->GetMoney() / 100)
        << ",\"group_size\":" << (bot->GetGroup() ? bot->GetGroup()->GetMembersCount() : 0);

    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

    if (target && target->GetDestination() && target->GetPosition() && target->GetStatus() != TravelStatus::TRAVEL_STATUS_NONE)
    {
        auto const purposeName = TravelDestinationPurposeName.find(target->GetDestination()->GetPurpose());

        out << ",\"current_target\":{\"type\":\"" << (purposeName != TravelDestinationPurposeName.end() ? purposeName->second : std::string("Other")) << "\""
            << ",\"status\":\"" << LlmTravelStatusName(target->GetStatus()) << "\""
            << ",\"distance\":" << uint32(target->Distance(bot))
            << ",\"failed_moves\":" << target->GetRetryCount(true) << "}";
    }
    else
    {
        out << ",\"current_target\":null";
    }

    // What an answer may name. Recorded here, checked in ConsumeResult.
    state.offeredQuestCount = 0;
    state.offeredTurnInMode = false;

    if (sPlayerbotAIConfig.llmQuestPlanEnabled)
    {
        // Native valid candidates from the whole log and the class quests
        // not taken yet, ranked, at most LLM_MAX_OFFERED_QUESTS.
        std::vector<LlmQuestCandidate> candidates;
        bool turnInMode = false;
        LlmCollectQuestCandidates(botAI, candidates, turnInMode);
        state.offeredTurnInMode = turnInMode;

        uint32 freeSlots = 0;
        for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
            if (!bot->GetQuestSlotQuestId(slot))
                ++freeSlots;

        out << ",\"map\":" << bot->GetMapId()
            << ",\"free_quest_slots\":" << freeSlots
            << ",\"mode\":\"" << (turnInMode ? "turn_in_first" : "normal") << "\""
            << ",\"quest_candidates\":[";

        QuestStatusMap& questStatus = bot->getQuestStatusMap();

        for (size_t i = 0; i < candidates.size() && state.offeredQuestCount < LLM_MAX_OFFERED_QUESTS; ++i)
        {
            const LlmQuestCandidate& candidate = candidates[i];
            Quest const* quest = candidate.quest;

            state.offeredQuests[state.offeredQuestCount].step = candidate.step;
            state.offeredQuests[state.offeredQuestCount].classQuest = candidate.classQuest;
            ++state.offeredQuestCount;

            out << (i ? "," : "")
                << "{\"id\":" << candidate.step.questId
                << ",\"name\":\"" << PlayerbotLLMInterface::SanitizeForJson(quest->GetTitle()) << "\""
                << ",\"level\":" << candidate.level
                << ",\"color\":\"" << LlmColorName(candidate.color) << "\""
                << ",\"kind\":\"" << LlmBehaviorProtocol::StepKindName(candidate.step.kind) << "\""
                << ",\"class_quest\":" << (candidate.classQuest ? "true" : "false")
                << ",\"zone\":\"" << PlayerbotLLMInterface::SanitizeForJson(LlmQuestZoneName(quest)) << "\""
                << ",\"dist\":" << uint32(candidate.distance)
                << ",\"cluster\":\"" << candidate.cluster << "\"";

            if (candidate.step.kind == LlmPlanStepKind::OBJECTIVE)
            {
                out << ",\"objectives\":[";

                auto const statusIt = questStatus.find(candidate.step.questId);
                bool firstObjective = true;

                for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && statusIt != questStatus.end(); ++objective)
                {
                    uint32 left = 0;

                    if (quest->ReqCreatureOrGOId[objective])
                    {
                        if (quest->ReqCreatureOrGOCount[objective] > statusIt->second.m_creatureOrGOcount[objective])
                            left = quest->ReqCreatureOrGOCount[objective] - statusIt->second.m_creatureOrGOcount[objective];
                    }
                    else if (quest->ReqItemId[objective])
                    {
                        if (quest->ReqItemCount[objective] > statusIt->second.m_itemcount[objective])
                            left = quest->ReqItemCount[objective] - statusIt->second.m_itemcount[objective];
                    }

                    if (!left)
                        continue;

                    out << (firstObjective ? "" : ",") << "{\"i\":" << objective << ",\"left\":" << left << "}";
                    firstObjective = false;
                }

                out << "]";
            }

            out << "}";
        }

        out << "]";
    }
    else
    {
        out << ",\"quests\":[";

        uint32 questCount = 0;
        for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE && questCount < LLM_MAX_PROMPT_QUESTS; ++slot)
        {
            uint32 const questId = bot->GetQuestSlotQuestId(slot);
            if (!questId)
                continue;

            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
            if (!quest)
                continue;

            if (questCount++)
                out << ",";

            out << "{\"id\":" << questId
                << ",\"name\":\"" << PlayerbotLLMInterface::SanitizeForJson(quest->GetTitle()) << "\""
                << ",\"level\":" << quest->GetQuestLevel()
                << ",\"complete\":" << (bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE ? "true" : "false") << "}";

            if (state.offeredQuestCount < LLM_MAX_OFFERED_QUESTS)
            {
                state.offeredQuests[state.offeredQuestCount].step.questId = questId;
                state.offeredQuests[state.offeredQuestCount].step.kind = LlmPlanStepKind::NONE;
                state.offeredQuests[state.offeredQuestCount].classQuest = quest->GetRequiredClasses() != 0;
                ++state.offeredQuestCount;
            }
        }

        out << "]";
    }

    out << ",\"recent_goals\":[";

    bool firstGoal = true;
    for (LlmBehaviorGoal goal : state.recentGoals)
    {
        if (goal == LlmBehaviorGoal::NONE)
            continue;

        out << (firstGoal ? "" : ",") << "\"" << LlmBehaviorProtocol::GoalName(goal) << "\"";
        firstGoal = false;
    }

    out << "],\"candidates\":[";

    for (uint32 i = 1; i < uint32(LlmBehaviorGoal::MAX); ++i)
        if (offeredGoals & (1u << i))
            out << "\"" << LlmBehaviorProtocol::GoalName(LlmBehaviorGoal(i)) << "\",";

    out << "\"none\"]}";

    return out.str();
}

void LlmBehaviorDirector::TryRequest(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now)
{
    Player* bot = botAI->GetBot();

    // Hard minimum time between two requests of one bot (longer after failures).
    if (state.requestedBefore && WorldTimer::getMSTimeDiff(state.lastRequestMs, now) < state.cooldownMs)
        return;

    // Not a moment at which the bot picks a next goal. The event is kept and
    // tried again on a later evaluation until it ages out.
    if (!bot->IsAlive() || bot->IsInCombat() || bot->IsTaxiFlying() || bot->InBattleGround())
        return;

    // Same gate as the native travel target requests: bots the activity
    // scaling keeps asleep do not ask either.
    if (!botAI->AllowActivity(TRAVEL_ACTIVITY))
        return;

    if (!botAI->HasStrategy("travel", BotState::BOT_STATE_NON_COMBAT))
        return;

    // Endpoint in backoff: nothing to ask, native behavior continues.
    if (!LlmBehaviorTransport::CanRequest())
        return;

    uint32 const events = state.events;

    // From here on the attempt counts, whether or not it gets a queue slot.
    state.requestedBefore = true;
    state.lastRequestMs = now;
    state.cooldownMs = LlmMinIntervalMs();
    state.events = 0;

    if (queuedCount.load(std::memory_order_relaxed) >= sPlayerbotAIConfig.llmBehaviorMaxQueueSize)
    {
        CountSkip(SKIP_QUEUE_FULL, now);
        return;
    }

    // All bots together: at most one request per GlobalMinRequestIntervalMs.
    // A bot that does not get the slot skips this request and stays native;
    // its own interval already started above, so it does not come back
    // sooner than any other attempt would.
    if (!ClaimGlobalSlot())
    {
        CountSkip(SKIP_RATE_LIMIT, now);
        return;
    }

    uint32 const offeredGoals = OfferedGoals(botAI);

    std::string body = sPlayerbotAIConfig.llmBehaviorApiJson;
    PlayerbotTextMgr::ReplaceAll(body, "<model>", PlayerbotLLMInterface::SanitizeForJson(sPlayerbotAIConfig.llmBehaviorModel));
    PlayerbotTextMgr::ReplaceAll(body, "<system>", PlayerbotLLMInterface::SanitizeForJson(sPlayerbotAIConfig.llmBehaviorSystemPrompt));
    PlayerbotTextMgr::ReplaceAll(body, "<state>", PlayerbotLLMInterface::SanitizeForJson(BuildStateJson(botAI, state, events, offeredGoals)));

    std::shared_ptr<LlmBehaviorMailbox> mailbox = std::make_shared<LlmBehaviorMailbox>();

    Request request;
    request.mailbox = mailbox;
    request.endpoint.hostname = sPlayerbotAIConfig.llmBehaviorEndPointUrl.hostname;
    request.endpoint.path = sPlayerbotAIConfig.llmBehaviorEndPointUrl.path;
    request.endpoint.port = sPlayerbotAIConfig.llmBehaviorEndPointUrl.port;
    request.endpoint.https = sPlayerbotAIConfig.llmBehaviorEndPointUrl.https;
    request.endpoint.apiKey = sPlayerbotAIConfig.llmBehaviorApiKey;
    request.limits.connectTimeoutSeconds = sPlayerbotAIConfig.llmBehaviorConnectTimeout;
    request.limits.timeoutMs = sPlayerbotAIConfig.llmBehaviorTimeoutMs;
    request.limits.backoffMinSeconds = sPlayerbotAIConfig.llmBehaviorUnavailableBackoffMin;
    request.limits.backoffMaxSeconds = sPlayerbotAIConfig.llmBehaviorUnavailableBackoffMax;
    request.body = std::move(body);
    request.maxQueueWaitMs = sPlayerbotAIConfig.llmBehaviorMaxQueueWait * IN_MILLISECONDS;
    request.offeredGoals = offeredGoals;

    if (!Enqueue(std::move(request)))
    {
        CountSkip(SKIP_QUEUE_FULL, now);
        return;
    }

    AiObjectContext* context = botAI->GetAiObjectContext();
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

    state.pending = mailbox;
    state.pendingSinceMs = now;
    state.pendingDestination = target ? target->GetDestination() : nullptr;
    state.pendingTargetFailing = target && target->GetRetryCount(true) > 0;

    if (sPlayerbotAIConfig.llmBehaviorLog)
        sLog.outString("[LLM_BEHAVIOR] bot=%s event=%s request=queued", bot->GetName(), LlmEventNames(events).c_str());
}

void LlmBehaviorDirector::ConsumeResult(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now)
{
    std::shared_ptr<LlmBehaviorMailbox> mailbox = std::move(state.pending);
    state.pending.reset();

    const void* const requestDestination = state.pendingDestination;
    bool const targetWasFailing = state.pendingTargetFailing;
    state.pendingDestination = nullptr;
    state.pendingTargetFailing = false;

    Player* bot = botAI->GetBot();

    if (mailbox->result != LlmBehaviorResult::OK)
    {
        // Nothing to apply. The previous decision (if any) simply runs out;
        // target selection is native either way.
        const char* resultName = "unavailable";

        switch (mailbox->result)
        {
            case LlmBehaviorResult::TRANSPORT:
                resultName = LlmTransportResultName(mailbox->detail);
                LlmRegisterFailure(state);
                break;
            case LlmBehaviorResult::INVALID_JSON:
                resultName = "invalid_json";
                LlmRegisterFailure(state);
                break;
            case LlmBehaviorResult::INVALID_CHOICE:
                resultName = "invalid_choice";
                LlmRegisterFailure(state);
                break;
            case LlmBehaviorResult::STALE:
                resultName = "queue_wait_exceeded";
                break;
            default:
                break;
        }

        if (sPlayerbotAIConfig.llmBehaviorLog)
            sLog.outString("[LLM_BEHAVIOR] bot=%s result=%s fallback=native (%s)", bot->GetName(), resultName, mailbox->detail);

        return;
    }

    state.failureCount = 0;

    LlmBehaviorDecision decision = mailbox->decision;

    uint32 const ttlMax = std::max<uint32>(LLM_MIN_DECISION_TTL, sPlayerbotAIConfig.llmBehaviorDecisionTtlMax);
    uint32 ttl = decision.ttlSec ? decision.ttlSec : sPlayerbotAIConfig.llmBehaviorDecisionTtl;
    ttl = std::min<uint32>(std::max<uint32>(ttl, LLM_MIN_DECISION_TTL), ttlMax);

    // A preferred quest only counts when it was offered in the request this
    // answers (and, without the quest plan, is still in the quest log).
    bool questIgnored = false;
    if (decision.preferredQuest)
    {
        bool offered = false;
        for (uint32 i = 0; i < state.offeredQuestCount && !offered; ++i)
            offered = state.offeredQuests[i].step.questId == decision.preferredQuest;

        if (!offered || (!sPlayerbotAIConfig.llmQuestPlanEnabled && bot->FindQuestSlot(decision.preferredQuest) >= MAX_QUEST_LOG_SIZE))
        {
            decision.preferredQuest = 0;
            questIgnored = true;
        }
    }

    uint32 const stepsDropped = ApplyPlan(botAI, state, decision);

    // "Avoid the current target" is honored only for the target the request
    // was about, and only when the native AI itself already fails to move to
    // it. The target then gets the cooldown status MoveToTravelTargetAction
    // gives it at its retry limit, with a short expiry of its own (see
    // LLM_AVOID_COOLDOWN_MS); the destination is skipped while the decision
    // lives.
    bool avoided = false;
    if (decision.avoidCurrentTarget)
    {
        AiObjectContext* context = botAI->GetAiObjectContext();
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

        if (target && target->GetDestination()
            && target->GetDestination() == requestDestination
            && targetWasFailing
            && target->GetRetryCount(true) > 0
            && !target->IsForced()
            && target->GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL)
        {
            // The destination is skipped for the life of the decision,
            // counted from the moment the bot can choose again.
            state.avoidDestination = target->GetDestination();
            state.avoidSinceMs = now;
            state.avoidTtlMs = ttl * IN_MILLISECONDS + LLM_AVOID_COOLDOWN_MS;

            {
                QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "llm_behavior", "llm_avoid_destination"); // TRAVEL_STEP_DIAG_20261015
                target->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
            }
            target->SetExpireIn(LLM_AVOID_COOLDOWN_MS);
            avoided = true;
        }
    }

    decision.avoidCurrentTarget = avoided;
    decision.ttlSec = ttl;

    state.decision = decision;
    state.decisionSinceMs = now;
    state.decisionTtlMs = ttl * IN_MILLISECONDS;
    state.hasDecision = decision.goal != LlmBehaviorGoal::NONE || decision.preferredQuest || decision.planCount;
    state.planExhausted = false;

    if (decision.goal != LlmBehaviorGoal::NONE)
    {
        state.recentGoals[0] = state.recentGoals[1];
        state.recentGoals[1] = decision.goal;
    }

    if (sPlayerbotAIConfig.llmBehaviorLog)
    {
        std::string goalName = LlmBehaviorProtocol::GoalName(decision.goal);
        std::transform(goalName.begin(), goalName.end(), goalName.begin(), [](unsigned char c) { return char(std::toupper(c)); });

        std::string plan;
        if (sPlayerbotAIConfig.llmQuestPlanEnabled)
        {
            plan = " plan=";
            for (uint32 i = 0; i < decision.planCount; ++i)
                plan += (i ? "," : "") + std::to_string(decision.plan[i].questId) + ":" + LlmBehaviorProtocol::StepKindName(decision.plan[i].kind);

            if (!decision.planCount)
                plan += "none";

            plan += std::string(" intent=") + LlmBehaviorProtocol::IntentName(decision.intent) + " dropped=" + std::to_string(stepsDropped);
        }

        sLog.outString("[LLM_BEHAVIOR] bot=%s goal=%s quest=%u avoid=%u ttl=%u%s%s", bot->GetName(), goalName.c_str(),
            decision.preferredQuest, avoided ? 1u : 0u, ttl, plan.c_str(), questIgnored ? " (preferred quest not offered, ignored)" : "");
    }
}

uint32_t LlmBehaviorDirector::ApplyPlan(PlayerbotAI* /*botAI*/, LlmBehaviorBotState& state, LlmBehaviorDecision& decision)
{
    if (!sPlayerbotAIConfig.llmQuestPlanEnabled)
    {
        decision.planCount = 0;
        return 0;
    }

    auto const isOffered = [&state](const LlmPlanStep& step, bool& classQuest)
    {
        for (uint32 i = 0; i < state.offeredQuestCount; ++i)
        {
            if (state.offeredQuests[i].step.questId == step.questId && state.offeredQuests[i].step.kind == step.kind)
            {
                classQuest = state.offeredQuests[i].classQuest;
                return true;
            }
        }

        return false;
    };

    // preferred_quest alone: a plan of one step, under the same rule.
    if (!decision.planCount && decision.preferredQuest)
    {
        for (uint32 i = 0; i < state.offeredQuestCount; ++i)
        {
            if (state.offeredQuests[i].step.questId == decision.preferredQuest)
            {
                decision.plan[0] = state.offeredQuests[i].step;
                decision.planCount = 1;
                break;
            }
        }
    }

    // With the quest plan the plan is the preference.
    decision.preferredQuest = 0;

    uint32 const maxSteps = std::min<uint32>(LLM_MAX_PLAN_STEPS, std::max<uint32>(1, sPlayerbotAIConfig.llmQuestPlanMaxSteps));
    uint32 dropped = 0;

    // Only steps that were offered exactly so (id and kind), each quest once.
    LlmPlanStep steps[LLM_MAX_PLAN_STEPS];
    uint32 count = 0;

    for (uint32 i = 0; i < decision.planCount; ++i)
    {
        const LlmPlanStep& step = decision.plan[i];
        bool classQuest = false;
        bool duplicate = false;

        for (uint32 k = 0; k < count; ++k)
            duplicate = duplicate || steps[k].questId == step.questId;

        if (count >= maxSteps || duplicate || !isOffered(step, classQuest))
        {
            ++dropped;
            continue;
        }

        steps[count++] = step;
    }

    // Class quests are not left behind: one of the three best offered
    // candidates that is a class quest and missing from the plan joins at
    // the end, while there is room.
    for (uint32 i = 0; i < state.offeredQuestCount && i < 3 && count < maxSteps; ++i)
    {
        if (!state.offeredQuests[i].classQuest)
            continue;

        bool planned = false;
        for (uint32 k = 0; k < count; ++k)
            planned = planned || steps[k].questId == state.offeredQuests[i].step.questId;

        if (!planned)
            steps[count++] = state.offeredQuests[i].step;
    }

    // Turn-ins are not put off: in hand-in mode at most one other step (an
    // objective or pickup on the way) before the first turn-in.
    if (state.offeredTurnInMode)
    {
        LlmPlanStep kept[LLM_MAX_PLAN_STEPS];
        uint32 keptCount = 0;
        uint32 before = 0;
        bool turnInSeen = false;

        for (uint32 i = 0; i < count; ++i)
        {
            if (steps[i].kind == LlmPlanStepKind::TURN_IN)
                turnInSeen = true;
            else if (!turnInSeen && ++before > 1)
            {
                ++dropped;
                continue;
            }

            kept[keptCount++] = steps[i];
        }

        for (uint32 i = 0; i < keptCount; ++i)
            steps[i] = kept[i];

        count = keptCount;
    }

    for (uint32 i = 0; i < count; ++i)
        decision.plan[i] = steps[i];

    decision.planCount = count;

    return dropped;
}

bool LlmBehaviorDirector::ClaimGlobalSlot()
{
    uint32 const intervalMs = sPlayerbotAIConfig.llmBehaviorGlobalMinRequestIntervalMs;
    if (!intervalMs)
        return true;

    int64_t const now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    int64_t last = lastGlobalRequestMs.load(std::memory_order_relaxed);

    if (last && now - last < int64_t(intervalMs))
        return false;

    // Bots on several map threads may get here in the same instant; exactly
    // one of them wins the slot.
    return lastGlobalRequestMs.compare_exchange_strong(last, now ? now : 1, std::memory_order_relaxed);
}

void LlmBehaviorDirector::CountSkip(SkipReason reason, uint32_t now)
{
    skippedCount[reason].fetch_add(1, std::memory_order_relaxed);

    if (!sPlayerbotAIConfig.llmBehaviorLog)
        return;

    // One summary per minute at most, whatever the number of bots: how many
    // requests were skipped since the previous summary, per reason.
    uint32 last = lastSkipLogMs.load(std::memory_order_relaxed);
    if (!last)
    {
        // First skip: only start the minute, so the summary has something to sum.
        lastSkipLogMs.compare_exchange_strong(last, now ? now : 1, std::memory_order_relaxed);
        return;
    }

    if (WorldTimer::getMSTimeDiff(last, now) < MINUTE * IN_MILLISECONDS)
        return;

    if (!lastSkipLogMs.compare_exchange_strong(last, now ? now : 1, std::memory_order_relaxed))
        return;

    for (uint32 i = 0; i < SKIP_REASON_COUNT; ++i)
        if (uint32 const count = skippedCount[i].exchange(0, std::memory_order_relaxed))
            sLog.outString("[LLM_BEHAVIOR] skipped=%u reason=%s fallback=native", count, llmSkipReasonNames[i]);
}

bool LlmBehaviorDirector::Enqueue(Request&& request)
{
    uint32 const wantedWorkers = std::min<uint32>(std::max<uint32>(1, sPlayerbotAIConfig.llmBehaviorMaxConcurrentRequests), MAX_WORKERS);

    {
        std::lock_guard<std::mutex> lock(queueMutex);

        if (stopping)
            return false;

        if (queue.size() >= sPlayerbotAIConfig.llmBehaviorMaxQueueSize)
            return false;

        // Workers start with the first request, so a server that never
        // enables the feature never has these threads.
        try
        {
            while (workers.size() < wantedWorkers)
                workers.emplace_back(&LlmBehaviorDirector::WorkerLoop, this);
        }
        catch (const std::exception& error)
        {
            sLog.outError("[LLM_BEHAVIOR] could not start a worker thread: %s", error.what());

            if (workers.empty())
                return false;
        }

        request.queuedAt = std::chrono::steady_clock::now();
        queue.push_back(std::move(request));
        queuedCount.store(uint32(queue.size()), std::memory_order_relaxed);
    }

    queueCv.notify_one();
    return true;
}

void LlmBehaviorDirector::WorkerLoop()
{
    while (true)
    {
        Request request;

        {
            std::unique_lock<std::mutex> lock(queueMutex);

            queueCv.wait(lock, [this]
            {
                return stopping || !queue.empty();
            });

            if (stopping)
                return;

            request = std::move(queue.front());
            queue.pop_front();
            queuedCount.store(uint32(queue.size()), std::memory_order_relaxed);
        }

        try
        {
            Process(request);
        }
        catch (...)
        {
            request.mailbox->result = LlmBehaviorResult::TRANSPORT;
            request.mailbox->detail = "request threw";
        }

        request.mailbox->done.store(true, std::memory_order_release);
    }
}

// Worker thread. Works on the request's own copies only.
void LlmBehaviorDirector::Process(Request& request)
{
    LlmBehaviorMailbox& mailbox = *request.mailbox;

    auto const waitedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - request.queuedAt).count();

    if (waitedMs > int64_t(request.maxQueueWaitMs))
    {
        // The bot's situation has moved on; an answer now would be about the past.
        mailbox.result = LlmBehaviorResult::STALE;
        mailbox.detail = "waited too long in the queue";
        return;
    }

    LlmBehaviorTransport::Result transport;
    std::string const response = LlmBehaviorTransport::Post(request.endpoint, request.body, request.limits, transport);

    if (!transport.sent)
    {
        mailbox.result = LlmBehaviorResult::UNAVAILABLE;
        mailbox.detail = transport.reason;
        return;
    }

    if (!transport.reachable)
    {
        mailbox.result = LlmBehaviorResult::TRANSPORT;
        mailbox.detail = transport.reason;
        return;
    }

    const char* detail = "";
    LlmBehaviorDecision decision;

    switch (LlmBehaviorProtocol::ParseDecision(response, request.offeredGoals, decision, detail))
    {
        case LlmBehaviorProtocol::ParseStatus::OK:
            mailbox.result = LlmBehaviorResult::OK;
            mailbox.decision = decision;
            break;
        case LlmBehaviorProtocol::ParseStatus::INVALID_CHOICE:
            mailbox.result = LlmBehaviorResult::INVALID_CHOICE;
            break;
        default:
            mailbox.result = LlmBehaviorResult::INVALID_JSON;
            break;
    }

    mailbox.detail = detail;
}

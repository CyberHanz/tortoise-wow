#include "playerbot/playerbot.h"
#include "QuestLevelingDiag.h"
#include "TravelTurnInDiag.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/WorldPosition.h"
#include "playerbot/strategy/values/TravelValues.h"
#include "BoundedBotThrottle.h"
#include "World.h"
#include "Maps/PathFinder.h" // JARVEN_DIAG_20261102
#include "playerbot/NpcLosFix.h" // JARVEN_DIAG_20261102
#include <cstring>

#include <cmath>
#include <future>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <atomic>
#include <vector>

using namespace ai;

namespace
{
    uint32 const kFocusRavanne = 970;
    uint32 const kFocusMalurith = 2190;
    uint32 const kFocusDatykley = 39366; // JARVEN_DIAG_20261102
    uint32 const kFocusDulnasha = 39190; // JARVEN_DIAG_20261102

    std::vector<uint32> const kTravelPartitions = {
        100, 250, 500, 1000, 2000, 3000, 4000, 5000, 6000, 10000, 50000, 100000, 500000
    };

    thread_local bool g_probeArmed = false;
    thread_local QuestLevelingDiag::PartitionStats g_probe;

    BoundedBotThrottle g_allow;

    std::string OneLine(std::string text)
    {
        for (char& c : text)
        {
            if (c == '\n' || c == '\r' || c == '"' || c == '%')
                c = ' ';
        }
        return text;
    }

    char const* ZoneName(int32 zoneOrSort)
    {
        if (zoneOrSort <= 0)
            return "";
        AreaTableEntry const* area = GetAreaEntryByAreaID(uint32(zoneOrSort));
        return area && area->area_name ? area->area_name : "";
    }

    bool IsContinentMap(uint32 map)
    {
        return map == 0 || map == 1 || map == 530 || map == 571;
    }

    std::string ChallengesOf(Player* bot)
    {
        static char const* names[] = {
            "SlowAndSteady", "Exhaustion", "War", "Hardcore", "Vagrant",
            "Boaring", "Craftmaster", "Lunatic", "Brewmaster", "Heroic"
        };
        std::string out;
        for (int i = 0; i < 10; ++i)
        {
            if (!bot->HasChallenge(static_cast<Challenges>(i)))
                continue;
            if (!out.empty())
                out += ',';
            out += names[i];
        }
        return out.empty() ? "none" : out;
    }

    std::string ShortRequest(std::string const& name)
    {
        if (name.find("request quest travel target") == 0)
            return "quest";
        auto pos = name.rfind("::");
        if (pos == std::string::npos)
            return name;
        uint32 const id = strtoul(name.c_str() + pos + 2, nullptr, 10);
        auto purpose = static_cast<TravelDestinationPurpose>(id);
        auto found = TravelDestinationPurposeName.find(purpose);
        if (found != TravelDestinationPurposeName.end())
            return found->second;
        return name.substr(pos + 2);
    }

    char const* ImpossibleReason(TravelDestination* dest, PlayerTravelInfo const& info)
    {
        if (!info.GetBoolValue2("has strategy", "rpg quest"))
            return "no_rpg_quest";
        if (dest->GetPurpose() != TravelDestinationPurpose::QuestTaker)
            return "impossible";

        auto* taker = static_cast<QuestRelationTravelDestination*>(dest);
        Quest const* quest = sObjectMgr.GetQuestTemplate(taker->GetQuestId());
        if (info.HasFocusQuest() && !info.IsFocusQuest(taker->GetQuestId()))
            return "not_focus";
        if (quest && (quest->GetType() == QUEST_TYPE_ELITE || quest->GetType() == QUEST_TYPE_DUNGEON) &&
            !info.GetBoolValue("can fight boss") && info.GetPosition().isOverworld())
            return "elite_or_dungeon";
        return "impossible";
    }

    void RememberNearest(float& bestDist, uint32& bestMap, float& bestX, float& bestY, float& bestZ,
        WorldPosition const* pos, float distance)
    {
        if (!pos || (bestDist >= 0.f && distance >= bestDist))
            return;
        bestDist = distance;
        bestMap = pos->getMapId();
        bestX = pos->getX();
        bestY = pos->getY();
        bestZ = pos->getZ();
    }

    char const* PrimaryReject(QuestLevelingDiag::PartitionStats const& stats)
    {
        if (stats.kept)
            return "kept";
        if (stats.rejectDistance)
            return "distance";
        if (stats.rejectLevelUnknown)
            return "area_unknown";
        if (stats.rejectLevel)
            return "area_level";
        if (stats.destRange)
            return "dest_range";
        if (stats.unreachable)
            return "unreachable";
        if (stats.noPartition)
            return "no_partition";
        if (stats.impossible)
            return stats.firstImpossible;
        return "no_destination";
    }

    void LogXpSnapshot(Player* bot)
    {
        Log::Instance().out(LOG_BOT_DIAG, "[XpGate] bot=%s guid=%u level=%u xp=%u next=%u levelTime=%u xpOn=%u hardcore=%u challenges=%s reason=snapshot",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(),
            bot->GetUInt32Value(PLAYER_XP), bot->GetUInt32Value(PLAYER_NEXT_LEVEL_XP),
            bot->GetLevelPlayedTime(), uint32(bot->HasXPGainEnabled()), uint32(bot->IsHardcore()),
            ChallengesOf(bot).c_str());
    }

    // TRAVEL_STEP_DIAG_20261015: state for the two focus bots.
    uint32 const TRAVEL_STEP_INTERVAL_MS = 10000;
    uint32 const TRAVEL_STEP_MAX_KEYS = 12;

    thread_local char const* t_statusSource = nullptr;
    thread_local char const* t_statusReason = nullptr;
    thread_local std::string t_statusDetail;

    char const* const kMttOutcomeNames[] = {
        "absent", "not_reached", "useless", "impossible", "mult0",
        "requeued", "prereq", "backoff", "ok", "failed"
    };
    static_assert(sizeof(kMttOutcomeNames) / sizeof(kMttOutcomeNames[0]) == size_t(QuestLevelingDiag::MttOutcome::Count),
        "kMttOutcomeNames must match MttOutcome");

    char const* TravelStatusName(uint8 status)
    {
        static char const* const names[] = { "NONE", "PREPARE", "READY", "TRAVEL", "WORK", "COOLDOWN", "EXPIRED" };
        return status < sizeof(names) / sizeof(names[0]) ? names[status] : "UNKNOWN";
    }

    typedef std::vector<std::pair<std::string, uint32>> CountList;

    void BumpCount(CountList& list, uint32& other, std::string const& key)
    {
        for (auto& entry : list)
        {
            if (entry.first == key)
            {
                ++entry.second;
                return;
            }
        }
        if (list.size() < TRAVEL_STEP_MAX_KEYS)
            list.emplace_back(key, 1u);
        else
            ++other;
    }

    std::string JoinCounts(CountList const& list, uint32 other)
    {
        if (list.empty() && !other)
            return "none";
        std::ostringstream out;
        for (auto const& entry : list)
        {
            if (out.tellp() > 0)
                out << ',';
            // Action names contain spaces and "::"; keep the field one token.
            std::string key = entry.first;
            for (char& c : key)
                if (c == ' ' || c == ',' || c == '"' || c == '%')
                    c = '_';
            out << key << ':' << entry.second;
        }
        if (other)
            out << (out.tellp() > 0 ? "," : "") << "other:" << other;
        return out.str();
    }

    struct TravelStepSlot
    {
        std::mutex lock;
        std::atomic<TravelTarget const*> target{ nullptr };

        uint32 windowStart = 0;
        uint32 ticks = 0;
        uint32 executedTicks = 0;
        CountList winners;
        uint32 winnersOther = 0;
        std::string lastWinner;
        float lastWinnerRelevance = 0.f;
        uint32 mtt[uint32(QuestLevelingDiag::MttOutcome::Count)] = {};
        float lastMttRelevance = -1.f;
        CountList useless;
        uint32 uselessOther = 0;
        CountList moves;
        uint32 movesOther = 0;
        std::string lastMove;
        float lastMoveDist = -1.f;
        uint32 lastMoveRetry = 0;

        bool statusLogged = false;
        uint8 lastStatus = 0;
        TravelDestination const* lastDest = nullptr;

        void ResetWindow(uint32 now)
        {
            windowStart = now;
            ticks = 0;
            executedTicks = 0;
            winners.clear();
            winnersOther = 0;
            lastWinner.clear();
            lastWinnerRelevance = 0.f;
            for (uint32& count : mtt)
                count = 0;
            lastMttRelevance = -1.f;
            useless.clear();
            uselessOther = 0;
            moves.clear();
            movesOther = 0;
            lastMove.clear();
            lastMoveDist = -1.f;
            lastMoveRetry = 0;
        }
    };

    TravelStepSlot g_travelStepSlots[4]; // JARVEN_DIAG_20261102: + Datykley, Dulnasha

    TravelStepSlot* TravelStepSlotFor(uint32 guid)
    {
        if (guid == kFocusRavanne)
            return &g_travelStepSlots[0];
        if (guid == kFocusMalurith)
            return &g_travelStepSlots[1];
        if (guid == kFocusDatykley) // JARVEN_DIAG_20261102
            return &g_travelStepSlots[2];
        if (guid == kFocusDulnasha)
            return &g_travelStepSlots[3];
        return nullptr;
    }

    std::string DescribeTravelTarget(Player* bot, TravelTarget const* target)
    {
        if (!target)
            return "status=none";

        TravelDestination const* dest = target->GetDestination();
        uint32 questId = 0;
        if (auto const* questDest = dynamic_cast<QuestTravelDestination const*>(dest))
            questId = questDest->GetQuestId();

        char const* purpose = "none";
        if (dest)
        {
            auto found = TravelDestinationPurposeName.find(dest->GetPurpose());
            if (found != TravelDestinationPurposeName.end())
                purpose = found->second.c_str();
        }

        float const dist = (bot && target->GetPosition()) ? target->Distance(bot) : -1.f;

        std::ostringstream out;
        out << std::fixed << std::setprecision(1)
            << "status=" << TravelStatusName(uint8(target->GetStatus()))
            << " purpose=" << purpose
            << " quest=" << questId
            << " entry=" << target->GetEntry()
            << " dist=" << dist
            << " left_ms=" << target->GetTimeLeft()
            << " retry=" << target->GetRetryCount(true) << '/' << target->GetRetryCount(false)
            << " forced=" << uint32(target->IsForced());
        return out.str();
    }

}

namespace ai
{
namespace QuestLevelingDiag
{
    bool IsFocusBot(uint32 guid)
    {
        return guid == kFocusRavanne || guid == kFocusMalurith ||
            guid == kFocusDatykley || guid == kFocusDulnasha; // JARVEN_DIAG_20261102
    }

    bool Allow(uint32 guid, uint32 channel, uint32 intervalMs)
    {
        uint64 const key = (uint64(guid) << 8) ^ channel;
        return g_allow.Allow(key, WorldTimer::getMSTime(), intervalMs);
    }

    char const* RewardBlockReason(Player* bot, Quest const* quest)
    {
        if (!bot || !quest)
            return "no_quest";
        if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_HARDCORE_ONLY) && !bot->IsHardcore())
            return "challenge_hardcore_only";
        if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_NOT_HARDCORE) && bot->IsHardcore())
            return "challenge_not_hardcore";
        if (quest->IsAutoComplete())
        {
            if (!bot->CanTakeQuest(quest, false, true))
                return "autocomplete_prereq";
        }
        else if (bot->GetQuestStatus(quest->GetQuestId()) != QUEST_STATUS_COMPLETE)
            return "not_complete";
        if (bot->GetQuestRewardStatus(quest->GetQuestId()))
            return "already_rewarded";
        if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_DELIVER))
        {
            for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
            {
                if (quest->ReqItemCount[i] && bot->GetItemCount(quest->ReqItemId[i]) < quest->ReqItemCount[i])
                    return "deliver_items";
            }
        }
        if (quest->GetRewOrReqMoney() < 0 && bot->GetMoney() < uint32(-quest->GetRewOrReqMoney()))
            return "money";
        return "ok";
    }

    void CountQuests(Player* bot, uint32& active, uint32& finished)
    {
        active = 0;
        finished = 0;
        if (!bot)
            return;
        for (auto const& entry : bot->getQuestStatusMap())
        {
            if (entry.second.m_rewarded)
                continue;
            ++active;
            if (entry.second.m_status == QUEST_STATUS_COMPLETE)
                ++finished;
        }
    }

    BotPlace MakePlace(Player* bot, bool turnInOnly)
    {
        BotPlace place;
        if (!bot)
            return place;
        place.name = bot->GetName();
        place.guid = bot->GetGUIDLow();
        place.level = bot->GetLevel();
        place.map = bot->GetMapId();
        place.zoneId = bot->GetZoneId();
        place.zone = WorldPosition(bot).getAreaName(true, true);
        place.xp = bot->GetUInt32Value(PLAYER_XP);
        place.levelTime = bot->GetLevelPlayedTime();
        place.xpOn = bot->HasXPGainEnabled();
        place.hardcore = bot->IsHardcore();
        place.turnInOnly = turnInOnly;
        CountQuests(bot, place.active, place.finished);
        return place;
    }

    void LogTravelPick(Player* bot, std::string const& winner, float winnerRelevance,
        std::vector<std::pair<std::string, float>> const& triggered)
    {
        // Focus bots only (Ravanne 970, Malurith 2190).
        if (!bot || !IsFocusBot(bot->GetGUIDLow()))
            return;

        uint32 const guid = bot->GetGUIDLow();
        if (!Allow(guid, 3, 10000u))
            return;

        uint32 active = 0, finished = 0;
        CountQuests(bot, active, finished);

        bool questTriggered = false;
        bool grindWon = ShortRequest(winner) == "Grind";
        std::ostringstream candidates;
        for (auto const& item : triggered)
        {
            std::string shortName = ShortRequest(item.first);
            if (shortName == "quest")
                questTriggered = true;
            if (candidates.tellp() > 0)
                candidates << ',';
            candidates << shortName << '@' << std::fixed << std::setprecision(3) << item.second;
        }

        char const* beat = !questTriggered ? "na" : (grindWon ? "yes" : "no");
        Log::Instance().out(LOG_BOT_DIAG, "[TravelPick] bot=%s guid=%u level=%u map=%u zone=%s zoneId=%u xp=%u xpOn=%u hardcore=%u levelTime=%u active=%u finished=%u winner=%s winnerRel=%.3f grindBeatQuest=%s candidates=%s",
            bot->GetName(), guid, bot->GetLevel(), bot->GetMapId(),
            OneLine(WorldPosition(bot).getAreaName(true, true)).c_str(), bot->GetZoneId(),
            bot->GetUInt32Value(PLAYER_XP), uint32(bot->HasXPGainEnabled()), uint32(bot->IsHardcore()),
            bot->GetLevelPlayedTime(), active, finished,
            ShortRequest(winner).c_str(), winnerRelevance, beat,
            candidates.str().empty() ? "-" : candidates.str().c_str());
    }

    void LogTurnIn(char const* source, BotPlace const& place, TurnInMeta const& meta, PartitionStats const* stats)
    {
        PartitionStats empty;
        PartitionStats const& probe = stats ? *stats : empty;
        uint32 nearestMap = probe.kept ? probe.nearestKeptMap : probe.nearestRejectMap;
        float nearestDist = probe.kept ? probe.nearestKept : probe.nearestReject;
        std::string nearestZone;
        if (probe.kept)
            nearestZone = WorldPosition(probe.nearestKeptMap, probe.nearestKeptX, probe.nearestKeptY, probe.nearestKeptZ).getAreaName(true, true);

        bool cross = nearestMap && IsContinentMap(place.map) && IsContinentMap(nearestMap) && nearestMap != place.map;
        char const* crossText = nearestMap ? (cross ? "yes" : "no") : "na";
        bool questInZone = meta.zoneOrSort > 0 && uint32(meta.zoneOrSort) == place.zoneId;

        Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnIn] source=%s bot=%s guid=%u level=%u map=%u zone=%s zoneId=%u active=%u finished=%u turnInOnly=%u quest=%u title=\"%s\" canReward=%u reason=%s questZone=%d questZoneName=%s questInCurrentZone=%u range=%.0f kept=%u nearestMap=%u nearestZone=%s dist=%.0f crossContinent=%s filter=%s impossible=%u/%s unreachable=%u destRange=%u noPartition=%u rejectLevel=%u rejectLevelUnknown=%u rejectDistance=%u",
            source, place.name.c_str(), place.guid, place.level, place.map, OneLine(place.zone).c_str(), place.zoneId,
            place.active, place.finished, uint32(place.turnInOnly),
            meta.questId, OneLine(meta.title).c_str(), uint32(strcmp(meta.reason, "ok") == 0), meta.reason,
            meta.zoneOrSort, ZoneName(meta.zoneOrSort), uint32(questInZone), meta.range,
            probe.kept, nearestMap, OneLine(nearestZone).c_str(), nearestDist < 0.f ? -1.0 : nearestDist, crossText,
            stats ? PrimaryReject(probe) : (meta.fetched ? "pending" : "not_fetched"),
            probe.impossible, probe.firstImpossible, probe.unreachable, probe.destRange, probe.noPartition,
            probe.rejectLevel, probe.rejectLevelUnknown, probe.rejectDistance);
    }

    void LogRelocate(Player* bot, char const* reason, uint32 newMap, float x, float y, float z, bool rpgCooldown)
    {
        if (!bot)
            return;

        uint32 const oldMap = bot->GetMapId();
        uint32 const oldZone = bot->GetZoneId();
        uint32 const newZone = sTerrainMgr.GetZoneId(newMap, x, y, z);
        uint32 active = 0, finished = 0;
        CountQuests(bot, active, finished);

        uint32 finOld = 0, actOld = 0, finNew = 0, actNew = 0, finOther = 0, actOther = 0;
        for (auto const& entry : bot->getQuestStatusMap())
        {
            if (entry.second.m_rewarded)
                continue;
            Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
            int32 const zoneOrSort = quest ? quest->GetZoneOrSort() : 0;
            bool const complete = entry.second.m_status == QUEST_STATUS_COMPLETE;
            bool const inOld = zoneOrSort > 0 && uint32(zoneOrSort) == oldZone;
            bool const inNew = zoneOrSort > 0 && uint32(zoneOrSort) == newZone;
            if (inOld)
            {
                ++actOld;
                if (complete)
                    ++finOld;
            }
            else
            {
                ++actOther;
                if (complete)
                    ++finOther;
            }
            if (inNew)
            {
                ++actNew;
                if (complete)
                    ++finNew;
            }
        }

        Log::Instance().out(LOG_BOT_DIAG, "[Relocate] bot=%s guid=%u level=%u reason=%s oldMap=%u oldZone=%u oldZoneName=%s newMap=%u newZone=%u newZoneName=%s active=%u finished=%u activeOldZone=%u finishedOldZone=%u activeNewZone=%u finishedNewZone=%u activeOtherZone=%u finishedOtherZone=%u travelCooldownSec=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), reason ? reason : "?",
            oldMap, oldZone, ZoneName(int32(oldZone)),
            newMap, newZone, ZoneName(int32(newZone)),
            active, finished, actOld, finOld, actNew, finNew, actOther, finOther,
            rpgCooldown ? 600u : 0u);
    }

    void LogTurnInResult(Player* bot, Quest const* quest, bool rewarded, int32 rewardIndex, char const* detail)
    {
        if (!bot || !quest || !IsFocusBot(bot->GetGUIDLow()))
            return;

        char const* reason = rewarded ? "ok" : RewardBlockReason(bot, quest);
        // RewardBlockReason mirrors CanRewardQuest(quest, msg) only. The
        // per-reward overload also needs bag space for the reward item, and
        // calling it would send SMSG_QUESTGIVER_QUEST_FAILED, so check the
        // space directly (read-only).
        if (!rewarded && strcmp(reason, "ok") == 0 && rewardIndex >= 0 &&
            uint32(rewardIndex) < QUEST_REWARD_CHOICES_COUNT && quest->RewChoiceItemId[rewardIndex])
        {
            ItemPosCountVec dest;
            if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, quest->RewChoiceItemId[rewardIndex],
                    quest->RewChoiceItemCount[rewardIndex]) != EQUIP_ERR_OK)
                reason = "reward_no_space";
        }
        Log::Instance().out(LOG_BOT_DIAG, "[TurnInResult] bot=%s guid=%u level=%u quest=%u title=\"%s\" result=%s reason=%s rewardIndex=%d detail=%s retry=none cooldown=none",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), quest->GetQuestId(),
            OneLine(quest->GetTitle()).c_str(), rewarded ? "rewarded" : "failed",
            reason, rewardIndex, detail ? detail : "-");
    }

    void LogFactoryLevel(Player* bot, char const* path, uint32 newLevel, uint32 oldXp, bool resetXp)
    {
        if (!bot)
            return;
        Log::Instance().out(LOG_BOT_DIAG, "[FactoryLevel] bot=%s guid=%u path=%s oldLevel=%u newLevel=%u oldXp=%u resetXp=%u disableRandomLevels=%u",
            bot->GetName(), bot->GetGUIDLow(), path ? path : "?",
            bot->GetLevel(), newLevel, oldXp, uint32(resetXp),
            uint32(sPlayerbotAIConfig.disableRandomLevels));
    }

    char const* TakerInactiveClause(Player* bot, TravelDestination* dest)
    {
        if (!bot || !dest)
            return "inactive";

        PlayerTravelInfo info(bot);
        if (!dest->IsPossible(info))
            return ImpossibleReason(dest, info);

        std::string param = "following party,can turn in quest npc::" + std::to_string(dest->GetEntry());
        bool canTurnIn = false;
        if (PlayerbotAI* takerAi = GetBotAI(bot))
        {
            if (auto* value = takerAi->GetAiObjectContext()->GetValue<bool>("group or", param))
                canTurnIn = value->Get();
        }
        if (!canTurnIn)
            return "can_turn_in";
        if (dest->GetEntry() > 0 && GuidPosition(HIGHGUID_UNIT, dest->GetEntry()).IsHostileTo(bot))
            return "hostile";
        return "inactive_other";
    }

    void LogTakerInactive(Player* bot, TravelDestination* dest)
    {
        if (!bot || !dest || dest->GetPurpose() != TravelDestinationPurpose::QuestTaker)
            return;
        if (!IsFocusBot(bot->GetGUIDLow()))
            return;
        if (!Allow(bot->GetGUIDLow(), 4, 5000u))
            return;

        auto* taker = static_cast<QuestRelationTravelDestination*>(dest);
        char const* clause = TakerInactiveClause(bot, dest);

        Quest const* quest = sObjectMgr.GetQuestTemplate(taker->GetQuestId());
        Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnIn] source=select bot=%s guid=%u level=%u quest=%u title=\"%s\" entry=%d filter=inactive clause=%s dist=%.0f",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), taker->GetQuestId(),
            quest ? OneLine(quest->GetTitle()).c_str() : "",
            dest->GetEntry(), clause, dest->DistanceTo(bot));
    }

    void LogTravelApply(Player* bot, uint32 questId, int32 entry, bool active, char const* reason, float dist)
    {
        if (!bot || !IsFocusBot(bot->GetGUIDLow()))
            return;
        if (!reason || !reason[0])
            reason = "none";

        uint32 const channel = TravelApplyChannel(active, reason);
        if (!Allow(bot->GetGUIDLow(), channel, TRAVEL_TURNIN_DIAG_INTERVAL_MS))
            return;

        Log::Instance().out(LOG_BOT_DIAG, "[TravelApply] bot=%s guid=%u quest=%u entry=%d active=%u reason=%s dist=%.0f",
            bot->GetName(), bot->GetGUIDLow(), questId, entry, uint32(active), reason, dist);
    }

    void LogTravelMove(Player* bot, uint32 questId, int32 entry, char const* reason, float dist, float cutoff)
    {
        if (!bot || !IsFocusBot(bot->GetGUIDLow()))
            return;
        if (!reason || !reason[0])
            reason = "none";

        uint32 const channel = TravelMoveChannel(reason);
        if (!Allow(bot->GetGUIDLow(), channel, TRAVEL_TURNIN_DIAG_INTERVAL_MS))
            return;

        if (cutoff >= 0.f)
        {
            Log::Instance().out(LOG_BOT_DIAG, "[TravelMove] bot=%s guid=%u quest=%u entry=%d reason=%s dist=%.0f cutoff=%.0f",
                bot->GetName(), bot->GetGUIDLow(), questId, entry, reason, dist, cutoff);
            return;
        }

        Log::Instance().out(LOG_BOT_DIAG, "[TravelMove] bot=%s guid=%u quest=%u entry=%d reason=%s dist=%.0f",
            bot->GetName(), bot->GetGUIDLow(), questId, entry, reason, dist);
    }

    void LogTravelMoveTarget(Player* bot, char const* reason, float dist, float cutoff, WorldPosition const* end)
    {
        if (!bot || !reason || !IsFocusBot(bot->GetGUIDLow()))
            return;

        PlayerbotAI* botAi = GetBotAI(bot);
        if (!botAi || !botAi->GetAiObjectContext())
            return;

        auto* value = botAi->GetAiObjectContext()->GetValue<TravelTarget*>("travel target");
        TravelTarget* target = value ? value->Get() : nullptr;
        if (!target || !target->GetDestination() || target->GetDestination()->GetPurpose() != TravelDestinationPurpose::QuestTaker)
            return;

        if (end)
        {
            if (!target->GetPosition() || target->GetPosition()->getMapId() != end->getMapId() || target->GetPosition()->distance(*end) > 1.f)
                return;
        }

        auto* relation = dynamic_cast<QuestRelationTravelDestination*>(target->GetDestination());
        LogTravelMove(bot, relation ? relation->GetQuestId() : 0, target->GetDestination()->GetEntry(), reason, dist, cutoff);
    }

    void MaybeProbeFocusBot(Player* bot)
    {
        if (!bot)
            return;
        uint32 const guid = bot->GetGUIDLow();
        if (!IsFocusBot(guid))
            return;

        if (World::IsStopped())
            return;

        // Deliberately leaked: a std::async future joins in its destructor,
        // and a static map would join an in-flight probe during static
        // destruction, after TravelMgr may already be gone. At most one probe
        // per focus bot is in flight (checked below), so this never grows.
        static std::mutex probeMu;
        static auto* probesPtr = new std::unordered_map<uint32, std::future<void>>();
        auto& probes = *probesPtr;
        {
            std::lock_guard<std::mutex> lock(probeMu);
            auto found = probes.find(guid);
            if (found != probes.end())
            {
                if (found->second.valid() &&
                    found->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    return;
                if (found->second.valid())
                {
                    try { found->second.get(); }
                    catch (...) {}
                }
                probes.erase(found);
            }
        }

        if (!Allow(guid, 1, 60000))
            return;

        LogXpSnapshot(bot);

        uint32 active = 0, finished = 0;
        CountQuests(bot, active, finished);
        BotPlace place = MakePlace(bot, false);
        if (!finished)
        {
            Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnIn] source=focus_probe bot=%s guid=%u level=%u map=%u zone=%s active=%u finished=0 turnInOnly=0",
                place.name.c_str(), place.guid, place.level, place.map, OneLine(place.zone).c_str(), place.active);
            return;
        }

        if (!GetBotAI(bot))
            return;

        std::vector<TurnInMeta> metas;
        float const range = std::max(5000.f, 1000.f + float(place.level) * float(place.level) * 75.f);
        for (auto const& entry : bot->getQuestStatusMap())
        {
            if (entry.second.m_rewarded || entry.second.m_status != QUEST_STATUS_COMPLETE)
                continue;
            Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
            if (!quest)
                continue;
            TurnInMeta meta;
            meta.questId = entry.first;
            meta.title = quest->GetTitle();
            meta.reason = RewardBlockReason(bot, quest);
            meta.zoneOrSort = quest->GetZoneOrSort();
            meta.range = range;
            meta.fetched = strcmp(meta.reason, "ok") == 0;
            metas.push_back(std::move(meta));
        }

        bool const threshold = finished >= 5 || active + 2 >= MAX_QUEST_LOG_SIZE;
        bool rewardable = false;
        for (auto const& meta : metas)
            rewardable = rewardable || meta.fetched;
        place.turnInOnly = threshold && rewardable;

        std::vector<TurnInMeta> fetched;
        for (auto const& meta : metas)
        {
            if (!meta.fetched)
                LogTurnIn("focus_probe", place, meta, nullptr);
            else
                fetched.push_back(meta);
        }

        if (fetched.empty())
            return;

        PlayerTravelInfo info(bot);
        WorldPosition center(bot);
        auto fut = std::async(std::launch::async, [place, fetched, info, center]()
        {
            for (auto const& meta : fetched)
            {
                PartitionProbeScope scope(true);
                sTravelMgr.GetPartitions(center, kTravelPartitions, info,
                    uint32(TravelDestinationPurpose::QuestTaker), { int32(meta.questId) }, true, meta.range);
                PartitionStats stats = ConsumePartitionProbe();
                LogTurnIn("focus_probe", place, meta, &stats);
            }
        });

        std::lock_guard<std::mutex> lock(probeMu);
        probes[guid] = std::move(fut);
    }

    bool PartitionProbeArmed()
    {
        return g_probeArmed;
    }

    void ArmPartitionProbe()
    {
        g_probe = PartitionStats();
        g_probeArmed = true;
    }

    PartitionStats ConsumePartitionProbe()
    {
        g_probeArmed = false;
        return g_probe;
    }

    void DisarmPartitionProbe()
    {
        g_probeArmed = false;
    }

    void NoteImpossible(TravelDestination* dest, PlayerTravelInfo const& info)
    {
        if (!g_probeArmed || !dest)
            return;
        ++g_probe.impossible;
        if (strcmp(g_probe.firstImpossible, "none") == 0)
            g_probe.firstImpossible = ImpossibleReason(dest, info);
    }

    void NoteUnreachable()
    {
        if (g_probeArmed)
            ++g_probe.unreachable;
    }

    void NoteDestRange(float distance)
    {
        if (!g_probeArmed)
            return;
        ++g_probe.destRange;
        if (g_probe.nearestReject < 0.f || distance < g_probe.nearestReject)
            g_probe.nearestReject = distance;
    }

    void NoteNoPartition()
    {
        if (g_probeArmed)
            ++g_probe.noPartition;
    }

    // DRT_REQ_DIAG_20261127 (TEMP)
    void NoteUnsafe()
    {
        if (g_probeArmed)
            ++g_probe.rejectUnsafe;
    }

    // DRT_REQ_DIAG_20261127 (TEMP)
    void NoteDestinations(uint32 count)
    {
        if (g_probeArmed)
            g_probe.destinations += count;
    }

    void NoteLevel(WorldPosition const* pos, float distance)
    {
        if (!g_probeArmed)
            return;
        if (pos && !pos->getAreaLevel())
            ++g_probe.rejectLevelUnknown;
        else
            ++g_probe.rejectLevel;
        if (g_probe.nearestReject < 0.f || distance < g_probe.nearestReject)
        {
            g_probe.nearestReject = distance;
            g_probe.nearestRejectMap = pos ? pos->getMapId() : 0;
        }
    }

    void NoteDistance(WorldPosition const* pos, float distance)
    {
        if (!g_probeArmed)
            return;
        ++g_probe.rejectDistance;
        if (g_probe.nearestReject < 0.f || distance < g_probe.nearestReject)
        {
            g_probe.nearestReject = distance;
            g_probe.nearestRejectMap = pos ? pos->getMapId() : 0;
        }
    }

    void NoteKept(WorldPosition const* pos, float distance)
    {
        if (!g_probeArmed)
            return;
        ++g_probe.kept;
        RememberNearest(g_probe.nearestKept, g_probe.nearestKeptMap, g_probe.nearestKeptX, g_probe.nearestKeptY, g_probe.nearestKeptZ, pos, distance);
    }
    // TRAVEL_STEP_DIAG_20261015 ------------------------------------------------

    TravelStatusReason::TravelStatusReason(bool active, char const* source, char const* reason, std::string detail)
        : m_active(active)
    {
        if (!m_active)
            return;
        m_prevSource = t_statusSource;
        m_prevReason = t_statusReason;
        m_prevDetail.swap(t_statusDetail);
        t_statusSource = source;
        t_statusReason = reason;
        t_statusDetail.swap(detail);
    }

    TravelStatusReason::~TravelStatusReason()
    {
        if (!m_active)
            return;
        t_statusSource = m_prevSource;
        t_statusReason = m_prevReason;
        t_statusDetail.swap(m_prevDetail);
    }

    void NoteMttUseless(Player* bot, char const* reason)
    {
        TravelStepSlot* slot = bot ? TravelStepSlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        BumpCount(slot->useless, slot->uselessOther, reason ? reason : "none");
    }

    void NoteTravelMove(Player* bot, char const* result, float dist, uint32 moveRetry)
    {
        TravelStepSlot* slot = bot ? TravelStepSlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        BumpCount(slot->moves, slot->movesOther, result ? result : "none");
        slot->lastMove = result ? result : "none";
        slot->lastMoveDist = dist;
        slot->lastMoveRetry = moveRetry;
    }

    void EndTravelTick(Player* bot, TravelTickNote const& note)
    {
        TravelStepSlot* slot = bot ? TravelStepSlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;

        // The bot's own, persistent travel target. Status hooks only report
        // changes of this object (temporary TravelTargets are ignored).
        TravelTarget* target = nullptr;
        if (PlayerbotAI* botAi = GetBotAI(bot))
            if (AiObjectContext* context = botAi->GetAiObjectContext())
                target = context->GetValue<TravelTarget*>("travel target")->Get();
        slot->target.store(target, std::memory_order_relaxed);

        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(slot->lock);

        if (!slot->windowStart)
            slot->windowStart = now;

        ++slot->ticks;
        if (note.executed)
        {
            ++slot->executedTicks;
            BumpCount(slot->winners, slot->winnersOther, note.winner);
            slot->lastWinner = note.winner;
            slot->lastWinnerRelevance = note.winnerRelevance;
        }

        MttOutcome const outcome = note.mtt < MttOutcome::Count ? note.mtt : MttOutcome::Absent;
        ++slot->mtt[uint32(outcome)];
        if (note.mttSeen || outcome == MttOutcome::NotReached)
            slot->lastMttRelevance = note.mttRelevance;

        uint32 const elapsed = WorldTimer::getMSTimeDiff(slot->windowStart, now);
        if (elapsed < TRAVEL_STEP_INTERVAL_MS)
            return;

        std::ostringstream mtt;
        for (uint32 i = 0; i < uint32(MttOutcome::Count); ++i)
        {
            if (!slot->mtt[i])
                continue;
            if (mtt.tellp() > 0)
                mtt << ',';
            mtt << kMttOutcomeNames[i] << ':' << slot->mtt[i];
        }

        std::string const targetText = DescribeTravelTarget(bot, target);

        Log::Instance().out(LOG_BOT_DIAG,
            "[TravelStep] bot=%s guid=%u window_ms=%u ticks=%u executed=%u winners=%s last_winner=\"%s\" last_rel=%.3f "
            "mtt=%s mtt_rel=%.3f mtt_useless=%s moves=%s last_move=%s move_dist=%.1f move_retry=%u %s",
            bot->GetName(), bot->GetGUIDLow(), elapsed, slot->ticks, slot->executedTicks,
            JoinCounts(slot->winners, slot->winnersOther).c_str(),
            OneLine(slot->lastWinner).c_str(), slot->lastWinnerRelevance,
            mtt.str().c_str(), slot->lastMttRelevance,
            JoinCounts(slot->useless, slot->uselessOther).c_str(),
            JoinCounts(slot->moves, slot->movesOther).c_str(),
            slot->lastMove.empty() ? "none" : slot->lastMove.c_str(), slot->lastMoveDist, slot->lastMoveRetry,
            targetText.c_str());

        slot->ResetWindow(now);
    }

    // DRT_REQ_DIAG_20261127 (TEMP): the reason a TravelStatusReason scope set on this thread.
    char const* CurrentStatusSource() { return t_statusSource; }
    char const* CurrentStatusReason() { return t_statusReason; }

    void OnTravelStatusSet(Player* bot, TravelTarget const* target, uint8 oldStatus, uint8 newStatus)
    {
        TravelStepSlot* slot = bot ? TravelStepSlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot || !target || slot->target.load(std::memory_order_relaxed) != target)
            return;

        TravelDestination const* dest = target->GetDestination();

        std::lock_guard<std::mutex> guard(slot->lock);
        // Re-setting the same status for the same destination only restarts
        // its timer; that is not a transition.
        if (oldStatus == newStatus && slot->statusLogged && slot->lastStatus == newStatus && slot->lastDest == dest)
            return;

        slot->statusLogged = true;
        slot->lastStatus = newStatus;
        slot->lastDest = dest;

        std::string const targetText = DescribeTravelTarget(bot, target);
        Log::Instance().out(LOG_BOT_DIAG,
            "[TravelStatus] bot=%s guid=%u from=%s to=%s source=%s reason=%s detail=\"%s\" %s",
            bot->GetName(), bot->GetGUIDLow(), TravelStatusName(oldStatus), TravelStatusName(newStatus),
            t_statusSource ? t_statusSource : "unattributed",
            t_statusReason ? t_statusReason : "unattributed",
            OneLine(t_statusDetail).c_str(), targetText.c_str());
    }
}
}

// ---- JARVEN_DIAG_20261102 (focus bots only, logging only) ----
namespace
{
    thread_local char const* t_moveTo2Reason = nullptr;
    thread_local char const* t_moveTo2Detail = nullptr;

    // Native PathFinder from the bot to a point, read only.
    std::string MovePathProbe(Player* bot, float x, float y, float z)
    {
        PathFinder path(bot);
        path.calculate(Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), Vector3(x, y, z), false);
        auto const& points = path.getPath();
        float gap = -1.f, endZ = 0.f;
        if (!points.empty())
        {
            Vector3 const& back = points.back();
            gap = std::sqrt((back.x - x) * (back.x - x) + (back.y - y) * (back.y - y) + (back.z - z) * (back.z - z));
            endZ = back.z;
        }
        std::ostringstream out;
        out << "type=0x" << std::hex << uint32(path.getPathType()) << std::dec
            << std::fixed << std::setprecision(1)
            << " points=" << points.size()
            << " len=" << (points.size() >= 2 ? path.Length() : 0.f)
            << " end_gap=" << gap << " end_z=" << endZ;
        return out.str();
    }
}

namespace ai
{
namespace QuestLevelingDiag
{
    void NoteMoveTo2(Player* bot, char const* reason, char const* detail)
    {
        if (!bot || !IsFocusBot(bot->GetGUIDLow()))
            return;
        t_moveTo2Reason = reason;
        t_moveTo2Detail = reason ? detail : nullptr;
    }

    void LogTravelMoveResult(Player* bot, TravelTarget* target, bool moved, char const* reasonOverride,
        std::string const& detailOverride, float px, float py, float pz, bool losChosen, bool losAtNpc)
    {
        char const* reason = reasonOverride ? reasonOverride : t_moveTo2Reason;
        char const* detail = reasonOverride ? detailOverride.c_str() : t_moveTo2Detail;
        t_moveTo2Reason = nullptr;
        t_moveTo2Detail = nullptr;

        if (!bot || !target || !IsFocusBot(bot->GetGUIDLow()))
            return;
        if (!reason)
            reason = "unattributed";

        uint32 channel = 40, interval = 1000u;
        if (reasonOverride)
        {
            channel = 42;
            interval = 5000u;
        }
        else if (moved)
        {
            // A move that was started or is still running is not logged.
            if (!strcmp(reason, "dispatched") || !strcmp(reason, "continue_running"))
                return;
            channel = 41;
            interval = 5000u;
        }
        if (!Allow(bot->GetGUIDLow(), channel, interval))
            return;

        WorldPosition const* dest = target->GetPosition();
        bool const sameMap = dest && dest->getMapId() == bot->GetMapId();
        float const dx = sameMap ? dest->getX() - bot->GetPositionX() : 0.f;
        float const dy = sameMap ? dest->getY() - bot->GetPositionY() : 0.f;
        bool const near = sameMap && dx * dx + dy * dy < 200.f * 200.f;

        std::string pathPoint = "na", pathDest = "na";
        uint32 seesDest = 2; // 2 = not checked
        if (near)
        {
            pathPoint = MovePathProbe(bot, px, py, pz);
            float const ex = dest->getX() - px, ey = dest->getY() - py, ez = dest->getZ() - pz;
            pathDest = (ex * ex + ey * ey + ez * ez < 0.25f) ? "same" : MovePathProbe(bot, dest->getX(), dest->getY(), dest->getZ());
            seesDest = uint32(npc_los_fix::BotSeesPoint(bot, dest->getX(), dest->getY(), dest->getZ()));
        }

        std::string const targetText = DescribeTravelTarget(bot, target);
        Log::Instance().out(LOG_BOT_DIAG,
            "[TravelMoveResult] bot=%s guid=%u result=%s reason=%s detail=\"%s\" pos=%.2f,%.2f,%.2f@%u "
            "point=%.2f,%.2f,%.2f dest=%.2f,%.2f,%.2f los_chosen=%u los_at_npc=%u sees_dest=%u "
            "path_point={%s} path_dest={%s} group=%u leader=%u %s",
            bot->GetName(), bot->GetGUIDLow(), moved ? "ok" : "failed", reason, OneLine(detail ? detail : "").c_str(),
            bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetMapId(),
            px, py, pz,
            dest ? dest->getX() : 0.f, dest ? dest->getY() : 0.f, dest ? dest->getZ() : 0.f,
            uint32(losChosen), uint32(losAtNpc), seesDest,
            pathPoint.c_str(), pathDest.c_str(),
            uint32(bot->GetGroup() != nullptr),
            uint32(bot->GetGroup() && bot->GetGroup()->IsLeader(bot->GetObjectGuid())),
            targetText.c_str());
    }
}
}

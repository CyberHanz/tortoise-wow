#pragma once

// TEMP START_QUEST_DRY_20261023. Logging only. When a TESTBOT changes zone,
// list unfinished quests whose givers all stand in its creation zone.
// Nothing is abandoned. Removal: delete this file and the OnZone call.

#include "Log.h"
#include "ObjectMgr.h"
#include "Maps/GridMap.h"
#include "Maps/Map.h"
#include "playerbot/PlayerbotAIConfig.h"

#include <atomic>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Player;

namespace start_quest_dry
{
    struct Spawn
    {
        uint32 map = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
    };

    struct Giver
    {
        uint32 entry = 0;
        bool gameObject = false;
    };

    struct Index
    {
        std::unordered_map<uint32, std::vector<Giver>> questGivers;
        std::unordered_map<uint32, std::vector<Spawn>> creatures;
        std::unordered_map<uint32, std::vector<Spawn>> objects;
    };

    inline Index const& Givers()
    {
        static Index index;
        static std::once_flag once;
        std::call_once(once, [&index]
        {

        std::unordered_set<uint32> creatureEntries;
        std::unordered_set<uint32> objectEntries;
        for (auto const& relation : sObjectMgr.GetCreatureQuestRelationsMap())
        {
            index.questGivers[relation.second].push_back(Giver{ relation.first, false });
            creatureEntries.insert(relation.first);
        }
        std::unordered_set<uint32> checkedObjectEntries;

        auto creatureWorker = [&](CreatureDataPair const& pair)
        {
            uint32 const entry = pair.second.creature_id[0];
            if (!creatureEntries.count(entry))
                return false;
            WorldLocation const& position = pair.second.position;
            index.creatures[entry].push_back(Spawn{ position.mapId, position.x, position.y, position.z });
            return false;
        };
        auto objectWorker = [&](GameObjectDataPair const& pair)
        {
            uint32 const entry = pair.second.id;
            if (checkedObjectEntries.insert(entry).second)
            {
                auto bounds = sObjectMgr.GetGOQuestRelationsMapBounds(entry);
                for (auto it = bounds.first; it != bounds.second; ++it)
                {
                    index.questGivers[it->second].push_back(Giver{ entry, true });
                    objectEntries.insert(entry);
                }
            }
            if (!objectEntries.count(entry))
                return false;
            WorldLocation const& position = pair.second.position;
            index.objects[entry].push_back(Spawn{ position.mapId, position.x, position.y, position.z });
            return false;
        };
        sObjectMgr.DoCreatureData(creatureWorker);
        sObjectMgr.DoGOData(objectWorker);
        });
        return index;
    }

    inline uint32 ZoneOf(Spawn const& spawn)
    {
        return sTerrainMgr.GetZoneId(spawn.map, spawn.x, spawn.y, spawn.z);
    }

    // Same result as before. The name is only for the reject counter.
    enum GiverReject : uint8
    {
        GiverOk = 0,
        GiverNone,
        GiverNoSpawn,
        GiverOtherZone
    };

    inline GiverReject GiversInStartZone(Index const& index, uint32 questId, uint32 startZone)
    {
        auto const found = index.questGivers.find(questId);
        if (found == index.questGivers.end() || found->second.empty())
            return GiverNone;

        for (Giver const& giver : found->second)
        {
            auto const& spawnMap = giver.gameObject ? index.objects : index.creatures;
            auto const spawns = spawnMap.find(giver.entry);
            if (spawns == spawnMap.end() || spawns->second.empty())
                return GiverNoSpawn;
            for (Spawn const& spawn : spawns->second)
            {
                uint32 const zone = ZoneOf(spawn);
                if (!zone || zone != startZone)
                    return GiverOtherZone;
            }
        }
        return GiverOk;
    }

    enum Gate : uint8
    {
        ZoneChange = 0,
        NotTestbot,
        NoCreateInfo,
        NoStartArea,
        StillHome,
        QuestNotOpen,
        QuestOtherZone,
        NoGiver,
        NoSpawn,
        OtherZone,
        Listed,
        GateCount
    };

    inline char const* GateName(Gate gate)
    {
        switch (gate)
        {
        case ZoneChange: return "zone_change";
        case NotTestbot: return "not_testbot";
        case NoCreateInfo: return "no_createinfo";
        case NoStartArea: return "no_start_area";
        case StillHome: return "still_home";
        case QuestNotOpen: return "quest_not_open";
        case QuestOtherZone: return "quest_other_zone";
        case NoGiver: return "no_giver";
        case NoSpawn: return "no_spawn";
        case OtherZone: return "giver_other_zone";
        case Listed: return "listed";
        default: return "other";
        }
    }

    inline std::atomic<uint32> gateCount[GateCount];
    inline std::atomic<uint32> gateFlush{ 0 };

    inline void Count(Gate gate)
    {
        gateCount[gate].fetch_add(1, std::memory_order_relaxed);
        uint32 const now = uint32(time(nullptr));
        uint32 prev = gateFlush.load(std::memory_order_relaxed);
        if (prev == 0)
        {
            gateFlush.compare_exchange_strong(prev, now, std::memory_order_relaxed);
            return;
        }
        if (now - prev < 60)
            return;
        if (!gateFlush.compare_exchange_strong(prev, now, std::memory_order_relaxed))
            return;

        for (uint8 gateIndex = 0; gateIndex < GateCount; ++gateIndex)
        {
            uint32 const n = gateCount[gateIndex].exchange(0, std::memory_order_relaxed);
            if (!n)
                continue;
            Log::Instance().out(LOG_BOT_DIAG, "[StartQuestDry] reject=%s n=%u",
                GateName(Gate(gateIndex)), n);
        }
    }

    inline void OnZone(Player* bot, uint32& seenZone)
    {
        if (!bot || !bot->IsInWorld())
            return;

        uint32 const zone = bot->GetZoneId();
        if (!zone || zone == seenZone)
            return;
        seenZone = zone;
        Count(ZoneChange);

        WorldSession* session = bot->GetSession();
        if (!session || sPlayerbotAIConfig.PopulationOfAccountId(session->GetAccountId()) != ai::BotPopulation::Testbot)
        {
            Count(NotTestbot);
            return;
        }

        PlayerInfo const* info = sObjectMgr.GetPlayerInfo(bot->getRace(), bot->getClass());
        if (!info || !info->areaId)
        {
            Count(NoCreateInfo);
            return;
        }
        AreaEntry const* startArea = AreaEntry::GetById(info->areaId);
        if (!startArea)
        {
            Count(NoStartArea);
            return;
        }
        uint32 const startZone = startArea->IsZone() ? startArea->Id : startArea->ZoneId;
        if (!startZone || zone == startZone)
        {
            Count(StillHome);
            return;
        }

        Index const& index = Givers();
        for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 const questId = bot->GetQuestSlotQuestId(slot);
            if (!questId)
                continue;
            QuestStatus const status = bot->GetQuestStatus(questId);
            if (status != QUEST_STATUS_INCOMPLETE && status != QUEST_STATUS_FAILED)
            {
                Count(QuestNotOpen);
                continue;
            }
            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
            if (!quest)
                continue;
            if (quest->GetZoneOrSort() > 0 && uint32(quest->GetZoneOrSort()) != startZone)
            {
                Count(QuestOtherZone);
                continue;
            }
            switch (GiversInStartZone(index, questId, startZone))
            {
            case GiverNone: Count(NoGiver); continue;
            case GiverNoSpawn: Count(NoSpawn); continue;
            case GiverOtherZone: Count(OtherZone); continue;
            case GiverOk: break;
            }

            Count(Listed);
            Log::Instance().out(LOG_BOT_DIAG,
                "[StartQuestDry] bot=%u quest=%u leftZone=%u",
                bot->GetGUIDLow(), questId, zone);
        }
    }
}

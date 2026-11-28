/*
 * Copyright (C) 2005-2011 MaNGOS <http://getmangos.com/>
 * Copyright (C) 2009-2011 MaNGOSZero <https://github.com/mangos/zero>
 * Copyright (C) 2011-2016 Nostalrius <https://nostalrius.org>
 * Copyright (C) 2016-2017 Elysium Project <https://github.com/elysium-project>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "DynamicExtraSpawn.h"

#include "CellImpl.h"
#include "Creature.h"
#include "CreatureLinkingMgr.h"
#include "GridNotifiers.h"
#include "Map.h"
#include "MoveMap.h"
#include "MoveMapSharedDefines.h"
#include "ObjectMgr.h"
#include "PathFinder.h"
#include "Player.h"
#include "PoolManager.h"
#include "TemporarySummon.h"
#include "Timer.h"
#include "CreatureGroups.h"
#include "World.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace
{
uint32 const BlockedExtraFlags =
    CREATURE_FLAG_EXTRA_INSTANCE_BIND |
    CREATURE_FLAG_EXTRA_GUARD |
    CREATURE_FLAG_EXTRA_INVISIBLE |
    CREATURE_FLAG_EXTRA_AGGRO_ZONE |
    CREATURE_FLAG_EXTRA_SUMMON_GUARD |
    CREATURE_FLAG_EXTRA_NO_TARGET |
    CREATURE_FLAG_EXTRA_ONLY_VISIBLE_TO_FRIENDLY |
    CREATURE_FLAG_EXTRA_DESPAWN_INSTANTLY;

uint32 const BlockedUnitFlags =
    UNIT_FLAG_IMMUNE_TO_PLAYER |
    UNIT_FLAG_NON_ATTACKABLE_2 |
    UNIT_FLAG_NOT_SELECTABLE;

uint32 const BlockedSpawnFlags =
    SPAWN_FLAG_DISABLED |
    SPAWN_FLAG_NOT_VISIBLE |
    SPAWN_FLAG_DEAD |
    SPAWN_FLAG_NO_DYNAMIC_RESPAWN;

std::once_flag s_uniqueOnce;
std::unordered_set<uint32> s_uniqueEntries;

struct PlayerSample
{
    Player* player = nullptr;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32 level = 0;
    uint32 areaId = 0;
    uint32 cellX = 0;
    uint32 cellY = 0;
    bool grouped = false;
};

struct Anchor
{
    Creature* creature = nullptr;
    uint32 entry = 0;
    uint32 level = 0;
    uint32 aliveStatic = 0;
};

uint64 CellKey(uint32 x, uint32 y)
{
    return (uint64(x) << 32) | uint64(y);
}

bool IsOrdinaryType(uint32 type)
{
    switch (type)
    {
        case CREATURE_TYPE_BEAST:
        case CREATURE_TYPE_DRAGONKIN:
        case CREATURE_TYPE_DEMON:
        case CREATURE_TYPE_ELEMENTAL:
        case CREATURE_TYPE_GIANT:
        case CREATURE_TYPE_UNDEAD:
        case CREATURE_TYPE_HUMANOID:
        case CREATURE_TYPE_MECHANICAL:
            return true;
        default:
            return false;
    }
}

bool HasQuestRelation(uint32 entry)
{
    QuestRelationsMapBounds starter = sObjectMgr.GetCreatureQuestRelationsMapBounds(entry);
    if (starter.first != starter.second)
        return true;
    QuestRelationsMapBounds turnIn = sObjectMgr.GetCreatureQuestInvolvedRelationsMapBounds(entry);
    return turnIn.first != turnIn.second;
}

bool IsEligibleTemplate(CreatureInfo const* info)
{
    if (!info)
        return false;
    if (info->rank != CREATURE_ELITE_NORMAL)
        return false;
    if (info->type_flags & CREATURE_TYPEFLAGS_BOSS)
        return false;
    if (!IsOrdinaryType(info->type))
        return false;
    if (info->npc_flags != UNIT_NPC_FLAG_NONE)
        return false;
    if (info->gossip_menu_id || info->trainer_id || info->trainer_spell || info->vendor_id)
        return false;
    if (info->civilian || info->racial_leader || info->phase_quest_id)
        return false;
    if (info->flags_extra & BlockedExtraFlags)
        return false;
    if (info->unit_flags & BlockedUnitFlags)
        return false;
    if (info->xp_multiplier <= 0.0f)
        return false;
    uint32 const maxLevel = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_MAX_LEVEL);
    if (maxLevel && info->level_max > maxLevel)
        return false;
    if (s_uniqueEntries.find(info->entry) != s_uniqueEntries.end())
        return false;
    if (HasQuestRelation(info->entry))
        return false;
    return true;
}

bool IsEligibleAnchor(Creature* creature)
{
    if (!creature || !creature->IsInWorld() || !creature->HasStaticDBSpawnData())
        return false;
    if (creature->IsTemporarySummon() || creature->IsPet() || creature->IsDeadByDefault() || creature->IsEscortable())
        return false;
    if (CreatureGroup* group = creature->GetCreatureGroup())
        if (group->IsFormation())
            return false;
    if (sCreatureLinkingMgr.IsLinkedEventTrigger(creature) || sCreatureLinkingMgr.GetLinkedTriggerInformation(creature))
        return false;
    if (sPoolMgr.IsPartOfAPool<Creature>(creature->GetDBTableGUIDLow()))
        return false;

    CreatureData const* data = creature->GetCreatureData();
    if (!data || (data->spawn_flags & BlockedSpawnFlags))
        return false;
    return IsEligibleTemplate(creature->GetCreatureInfo());
}

bool IsSafeSpawnPoint(Map* map, float originX, float originY, float originZ, float x, float y, float z, float maxRadius)
{
    if (!MaNGOS::IsValidMapCoord(x, y, z))
        return false;
    float const dx = x - originX;
    float const dy = y - originY;
    if (std::sqrt(dx * dx + dy * dy) < 3.0f)
        return false;
    if (std::sqrt(dx * dx + dy * dy) > maxRadius * 1.5f)
        return false;

    MMAP::MMapManager* mmap = MMAP::MMapFactory::createOrGetMMapManager();
    dtNavMeshQuery const* query = mmap ? mmap->GetNavMeshQuery(map->GetId()) : nullptr;
    if (!query)
        return false;

    float point[3] = { y, z, x };
    float closest[3] = { 0.0f, 0.0f, 0.0f };
    dtQueryFilter filter;
    filter.setIncludeFlags(NAV_GROUND);
    filter.setExcludeFlags(NAV_STEEP_SLOPES);
    if (!PathInfo::FindWalkPoly(query, point, filter, closest))
        return false;

    float const height = map->GetHeight(x, y, z + 2.0f);
    if (height <= INVALID_HEIGHT || std::fabs(height - z) > 3.0f)
        return false;
    // Same path as WorldObject::GetAreaId(): Map has no coordinate overload.
    TerrainInfo const* terrain = map->GetTerrain();
    if (!terrain || terrain->GetAreaId(x, y, z) != terrain->GetAreaId(originX, originY, originZ))
        return false;
    return true;
}

bool CanRetireLiving(Creature* creature)
{
    if (!creature || !creature->IsInWorld() || !creature->IsAlive())
        return false;
    if (creature->IsInCombat() || creature->IsCharmed() || creature->GetVictim())
        return false;
    if (!creature->GetThreatManager().isThreatListEmpty())
        return false;
    if (creature->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SKINNABLE) || !creature->loot.empty())
        return false;
    return true;
}
}

void BuildDynamicExtraSpawnCache()
{
    std::call_once(s_uniqueOnce, []
    {
        std::unordered_map<uint32, uint32> counts;
        for (auto const& pair : sObjectMgr.GetAllCreatureData())
        {
            for (uint32 entry : pair.second.creature_id)
            {
                if (entry)
                    ++counts[entry];
            }
        }
        for (auto const& count : counts)
        {
            if (count.second < 2)
                s_uniqueEntries.insert(count.first);
        }
    });
}

void DynamicExtraSpawn::Update(Map* map, uint32 diff)
{
    if (!map || map->IsUnloading())
        return;

    BuildDynamicExtraSpawnCache();

    uint32 const interval = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_INTERVAL_MS);
    if (!m_started)
        m_started = true;
    else
    {
        m_timer += diff;
        if (m_timer < interval)
            return;
        m_timer = 0;
    }

    bool const enabled = sWorld.getConfig(CONFIG_BOOL_DYNAMIC_EXTRA_SPAWN_ENABLE);
    bool const continentOnly = sWorld.getConfig(CONFIG_BOOL_DYNAMIC_EXTRA_SPAWN_CONTINENT_ONLY);
    bool const mapAllowed = enabled && map && !map->IsDungeon() && !map->IsBattleGround()
        && (!continentOnly || map->IsContinent());

    uint32 const now = WorldTimer::getMSTime();
    uint32 const lifetime = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_LIFETIME_MS);
    uint32 spawned = 0;

    auto retireRecord = [&](Record& record, Creature* creature) -> bool
    {
        if (!creature)
        {
            record.guid = 0;
            return true;
        }
        if (!CanRetireLiving(creature) || !creature->IsTemporarySummon())
            return false;
        static_cast<TemporarySummon*>(creature)->UnSummon();
        record.guid = 0;
        return true;
    };

    for (Record& record : m_records)
    {
        if (!record.guid)
            continue;
        Creature* creature = map->GetCreature(ObjectGuid(record.guid));
        if (!creature)
        {
            record.guid = 0;
            continue;
        }
        if (!mapAllowed)
            retireRecord(record, creature);
        else if (lifetime && WorldTimer::getMSTimeDiff(record.spawnedAtMs, now) >= lifetime)
            retireRecord(record, creature);
    }

    if (mapAllowed && map->HavePlayers())
    {
        float const range = sWorld.getConfig(CONFIG_FLOAT_DYNAMIC_EXTRA_SPAWN_RANGE);
        float const spawnRadius = sWorld.getConfig(CONFIG_FLOAT_DYNAMIC_EXTRA_SPAWN_SPAWN_RADIUS);
        uint32 const threshold = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_PLAYERS_THRESHOLD);
        uint32 const maxLevelDiff = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_PLAYERS_LEVELDIFF);
        uint32 const extraPerPlayer = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_EXTRA_PER_PLAYER);
        uint32 const maxPerArea = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_MAX_PER_AREA);
        uint32 const maxPerMap = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_MAX_PER_MAP);
        uint32 const maxPerPass = sWorld.getConfig(CONFIG_UINT32_DYNAMIC_EXTRA_SPAWN_MAX_PER_PASS);
        uint32 const cellRing = std::max<uint32>(1, uint32(range / SIZE_OF_GRID_CELL) + 1);

        std::vector<PlayerSample> samples;
        std::unordered_map<uint64, std::vector<uint32>> cells;
        samples.reserve(64);

        for (auto const& ref : map->GetPlayers())
        {
            Player* player = ref.getSource();
            if (!player || !player->IsInWorld() || !player->IsAlive() || player->IsGameMaster() || player->IsTaxiFlying())
                continue;
            PlayerSample sample;
            sample.player = player;
            sample.x = player->GetPositionX();
            sample.y = player->GetPositionY();
            sample.z = player->GetPositionZ();
            sample.level = player->GetLevel();
            sample.areaId = player->GetAreaId();
            CellPair pair = MaNGOS::ComputeCellPair(sample.x, sample.y);
            sample.cellX = pair.x_coord;
            sample.cellY = pair.y_coord;
            cells[CellKey(sample.cellX, sample.cellY)].push_back(uint32(samples.size()));
            samples.push_back(sample);
        }

        std::unordered_set<uint64> extraGuids;
        std::unordered_map<uint32, uint32> aliveExtrasPerArea;
        std::unordered_map<uint64, uint32> aliveExtrasPerAreaEntry;
        uint32 aliveOnMap = 0;
        for (Record const& record : m_records)
        {
            if (!record.guid)
                continue;
            extraGuids.insert(record.guid);
            Creature* creature = map->GetCreature(ObjectGuid(record.guid));
            if (!creature || !creature->IsAlive())
                continue;
            ++aliveOnMap;
            ++aliveExtrasPerArea[record.areaId];
            uint64 const key = (uint64(record.areaId) << 32) | record.entry;
            ++aliveExtrasPerAreaEntry[key];
        }

        auto playersNear = [&](float x, float y, uint32 areaId, uint32 level) -> uint32
        {
            uint32 count = 0;
            for (PlayerSample const& sample : samples)
            {
                if (sample.areaId != areaId)
                    continue;
                uint32 const delta = sample.level > level ? sample.level - level : level - sample.level;
                if (delta > maxLevelDiff)
                    continue;
                float const dx = sample.x - x;
                float const dy = sample.y - y;
                if (std::sqrt(dx * dx + dy * dy) <= range)
                    ++count;
            }
            return count;
        };

        auto tooCloseToPlayer = [&](float x, float y) -> bool
        {
            for (PlayerSample const& sample : samples)
            {
                float const dx = sample.x - x;
                float const dy = sample.y - y;
                if (std::sqrt(dx * dx + dy * dy) < 8.0f)
                    return true;
            }
            return false;
        };

        std::vector<std::pair<float, float>> spawnedPoints;

        auto considerGroup = [&](std::vector<uint32> const& group)
        {
            if (spawned >= maxPerPass || aliveOnMap >= maxPerMap)
                return;

            bool escort = false;
            for (uint32 index : group)
            {
                if (samples[index].player->GetEscortingGuid())
                    escort = true;
            }

            PlayerSample const& seed = samples[group.front()];
            if (escort)
                return;

            struct Collector
            {
                std::unordered_set<uint64> const* extras;
                std::vector<Creature*> found;
                void operator()(Creature* creature)
                {
                    if (!creature || extras->find(creature->GetGUID()) != extras->end())
                        return;
                    if (IsEligibleAnchor(creature))
                        found.push_back(creature);
                }
            } collector{ &extraGuids, {} };

            MaNGOS::CreatureWorker<Collector> worker(seed.player, collector);
            Cell::VisitGridObjects(seed.player, worker, range);

            std::unordered_map<uint32, Anchor> anchors;
            for (Creature* creature : collector.found)
            {
                if (creature->GetAreaId() != seed.areaId)
                    continue;
                bool attackable = creature->IsHostileToPlayers();
                if (!attackable)
                {
                    for (uint32 index : group)
                    {
                        if (!creature->IsFriendlyTo(samples[index].player))
                        {
                            attackable = true;
                            break;
                        }
                    }
                }
                if (!attackable)
                    continue;
                Anchor& anchor = anchors[creature->GetEntry()];
                anchor.entry = creature->GetEntry();
                anchor.level = creature->GetLevel();
                if (!anchor.creature || (creature->IsAlive() && !anchor.creature->IsAlive()))
                    anchor.creature = creature;
                if (creature->IsAlive())
                    ++anchor.aliveStatic;
            }
            if (anchors.empty())
                return;

            uint32 matchingPlayers = 0;
            for (uint32 index : group)
            {
                PlayerSample const& sample = samples[index];
                if (sample.areaId != seed.areaId)
                    continue;
                for (auto const& pair : anchors)
                {
                    uint32 const delta = sample.level > pair.second.level ? sample.level - pair.second.level : pair.second.level - sample.level;
                    if (delta <= maxLevelDiff)
                    {
                        ++matchingPlayers;
                        break;
                    }
                }
            }

            uint32 desired = 0;
            if (matchingPlayers >= threshold && extraPerPlayer && maxPerArea)
            {
                uint64 const raw = uint64(matchingPlayers - threshold + 1) * extraPerPlayer;
                desired = uint32(std::min<uint64>(raw, maxPerArea));
            }

            uint32 const already = aliveExtrasPerArea[seed.areaId];
            if (!desired || already >= maxPerArea)
                return;
            uint32 deficit = std::min(desired, maxPerArea - already);
            if (!deficit)
                return;

            std::vector<Anchor*> order;
            order.reserve(anchors.size());
            for (auto& pair : anchors)
                order.push_back(&pair.second);
            std::sort(order.begin(), order.end(), [&](Anchor const* a, Anchor const* b)
            {
                uint64 const keyA = (uint64(seed.areaId) << 32) | a->entry;
                uint64 const keyB = (uint64(seed.areaId) << 32) | b->entry;
                uint32 const loadA = a->aliveStatic + aliveExtrasPerAreaEntry[keyA];
                uint32 const loadB = b->aliveStatic + aliveExtrasPerAreaEntry[keyB];
                return loadA < loadB;
            });

            for (Anchor* anchor : order)
            {
                if (!deficit || spawned >= maxPerPass || aliveOnMap >= maxPerMap)
                    break;
                uint32 const nearby = playersNear(anchor->creature->GetPositionX(), anchor->creature->GetPositionY(), seed.areaId, anchor->level);
                if (nearby < threshold)
                    continue;

                float homeX, homeY, homeZ, homeO;
                anchor->creature->GetHomePosition(homeX, homeY, homeZ, homeO);
                bool placed = false;
                for (uint32 attempt = 0; attempt < 4 && !placed; ++attempt)
                {
                    float x = homeX;
                    float y = homeY;
                    float z = homeZ;
                    if (!map->GetWalkRandomPosition(nullptr, x, y, z, spawnRadius, false, NAV_GROUND))
                        continue;
                    if (map->IsInWater(x, y, z) && !anchor->creature->CanSwim())
                        continue;
                    if (!IsSafeSpawnPoint(map, homeX, homeY, homeZ, x, y, z, spawnRadius))
                        continue;
                    if (tooCloseToPlayer(x, y))
                        continue;
                    bool crowded = false;
                    for (auto const& point : spawnedPoints)
                    {
                        float const dx = point.first - x;
                        float const dy = point.second - y;
                        if (std::sqrt(dx * dx + dy * dy) < 4.0f)
                            crowded = true;
                    }
                    if (crowded)
                        continue;

                    Creature* created = map->SummonCreature(anchor->entry, x, y, z, homeO, TEMPSUMMON_DEAD_DESPAWN, 0, false);
                    if (!created)
                        continue;
                    created->SetHomePosition(x, y, z, homeO);
                    if (created->GetWorldMask() != anchor->creature->GetWorldMask())
                    {
                        created->SetWorldMask(anchor->creature->GetWorldMask());
                        created->UpdateObjectVisibility();
                    }
                    float const wander = anchor->creature->GetWanderDistance();
                    if (wander > 0.0f)
                    {
                        created->SetWanderDistance(wander);
                        created->GetMotionMaster()->MoveRandom(false, wander);
                    }

                    Record record;
                    record.guid = created->GetGUID();
                    record.entry = created->GetEntry();
                    record.areaId = seed.areaId;
                    record.spawnedAtMs = now;
                    m_records.push_back(record);
                    extraGuids.insert(record.guid);
                    uint64 const key = (uint64(seed.areaId) << 32) | record.entry;
                    ++aliveExtrasPerAreaEntry[key];
                    ++aliveExtrasPerArea[seed.areaId];
                    ++aliveOnMap;
                    ++spawned;
                    --deficit;
                    spawnedPoints.push_back(std::make_pair(x, y));
                    placed = true;
                }
            }
        };

        for (uint32 i = 0; i < samples.size() && spawned < maxPerPass; ++i)
        {
            if (samples[i].grouped)
                continue;
            std::vector<uint32> group;
            uint32 const minX = samples[i].cellX > cellRing ? samples[i].cellX - cellRing : 0;
            uint32 const minY = samples[i].cellY > cellRing ? samples[i].cellY - cellRing : 0;
            for (uint32 x = minX; x <= samples[i].cellX + cellRing; ++x)
            {
                for (uint32 y = minY; y <= samples[i].cellY + cellRing; ++y)
                {
                    auto found = cells.find(CellKey(x, y));
                    if (found == cells.end())
                        continue;
                    for (uint32 index : found->second)
                    {
                        if (samples[index].grouped)
                            continue;
                        float const dx = samples[index].x - samples[i].x;
                        float const dy = samples[index].y - samples[i].y;
                        if (std::sqrt(dx * dx + dy * dy) <= range)
                            group.push_back(index);
                    }
                }
            }
            if (group.size() < threshold)
                continue;
            for (uint32 index : group)
                samples[index].grouped = true;
            considerGroup(group);
        }

        for (Record& record : m_records)
        {
            if (!record.guid || record.spawnedAtMs == now)
                continue;
            Creature* creature = map->GetCreature(ObjectGuid(record.guid));
            if (!creature)
            {
                record.guid = 0;
                continue;
            }
            bool escortNear = false;
            uint32 near = 0;
            uint32 const level = creature->GetLevel();
            for (PlayerSample const& sample : samples)
            {
                if (sample.areaId != record.areaId)
                    continue;
                uint32 const delta = sample.level > level ? sample.level - level : level - sample.level;
                if (delta > maxLevelDiff)
                    continue;
                float const dx = sample.x - creature->GetPositionX();
                float const dy = sample.y - creature->GetPositionY();
                if (std::sqrt(dx * dx + dy * dy) > range)
                    continue;
                if (sample.player->GetEscortingGuid())
                    escortNear = true;
                ++near;
            }
            if (escortNear || near < threshold)
                retireRecord(record, creature);
        }
    }
    else if (!map->HavePlayers())
    {
        for (Record& record : m_records)
        {
            if (!record.guid)
                continue;
            Creature* creature = map->GetCreature(ObjectGuid(record.guid));
            retireRecord(record, creature);
        }
    }

    m_records.erase(std::remove_if(m_records.begin(), m_records.end(), [](Record const& record)
    {
        return record.guid == 0;
    }), m_records.end());
}

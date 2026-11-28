#ifndef MANGOS_AREA_LEVEL_CACHE_H
#define MANGOS_AREA_LEVEL_CACHE_H

// AREA_LEVEL_CACHE_FIX_20261030
//
// Area levels used by the travel level gates (TravelMgr::GetAreaLevel).
//
// What went wrong before:
//  - ai_playerbot_zone_level was write-once: a row was loaded and trusted
//    forever. Alah'Thalas (2040) carried -2 ("area not found") although
//    area_template has it with area_level 10, so every non-quest destination
//    there (trainers, auction house, vendors, mail) was refused.
//  - Generation and the sub-area average looped 0..GetNumRows(), the record
//    count (1633), while area ids run to 5556: 927 areas were never generated
//    and never counted as sub-areas.
//  - Negative sub-levels (-1/-2) went into the zone average, and the division
//    was unsigned (level / cnt with uint32): -2 became 4294967294, averages
//    became 715827881 or 2147483647.
//  - Missing areas were computed on demand from the destination search
//    threads, writing an unprotected std::unordered_map.
//
// Now: every area record is resolved once at startup, before any search runs,
// with signed arithmetic; the result is read-only afterwards. Precedence for
// one area:
//   1. not in area_template                      -> -2 (AreaMissing)
//   2. own area_level > 0                        -> area_level
//   3. stored cache value 1..MaxValidLevel       -> kept as it was
//   4. average of the sub-areas' own levels > 0  -> average (sub-areas with
//      nothing of their own are skipped, never counted as 0 or negative)
//   5. average of the hostile/neutral creatures in the area (needs a spawn
//      scan; only for areas that reach this step)
//   6. the first ancestor zone with an own level -> that level
//   7. nothing                                   -> -1 (AreaUnknown)
// A stored value of -2, 0, a negative or an absurd value is not trusted and
// recomputed; a stored -1 means "a creature scan found nothing" (that is the
// only way the old code wrote -1), so it skips step 5 and keeps steps 6/7.
//
// Standalone (no server headers): see tmp/area-level-cache-20261030/tests.

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ai
{
namespace area_level
{
    constexpr int32_t AreaMissing = -2;
    constexpr int32_t AreaUnknown = -1;
    constexpr int32_t MaxValidLevel = 255;

    inline bool IsValidLevel(int64_t level)
    {
        return level >= 1 && level <= MaxValidLevel;
    }

    // Signed average of the valid levels; anything <= 0 or absurd is skipped.
    // 0 when there is none. Never below 1 otherwise (as the old max(1, ...)).
    inline int32_t AverageValid(std::vector<int32_t> const& levels)
    {
        int64_t sum = 0;
        int64_t count = 0;
        for (int32_t level : levels)
        {
            if (!IsValidLevel(level))
                continue;
            sum += level;
            ++count;
        }
        if (!count)
            return 0;
        return static_cast<int32_t>(std::max<int64_t>(1, sum / count));
    }

    struct AreaRecord
    {
        uint32_t id = 0;
        uint32_t zone = 0;     // parent zone id, 0 for a zone
        int32_t areaLevel = 0; // area_template.area_level
    };

    enum class Source : uint8_t
    {
        Missing,
        Explicit,
        Stored,
        SubAreas,
        Creatures,
        Parent,
        Unknown
    };

    struct ResolveStats
    {
        uint32_t areas = 0;
        uint32_t explicitLevel = 0;
        uint32_t keptStored = 0;
        uint32_t subAreas = 0;
        uint32_t creatures = 0;
        uint32_t parent = 0;
        uint32_t unknown = 0;
        uint32_t storedReplaced = 0;   // a stored row whose value changed
        uint32_t storedInvalid = 0;    // stored -2, 0, other negative or absurd
    };

    struct StoredChange
    {
        uint32_t id = 0;
        int32_t stored = 0;
        int32_t level = 0;
    };

    class AreaLevelResolver
    {
    public:
        AreaLevelResolver(std::vector<AreaRecord> const& records, std::unordered_map<uint32_t, int32_t> const& stored)
            : storedLevels(stored)
        {
            for (AreaRecord const& record : records)
            {
                if (!record.id)
                    continue;
                areas[record.id] = record;
            }
            for (auto const& [id, record] : areas)
            {
                if (record.zone && record.zone != id)
                    children[record.zone].push_back(id);
            }
            for (auto& [zone, list] : children)
                std::sort(list.begin(), list.end());
        }

        // Areas whose own level can only come from their creatures (step 5).
        // The caller scans spawns for these ids only.
        std::vector<uint32_t> AreasNeedingCreatureLevel()
        {
            std::vector<uint32_t> result;
            ResetOwn();
            for (auto const& [id, record] : areas)
            {
                OwnLevel(id, nullptr);
                if (needsCreatures.count(id))
                    result.push_back(id);
            }
            std::sort(result.begin(), result.end());
            return result;
        }

        // creatureLevels: area id -> average creature level (> 0), from the
        // caller's spawn scan; may be empty.
        std::unordered_map<uint32_t, int32_t> Resolve(std::unordered_map<uint32_t, int32_t> const& creatureLevels,
            ResolveStats* stats = nullptr, std::vector<StoredChange>* changes = nullptr,
            std::unordered_map<uint32_t, Source>* sources = nullptr)
        {
            ResetOwn();
            std::unordered_map<uint32_t, int32_t> result;
            result.reserve(areas.size());

            for (auto const& [id, record] : areas)
            {
                Source source = Source::Unknown;
                int32_t level = OwnLevel(id, &creatureLevels, &source);
                if (level <= 0)
                {
                    level = AncestorLevel(id, creatureLevels);
                    source = level > 0 ? Source::Parent : Source::Unknown;
                    if (level <= 0)
                        level = AreaUnknown;
                }
                result[id] = level;
                if (sources)
                    (*sources)[id] = source;

                if (stats)
                {
                    ++stats->areas;
                    switch (source)
                    {
                        case Source::Explicit: ++stats->explicitLevel; break;
                        case Source::Stored: ++stats->keptStored; break;
                        case Source::SubAreas: ++stats->subAreas; break;
                        case Source::Creatures: ++stats->creatures; break;
                        case Source::Parent: ++stats->parent; break;
                        default: ++stats->unknown; break;
                    }
                }

                auto const storedIt = storedLevels.find(id);
                if (storedIt != storedLevels.end())
                {
                    if (!IsValidLevel(storedIt->second) && storedIt->second != AreaUnknown && stats)
                        ++stats->storedInvalid;
                    if (storedIt->second != level)
                    {
                        if (stats)
                            ++stats->storedReplaced;
                        if (changes)
                            changes->push_back({ id, storedIt->second, level });
                    }
                }
            }

            if (changes)
                std::sort(changes->begin(), changes->end(), [](StoredChange const& a, StoredChange const& b) { return a.id < b.id; });
            return result;
        }

        bool HasArea(uint32_t id) const { return areas.count(id) != 0; }

    private:
        void ResetOwn()
        {
            own.clear();
            inProgress.clear();
            needsCreatures.clear();
        }

        // Steps 2-5 for one area: what the area has of its own (not
        // inherited). 0 = nothing. creatureLevels nullptr = dry run that
        // only records which areas would need a creature scan.
        int32_t OwnLevel(uint32_t id, std::unordered_map<uint32_t, int32_t> const* creatureLevels, Source* source = nullptr)
        {
            auto const done = own.find(id);
            if (done != own.end())
            {
                if (source)
                    *source = done->second.second;
                return done->second.first;
            }

            auto const areaIt = areas.find(id);
            if (areaIt == areas.end())
            {
                if (source)
                    *source = Source::Missing;
                return 0;
            }

            // A zone listed (directly or not) as its own sub-area: nothing
            // of its own along that path.
            if (!inProgress.insert(id).second)
                return 0;

            AreaRecord const& record = areaIt->second;
            int32_t level = 0;
            Source found = Source::Unknown;
            bool storedUnknown = false;

            if (IsValidLevel(record.areaLevel))
            {
                level = record.areaLevel;
                found = Source::Explicit;
            }
            else
            {
                auto const storedIt = storedLevels.find(id);
                if (storedIt != storedLevels.end() && IsValidLevel(storedIt->second))
                {
                    level = storedIt->second;
                    found = Source::Stored;
                }
                else
                {
                    storedUnknown = storedIt != storedLevels.end() && storedIt->second == AreaUnknown;

                    std::vector<int32_t> subLevels;
                    auto const childIt = children.find(id);
                    if (childIt != children.end())
                    {
                        for (uint32_t child : childIt->second)
                            subLevels.push_back(OwnLevel(child, creatureLevels));
                    }
                    level = AverageValid(subLevels);
                    if (level > 0)
                        found = Source::SubAreas;
                    else if (!storedUnknown)
                    {
                        if (!creatureLevels)
                            needsCreatures.insert(id);
                        else
                        {
                            auto const creatureIt = creatureLevels->find(id);
                            if (creatureIt != creatureLevels->end() && IsValidLevel(creatureIt->second))
                            {
                                level = creatureIt->second;
                                found = Source::Creatures;
                            }
                        }
                    }
                }
            }

            inProgress.erase(id);
            if (level <= 0)
                level = 0;
            own[id] = { level, found };
            if (source)
                *source = found;
            return level;
        }

        // Step 6: the first ancestor zone with an own level.
        int32_t AncestorLevel(uint32_t id, std::unordered_map<uint32_t, int32_t> const& creatureLevels)
        {
            std::unordered_set<uint32_t> seen{ id };
            auto areaIt = areas.find(id);
            while (areaIt != areas.end() && areaIt->second.zone && seen.insert(areaIt->second.zone).second)
            {
                uint32_t const parent = areaIt->second.zone;
                int32_t const level = OwnLevel(parent, &creatureLevels);
                if (level > 0)
                    return level;
                areaIt = areas.find(parent);
            }
            return 0;
        }

        std::unordered_map<uint32_t, AreaRecord> areas;
        std::unordered_map<uint32_t, std::vector<uint32_t>> children;
        std::unordered_map<uint32_t, int32_t> const& storedLevels;
        std::unordered_map<uint32_t, std::pair<int32_t, Source>> own;
        std::unordered_set<uint32_t> inProgress;
        std::unordered_set<uint32_t> needsCreatures;
    };

    // Value written for an area that has no cache row yet (as the old code
    // did: the resolved level). Anything not a real level is written as -1,
    // never -2/0/absurd, so the row is readable by old and new code alike.
    inline int32_t PersistValue(Source source, int32_t level)
    {
        (void)source;
        return IsValidLevel(level) ? level : AreaUnknown;
    }

    // Read-only lookup for an area missing from the resolved table (an area
    // added after startup, or a call before the table was built). Never writes.
    // explicitLevel/parentLevel: area_template.area_level of the area and the
    // resolved level of its parent zone (0 when none).
    inline int32_t FallbackLevel(bool areaExists, int32_t explicitLevel, int32_t parentLevel)
    {
        if (!areaExists)
            return AreaMissing;
        if (IsValidLevel(explicitLevel))
            return explicitLevel;
        if (IsValidLevel(parentLevel))
            return parentLevel;
        return AreaUnknown;
    }

    // IsLocationLevelValid: the level the non-quest gate measures. A negative
    // area level (-1 unknown, -2 missing) is not a level: the hostile spawn
    // level around the point is used instead, as IsLocationClearlyTooHigh does.
    // 0 (area not resolved) stays 0, as before. Dungeon (+10) unchanged.
    inline uint32_t GateAreaLevel(int32_t areaLevel, uint32_t mobLevel, bool overworld, bool canFightElite)
    {
        uint32_t level = areaLevel > 0 ? static_cast<uint32_t>(areaLevel) : (areaLevel < 0 ? mobLevel : 0u);
        if (!overworld && !canFightElite)
            level += 10;
        return level;
    }
}
}

#endif

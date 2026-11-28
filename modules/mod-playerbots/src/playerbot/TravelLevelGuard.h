#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ai
{
    // Native level guard for travel targets: a bot does not pick a quest,
    // grind, gather or rpg target in a place that is clearly above its level.
    //
    // "Clearly" has one definition, used everywhere the guard is applied: the
    // level of the place is known and more than `margin` levels above the
    // bot. A place whose level is not known (<= 0) is never rejected by this
    // rule; the existing per-purpose gates decide those.
    inline bool IsLevelClearlyTooHigh(std::int32_t placeLevel, std::uint32_t botLevel, std::uint32_t margin)
    {
        return placeLevel > 0 && placeLevel > static_cast<std::int32_t>(botLevel + margin);
    }

    // Area-level gate for non-quest travel (vendor, grind, rpg, explore,
    // gather...) in TravelMgr::IsLocationLevelValid: the area level must be
    // known and not above the bot's adjusted level (combat capability and
    // death count already applied, clamped to 1).
    //
    // With margin 0 that is the rule as it always was. It leaves a level 1
    // bot without a single valid non-quest destination: every start area is
    // rated 2 to 6 and the adjusted level of a level 1 bot is 1. Organic
    // TESTBOTs pass AiPlayerbot.TravelLevelGuardMargin here, the same margin
    // the level guard above and the quest gate already allow.
    inline bool IsNonQuestAreaLevelAllowed(std::uint32_t areaLevel, std::int32_t adjustedBotLevel, std::uint32_t margin)
    {
        if (!areaLevel)
            return false;

        std::int64_t const limit = static_cast<std::int64_t>(adjustedBotLevel < 1 ? 1 : adjustedBotLevel) + margin;
        return static_cast<std::int64_t>(areaLevel) <= limit;
    }

    // The level of the hostile creatures that live around a position, taken
    // from spawn data alone.
    //
    // Why this exists next to the area levels: an area level needs the area a
    // point lies in, and that lookup only works where terrain is loaded. The
    // asynchronous destination search mostly runs over places where it is
    // not, and quest points with an unresolved area were let through. Spawn
    // positions and creature levels are always in memory.
    //
    // The world is cut into square cells. Each cell gets the median level of
    // the hostile spawns in the 3x3 cells around it; where those hold too few
    // spawns (a camp or town inside the zone) the 5x5 cells around it are
    // used instead. A cell with too few hostile spawns even then has no level
    // (0): nothing dangerous lives there.
    //
    // Fill it once with Add(), call Finish(), then GetLevel() is a single
    // hash lookup and safe from any number of threads.
    class MobLevelGrid
    {
    public:
        static constexpr float CELL_SIZE = 100.0f;
        static constexpr std::size_t MIN_SPAWNS = 3;

        void Add(std::uint32_t mapId, float x, float y, std::uint32_t level)
        {
            if (finished || !level)
                return;

            spawns[Key(mapId, Cell(x), Cell(y))].push_back(static_cast<std::uint8_t>(std::min<std::uint32_t>(level, 255)));
        }

        void Finish()
        {
            if (finished)
                return;

            // Every cell that has spawns within two cells of it gets a level.
            std::unordered_map<std::uint64_t, bool> candidates;
            for (auto const& cell : spawns)
            {
                std::uint32_t const mapId = static_cast<std::uint32_t>(cell.first >> 32);
                int const cx = CellFromKey(cell.first, 16);
                int const cy = CellFromKey(cell.first, 0);

                for (int dx = -2; dx <= 2; ++dx)
                    for (int dy = -2; dy <= 2; ++dy)
                        candidates[Key(mapId, cx + dx, cy + dy)] = true;
            }

            std::vector<std::uint8_t> nearby;

            for (auto const& candidate : candidates)
            {
                std::uint32_t const mapId = static_cast<std::uint32_t>(candidate.first >> 32);
                int const cx = CellFromKey(candidate.first, 16);
                int const cy = CellFromKey(candidate.first, 0);

                for (int reach = 1; reach <= 2; ++reach)
                {
                    nearby.clear();

                    for (int dx = -reach; dx <= reach; ++dx)
                    {
                        for (int dy = -reach; dy <= reach; ++dy)
                        {
                            auto const found = spawns.find(Key(mapId, cx + dx, cy + dy));
                            if (found != spawns.end())
                                nearby.insert(nearby.end(), found->second.begin(), found->second.end());
                        }
                    }

                    if (nearby.size() < MIN_SPAWNS)
                        continue;

                    // Lower median: a single boss or a few elites among
                    // ordinary creatures do not move it.
                    std::size_t const middle = (nearby.size() - 1) / 2;
                    std::nth_element(nearby.begin(), nearby.begin() + middle, nearby.end());
                    levels[candidate.first] = nearby[middle];
                    break;
                }
            }

            spawns.clear();
            finished = true;
        }

        // 0: no level known for this position.
        std::uint8_t GetLevel(std::uint32_t mapId, float x, float y) const
        {
            auto const found = levels.find(Key(mapId, Cell(x), Cell(y)));
            return found != levels.end() ? found->second : 0;
        }

        bool IsFinished() const { return finished; }
        std::size_t GetCellCount() const { return levels.size(); }

    private:
        static int Cell(float coordinate)
        {
            return static_cast<int>(std::floor(coordinate / CELL_SIZE));
        }

        // Map coordinates stay within +-17100 yards, so a cell index fits in
        // 16 bits with room to spare.
        static std::uint64_t Key(std::uint32_t mapId, int cx, int cy)
        {
            return (static_cast<std::uint64_t>(mapId) << 32)
                | (static_cast<std::uint64_t>(static_cast<std::uint16_t>(cx + 0x8000)) << 16)
                | static_cast<std::uint64_t>(static_cast<std::uint16_t>(cy + 0x8000));
        }

        static int CellFromKey(std::uint64_t key, int shift)
        {
            return static_cast<int>(static_cast<std::uint16_t>(key >> shift)) - 0x8000;
        }

        std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> spawns;
        std::unordered_map<std::uint64_t, std::uint8_t> levels;
        bool finished = false;
    };
}

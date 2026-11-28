#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

// ORGANIC_DIAG_M6_20261025
// Throttle for the temporary diagnostics (AiPlayerbot.OrganicQuestDiag,
// default 0). Lines: NO_ROUTE, quest drops with reason, objective selection.
// Only organic TESTBOTs log. Pure: callers pass the time and the key.

namespace ai
{
namespace organic_diag
{
    enum class Kind : std::uint8_t { NoRoute = 0, Drop = 1, Objective = 2, SwimTerrain = 3, DropGuard = 4, GroundFix = 5 }; // SwimTerrain: SWIM_TERRAIN_GUARD_20261026, DropGuard: DROP_GUARD_20261028, GroundFix: LAVA_RING_FIX_20261028

    inline char const* KindName(Kind kind)
    {
        switch (kind)
        {
        case Kind::NoRoute: return "NO_ROUTE";
        case Kind::Drop: return "QUEST_DROP";
        case Kind::Objective: return "OBJECTIVE";
        case Kind::SwimTerrain: return "SWIM_TERRAIN";
        case Kind::DropGuard: return "DROP_GUARD"; // DROP_GUARD_20261028
        case Kind::GroundFix: return "GROUND_FIX"; // LAVA_RING_FIX_20261028
        }
        return "?";
    }

    // Minimum interval per (bot, kind, subject) in ms.
    constexpr std::uint32_t kIntervalMs = 10000;
    constexpr std::size_t kMaxEntries = 8192;

    inline bool Enabled(bool configOn, bool organic)
    {
        return configOn && organic;
    }

    // SWIM_ESCAPE_THROTTLE_20261026 (B): stable subject for a call-site tag
    // (FNV-1a, 28 bits), so SWIM_TERRAIN throttles per bot and per at=.
    inline std::uint32_t SubjectFromTag(char const* tag)
    {
        std::uint32_t h = 2166136261u;
        for (char const* p = tag; p && *p; ++p)
        {
            h ^= std::uint8_t(*p);
            h *= 16777619u;
        }
        return h & 0x0FFFFFFFu;
    }

    // SWIM_ESCAPE_THROTTLE_20261026 (B): SWIM_TERRAIN is a high-volume
    // diagnostic (route planning hits it many times per bot), so it gets a
    // longer interval. Other kinds keep kIntervalMs.
    constexpr std::uint32_t kSwimTerrainIntervalMs = 60000;

    inline std::uint32_t IntervalFor(Kind kind)
    {
        return kind == Kind::SwimTerrain ? kSwimTerrainIntervalMs : kIntervalMs;
    }

    inline std::uint64_t Key(std::uint32_t botCounter, Kind kind, std::uint32_t subject)
    {
        return (std::uint64_t(botCounter) << 32) ^ (std::uint64_t(std::uint8_t(kind)) << 28) ^ std::uint64_t(subject & 0x0FFFFFFFu);
    }

    class Throttle
    {
    public:
        bool Allow(std::uint64_t key, std::uint32_t nowMs, std::uint32_t intervalMs = kIntervalMs)
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto found = last.find(key);
            if (found != last.end() && std::uint32_t(nowMs - found->second) < intervalMs)
                return false;
            if (last.size() >= kMaxEntries)
                last.clear();
            last[key] = nowMs;
            return true;
        }

    private:
        std::mutex mutex;
        std::unordered_map<std::uint64_t, std::uint32_t> last;
    };
}
}

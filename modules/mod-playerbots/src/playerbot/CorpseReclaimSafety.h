#pragma once

#include <cstdint>
#include <ctime>
#include <optional>

namespace ai
{
    // DEATH_RECOVERY_CONSISTENCY_20261115 P1: a single observation from the
    // immediately preceding action on the same map owner and AI decision.
    struct ReclaimSafetyKey
    {
        void const* bot;
        void const* map;
        std::uint64_t mapGeneration;
        std::uint32_t transition;
        std::uint64_t corpse;
        std::time_t released;
        std::uint32_t phase;
        std::uint32_t level;
        std::uint32_t deathState;
        bool ghost;
        bool hazards;
        float margin;
        float x, y, z;

        bool operator==(ReclaimSafetyKey const& other) const
        {
            return bot == other.bot && map == other.map && mapGeneration == other.mapGeneration &&
                transition == other.transition && corpse == other.corpse && released == other.released &&
                phase == other.phase && level == other.level && deathState == other.deathState &&
                ghost == other.ghost && hazards == other.hazards && margin == other.margin &&
                x == other.x && y == other.y && z == other.z;
        }
    };

    class ReclaimSafetyObservation
    {
    public:
        void Record(ReclaimSafetyKey const& position, bool safe, std::uint64_t decision, std::uint64_t action)
        {
            key = position;
            result = safe;
            decisionEpoch = decision;
            nextAction = action + 1;
        }

        std::optional<bool> Take(ReclaimSafetyKey const& position, std::uint64_t decision, std::uint64_t action)
        {
            if (!decision || decision != decisionEpoch || action != nextAction || !(position == key))
                return std::nullopt;

            decisionEpoch = 0;
            return result;
        }

    private:
        ReclaimSafetyKey key{};
        std::uint64_t decisionEpoch = 0;
        std::uint64_t nextAction = 0;
        bool result = false;
    };
}

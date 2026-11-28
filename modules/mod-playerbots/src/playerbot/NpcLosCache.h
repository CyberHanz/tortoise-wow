#pragma once

// NPC_LOS_FIX_20261101: per action object (= per bot) result of the last
// line-of-sight approach search (see NpcLosFix.h). Dependency free so that
// action headers can hold it.

#include <cstdint>

namespace ai
{
namespace npc_los_fix
{
    struct ApproachCache
    {
        bool valid = false;
        std::uint32_t mapId = 0;
        std::uint32_t key = 0;
        float cx = 0.f, cy = 0.f, cz = 0.f;
        float radius = 0.f, startAngle = 0.f;
        float x = 0.f, y = 0.f, z = 0.f, angle = 0.f;
        bool atNpc = false;
    };
}
}

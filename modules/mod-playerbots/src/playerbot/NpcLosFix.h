#pragma once

// NPC_LOS_FIX_20261101: the approach point around an NPC was a stable angle
// at up to ~3 yd without any check, and arrival (TRAVEL -> WORK) and quest
// interaction only compared distances. Where an NPC stands close to a wall the
// point could lie on the other side (Northshire Abbey 2026-11-01: 23 bots
// stood 2.4-4.2 yd from Marshal McBride behind the wall, a 33-37 yd walk
// round, and turned in through it). For creature NPCs approached by autonomous bots:
//  - an approach point needs static line of sight to the NPC and a short
//    navmesh walk to it; other angles are tried, else the NPC position;
//  - arrival at an NPC interaction destination and quest interaction need
//    line of sight, except in contact range (a bot at the NPC's own position
//    never waits on a LOS false negative).
// Game objects and players are unchanged. No config, no logging, no shared
// state (the approach cache lives in the per-bot action object).
// Include after playerbot/playerbot.h.

#include "Maps/Map.h"
#include "Maps/PathFinder.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/NpcLosCache.h"
#include <cmath>
#include <ctime>

namespace ai
{
namespace npc_los_fix
{
    // Eye height used on both ends (core default target height).
    constexpr float kEyeHeight = 2.0f;
    // Within this distance of the NPC LOS is not required.
    constexpr float kContactDistance = 1.5f;
    constexpr int kAngleSteps = 8;
    // An approach point may need at most this walk to the NPC.
    constexpr float kMaxWalkFactor = 2.0f;
    constexpr float kMaxWalkSlack = 3.0f;

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_NPC_LOS: every bot without a real
    // player master (was organic TESTBOTs only).
    inline bool Applies(PlayerbotAI* ai, Player* bot)
    {
        return ai && bot && bot->GetSession() && bot->IsInWorld() && !ai->IsRealPlayer() &&
            !ai->HasRealPlayerMaster();
    }

    // Creature NPC (not a player, not a game object).
    inline bool IsNpc(WorldObject const* wo)
    {
        return wo && wo->GetTypeId() == TYPEID_UNIT;
    }

    // Travel destinations that end in talking to a creature NPC.
    inline bool IsNpcInteractionDestination(TravelDestination* dest)
    {
        if (!dest || dest->GetEntry() <= 0 || dest->GetRadiusMin() > INTERACTION_DISTANCE)
            return false;

        uint32 const mask = uint32(TravelDestinationPurpose::QuestGiver) | uint32(TravelDestinationPurpose::QuestTaker) |
            uint32(TravelDestinationPurpose::Trainer) | uint32(TravelDestinationPurpose::Repair) |
            uint32(TravelDestinationPurpose::Vendor) | uint32(TravelDestinationPurpose::AH) |
            uint32(TravelDestinationPurpose::Mail);
        return (uint32(dest->GetPurpose()) & mask) != 0;
    }

    // Static (vmap) line of sight between two ground points at eye height.
    inline bool PointsSee(Player* bot, float ax, float ay, float az, float bx, float by, float bz)
    {
        Map* map = bot ? bot->GetMap() : nullptr;
        if (!map)
            return true;
        return map->isInLineOfSight(ax, ay, az + kEyeHeight, bx, by, bz + kEyeHeight, false);
    }

    // Navmesh walk from the point to the NPC is not a detour round a wall.
    // No path information (no navmesh): line of sight decides alone.
    inline bool ShortWalk(Player* bot, float ax, float ay, float az, float bx, float by, float bz)
    {
        float const dx = bx - ax, dy = by - ay, dz = bz - az;
        float const straight = std::sqrt(dx * dx + dy * dy + dz * dz);
        PathFinder path(bot);
        path.calculate(Vector3(ax, ay, az), Vector3(bx, by, bz), false);
        if ((path.getPathType() & PATHFIND_NOPATH) || path.getPath().size() < 2)
            return true;
        return path.Length() <= straight * kMaxWalkFactor + kMaxWalkSlack;
    }

    // Bot may arrive at / interact with a point: contact range or LOS.
    inline bool BotSeesPoint(Player* bot, float x, float y, float z)
    {
        if (bot->GetDistance(x, y, z) <= kContactDistance)
            return true;
        return PointsSee(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), x, y, z);
    }

    // Bot may interact with this object: non-NPCs always, NPCs in contact
    // range or static LOS.
    inline bool BotSeesNpc(Player* bot, WorldObject const* wo)
    {
        if (!IsNpc(wo) || !bot->IsInMap(wo))
            return true;
        if (bot->GetDistance(wo) <= kContactDistance)
            return true;
        return bot->IsWithinLOSInMap(wo, false);
    }

    // BotSeesNpc for hot paths (rpg triggers ask once per sub-action every
    // tick): one entry per thread, reused while bot and NPC stay within a
    // quarter yard and the same second.
    inline bool BotSeesNpcCached(Player* bot, WorldObject const* wo)
    {
        if (!IsNpc(wo) || !bot->IsInMap(wo))
            return true;

        struct Entry
        {
            uint64 bot = 0, npc = 0;
            int32 bx = 0, by = 0, bz = 0, nx = 0, ny = 0;
            time_t when = 0;
            bool sees = true;
        };
        thread_local Entry last;
        auto q = [](float v) { return int32(std::floor(v * 4.0f)); };
        Entry now;
        now.bot = bot->GetObjectGuid().GetRawValue();
        now.npc = wo->GetObjectGuid().GetRawValue();
        now.bx = q(bot->GetPositionX()); now.by = q(bot->GetPositionY()); now.bz = q(bot->GetPositionZ());
        now.nx = q(wo->GetPositionX()); now.ny = q(wo->GetPositionY());
        now.when = time(nullptr);
        if (last.when == now.when && last.bot == now.bot && last.npc == now.npc && last.bx == now.bx &&
            last.by == now.by && last.bz == now.bz && last.nx == now.nx && last.ny == now.ny)
            return last.sees;

        now.sees = BotSeesNpc(bot, wo);
        last = now;
        return now.sees;
    }

    // Point at `radius` around the NPC (cx, cy, cz), starting at the native
    // stable angle and stepping round, that sees the NPC and walks to it
    // directly. The native angle is tried first, so a good native point is
    // returned unchanged. None: the NPC position itself (atNpc = true).
    inline void ChooseApproach(Player* bot, ApproachCache& cache, uint32 key, float cx, float cy, float cz,
        float startAngle, float radius, float& outX, float& outY, float& outZ, float& outAngle, bool& atNpc)
    {
        if (cache.valid && cache.mapId == bot->GetMapId() && cache.key == key &&
            std::fabs(cache.cx - cx) < 0.25f && std::fabs(cache.cy - cy) < 0.25f && std::fabs(cache.cz - cz) < 1.0f &&
            std::fabs(cache.radius - radius) < 0.01f && std::fabs(cache.startAngle - startAngle) < 0.001f)
        {
            outX = cache.x; outY = cache.y; outZ = cache.z; outAngle = cache.angle; atNpc = cache.atNpc;
            return;
        }

        constexpr float twoPi = 6.28318530717958647692f;
        bool found = false;
        float px = cx, py = cy, pz = cz, pa = startAngle;
        for (int i = 0; i < kAngleSteps && !found; ++i)
        {
            float const a = startAngle + twoPi * float(i) / float(kAngleSteps);
            float const tx = cx + std::cos(a) * radius;
            float const ty = cy + std::sin(a) * radius;
            if (PointsSee(bot, tx, ty, cz, cx, cy, cz) && ShortWalk(bot, tx, ty, cz, cx, cy, cz))
            {
                found = true;
                px = tx; py = ty; pz = cz; pa = a;
            }
        }

        cache.valid = true;
        cache.mapId = bot->GetMapId();
        cache.key = key;
        cache.cx = cx; cache.cy = cy; cache.cz = cz;
        cache.radius = radius; cache.startAngle = startAngle;
        cache.x = px; cache.y = py; cache.z = pz; cache.angle = pa;
        cache.atNpc = !found;

        outX = px; outY = py; outZ = pz; outAngle = pa; atNpc = !found;
    }
}
}

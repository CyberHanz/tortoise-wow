#include "playerbot/playerbot.h"
#include "playerbot/NavUnstuck.h"
#include "playerbot/PlayerbotAI.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/TravelNode.h"
#include "playerbot/WorldPosition.h"
#include "playerbot/LavaRingFixBot.h" // UNDERGROUND_MOVEMENT_FIX_20261101
#include "playerbot/strategy/values/LastMovementValue.h"
#include "Maps/MoveMap.h"
#include "Maps/PathFinder.h"
#include "Maps/MoveMapSharedDefines.h"
#include "Group/Group.h"
#include "ObjectAccessor.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cmath>
#include <mutex>
#include <unordered_set>
#include <vector>

// NAV_UNSTUCK_20261015 - see NavUnstuck.h.

using namespace ai;

namespace
{
    // Suspicion.
    uint32 const FAIL_STREAK_MIN = 6;                              // failed MoveTo calls in a row
    uint32 const FAIL_STREAK_MIN_MS = 60 * IN_MILLISECONDS;        // ... spread over at least this long
    float const STAY_RADIUS = 30.0f;                               // ... while the bot stays this close
    uint32 const PROGRESS_WINDOW_MS = 5 * MINUTE * IN_MILLISECONDS; // or no STAY_RADIUS progress this long

    // Backoff per bot.
    uint32 const BACKOFF_CONNECTED_MS = 10 * MINUTE * IN_MILLISECONDS;
    uint32 const BACKOFF_INELIGIBLE_MS = MINUTE * IN_MILLISECONDS;
    uint32 const BACKOFF_GROUP_MS = 10 * MINUTE * IN_MILLISECONDS;   // NAV_UNSTUCK_GROUP_20261015
    uint32 const BACKOFF_BUDGET_MS = 15 * IN_MILLISECONDS;
    uint32 const BACKOFF_NO_CANDIDATE_MS = 15 * MINUTE * IN_MILLISECONDS;
    uint32 const BACKOFF_DRY_RUN_MS = 30 * MINUTE * IN_MILLISECONDS;
    uint32 const BACKOFF_AFTER_RESCUE_MS = 10 * MINUTE * IN_MILLISECONDS;
    uint32 const BACKOFF_CAPPED_MS = 30 * MINUTE * IN_MILLISECONDS;
    uint32 const VERIFY_DELAY_MS = 90 * IN_MILLISECONDS;

    // Per-bot rescue caps.
    uint32 const CAP_SHORT_MS = 30 * MINUTE * IN_MILLISECONDS;
    uint32 const CAP_SHORT_COUNT = 2;
    uint32 const CAP_LONG_MS = DAY * IN_MILLISECONDS;
    uint32 const CAP_LONG_COUNT = 4;

    // Server-wide probe budget (rescues use AiPlayerbot.NavUnstuck.MaxPerMinute).
    uint32 const PROBES_PER_MINUTE = 120;

    // Island proof.
    size_t const ISLAND_MAX_POLYS = 512;
    float const ISLAND_RADIUS = 150.0f;

    // Destination.
    float const NODE_SEARCH_RANGE = 300.0f;
    float const NODE_MIN_DIST = 20.0f;
    uint32 const NODE_MAX_CHECKED = 12;
    float const SNAP_MAX_XY = 3.0f;
    float const SNAP_MAX_DZ = 3.0f;
    float const HEIGHT_MAX_DZ = 3.0f;
    float const LAND_Z_OFFSET = 0.5f;
    float const VERIFY_MIN_MOVE = 8.0f;

    uint32 const SUMMARY_INTERVAL_MS = 10 * MINUTE * IN_MILLISECONDS;

    bool Reached(uint32 now, uint32 when) { return int32(now - when) >= 0; }

    float Dist2d(float ax, float ay, float bx, float by)
    {
        return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
    }

    class MinuteBudget
    {
    public:
        bool Take(uint32 now, uint32 perMinute)
        {
            std::lock_guard<std::mutex> guard(m_lock);
            if (!m_windowStart || WorldTimer::getMSTimeDiff(m_windowStart, now) >= MINUTE * IN_MILLISECONDS)
            {
                m_windowStart = now ? now : 1;
                m_used = 0;
            }
            if (m_used >= perMinute)
                return false;
            ++m_used;
            return true;
        }

        // NAV_UNSTUCK_THROUGHPUT_20261123: true if Take() would succeed now.
        bool HasRoom(uint32 now, uint32 perMinute)
        {
            std::lock_guard<std::mutex> guard(m_lock);
            if (!m_windowStart || WorldTimer::getMSTimeDiff(m_windowStart, now) >= MINUTE * IN_MILLISECONDS)
                return perMinute > 0;
            return m_used < perMinute;
        }

        // NAV_UNSTUCK_THROUGHPUT_20261123: return a slot taken in this window.
        void GiveBack()
        {
            std::lock_guard<std::mutex> guard(m_lock);
            if (m_used)
                --m_used;
        }
    private:
        std::mutex m_lock;
        uint32 m_windowStart = 0;
        uint32 m_used = 0;
    };

    MinuteBudget g_probeBudget;
    MinuteBudget g_rescueBudget;

    struct Counters
    {
        std::atomic<uint32> probes{ 0 }, islands{ 0 }, unknown{ 0 }, rescues{ 0 }, dryRuns{ 0 }, noCandidate{ 0 },
            capped{ 0 }, budgetSkips{ 0 }, teleportFailed{ 0 }, verifyOk{ 0 }, verifyFail{ 0 };
    };
    Counters g_counters;
    std::mutex g_summaryLock;
    uint32 g_summaryStart = 0;

    void MaybeLogSummary(uint32 now)
    {
        std::lock_guard<std::mutex> guard(g_summaryLock);
        if (!g_summaryStart)
        {
            g_summaryStart = now ? now : 1;
            return;
        }
        if (WorldTimer::getMSTimeDiff(g_summaryStart, now) < SUMMARY_INTERVAL_MS)
            return;
        uint32 const window = WorldTimer::getMSTimeDiff(g_summaryStart, now) / IN_MILLISECONDS;
        g_summaryStart = now ? now : 1;
        Log::Instance().out(LOG_BOT_DIAG,
            "[NavUnstuck] summary window_s=%u dryrun=%u probes=%u islands=%u unknown=%u rescues=%u dryruns=%u "
            "no_candidate=%u capped=%u budget_skip=%u teleport_failed=%u verify_ok=%u verify_fail=%u",
            window, uint32(sPlayerbotAIConfig.navUnstuckDryRun),
            g_counters.probes.exchange(0), g_counters.islands.exchange(0), g_counters.unknown.exchange(0),
            g_counters.rescues.exchange(0), g_counters.dryRuns.exchange(0), g_counters.noCandidate.exchange(0),
            g_counters.capped.exchange(0), g_counters.budgetSkips.exchange(0), g_counters.teleportFailed.exchange(0),
            g_counters.verifyOk.exchange(0), g_counters.verifyFail.exchange(0));
    }

    enum class ProbeKind { NoNavMesh, NoPoly, Unknown, Island, Connected };

    char const* ProbeName(ProbeKind kind)
    {
        switch (kind)
        {
            case ProbeKind::NoNavMesh: return "no_navmesh";
            case ProbeKind::NoPoly: return "no_poly";
            case ProbeKind::Unknown: return "unknown";
            case ProbeKind::Island: return "island";
            case ProbeKind::Connected: return "connected";
        }
        return "?";
    }

    struct ProbeResult
    {
        ProbeKind kind = ProbeKind::NoNavMesh;
        uint32 polys = 0;
        float extent = 0.f;
        float x = 0.f, y = 0.f, z = 0.f; // point on the start polygon
    };

    // Detour portal sides 0..7 -> neighbour tile offset.
    void SideOffset(int side, int& dx, int& dy)
    {
        static int const ox[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
        static int const oy[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
        dx = ox[side & 7];
        dy = oy[side & 7];
    }

    // Walks the navmesh from the polygon under (x, y, z), using the polygons a
    // bot may plan across. Connected: the walk reached ISLAND_RADIUS or
    // ISLAND_MAX_POLYS. Island: the walk ran out before either. Unknown: the
    // walk touched an edge towards a navmesh tile that is not loaded.
    ProbeResult Probe(uint32 mapId, float x, float y, float z)
    {
        ProbeResult result;

        MMAP::MMapManager* mmap = MMAP::MMapFactory::createOrGetMMapManager();
        dtNavMeshQuery const* query = mmap ? mmap->GetNavMeshQuery(mapId) : nullptr;
        dtNavMesh const* nav = query ? query->getAttachedNavMesh() : nullptr;
        if (!nav)
            return result;

        dtQueryFilter walkFilter;
        walkFilter.setIncludeFlags(NAV_GROUND | NAV_WATER);
        walkFilter.setExcludeFlags(sPlayerbotAIConfig.excludeSteepSlopes ? NAV_STEEP_SLOPES : 0);

        // As in PathInfo::BuildPolyPath, the start polygon itself is not
        // filtered for steepness.
        dtQueryFilter startFilter = walkFilter;
        startFilter.setExcludeFlags(0);

        float point[3] = { y, z, x }; // Detour order: y, z, x
        float closest[3] = { 0.f, 0.f, 0.f };
        dtPolyRef const start = PathInfo::FindWalkPoly(query, point, startFilter, closest);
        if (!start)
        {
            result.kind = ProbeKind::NoPoly;
            return result;
        }
        result.x = closest[2];
        result.y = closest[0];
        result.z = closest[1];

        dtAccessGate::Read navRead(nav->accessGate());

        std::vector<dtPolyRef> open;
        open.reserve(64);
        std::unordered_set<dtPolyRef> seen;
        seen.reserve(ISLAND_MAX_POLYS * 2);
        open.push_back(start);
        seen.insert(start);

        float const radiusSq = ISLAND_RADIUS * ISLAND_RADIUS;
        float maxSq = 0.f;

        while (!open.empty())
        {
            dtPolyRef const ref = open.back();
            open.pop_back();

            dtMeshTile const* tile = nullptr;
            dtPoly const* poly = nullptr;
            if (dtStatusFailed(nav->getTileAndPolyByRef(ref, &tile, &poly)) || !tile || !poly || !tile->header)
                continue;

            for (unsigned int i = 0; i < poly->vertCount; ++i)
            {
                float const* v = &tile->verts[poly->verts[i] * 3];
                float const dx = v[2] - x;
                float const dy = v[0] - y;
                float const sq = dx * dx + dy * dy;
                if (sq > maxSq)
                    maxSq = sq;
            }

            if (maxSq > radiusSq)
            {
                result.kind = ProbeKind::Connected;
                result.polys = uint32(seen.size());
                result.extent = std::sqrt(maxSq);
                return result;
            }

            // A portal edge to a tile that is not loaded: the walk cannot see
            // what lies behind it, so no verdict.
            for (unsigned int e = 0; e < poly->vertCount; ++e)
            {
                unsigned short const nei = poly->neis[e];
                if (!(nei & DT_EXT_LINK))
                    continue;
                int dx = 0, dy = 0;
                SideOffset(int(nei & 0xff), dx, dy);
                if (!nav->getTileAt(tile->header->x + dx, tile->header->y + dy, tile->header->layer))
                {
                    result.kind = ProbeKind::Unknown;
                    result.polys = uint32(seen.size());
                    result.extent = std::sqrt(maxSq);
                    return result;
                }
            }

            for (unsigned int l = poly->firstLink; l != DT_NULL_LINK; l = tile->links[l].next)
            {
                dtPolyRef const next = tile->links[l].ref;
                if (!next || seen.count(next))
                    continue;

                dtMeshTile const* nextTile = nullptr;
                dtPoly const* nextPoly = nullptr;
                if (dtStatusFailed(nav->getTileAndPolyByRef(next, &nextTile, &nextPoly)) || !nextTile || !nextPoly)
                    continue;
                // dtQueryFilter::passFilter is inline inside Detour's own .cpp
                // and cannot be linked from here; same flag test as PathFinder.cpp.
                if (!(nextPoly->flags & walkFilter.getIncludeFlags()) || (nextPoly->flags & walkFilter.getExcludeFlags()))
                    continue;

                if (seen.size() >= ISLAND_MAX_POLYS)
                {
                    result.kind = ProbeKind::Connected;
                    result.polys = uint32(seen.size());
                    result.extent = std::sqrt(maxSq);
                    return result;
                }

                seen.insert(next);
                open.push_back(next);
            }
        }

        result.kind = ProbeKind::Island;
        result.polys = uint32(seen.size());
        result.extent = std::sqrt(maxSq);
        return result;
    }

    // NAV_UNSTUCK_GROUP_20261015
    // A bot in a group may be rescued only when the group is bots alone:
    // every member is a random bot, and no member online is a real player or
    // a player without bot AI (HasRealPlayerMaster() counts that as real too).
    // Only the stuck bot itself is ever moved; the group is left as it is.
    char const* GroupBlockReason(Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return nullptr;
        if (group->isBGGroup())
            return "group_bg";

        std::vector<ObjectGuid> members;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            members.push_back(slot.guid);
        if (members.empty())
            return "group_unknown";

        // Account/event check, also for members that are offline. No lock
        // held here: the first lookup of a bot may read the database.
        for (ObjectGuid const& guid : members)
            if (!sRandomPlayerbotMgr.IsRandomBot(guid.GetCounter()))
                return "group_non_random_member";

        // Online members: same lookup and real-player test as
        // PlayerbotAI::HasRealPlayerMaster(), under the Player holder lock.
        HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());
        auto& players = HashMapHolder<Player>::GetContainer();
        for (ObjectGuid const& guid : members)
        {
            auto itr = players.find(guid);
            if (itr == players.end() || !itr->second)
                continue;
            Player* const member = itr->second;
            if (!member->GetSession())
                return "group_member_no_session";
            PlayerbotAI* const memberAI = GetBotAI(member);
            if (!memberAI || memberAI->IsRealPlayer())
                return "group_real_player";
        }
        return nullptr;
    }

    // Never a real player, a bot of a real player, or a bot in a group that
    // has a real player or a non-random member (NAV_UNSTUCK_GROUP_20261015).
    // UNDERGROUND_MOVEMENT_FIX_20261101: an organic TESTBOT standing still
    // outdoors more than 1 yd under the raw terrain for 5 s is put back on the
    // surface at the same x/y with ForceJumpLanding (Relocate + MSG_MOVE_STOP
    // + MSG_MOVE_FALL_LAND, as the normal jump landing; no teleport). Allowed
    // in combat (the stuck bots kept pulling); not for real players or bots
    // with a real master, GMs, dead bots / ghosts, teleport, taxi, transport,
    // water, flying, rooted / stunned or a jump (a running spline: see
    // FAKE_COMBAT_FIX_20261101 below). Caves and
    // tunnels: see ai::LiftUnderTerrainZ. At most one lift per minute per bot.
    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115: UndergroundFixApplies now covers
    // every bot; IsRealPlayer / HasRealPlayerMaster below stay (no relocation
    // of a real player or of a bot a real player commands).
    bool TryLiftUnderground(PlayerbotAI* ai, Player* bot, NavUnstuckState& s, uint32 now)
    {
        if (!ai::UndergroundFixApplies(bot) || ai->IsRealPlayer() || ai->HasRealPlayerMaster() ||
            bot->IsGameMaster() || !bot->IsAlive() || bot->IsBeingTeleported() || bot->IsTaxiFlying() ||
            bot->GetTransport() || bot->IsInWater() || bot->IsFlying() || bot->IsImmobilizedState() ||
            ai->IsJumping() ||
            bot->m_movementInfo.HasMovementFlag(MovementFlags(MOVEFLAG_ROOT | MOVEFLAG_SWIMMING | MOVEFLAG_FLYING |
                MOVEFLAG_CAN_FLY | MOVEFLAG_LEVITATING | MOVEFLAG_HOVER | MOVEFLAG_ONTRANSPORT)))
        {
            s.undergroundSinceMs = 0;
            return false;
        }

        if (s.undergroundNextMs && !Reached(now, s.undergroundNextMs))
            return false;

        float const x = bot->GetPositionX(), y = bot->GetPositionY();
        float z = bot->GetPositionZ();
        if (ai::LiftUnderTerrainZ(bot, x, y, z) != ai::UnderTerrain::Lifted)
        {
            s.undergroundSinceMs = 0;
            return false;
        }

        if (!s.undergroundSinceMs)
        {
            s.undergroundSinceMs = now ? now : 1;
            return false;
        }
        uint32 const underMs = WorldTimer::getMSTimeDiff(s.undergroundSinceMs, now);
        if (underMs < 5 * IN_MILLISECONDS)
            return false;

        // FAKE_COMBAT_FIX_20261101: a running spline no longer resets the 5 s
        // timer (a bot chasing under the ground never had 5 s without one).
        // A chase spline that stayed under the terrain for those 5 s, or any
        // spline after 15 s under the terrain, is stopped and the bot lifted;
        // other splines get those 15 s to leave the ground on their own.
        if (bot->movespline && !bot->movespline->Finalized())
        {
            MotionMaster* mm = bot->GetMotionMaster();
            if (mm->GetCurrentMovementGeneratorType() != CHASE_MOTION_TYPE && underMs < 15 * IN_MILLISECONDS)
                return false;

            mm->Clear(false, true);
            bot->StopMoving(true);
            // MOTIONMASTER_CRASH_FIX_20261101: Clear(false, true) also pops the idle
            // generator; an empty stack asserts in MotionMaster::UpdateMotion. Push it back.
            mm->MoveIdle();
        }

        ai->ForceJumpLanding(true, x, y, z);
        s.undergroundSinceMs = 0;
        uint32 const next = now + MINUTE * IN_MILLISECONDS;
        s.undergroundNextMs = next ? next : 1;
        // the old position no longer counts against the bot
        s.failStreak = 0;
        s.progressSet = false;
        return true;
    }

    char const* IneligibleReason(PlayerbotAI* ai, Player* bot)
    {
        if (!bot->IsInWorld() || bot->IsBeingTeleported())
            return "teleporting";
        if (ai->IsRealPlayer())
            return "real_player";
        if (!sRandomPlayerbotMgr.IsRandomBot(bot))
            return "not_random_bot";
        if (ai->HasRealPlayerMaster())
            return "real_master";
        if (char const* groupReason = GroupBlockReason(bot))
            return groupReason;
        if (!bot->IsAlive())
            return "dead";
        if (bot->IsTaxiFlying())
            return "taxi";
        if (bot->GetTransport())
            return "transport";
        if (bot->InBattleGround())
            return "battleground";
        if (!bot->GetMap() || !bot->GetMap()->IsContinent())
            return "not_continent";
        if (bot->IsInCombat())
            return "combat";
        return nullptr;
    }

    bool Capped(NavUnstuckState const& s, uint32 now)
    {
        uint32 shortCount = 0, longCount = 0;
        for (uint8 i = 0; i < s.rescueCount && i < 4; ++i)
        {
            uint32 const age = WorldTimer::getMSTimeDiff(s.rescueMs[i], now);
            if (age < CAP_SHORT_MS)
                ++shortCount;
            if (age < CAP_LONG_MS)
                ++longCount;
        }
        return shortCount >= CAP_SHORT_COUNT || longCount >= CAP_LONG_COUNT;
    }

    void RecordRescue(NavUnstuckState& s, uint32 now)
    {
        // Keep the newest four.
        if (s.rescueCount < 4)
            s.rescueMs[s.rescueCount++] = now;
        else
        {
            for (uint8 i = 0; i < 3; ++i)
                s.rescueMs[i] = s.rescueMs[i + 1];
            s.rescueMs[3] = now;
        }
    }

    struct Rejects
    {
        uint32 near = 0, link = 0, level = 0, mesh = 0, island = 0, height = 0, water = 0;
    };

    struct Destination
    {
        bool found = false;
        float x = 0.f, y = 0.f, z = 0.f;
        float dist = 0.f;
        std::string node;
        uint32 checked = 0;
        uint32 polys = 0;
    };

    bool HasCompleteWalkLink(TravelNode* node)
    {
        for (auto const& link : *node->getLinks())
            if (link.second && link.second->getPathType() == TravelNodePathType::walk && link.second->getComplete())
                return true;
        return false;
    }

    // Nearest TravelNode whose own spot is proven connected navmesh at the
    // right height and dry. The landing point is that navmesh point.
    Destination ChooseDestination(Player* bot, Rejects& rej)
    {
        Destination dest;
        WorldPosition const botPos(bot);
        Map* map = bot->GetMap();

        // NAV_ISLAND_STEP_20261123 (NavUnstuck.h): connected navmesh right
        // next to the island first. One polygon query and at most
        // NEAR_STEP_MAX_CHECKED probes, only for a bot already proven stuck.
        if (MMAP::MMapManager* mmap = MMAP::MMapFactory::createOrGetMMapManager())
        {
            if (dtNavMeshQuery const* query = mmap->GetNavMeshQuery(bot->GetMapId()))
            {
                dtQueryFilter walkFilter;
                walkFilter.setIncludeFlags(NAV_GROUND | NAV_WATER);
                walkFilter.setExcludeFlags(sPlayerbotAIConfig.excludeSteepSlopes ? NAV_STEEP_SLOPES : 0);
                float const center[3] = { botPos.getY(), botPos.getZ(), botPos.getX() }; // Detour order: y, z, x
                float const extents[3] = { NavUnstuck::NEAR_STEP_MAX_XY, std::max(NavUnstuck::NEAR_STEP_MAX_DZ, NavUnstuck::NEAR_STEP_MAX_DROP), NavUnstuck::NEAR_STEP_MAX_XY }; // NAV_ISLAND_DROP_20261123
                dtPolyRef refs[32];
                int count = 0;
                std::vector<std::pair<float, G3D::Vector3>> nearPolys; // not "near": Windows macro
                dtNavMesh const* nav = query->getAttachedNavMesh();
                if (nav)
                {
                    dtAccessGate::Read navRead(nav->accessGate());
                    if (dtStatusFailed(query->queryPolygons(center, extents, &walkFilter, refs, &count, 32)))
                        count = 0;
                    for (int i = 0; i < count; ++i)
                    {
                        float cp[3];
                        if (dtStatusFailed(query->closestPointOnPoly(refs[i], center, cp, nullptr)))
                            continue;
                        float const d = Dist2d(cp[2], cp[0], botPos.getX(), botPos.getY());
                        if (d <= NavUnstuck::NEAR_STEP_MAX_XY)
                            nearPolys.emplace_back(d, G3D::Vector3(cp[2], cp[0], cp[1]));
                    }
                }
                std::sort(nearPolys.begin(), nearPolys.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
                unsigned checked = 0;
                for (auto const& [d, p] : nearPolys)
                {
                    if (checked >= NavUnstuck::NEAR_STEP_MAX_CHECKED)
                        break;
                    ++checked;
                    ProbeResult const probe = Probe(bot->GetMapId(), p.x, p.y, p.z);
                    if (!NavUnstuck::NearStepAccepted(Dist2d(probe.x, probe.y, botPos.getX(), botPos.getY()),
                            probe.z - botPos.getZ(), probe.kind == ProbeKind::Connected))
                        continue;
                    float const ground = map->GetHeight(probe.x, probe.y, probe.z + 2.0f);
                    if (ground <= INVALID_HEIGHT || std::fabs(ground - probe.z) > HEIGHT_MAX_DZ)
                        continue;
                    WorldPosition const land(bot->GetMapId(), probe.x, probe.y, probe.z + LAND_Z_OFFSET);
                    if (land.isUnderWater())
                        continue;
                    // NAV_ISLAND_LANDING_PROBE_20261127: judge the spot the bot
                    // will stand on, not only the candidate point. A candidate
                    // right over the island (Darnassus 9575.5,2220.3: d 0.05,
                    // dz +0.55) probed connected, but at probe.z + LAND_Z_OFFSET
                    // the walk poly is the island again (35/35 verify fail).
                    if (Probe(bot->GetMapId(), probe.x, probe.y, probe.z + LAND_Z_OFFSET).kind != ProbeKind::Connected)
                        continue;
                    dest.found = true;
                    dest.x = probe.x;
                    dest.y = probe.y;
                    dest.z = probe.z + LAND_Z_OFFSET;
                    dest.dist = Dist2d(probe.x, probe.y, botPos.getX(), botPos.getY());
                    dest.node = "near_connected_navmesh";
                    dest.polys = probe.polys;
                    dest.checked = checked;
                    return dest;
                }
            }
        }

        std::vector<TravelNode*> nodes = sTravelNodeMap.getNodes(botPos, NODE_SEARCH_RANGE);
        for (TravelNode* node : nodes)
        {
            if (dest.checked >= NODE_MAX_CHECKED)
                break;
            if (!node)
                continue;

            WorldPosition const* pos = node->getPosition();
            if (!pos || pos->getMapId() != bot->GetMapId())
                continue;

            float const dist = botPos.fDist(*pos);
            if (dist < NODE_MIN_DIST)
            {
                ++rej.near;
                continue;
            }

            ++dest.checked;

            if (node->isTransport() || node->isPortal() || !HasCompleteWalkLink(node))
            {
                ++rej.link;
                continue;
            }

            if (TravelMgr::IsLocationClearlyTooHigh(*pos, bot->GetLevel()))
            {
                ++rej.level;
                continue;
            }

            ProbeResult const probe = Probe(pos->getMapId(), pos->getX(), pos->getY(), pos->getZ());
            if (probe.kind == ProbeKind::NoNavMesh || probe.kind == ProbeKind::NoPoly ||
                Dist2d(probe.x, probe.y, pos->getX(), pos->getY()) > SNAP_MAX_XY ||
                std::fabs(probe.z - pos->getZ()) > SNAP_MAX_DZ)
            {
                ++rej.mesh;
                continue;
            }

            if (probe.kind != ProbeKind::Connected)
            {
                ++rej.island;
                continue;
            }

            float const ground = map->GetHeight(probe.x, probe.y, probe.z + 2.0f);
            if (ground <= INVALID_HEIGHT || std::fabs(ground - probe.z) > HEIGHT_MAX_DZ)
            {
                ++rej.height;
                continue;
            }

            WorldPosition const land(bot->GetMapId(), probe.x, probe.y, probe.z + LAND_Z_OFFSET);
            if (land.isUnderWater())
            {
                ++rej.water;
                continue;
            }

            dest.found = true;
            dest.x = probe.x;
            dest.y = probe.y;
            dest.z = probe.z + LAND_Z_OFFSET;
            dest.dist = dist;
            dest.node = node->getName();
            dest.polys = probe.polys;
            return dest;
        }

        return dest;
    }

    void Verify(Player* bot, NavUnstuckState& s, uint32 now)
    {
        s.verifyAtMs = 0;

        float const moved = bot->GetMapId() == s.landMap ?
            Dist2d(bot->GetPositionX(), bot->GetPositionY(), s.landX, s.landY) : -1.f;

        ProbeResult const probe = Probe(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        bool const ok = probe.kind == ProbeKind::Connected &&
            (moved < 0.f || moved >= VERIFY_MIN_MOVE || s.movesOkSinceRescue > 0);

        if (ok)
        {
            ++g_counters.verifyOk;
        }
        else
        {
            ++g_counters.verifyFail;
            s.nextProbeMs = now; // a failed rescue may be retried at once (caps still apply)
        }

        Log::Instance().out(LOG_BOT_DIAG,
            "[NavUnstuck] action=verify result=%s bot=%s guid=%u map=%u pos=%.1f,%.1f,%.1f moved=%.1f moves_ok=%u probe=%s probe_polys=%u",
            ok ? "ok" : "fail", bot->GetName(), bot->GetGUIDLow(), bot->GetMapId(),
            bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), moved, s.movesOkSinceRescue,
            ProbeName(probe.kind), probe.polys);
    }

    void Rescue(PlayerbotAI* ai, Player* bot, NavUnstuckState& s, uint32 now, char const* why, ProbeResult const& island)
    {
        float const fromX = bot->GetPositionX(), fromY = bot->GetPositionY(), fromZ = bot->GetPositionZ();

        if (Capped(s, now))
        {
            ++g_counters.capped;
            s.nextProbeMs = now + BACKOFF_CAPPED_MS;
            Log::Instance().out(LOG_BOT_DIAG,
                "[NavUnstuck] action=capped bot=%s guid=%u map=%u from=%.1f,%.1f,%.1f",
                bot->GetName(), bot->GetGUIDLow(), bot->GetMapId(), fromX, fromY, fromZ);
            return;
        }

        if (!g_rescueBudget.Take(now, sPlayerbotAIConfig.navUnstuckMaxPerMinute))
        {
            ++g_counters.budgetSkips;
            s.nextProbeMs = now + BACKOFF_BUDGET_MS;
            return;
        }

        Rejects rej;
        Destination const dest = ChooseDestination(bot, rej);
        if (!NavUnstuck::RescueSlotSpent(dest.found))
            g_rescueBudget.GiveBack(); // NAV_UNSTUCK_THROUGHPUT_20261123
        if (!dest.found)
        {
            ++g_counters.noCandidate;
            s.nextProbeMs = now + BACKOFF_NO_CANDIDATE_MS;
            Log::Instance().out(LOG_BOT_DIAG,
                "[NavUnstuck] action=no_candidate bot=%s guid=%u level=%u map=%u zone=%u from=%.1f,%.1f,%.1f "
                "island_polys=%u island_extent=%.0f checked=%u rej=near:%u,link:%u,level:%u,mesh:%u,island:%u,height:%u,water:%u",
                bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), bot->GetMapId(), bot->GetZoneId(),
                fromX, fromY, fromZ, island.polys, island.extent, dest.checked,
                rej.near, rej.link, rej.level, rej.mesh, rej.island, rej.height, rej.water);
            return;
        }

        bool const dryRun = sPlayerbotAIConfig.navUnstuckDryRun;
        bool teleported = false;

        if (!dryRun)
        {
            bot->GetMotionMaster()->Clear();
            teleported = bot->NearTeleportTo(dest.x, dest.y, dest.z, bot->GetOrientation());
        }

        Log::Instance().out(LOG_BOT_DIAG,
            "[NavUnstuck] action=%s bot=%s guid=%u level=%u map=%u zone=%u why=%s group=%u group_leader=%u from=%.1f,%.1f,%.1f "
            "island_polys=%u island_extent=%.0f to=%.1f,%.1f,%.1f node=\"%s\" node_dist=%.0f dest_polys=%u checked=%u "
            "rej=near:%u,link:%u,level:%u,mesh:%u,island:%u,height:%u,water:%u",
            dryRun ? "would_teleport" : (teleported ? "rescue" : "teleport_failed"),
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), bot->GetMapId(), bot->GetZoneId(), why,
            bot->GetGroup() ? bot->GetGroup()->GetId() : 0u,
            bot->GetGroup() ? uint32(bot->GetGroup()->GetLeaderGuid() == bot->GetObjectGuid()) : 0u,
            fromX, fromY, fromZ, island.polys, island.extent, dest.x, dest.y, dest.z, dest.node.c_str(), dest.dist,
            dest.polys, dest.checked, rej.near, rej.link, rej.level, rej.mesh, rej.island, rej.height, rej.water);

        if (dryRun)
        {
            ++g_counters.dryRuns;
            s.nextProbeMs = now + BACKOFF_DRY_RUN_MS;
            s.failStreak = 0;
            s.progressSet = false;
            return;
        }

        if (!teleported)
        {
            ++g_counters.teleportFailed;
            s.nextProbeMs = now + BACKOFF_INELIGIBLE_MS;
            return;
        }

        ++g_counters.rescues;
        RecordRescue(s, now);

        // The old route was planned from the island. The travel target itself
        // is kept: from connected navmesh it is usually reachable again.
        AiObjectContext* context = ai->GetAiObjectContext();
        context->GetValue<LastMovement&>("last movement")->Get().clear();
        if (TravelTarget* target = context->GetValue<TravelTarget*>("travel target")->Get())
            target->SetRetry(true, 0);

        s.failStreak = 0;
        s.progressSet = false;
        s.nextProbeMs = now + BACKOFF_AFTER_RESCUE_MS;
        s.verifyAtMs = now + VERIFY_DELAY_MS;
        s.landMap = bot->GetMapId();
        s.landX = dest.x;
        s.landY = dest.y;
        s.landZ = dest.z;
        s.movesOkSinceRescue = 0;
    }
}

namespace NavUnstuck
{
    void NoteMove(PlayerbotAI* ai, bool moved)
    {
        if (!sPlayerbotAIConfig.navUnstuckEnabled || !ai)
            return;
        Player* bot = ai->GetBot();
        if (!bot)
            return;

        NavUnstuckState& s = ai->GetNavUnstuckState();
        if (moved)
        {
            s.failStreak = 0;
            if (s.verifyAtMs)
                ++s.movesOkSinceRescue;
            return;
        }

        if (!s.failStreak || s.failMap != bot->GetMapId() ||
            Dist2d(bot->GetPositionX(), bot->GetPositionY(), s.failX, s.failY) > STAY_RADIUS)
        {
            uint32 const now = WorldTimer::getMSTime();
            s.failStreak = 0;
            s.failStartMs = now ? now : 1;
            s.failMap = bot->GetMapId();
            s.failX = bot->GetPositionX();
            s.failY = bot->GetPositionY();
            s.failZ = bot->GetPositionZ();
        }
        ++s.failStreak;
    }

    void Update(PlayerbotAI* ai)
    {
        if (!sPlayerbotAIConfig.navUnstuckEnabled || !ai)
            return;
        Player* bot = ai->GetBot();
        if (!bot || !bot->IsInWorld())
            return;

        NavUnstuckState& s = ai->GetNavUnstuckState();
        uint32 const now = WorldTimer::getMSTime();

        MaybeLogSummary(now);

        if (s.verifyAtMs && Reached(now, s.verifyAtMs))
            Verify(bot, s, now);

        // UNDERGROUND_MOVEMENT_FIX_20261101: vertical lift before the island checks.
        if (TryLiftUnderground(ai, bot, s, now))
            return;

        // Slow progress check.
        bool noProgress = false;
        if (!s.progressSet || s.progressMap != bot->GetMapId() ||
            Dist2d(bot->GetPositionX(), bot->GetPositionY(), s.progressX, s.progressY) > STAY_RADIUS)
        {
            s.progressSet = true;
            s.progressMs = now;
            s.progressMap = bot->GetMapId();
            s.progressX = bot->GetPositionX();
            s.progressY = bot->GetPositionY();
            s.progressZ = bot->GetPositionZ();
        }
        else if (WorldTimer::getMSTimeDiff(s.progressMs, now) >= PROGRESS_WINDOW_MS)
            noProgress = true;

        bool const failSuspect = s.failStreak >= FAIL_STREAK_MIN &&
            WorldTimer::getMSTimeDiff(s.failStartMs, now) >= FAIL_STREAK_MIN_MS &&
            s.failMap == bot->GetMapId() &&
            Dist2d(bot->GetPositionX(), bot->GetPositionY(), s.failX, s.failY) <= STAY_RADIUS;

        if (!failSuspect && !noProgress)
            return;

        if (s.nextProbeMs && !Reached(now, s.nextProbeMs))
            return;

        if (char const* reason = IneligibleReason(ai, bot))
        {
            // NAV_UNSTUCK_GROUP_20261015: a group refusal is logged (it used
            // to be silent) and retried every 10 minutes, not every minute.
            if (!strncmp(reason, "group_", 6))
            {
                Group* group = bot->GetGroup();
                s.nextProbeMs = now + BACKOFF_GROUP_MS;
                Log::Instance().out(LOG_BOT_DIAG,
                    "[NavUnstuck] action=skip reason=%s bot=%s guid=%u map=%u group=%u members=%u pos=%.1f,%.1f,%.1f",
                    reason, bot->GetName(), bot->GetGUIDLow(), bot->GetMapId(), group ? group->GetId() : 0u,
                    group ? group->GetMembersCount() : 0u, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                return;
            }
            s.nextProbeMs = now + BACKOFF_INELIGIBLE_MS;
            return;
        }

        // NAV_UNSTUCK_THROUGHPUT_20261123: no probe while the rescue limit of
        // this minute is used up. A proven island then could only be skipped
        // and probed again 15 s later; those repeat probes used up the probe
        // budget (budget_skip ~17,000 per 10 min) and starved other bots.
        if (!g_rescueBudget.HasRoom(now, sPlayerbotAIConfig.navUnstuckMaxPerMinute))
        {
            ++g_counters.budgetSkips;
            s.nextProbeMs = now + BACKOFF_BUDGET_MS;
            return;
        }

        if (!g_probeBudget.Take(now, PROBES_PER_MINUTE))
        {
            ++g_counters.budgetSkips;
            s.nextProbeMs = now + BACKOFF_BUDGET_MS;
            return;
        }

        ++g_counters.probes;
        ProbeResult const island = Probe(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());

        // LOW_ACTIVITY_FIX_20261104: an off-mesh own position (NoPoly) with a
        // MoveTo failure streak gets the same bounded, validated rescue.
        bool const noPolyStuck = island.kind == ProbeKind::NoPoly && failSuspect;
        if (!ProbeAllowsRescue(island.kind == ProbeKind::Island, island.kind == ProbeKind::NoPoly, failSuspect))
        {
            if (island.kind == ProbeKind::Unknown)
                ++g_counters.unknown;
            // Not proven stuck: no action. Start both signals over.
            s.failStreak = 0;
            s.progressSet = false;
            s.nextProbeMs = now + BACKOFF_CONNECTED_MS;
            return;
        }

        ++g_counters.islands;
        Rescue(ai, bot, s, now, noPolyStuck ? "no_poly_move_failures" : (failSuspect ? "move_failures" : "no_progress"), island); // LOW_ACTIVITY_FIX_20261104
    }
}

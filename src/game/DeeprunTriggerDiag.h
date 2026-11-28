#pragma once

// TEMP DRT-DIAG phase 2 (2026-10-16): core-side observation of the four
// Deeprun Tram area triggers (2166, 2171, 2173, 2175) for every player,
// real clients and bots alike.
//
// LOGGING ONLY. Nothing here changes movement handling, the packet queues,
// HandleAreaTriggerOpcode() decisions, transports or teleports:
//   - OnMovement() runs after the movement handler has applied the position.
//     It only reads the player's position and writes a small per-player
//     record in this file's own map.
//   - HandlerScope is a scope guard placed in HandleAreaTriggerOpcode(). It
//     reads the state before the handler body runs and logs from its
//     destructor which exit the body took (g_drtAreaTriggerResult, phase 1).
//     It does not touch control flow.
//   - Reading the movement queue length uses LockedQueue::size(), which takes
//     and releases the queue's own lock (the same lock add()/next() use). The
//     queue is never modified.
//
// Output: LOG_BOT_DIAG (botdiag.log), every line starts with "[DRTCORE]".
//
// CPU: OnMovement() first compares the map id (0 or 369) and returns at once
// elsewhere. On maps 0/369 it does a 2D distance test against two fixed
// positions; only within NEAR_RANGE of a tram trigger does it look at the
// trigger geometry and take this file's mutex. Records exist only for players
// inside a trigger, with a pending transfer, or with a packet in the last 2 s;
// stale records are pruned. Lines are rate limited per (player, trigger, event).
//
// Classes:
//   TRIGGER_NOT_RECEIVED  server position was inside the trigger (delta 0,
//                         as a client would see it) but no CMSG_AREATRIGGER
//                         arrived for it (left the zone, or > 3 s inside).
//   TRIGGER_TOO_FAR       the packet arrived but the server position was
//                         outside the 5.0 tolerance (handler "too_far_delta5").
//   HANDLER_REFUSED       the packet arrived and was inside, but the handler
//                         returned at another exit (result= names it).
//   TELEPORT_STARTED      TeleportTo() returned true ("teleport_ok").
//   TELEPORT_ARRIVED      the same player was next seen on the destination map.
//   TELEPORT_NOT_COMPLETED  still on the source map 15 s after TELEPORT_STARTED.
//   ZONE_ENTER            server position entered the trigger (delta 0).
//
// Remove this file and every "TEMP DRT-DIAG phase 2" block together.

#include "Common.h"
#include "Log.h"
#include "Timer.h"
#include "Objects/Player.h"
#include "WorldSession.h"
#include "ObjectMgr.h"
#include "Database/DBCStores.h"
#include "BoundedBotThrottle.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

// Phase 1: defined in Handlers/MiscHandler.cpp, set at every exit of
// HandleAreaTriggerOpcode() on the calling thread.
extern thread_local char const* g_drtAreaTriggerResult;

namespace drttram
{
    constexpr uint32 NEAR_RANGE = 60;            // yards (2D) around a tram trigger
    constexpr uint32 NOT_RECEIVED_MS = 3000;     // inside without a packet
    constexpr uint32 TRANSFER_TIMEOUT_MS = 15000;
    constexpr uint32 LOG_INTERVAL_MS = 1000;
    constexpr uint32 RACE_WINDOW_MS = 2000;      // packet shortly before server entry

    // Pre-filter positions only (the trigger geometry itself is always read
    // from sObjectMgr.GetAreaTrigger()). Values of areatrigger_template.
    struct TramTrigger { uint32 id; uint32 map; float x; float y; };
    static constexpr TramTrigger TRIGGERS[4] =
    {
        { 2166, 369,    76.027f,   10.5043f },  // tram -> Ironforge (box)
        { 2171, 369,    80.1633f, 2490.88f  },  // tram -> Stormwind (sphere)
        { 2173,   0, -8346.46f,   514.031f },   // Stormwind -> tram (sphere)
        { 2175,   0, -4840.26f, -1330.46f  },   // Ironforge -> tram (sphere)
    };

    inline bool IsTramTrigger(uint32 id)
    {
        return id == 2166 || id == 2171 || id == 2173 || id == 2175;
    }

    // Nearest tram trigger on this map within NEAR_RANGE (2D), else 0.
    inline uint32 NearTrigger(uint32 mapId, float x, float y)
    {
        if (mapId != 0 && mapId != 369)
            return 0;
        for (TramTrigger const& t : TRIGGERS)
        {
            if (t.map != mapId)
                continue;
            float const dx = x - t.x, dy = y - t.y;
            if (dx * dx + dy * dy <= float(NEAR_RANGE * NEAR_RANGE))
                return t.id;
        }
        return 0;
    }

    struct Zone
    {
        bool known = false;
        bool in00 = false;   // client view (no tolerance)
        bool in05 = false;   // playerbot tolerance
        bool in50 = false;   // HandleAreaTriggerOpcode tolerance
        float dist = -1.0f;  // 3D distance to the trigger center
    };

    inline Zone ZoneOf(uint32 triggerId, uint32 mapId, float x, float y, float z)
    {
        Zone s;
        AreaTriggerEntry const* at = sObjectMgr.GetAreaTrigger(triggerId);
        if (!at)
            return s;
        s.known = true;
        s.in00 = IsPointInAreaTriggerZone(at, mapId, x, y, z, 0.0f);
        s.in05 = IsPointInAreaTriggerZone(at, mapId, x, y, z, 0.5f);
        s.in50 = IsPointInAreaTriggerZone(at, mapId, x, y, z, 5.0f);
        if (at->mapid == mapId)
        {
            float const dx = x - at->x, dy = y - at->y, dz = z - at->z;
            s.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        return s;
    }

    struct PlayerRecord
    {
        uint32 insideTrigger = 0;   // trigger the server position is in (delta 0)
        uint32 enterMs = 0;
        bool received = false;      // a packet for insideTrigger arrived since entry
        bool notReceivedLogged = false;
        uint32 lastMoveMs = 0;      // last OnMovement() call (= processed movement)
        uint32 lastPacketTrigger = 0;
        uint32 lastPacketMs = 0;
        uint32 pendingTrigger = 0;  // TELEPORT_STARTED, waiting for arrival
        uint32 pendingSrcMap = 0;
        uint32 pendingDstMap = 0;
        uint32 pendingMs = 0;
    };

    inline std::mutex& Mutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    inline std::unordered_map<uint32, PlayerRecord>& Records()
    {
        static std::unordered_map<uint32, PlayerRecord> records;
        return records;
    }

    inline BoundedBotThrottle& Throttle()
    {
        static BoundedBotThrottle throttle;
        return throttle;
    }

    inline bool Allow(uint32 guid, uint32 triggerId, uint32 eventCode)
    {
        uint64 const key = (uint64(guid) << 32) | (uint64(triggerId) << 8) | uint64(eventCode & 0xFF);
        return Throttle().Allow(key, WorldTimer::getMSTime(), LOG_INTERVAL_MS);
    }

    inline bool IsBotSession(Player* p)
    {
        return p->GetSession() && !p->GetSession()->GetSocket();
    }

    inline void Line(Player* p, char const* ev, char const* cls, uint32 triggerId, char const* tailFmt, ...)
    {
        char tail[512];
        va_list ap;
        va_start(ap, tailFmt);
        vsnprintf(tail, sizeof(tail), tailFmt, ap);
        va_end(ap);

        Log::Instance().out(LOG_BOT_DIAG,
            "[DRTCORE] ev=%s class=%s player=%s guid=%u bot=%u gm=%u death_state=%u mounted=%u run_speed=%.2f "
            "map=%u pos=%.2f,%.2f,%.2f trigger=%u %s",
            ev, cls, p->GetName(), p->GetGUIDLow(), unsigned(IsBotSession(p)), unsigned(p->IsGameMaster()),
            unsigned(p->GetDeathState()), unsigned(p->IsMounted()), p->GetSpeed(MOVE_RUN),
            p->GetMapId(), p->GetPositionX(), p->GetPositionY(), p->GetPositionZ(), triggerId, tail);
    }

    // Arrival / timeout bookkeeping for a TELEPORT_STARTED record. Caller holds Mutex().
    inline void CheckPendingLocked(Player* p, PlayerRecord& r, uint32 now)
    {
        if (!r.pendingTrigger)
            return;
        uint32 const age = WorldTimer::getMSTimeDiff(r.pendingMs, now);
        if (p->GetMapId() == r.pendingDstMap && !p->IsBeingTeleported())
        {
            Line(p, "transfer", "TELEPORT_ARRIVED", r.pendingTrigger, "src_map=%u dst_map=%u elapsed_ms=%u",
                r.pendingSrcMap, r.pendingDstMap, age);
            r.pendingTrigger = 0;
        }
        else if (age > TRANSFER_TIMEOUT_MS && p->GetMapId() == r.pendingSrcMap)
        {
            Line(p, "transfer", "TELEPORT_NOT_COMPLETED", r.pendingTrigger,
                "src_map=%u dst_map=%u elapsed_ms=%u being_teleported=%u far=%u",
                r.pendingSrcMap, r.pendingDstMap, age, unsigned(p->IsBeingTeleported()),
                unsigned(p->IsBeingTeleportedFar()));
            r.pendingTrigger = 0;
        }
    }

    inline uint32 LastActivity(PlayerRecord const& r)
    {
        uint32 t = r.lastMoveMs;
        if (r.lastPacketMs && (!t || int32(r.lastPacketMs - t) > 0)) t = r.lastPacketMs;
        if (r.pendingMs && (!t || int32(r.pendingMs - t) > 0)) t = r.pendingMs;
        return t;
    }

    // A record is kept while it can still produce a line.
    inline bool KeepRecord(PlayerRecord const& r, uint32 now)
    {
        return r.insideTrigger || r.pendingTrigger ||
            (r.lastPacketMs && WorldTimer::getMSTimeDiff(r.lastPacketMs, now) <= RACE_WINDOW_MS);
    }

    // Drop records of players that went quiet (logout, far away, bots that
    // are not followed by the playerbot diagnostics). Caller holds Mutex().
    inline void PruneLocked(uint32 now)
    {
        auto& records = Records();
        for (auto it = records.begin(); it != records.end();)
        {
            uint32 const last = LastActivity(it->second);
            if (!last || WorldTimer::getMSTimeDiff(last, now) > 60000)
                it = records.erase(it);
            else
                ++it;
        }
        if (records.size() > 2048) // hard bound
            records.clear();
    }

    // Called after the movement handler applied the player's own position
    // (real clients), and from the playerbot diagnostics for focus bots.
    // queueLength: callable returning the number of movement packets still
    // queued (or -1); only evaluated near a tram trigger.
    template <typename QueueLength>
    inline void OnMovement(Player* p, QueueLength queueLength)
    {
        if (!p)
            return;

        uint32 const mapId = p->GetMapId();
        if (mapId != 0 && mapId != 369)
            return;

        uint32 const near = NearTrigger(mapId, p->GetPositionX(), p->GetPositionY());
        if (!near)
            return;

        Zone const z = ZoneOf(near, mapId, p->GetPositionX(), p->GetPositionY(), p->GetPositionZ());
        int32 const movementQueue = int32(queueLength());
        uint32 const guid = p->GetGUIDLow();
        uint32 const now = WorldTimer::getMSTime();

        std::lock_guard<std::mutex> lock(Mutex());
        auto& records = Records();
        auto it = records.find(guid);
        if (it == records.end())
        {
            if (!z.in00)
                return; // nothing to observe for this player
            if (records.size() > 256)
                PruneLocked(now);
            it = records.emplace(guid, PlayerRecord()).first;
        }

        PlayerRecord& r = it->second;
        CheckPendingLocked(p, r, now);
        r.lastMoveMs = now;

        if (r.insideTrigger && (!z.in00 || r.insideTrigger != near))
        {
            // Left the trigger (server view) without any packet for it.
            if (!r.received && !r.notReceivedLogged && Allow(guid, r.insideTrigger, 1))
                Line(p, "zone_leave", "TRIGGER_NOT_RECEIVED", r.insideTrigger,
                    "reason=left_zone dwell_ms=%u movement_queue=%d",
                    WorldTimer::getMSTimeDiff(r.enterMs, now), movementQueue);
            r.insideTrigger = 0;
        }

        if (z.in00 && r.insideTrigger != near)
        {
            r.insideTrigger = near;
            r.enterMs = now;
            r.notReceivedLogged = false;
            // A packet for this trigger that was handled shortly BEFORE the
            // server position entered the zone is the packet/position race.
            bool const packetFirst = r.lastPacketTrigger == near &&
                WorldTimer::getMSTimeDiff(r.lastPacketMs, now) <= RACE_WINDOW_MS;
            r.received = packetFirst;
            if (Allow(guid, near, 2))
                Line(p, "zone_enter", "ZONE_ENTER", near,
                    "dist=%.2f in05=%u in50=%u packet_before_entry=%u packet_age_ms=%u movement_queue=%d",
                    z.dist, unsigned(z.in05), unsigned(z.in50), unsigned(packetFirst),
                    packetFirst ? WorldTimer::getMSTimeDiff(r.lastPacketMs, now) : 0u, movementQueue);
        }
        else if (r.insideTrigger && !r.received && !r.notReceivedLogged &&
            WorldTimer::getMSTimeDiff(r.enterMs, now) > NOT_RECEIVED_MS)
        {
            r.notReceivedLogged = true;
            if (Allow(guid, r.insideTrigger, 3))
                Line(p, "zone_inside", "TRIGGER_NOT_RECEIVED", r.insideTrigger,
                    "reason=inside_without_packet dwell_ms=%u dist=%.2f movement_queue=%d",
                    WorldTimer::getMSTimeDiff(r.enterMs, now), z.dist, movementQueue);
        }

        if (!KeepRecord(r, now))
            records.erase(it);
    }

    // Scope guard for HandleAreaTriggerOpcode(): snapshot at entry, one line
    // at exit naming the exit taken. Inactive (two compares) for every other
    // trigger id.
    class HandlerScope
    {
    public:
        // packetTime: WorldPacket::GetPacketTime() of the CMSG_AREATRIGGER
        // (0 for packets built in-process by the playerbot module).
        HandlerScope(Player* p, uint32 triggerId, uint32 packetTime, int32 movementQueue)
            : m_player(p), m_trigger(triggerId), m_packetTime(packetTime), m_queue(movementQueue)
        {
            m_active = p && IsTramTrigger(triggerId);
            if (!m_active)
                return;

            m_now = WorldTimer::getMSTime();
            m_map = p->GetMapId();
            m_moveSTime = p->m_movementInfo.stime;
            m_zone = ZoneOf(triggerId, m_map, p->GetPositionX(), p->GetPositionY(), p->GetPositionZ());

            std::lock_guard<std::mutex> lock(Mutex());
            auto it = Records().find(p->GetGUIDLow());
            m_serverInside = it != Records().end() && it->second.insideTrigger == triggerId;
        }

        ~HandlerScope()
        {
            if (!m_active)
                return;

            char const* result = g_drtAreaTriggerResult ? g_drtAreaTriggerResult : "not_entered";
            bool const teleport = std::strcmp(result, "teleport_ok") == 0;
            bool const tooFar = std::strcmp(result, "too_far_delta5") == 0;
            char const* cls = teleport ? "TELEPORT_STARTED" : (tooFar ? "TRIGGER_TOO_FAR" : "HANDLER_REFUSED");
            uint32 const guid = m_player->GetGUIDLow();
            WorldLocation const dest = m_player->GetTeleportDest();

            {
                std::lock_guard<std::mutex> lock(Mutex());
                auto& records = Records();
                PruneLocked(m_now);
                PlayerRecord& r = records[guid];
                r.lastPacketTrigger = m_trigger;
                r.lastPacketMs = m_now;
                if (r.insideTrigger == m_trigger)
                    r.received = true;
                if (teleport)
                {
                    r.pendingTrigger = m_trigger;
                    r.pendingSrcMap = m_map;
                    r.pendingDstMap = dest.mapId;
                    r.pendingMs = m_now;
                }
            }

            uint32 const code = teleport ? 10 : (tooFar ? 11 : 12);
            if (!Allow(guid, m_trigger, code))
                return;

            // move_age: age of the last applied movement (server receive time)
            // when the handler ran. packet_after_move: >0 means the trigger
            // packet was received after that movement; movement_queue>0 means
            // newer movement packets were still waiting in their own queue.
            int32 const moveAge = m_moveSTime ? int32(WorldTimer::getMSTimeDiff(m_moveSTime, m_now)) : -1;
            int32 const queueWait = m_packetTime ? int32(WorldTimer::getMSTimeDiff(m_packetTime, m_now)) : -1;
            int32 const afterMove = (m_packetTime && m_moveSTime) ? int32(m_packetTime - m_moveSTime) : 0;

            Line(m_player, "handler", cls, m_trigger,
                "result=%s in00=%u in05=%u in50=%u dist=%.2f server_inside=%u move_age_ms=%d packet_wait_ms=%d "
                "packet_after_move_ms=%d movement_queue=%d src_map=%u dest=%u:%.2f,%.2f,%.2f",
                result, unsigned(m_zone.in00), unsigned(m_zone.in05), unsigned(m_zone.in50), m_zone.dist,
                unsigned(m_serverInside), moveAge, queueWait, afterMove, m_queue, m_map,
                teleport ? dest.mapId : 0u, teleport ? dest.x : 0.f, teleport ? dest.y : 0.f, teleport ? dest.z : 0.f);
        }

        HandlerScope(HandlerScope const&) = delete;
        HandlerScope& operator=(HandlerScope const&) = delete;

    private:
        Player* m_player;
        uint32 m_trigger;
        uint32 m_packetTime;
        int32 m_queue;
        bool m_active = false;
        uint32 m_now = 0;
        uint32 m_map = 0;
        uint32 m_moveSTime = 0;
        Zone m_zone;
        bool m_serverInside = false;
    };
}

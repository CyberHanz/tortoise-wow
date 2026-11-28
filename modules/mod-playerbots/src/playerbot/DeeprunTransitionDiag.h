#pragma once

// TEMP DRT-DIAG (2026-10-16): Deeprun Tram (map 369) -> map 0 transition
// diagnostics for Malurith (guid 2190) and the members of his group.
//
// LOGGING ONLY. Every function in this file only reads state and writes
// LOG_BOT_DIAG lines (file only, BotDiagLogFile). No movement, path, value,
// strategy, retry or transition state is changed here. The single exception
// in spirit is PathProbe(): it runs one extra, local PathFinder query whose
// result is only logged - it is not dispatched and not stored anywhere.
//
// Scope / CPU:
//   - Active() tests the map first (one integer compare), so every bot that is
//     not on map 369 leaves after that compare. Only on map 369 is the group
//     membership looked up (Group::IsMember, a scan of <= 40 member slots).
//   - Every log site is rate limited per bot and event (Allow()). A change of
//     the logged state code bypasses the interval once, so a transition is
//     never hidden by the throttle while a steady state repeats at most once
//     per interval.
//   - PathProbe() is limited to one probe per bot per PROBE_INTERVAL_MS.
//
// Phase 2 (2026-10-16, TEMP DRT-DIAG phase 2): focus extended to Ravanne
// (guid 970) and her group, and Active() also covers map 0 within
// MAP0_RANGE (2D) of the Ironforge (2175) and Stormwind (2173) tram
// entrances. Focus bots additionally feed the core trigger observation
// (src/game/DeeprunTriggerDiag.h) so zone entry, missing trigger calls and
// arrival after a transfer are recorded for them as well.
//
// Remove this file together with every "TEMP DRT-DIAG" block when the
// investigation is finished.

#include "playerbot/playerbot.h"
#include "Group/Group.h"
#include "Database/DBCStores.h"
#include "Maps/PathFinder.h"
#include "BoundedBotThrottle.h"
#include "DeeprunTriggerDiag.h" // TEMP DRT-DIAG phase 2 (core)

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

// Defined in src/game/Handlers/MiscHandler.cpp. HandleAreaTriggerOpcode()
// stores a string literal naming the exit it took (store only, no logging,
// no behaviour). Read by the module directly after its own synchronous call.
extern thread_local char const* g_drtAreaTriggerResult;

namespace ai
{
namespace drtdiag
{
    constexpr uint32 FOCUS_GUID = 2190;          // Malurith
    constexpr uint32 FOCUS_GUID_2 = 970;         // Ravanne (phase 2)
    constexpr uint32 TRAM_MAP = 369;             // Deeprun Tram
    constexpr float MAP0_RANGE = 120.0f;         // phase 2: map 0 scope around 2173/2175
    constexpr uint32 STEADY_INTERVAL_MS = 2000;  // repeated identical state
    constexpr uint32 PROBE_INTERVAL_MS = 5000;   // extra PathFinder probe
    constexpr uint32 ACTION_STALE_MS = 3000;     // trigger set, action not run

    enum Event : uint32
    {
        EV_MOVE_GATE = 1,   // MoveTo2 left before path resolution
        EV_NO_ROUTE,        // no usable path
        EV_SPECIAL_EVAL,    // UpcommingSpecialMovement() evaluated
        EV_SPECIAL_SET,     // HandleSpecialMovement() set "last area trigger"
        EV_APPROACH,        // ordinary move dispatched toward the trigger
        EV_DISPATCH,        // DispatchMovement() result
        EV_PROBE,           // extra PathFinder probe (log only)
        EV_NATIVE_TELEPORT, // existing native MoveTo2 teleport branch taken
        EV_TRIGGER_CHECK,   // WithinAreaTrigger::IsActive()
        EV_ACTION,          // AreaTriggerAction / ReachAreaTriggerAction
        EV_HANDLER,         // HandleAreaTriggerOpcode() outcome
        EV_ACTION_STALE,    // trigger set but no action consumed it
        EV_TRAVEL,          // MoveToTravelTargetAction retries/status
        EV_TRAVEL_USELESS,  // MoveToTravelTargetAction::isUseful() refusal
        EV_PENDING          // ProcessPendingTransition() (master relay path)
    };

    inline bool IsFocus(Player* bot)
    {
        if (!bot)
            return false;
        uint32 const guid = bot->GetGUIDLow();
        if (guid == FOCUS_GUID || guid == FOCUS_GUID_2)
            return true;
        Group* group = bot->GetGroup();
        return group && (group->IsMember(ObjectGuid(HIGHGUID_PLAYER, FOCUS_GUID)) ||
            group->IsMember(ObjectGuid(HIGHGUID_PLAYER, FOCUS_GUID_2)));
    }

    // Phase 2: within MAP0_RANGE (2D) of a map-0 tram entrance trigger.
    inline bool NearMap0Entrance(float x, float y)
    {
        for (drttram::TramTrigger const& t : drttram::TRIGGERS)
        {
            if (t.map != 0)
                continue;
            float const dx = x - t.x, dy = y - t.y;
            if (dx * dx + dy * dy <= MAP0_RANGE * MAP0_RANGE)
                return true;
        }
        return false;
    }

    // Cheapest test first: one map compare; on map 0 two 2D distance tests;
    // the group lookup only for bots that pass those.
    inline bool Active(Player* bot)
    {
        if (!bot)
            return false;
        uint32 const mapId = bot->GetMapId();
        if (mapId == TRAM_MAP)
            return IsFocus(bot);
        if (mapId == 0 && NearMap0Entrance(bot->GetPositionX(), bot->GetPositionY()))
            return IsFocus(bot);
        return false;
    }

    inline BoundedBotThrottle& Throttle()
    {
        static BoundedBotThrottle throttle;
        return throttle;
    }

    // Rate limit per (bot, event). stateCode: a different value than the last
    // one logged for this (bot, event) logs immediately (force); the same value
    // logs at most once per intervalMs. The state map only ever holds keys of
    // focus-group bots (Active() gates every caller), so it stays tiny.
    inline bool Allow(Player* bot, Event ev, uint32 intervalMs, uint32 stateCode)
    {
        static std::mutex mutex;
        static std::unordered_map<uint64, uint32> lastState;

        uint64 const key = (uint64(bot->GetGUIDLow()) << 8) | uint64(ev);
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (lastState.size() > 4096)
                lastState.clear();
            auto it = lastState.find(key);
            uint32 const stored = stateCode + 1; // 0 = never logged
            if (it == lastState.end() || it->second != stored)
            {
                changed = true;
                lastState[key] = stored;
            }
        }
        return Throttle().Allow(key, WorldTimer::getMSTime(), intervalMs, changed);
    }

    inline uint32 LeaderLow(Player* bot)
    {
        Group* group = bot ? bot->GetGroup() : nullptr;
        return group ? group->GetLeaderGuid().GetCounter() : 0;
    }

    struct ZoneState
    {
        bool known = false;
        bool in05 = false;   // module tolerance (UpcommingSpecialMovement, WithinAreaTrigger)
        bool in50 = false;   // core tolerance (HandleAreaTriggerOpcode)
        float dist = -1.0f;  // 3D distance to the official trigger center
    };

    inline ZoneState Zone(uint32 triggerId, uint32 mapId, float x, float y, float z)
    {
        ZoneState s;
        AreaTriggerEntry const* at = triggerId ? sObjectMgr.GetAreaTrigger(triggerId) : nullptr;
        if (!at)
            return s;
        s.known = true;
        s.in05 = ::IsPointInAreaTriggerZone(at, mapId, x, y, z, 0.5f);
        s.in50 = ::IsPointInAreaTriggerZone(at, mapId, x, y, z, 5.0f);
        if (at->mapid == mapId)
        {
            float const dx = x - at->x, dy = y - at->y, dz = z - at->z;
            s.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        return s;
    }

    inline ZoneState Zone(uint32 triggerId, Player* bot)
    {
        return Zone(triggerId, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    }

    // Common line prefix: event, class, bot identity, leader, map, position.
    inline void Prefix(char* buf, size_t size, Player* bot, char const* ev, char const* cls)
    {
        std::snprintf(buf, size,
            "[DRTDIAG] ev=%s class=%s bot=%s guid=%u leader=%u death_state=%u map=%u inst=%u pos=%.2f,%.2f,%.2f",
            ev, cls, bot->GetName(), bot->GetGUIDLow(), LeaderLow(bot), unsigned(bot->GetDeathState()),
            bot->GetMapId(), bot->GetInstanceId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    }

    template <typename... Args>
    inline void Out(Player* bot, char const* ev, char const* cls, char const* fmt, Args... args)
    {
        char head[320];
        char tail[640];
        Prefix(head, sizeof(head), bot, ev, cls);
        std::snprintf(tail, sizeof(tail), fmt, args...);
        Log::Instance().out(LOG_BOT_DIAG, "%s %s", head, tail);
    }

    inline void Out(Player* bot, char const* ev, char const* cls)
    {
        char head[320];
        Prefix(head, sizeof(head), bot, ev, cls);
        Log::Instance().out(LOG_BOT_DIAG, "%s", head);
    }

    // MoveTo2 left before any path was resolved or dispatched.
    inline void Gate(Player* bot, char const* cls, char const* reason, uint32 code,
        uint32 destMap, float dx, float dy, float dz, int32 extraMs = -1)
    {
        if (!Allow(bot, EV_MOVE_GATE, STEADY_INTERVAL_MS, code))
            return;
        Out(bot, "move_gate", cls, "reason=%s dest=%u:%.2f,%.2f,%.2f extra_ms=%d",
            reason, destMap, dx, dy, dz, extraMs);
    }

    inline char const* PathTypeName(uint32 t)
    {
        if (t == PATHFIND_BLANK) return "BLANK";
        if (t == PATHFIND_NORMAL) return "NORMAL";
        if (t == PATHFIND_INCOMPLETE) return "INCOMPLETE";
        if (t == PATHFIND_NOPATH) return "NOPATH";
        if (t == PATHFIND_SHORTCUT) return "SHORTCUT";
        return nullptr; // combined flags: caller prints the hex value
    }

    // ---- "trigger set, action never ran" bookkeeping ------------------------
    // HandleSpecialMovement() records when it set "last area trigger";
    // AreaTriggerAction::Execute() erases the record when it consumes it.
    // StaleCheck() reports a record older than ACTION_STALE_MS. Focus bots only.
    struct PendingSet
    {
        uint32 triggerId = 0;
        uint32 setMs = 0;
    };

    inline std::mutex& PendingMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    inline std::unordered_map<uint32, PendingSet>& PendingMap()
    {
        static std::unordered_map<uint32, PendingSet> map;
        return map;
    }

    inline void NoteSpecialSet(Player* bot, uint32 triggerId)
    {
        std::lock_guard<std::mutex> lock(PendingMutex());
        auto& map = PendingMap();
        if (map.size() > 1024)
            map.clear();
        PendingSet& p = map[bot->GetGUIDLow()];
        if (p.triggerId != triggerId)
        {
            p.triggerId = triggerId;
            p.setMs = WorldTimer::getMSTime();
        }
    }

    inline void NoteConsumed(Player* bot)
    {
        std::lock_guard<std::mutex> lock(PendingMutex());
        PendingMap().erase(bot->GetGUIDLow());
    }

    // currentValue: the bot's "last area trigger" value right now (read only).
    inline void StaleCheck(Player* bot, uint32 currentValue, char const* where)
    {
        PendingSet p;
        {
            std::lock_guard<std::mutex> lock(PendingMutex());
            auto it = PendingMap().find(bot->GetGUIDLow());
            if (it == PendingMap().end())
                return;
            p = it->second;
        }

        uint32 const age = WorldTimer::getMSTimeDiff(p.setMs, WorldTimer::getMSTime());
        if (age < ACTION_STALE_MS)
            return;

        if (!Allow(bot, EV_ACTION_STALE, STEADY_INTERVAL_MS, p.triggerId))
            return;

        ZoneState const z = Zone(p.triggerId, bot);
        Out(bot, "action_stale", "ACTION_NOT_RUN",
            "where=%s trigger=%u age_ms=%u last_area_trigger_now=%u in05=%u in50=%u dist=%.2f",
            where, p.triggerId, age, currentValue, unsigned(z.in05), unsigned(z.in50), z.dist);
    }

    // One extra PathFinder query from the bot to (x,y,z), result logged only.
    // Same PathFinder type and arguments as the module's own calls (bot as
    // source, forceDest=false), so the filter (incl. the machine-driven
    // steep-slope rule) matches what the core uses for this bot.
    inline void PathProbe(Player* bot, char const* label, uint32 triggerId, float x, float y, float z)
    {
        if (!Allow(bot, EV_PROBE, PROBE_INTERVAL_MS, 0))
            return;

        PathFinder probe(bot);
        probe.calculate(x, y, z, false);
        uint32 const type = uint32(probe.getPathType());
        Vector3 const end = probe.getActualEndPosition();
        ZoneState const ze = Zone(triggerId, bot->GetMapId(), end.x, end.y, end.z);
        char const* name = PathTypeName(type);
        char typeBuf[16];
        if (!name)
        {
            std::snprintf(typeBuf, sizeof(typeBuf), "0x%X", type);
            name = typeBuf;
        }

        Out(bot, "probe", ze.in05 ? "PROBE_END_IN_TRIGGER" : "PROBE_END_OUTSIDE_TRIGGER",
            "label=%s trigger=%u to=%.2f,%.2f,%.2f type=%s points=%u end=%.2f,%.2f,%.2f end_in05=%u end_in50=%u end_dist=%.2f",
            label, triggerId, x, y, z, name, uint32(probe.getPath().size()),
            end.x, end.y, end.z, unsigned(ze.in05), unsigned(ze.in50), ze.dist);
    }

    // Logs the outcome of one synchronous HandleAreaTriggerOpcode() call made
    // by the module. 'pre' is the zone state taken just before the call.
    inline void LogHandlerResult(Player* bot, char const* caller, uint32 triggerId, ZoneState const& pre,
        uint32 mapBefore)
    {
        char const* result = g_drtAreaTriggerResult ? g_drtAreaTriggerResult : "not_entered";
        bool const ok = std::strcmp(result, "teleport_ok") == 0;
        WorldLocation const& dest = bot->GetTeleportDest();
        // Always logged (no throttle on the outcome itself beyond a 250 ms
        // guard against a tight loop): one line per handler call.
        if (!Allow(bot, EV_HANDLER, 250, ok ? 1 : 2))
            return;
        Out(bot, "handler", ok ? "HANDLER_TELEPORT_OK" : "HANDLER_REFUSED",
            "caller=%s trigger=%u result=%s pre_in05=%u pre_in50=%u pre_dist=%.2f map_before=%u being_teleported=%u far=%u near=%u dest=%u:%.2f,%.2f,%.2f",
            caller, triggerId, result, unsigned(pre.in05), unsigned(pre.in50), pre.dist, mapBefore,
            unsigned(bot->IsBeingTeleported()), unsigned(bot->IsBeingTeleportedFar()),
            unsigned(bot->IsBeingTeleportedNear()), dest.mapId, dest.x, dest.y, dest.z);
    }
}
}

#pragma once

// TEMP DRT-FALL (2026-10-17): why characters fall off a moving Deeprun Tram car.
//
// LOGGING ONLY. Small shared bookkeeping for three call sites:
//   - Object.cpp (DrtLogTramCreate): NoteCreate() for every create block of a
//     tram car (map 369, entries 176080-176085) sent to a real client.
//   - MovementHandler.cpp: NoteTimeSkip() in HandleMoveTimeSkippedOpcode, and
//     the [DRTFALL] kind=player line when a real client on map 369 drops
//     MOVEFLAG_ONTRANSPORT inside the tunnel (100 < y < 2400).
//   - MoveSplineInit.cpp: Throttle() for the [DRTFALL] kind=bot_spline_refused
//     line (DRT_FALL_FIX guard).
//
// Output: LOG_BOT_DIAG (botdiag.log), every line starts with "[DRTFALL]".
// CPU: NoteCreate/NoteTimeSkip only run for real clients on map 369; one mutex,
// maps capped at 4096 entries. Remove this file with every "TEMP DRT-FALL" line.

#include "Common.h"
#include "Timer.h"

#include <mutex>
#include <unordered_map>
#include <utility>

namespace drtfall
{
    constexpr uint32 MAP_ID = 369;
    constexpr uint32 ENTRY_FIRST = 176080;
    constexpr uint32 ENTRY_LAST = 176085;

    inline bool IsTramEntry(uint32 entry) { return entry >= ENTRY_FIRST && entry <= ENTRY_LAST; }
    // Between the two station bands used by the tram telemetry.
    inline bool InTunnel(float y) { return y > 100.0f && y < 2400.0f; }

    struct CreateRec
    {
        uint32 lastMs = 0;      // getMSTime() when the last create was built
        uint32 lastSentT = 0;   // clock value written into that create block
        uint32 windowStart = 0; // start of the current 5 s counting window
        uint32 inWindow = 0;    // creates in that window
        uint32 prevWindow = 0;  // creates in the previous full window
    };

    inline std::mutex& Mutex() { static std::mutex m; return m; }
    inline std::unordered_map<uint64, CreateRec>& Creates() { static std::unordered_map<uint64, CreateRec> m; return m; }
    inline std::unordered_map<uint32, std::pair<uint32, uint32>>& Skips() { static std::unordered_map<uint32, std::pair<uint32, uint32>> m; return m; }
    inline std::unordered_map<uint32, uint32>& Throttles() { static std::unordered_map<uint32, uint32> m; return m; }

    inline uint64 Key(uint32 playerLow, uint32 goLow) { return (uint64(playerLow) << 32) | uint64(goLow); }

    inline void NoteCreate(uint32 playerLow, uint32 goLow, uint32 sentT)
    {
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(Mutex());
        auto& map = Creates();
        if (map.size() > 4096)
            map.clear();
        CreateRec& r = map[Key(playerLow, goLow)];
        if (!r.windowStart || WorldTimer::getMSTimeDiff(r.windowStart, now) >= 5000)
        {
            r.prevWindow = r.windowStart ? r.inWindow : 0;
            r.windowStart = now ? now : 1;
            r.inWindow = 0;
        }
        ++r.inWindow;
        r.lastMs = now ? now : 1;
        r.lastSentT = sentT;
    }

    // false when no create of this car was recorded for this player.
    inline bool GetCreate(uint32 playerLow, uint32 goLow, CreateRec& out)
    {
        std::lock_guard<std::mutex> guard(Mutex());
        auto const itr = Creates().find(Key(playerLow, goLow));
        if (itr == Creates().end())
            return false;
        out = itr->second;
        return true;
    }

    inline void NoteTimeSkip(uint32 playerLow, uint32 lag)
    {
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(Mutex());
        auto& map = Skips();
        if (map.size() > 4096)
            map.clear();
        map[playerLow] = std::make_pair(now ? now : 1u, lag);
    }

    inline bool GetTimeSkip(uint32 playerLow, uint32& ms, uint32& lag)
    {
        std::lock_guard<std::mutex> guard(Mutex());
        auto const itr = Skips().find(playerLow);
        if (itr == Skips().end())
            return false;
        ms = itr->second.first;
        lag = itr->second.second;
        return true;
    }

    // true at most once per intervalMs per key.
    inline bool Throttle(uint32 key, uint32 intervalMs)
    {
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(Mutex());
        auto& map = Throttles();
        if (map.size() > 4096)
            map.clear();
        uint32& last = map[key];
        if (last && WorldTimer::getMSTimeDiff(last, now) < intervalMs)
            return false;
        last = now ? now : 1;
        return true;
    }
}

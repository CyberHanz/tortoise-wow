#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// GROUP_TRAVEL_SHARE_20261127
// A group follower on another map than its leader cannot read the leader's
// travel target: "choose group travel target" only looks at the players of
// its own map (another map is updated by another thread, its Player and AI
// objects are not safe to read). The leader therefore publishes the shape of
// its own active travel target here, from its own update, and a follower on
// another map copies it from here.
//
// Only what is safe to hand to another thread is published:
//  - the destination and point pointers. Both belong to sTravelMgr's global
//    destination lists (points live in its node-based pointsMap), which are
//    already read by the bots of every map and are only deleted by
//    TravelMgr::Clear (see ClearAll); temporary/null destinations are never
//    published;
//  - plain copies of the rest (map, relevance, conditions, leader position).
// An entry is withdrawn by its leader and also expires on its own, so a
// leader that logs out, disbands or stops updating cannot leave a stale one.
//
// Thread model (GROUP_TRAVEL_SHARE_TS_20261127):
//  - every access to the table goes through Lock(); readers get a copy;
//  - TravelMgr::Clear (runtime config reload) deletes the destinations, so it
//    calls ClearAll() before the delete: the table is emptied and the
//    generation advances; a leader that read its target before that cannot
//    publish the old pointers afterwards (Publish checks the generation);
//  - the lock and the table are never destroyed, so a late caller during
//    process shutdown never touches a destroyed mutex;
//  - expired entries are also pruned on publish, so leaders that logged out
//    without a follower reading their entry do not accumulate.
namespace ai
{
    class TravelDestination;
    class WorldPosition;

namespace group_travel_share
{
    constexpr std::uint32_t kEntryLifetimeMs = 30000; // an entry the leader stopped refreshing expires
    constexpr std::uint32_t kRefreshMs = 10000;       // the leader re-publishes an unchanged target this often
    constexpr std::uint32_t kCheckMs = 1000;          // the leader looks at its own target at most this often

    struct Entry
    {
        std::uint32_t groupId = 0;
        std::uint32_t mapId = 0;
        std::uint32_t instanceId = 0;
        TravelDestination* destination = nullptr;
        WorldPosition* position = nullptr;
        std::uint32_t relevance = 0;
        std::vector<std::string> conditions;
        float leaderX = 0.f, leaderY = 0.f, leaderZ = 0.f; // leader position at publish time
        std::uint32_t expiresMs = 0;
    };

    // Leader-side bookkeeping, owned by the leader's PlayerbotAI and only
    // touched from its own update (UpdateAI holds updateExecutionMutex).
    struct PublishState
    {
        bool published = false;
        TravelDestination const* destination = nullptr;
        WorldPosition const* position = nullptr;
        std::uint8_t status = 0;
        std::uint32_t groupId = 0;
        std::uint32_t mapId = 0;
        std::uint32_t instanceId = 0;
        std::uint32_t nextRefreshMs = 0;
        std::uint32_t nextCheckMs = 0;
        std::uint64_t generation = 0;
    };

    // Intentionally leaked: see the thread model above.
    inline std::mutex& Lock()
    {
        static std::mutex* lock = new std::mutex();
        return *lock;
    }

    // Table and generation; only touched with Lock() held.
    inline std::unordered_map<std::uint64_t, Entry>& Table()
    {
        static auto* table = new std::unordered_map<std::uint64_t, Entry>();
        return *table;
    }

    inline std::uint64_t& GenerationLocked()
    {
        static auto* generation = new std::uint64_t(1);
        return *generation;
    }

    // Generation to capture before the leader reads its own travel target.
    inline std::uint64_t CurrentGeneration()
    {
        std::lock_guard<std::mutex> guard(Lock());
        return GenerationLocked();
    }

    inline bool Expired(Entry const& entry, std::uint32_t nowMs)
    {
        return std::int32_t(entry.expiresMs - nowMs) <= 0;
    }

    // False (nothing written) when ClearAll ran after `generation` was read.
    inline bool Publish(std::uint64_t leaderGuid, Entry entry, std::uint64_t generation, std::uint32_t nowMs)
    {
        std::lock_guard<std::mutex> guard(Lock());
        if (generation != GenerationLocked())
            return false;
        auto& table = Table();
        for (auto it = table.begin(); it != table.end();)
        {
            if (it->first != leaderGuid && Expired(it->second, nowMs))
                it = table.erase(it);
            else
                ++it;
        }
        table[leaderGuid] = std::move(entry);
        return true;
    }

    // Called by TravelMgr::Clear before the destinations are deleted.
    inline void ClearAll()
    {
        std::lock_guard<std::mutex> guard(Lock());
        Table().clear();
        ++GenerationLocked();
    }

    inline void Withdraw(std::uint64_t leaderGuid)
    {
        std::lock_guard<std::mutex> guard(Lock());
        Table().erase(leaderGuid);
    }

    // Copy of the leader's entry when it exists and has not expired.
    inline bool Read(std::uint64_t leaderGuid, std::uint32_t nowMs, Entry& out)
    {
        std::lock_guard<std::mutex> guard(Lock());
        auto& table = Table();
        auto it = table.find(leaderGuid);
        if (it == table.end())
            return false;
        if (Expired(it->second, nowMs))
        {
            table.erase(it);
            return false;
        }
        out = it->second;
        return true;
    }

    // Pure rule for the leader: does the published entry have to be written
    // again? (target, group or generation changed, or the refresh is due)
    inline bool NeedsPublish(PublishState const& state, TravelDestination const* destination, WorldPosition const* position,
        std::uint8_t status, std::uint32_t groupId, std::uint32_t mapId, std::uint32_t instanceId, std::uint32_t nowMs,
        std::uint64_t generation)
    {
        if (!state.published || state.generation != generation)
            return true;
        if (state.destination != destination || state.position != position || state.status != status ||
            state.groupId != groupId || state.mapId != mapId || state.instanceId != instanceId)
            return true;
        return std::int32_t(nowMs - state.nextRefreshMs) >= 0;
    }

    // Pure rule for a follower: an entry is a cross-map copy source when it
    // belongs to the follower's group and the leader is not on the
    // follower's map instance (same-map leaders are read directly).
    inline bool UsableCrossMap(Entry const& entry, std::uint32_t groupId, std::uint32_t mapId, std::uint32_t instanceId)
    {
        return entry.destination && entry.position && entry.groupId == groupId &&
            (entry.mapId != mapId || entry.instanceId != instanceId);
    }
}
}

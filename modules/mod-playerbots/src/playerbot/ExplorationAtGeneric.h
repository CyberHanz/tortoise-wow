#pragma once

// EXPLORATION_AT_GENERIC_20261106
// Autonomous exploration-trigger relay for bots (analysis:
// claude/frostmane-hold-at97-exploration-analysis-20261106.md).
//
// 1. Credit: a real client sends CMSG_AREATRIGGER whenever the player stands
//    in a trigger volume. Bots have no client and the only relay ran in WORK
//    at <= 5 yd of the trigger centre. Credit() checks, throttled, the
//    involvedrelation triggers of the bot's own open quests and relays the
//    core handler (HandleAreaTriggerOpcode -> AreaExploredOrEventHappens),
//    independent of the travel target. Teleport and battleground-entrance
//    triggers are never relayed (no teleports).
// 2. StillShort: an explore objective counts as "still short" until
//    m_explored, so an interrupted AT trip is remembered and resumed.
// 3. Travel pause: time spent outside the non-combat engine (combat, dead,
//    reaction) does not consume the TRAVEL budget of an organic own trip,
//    capped per trip.
// 4. Volume arrival: an AT destination is reached inside the trigger volume;
//    the move point is the nearest walkable navmesh point inside the volume
//    (the centre can be under ground or off the mesh).
//
// Everything in this header except the declarations at the end is pure and
// covered by tests/ExplorationAtGenericTest.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

class Player;
class PlayerbotAI;

namespace ai
{
namespace exploration_at
{
    constexpr char const* Marker = "EXPLORATION_AT_GENERIC_20261106";

    // Same accept delta as WorldSession::HandleAreaTriggerOpcode.
    constexpr float kCoreAcceptDelta = 5.0f;
    // Arrival and approach point use the real volume (no delta), so the
    // relay that follows always passes the core's own check.
    constexpr float kArrivalDelta = 0.0f;

    // Credit throttle: at most one volume check per bot per interval, and only
    // after moving this far (or when the candidate list was just rebuilt).
    constexpr std::uint32_t kCheckIntervalMs = 1000;
    constexpr float kMinMoveYards = 1.0f;
    // The open-quest candidate list is rebuilt this often (quest log changes
    // are rare; the list is usually empty).
    constexpr std::uint32_t kCandidateRefreshMs = 10000;
    // Both relay paths share a cooldown per trigger. The native script hook
    // runs before quest credit and can consume the trigger without credit.
    constexpr std::uint32_t kRefireWindowMs = 30000;

    // Travel pause cap per trip.
    constexpr std::uint32_t kMaxTravelPauseMs = 15 * 60 * 1000;

    // Approach point: a failed nearest-point lookup (tile not loaded) is
    // retried after this long.
    constexpr std::uint32_t kApproachRetryMs = 5000;

    // ---- volume (pure copy of IsPointInAreaTriggerZone) ----
    struct Volume
    {
        std::uint32_t mapId = 0;
        float x = 0.f, y = 0.f, z = 0.f;
        float radius = 0.f;
        float boxX = 0.f, boxY = 0.f, boxZ = 0.f, boxOrientation = 0.f;
    };

    inline bool InVolume(Volume const& v, std::uint32_t mapId, float px, float py, float pz, float delta)
    {
        if (mapId != v.mapId)
            return false;
        if (v.radius > 0.f)
        {
            float const dx = px - v.x, dy = py - v.y, dz = pz - v.z;
            float const r = v.radius + delta;
            return dx * dx + dy * dy + dz * dz <= r * r;
        }
        double const rotation = 2 * M_PI - v.boxOrientation;
        double const s = std::sin(rotation), c = std::cos(rotation);
        float const bx = px - v.x, by = py - v.y;
        float const rx = float(v.x + bx * c - by * s) - v.x;
        float const ry = float(v.y + by * c + bx * s) - v.y;
        float const rz = pz - v.z;
        return !(std::fabs(rx) > v.boxX / 2 + delta || std::fabs(ry) > v.boxY / 2 + delta ||
            std::fabs(rz) > v.boxZ / 2 + delta);
    }

    // Search half-extents for the nearest walkable point: the volume itself.
    inline void SearchExtents(Volume const& v, float& horizontal, float& vertical)
    {
        if (v.radius > 0.f)
        {
            horizontal = v.radius;
            vertical = v.radius;
            return;
        }
        horizontal = std::sqrt(v.boxX * v.boxX + v.boxY * v.boxY) / 2.f; // rotated box
        vertical = v.boxZ / 2.f;
    }

    // Move point for an AT destination: the walkable candidate when the
    // lookup found one inside the real volume, else the centre (old point).
    struct Point { float x, y, z; };
    inline Point ChooseApproachPoint(Volume const& v, bool candidateFound, Point candidate)
    {
        if (candidateFound && InVolume(v, v.mapId, candidate.x, candidate.y, candidate.z, kArrivalDelta))
            return candidate;
        return Point{ v.x, v.y, v.z };
    }

    // Arrival at an AT destination: inside the real volume.
    inline bool ArrivedInVolume(Volume const& v, std::uint32_t botMap, float bx, float by, float bz)
    {
        return InVolume(v, botMap, bx, by, bz, kArrivalDelta);
    }

    // ---- trigger index ----
    struct TriggerRow
    {
        std::uint32_t triggerId = 0;
        std::uint32_t questId = 0;
        bool teleport = false;   // areatrigger_teleport row: never relayed
        bool bgEntrance = false; // areatrigger_bg_entrance row: never relayed
    };

    // questId -> trigger ids (involvedrelation rows only). Built once.
    using TriggerIndex = std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>;

    inline TriggerIndex BuildTriggerIndex(std::vector<TriggerRow> const& rows, std::uint32_t* excluded = nullptr)
    {
        TriggerIndex index;
        std::uint32_t skipped = 0;
        for (TriggerRow const& r : rows)
        {
            if (!r.triggerId || !r.questId)
                continue;
            if (r.teleport || r.bgEntrance)
            {
                ++skipped;
                continue;
            }
            index[r.questId].push_back(r.triggerId);
        }
        if (excluded)
            *excluded = skipped;
        return index;
    }

    // ---- relay decision ----
    // The quest row as the core sees it in HandleAreaTriggerOpcode.
    struct QuestRow
    {
        bool inLog = false;      // quest in a log slot (IsActiveQuest + slot)
        bool incomplete = false; // QUEST_STATUS_INCOMPLETE
        bool explored = false;   // m_explored
    };

    // A candidate trigger is kept only while the quest can still take the
    // credit: no double credit, the core would refuse it anyway.
    inline bool IsCandidate(QuestRow const& q)
    {
        return q.inLog && q.incomplete && !q.explored;
    }

    struct BotPhysical
    {
        bool alive = true;
        bool taxiFlying = false;
        bool teleporting = false;
        bool inBattleground = false;
    };

    inline bool CanRelayNow(BotPhysical const& p)
    {
        return p.alive && !p.taxiFlying && !p.teleporting && !p.inBattleground;
    }

    // ---- per-bot throttle state (lives in PlayerbotAI) ----
    struct CreditState
    {
        std::uint32_t lastCheckMs = 0;
        std::uint32_t lastRefreshMs = 0;
        bool haveCheckPos = false;
        bool candidatesDirty = true;     // a rebuilt list is checked at once
        std::uint32_t checkMap = 0;
        float cx = 0.f, cy = 0.f, cz = 0.f;
        std::vector<std::uint32_t> candidates; // trigger ids on any map
        struct Relay { std::uint32_t triggerId, when; };
        std::vector<Relay> recentRelays;
    };

    inline std::uint32_t Elapsed(std::uint32_t now, std::uint32_t then)
    {
        return now - then; // getMSTime wraps; unsigned difference is correct
    }

    inline bool RefreshDue(CreditState const& s, std::uint32_t now)
    {
        return s.lastRefreshMs == 0 || Elapsed(now, s.lastRefreshMs) >= kCandidateRefreshMs;
    }

    // A volume check is due when the interval passed and the bot moved (or the
    // candidate list was just rebuilt / the map changed).
    inline bool CheckDue(CreditState const& s, std::uint32_t now, std::uint32_t mapId, float x, float y, float z)
    {
        if (s.candidates.empty())
            return false;
        if (s.lastCheckMs != 0 && Elapsed(now, s.lastCheckMs) < kCheckIntervalMs)
            return false;
        if (s.candidatesDirty || !s.haveCheckPos || s.checkMap != mapId)
            return true;
        float const dx = x - s.cx, dy = y - s.cy, dz = z - s.cz;
        return dx * dx + dy * dy + dz * dz >= kMinMoveYards * kMinMoveYards;
    }

    inline void NoteCheck(CreditState& s, std::uint32_t now, std::uint32_t mapId, float x, float y, float z)
    {
        s.lastCheckMs = now ? now : 1;
        s.haveCheckPos = true;
        s.candidatesDirty = false;
        s.checkMap = mapId;
        s.cx = x; s.cy = y; s.cz = z;
    }

    inline bool RefireBlocked(CreditState const& s, std::uint32_t triggerId, std::uint32_t now)
    {
        return std::any_of(s.recentRelays.begin(), s.recentRelays.end(), [=](CreditState::Relay const& relay)
        {
            return relay.triggerId == triggerId && Elapsed(now, relay.when) < kRefireWindowMs;
        });
    }

    inline void NoteFired(CreditState& s, std::uint32_t triggerId, std::uint32_t now)
    {
        auto& relays = s.recentRelays;
        relays.erase(std::remove_if(relays.begin(), relays.end(), [=](CreditState::Relay const& relay)
        {
            return Elapsed(now, relay.when) >= kRefireWindowMs;
        }), relays.end());
        relays.push_back({ triggerId, now });
    }

    // ---- StillShort (both implementations) ----
    // isAreaTrigger: the destination is an AT entry. needExplore:
    // NeedsExploreObjective(flag, incomplete, !explored). required/have: the
    // concrete count of the objective index (ignored for AT destinations).
    inline bool ObjectiveStillShort(bool isAreaTrigger, bool needExplore, std::uint32_t required, std::uint32_t have)
    {
        if (isAreaTrigger)
            return needExplore;
        return required > have;
    }

    // ---- travel pause ----
    // Credit for one pause slice, capped per trip.
    inline std::uint32_t PauseCredit(std::uint32_t slice, std::uint32_t pausedTotal, std::uint32_t cap = kMaxTravelPauseMs)
    {
        if (pausedTotal >= cap)
            return 0;
        std::uint32_t const room = cap - pausedTotal;
        return slice < room ? slice : room;
    }

    // Whether a trip pauses at all: an organic own trip in TRAVEL status, not
    // forced. RNDBOTs and real-player groups keep the native budget.
    inline bool PauseApplies(bool travelStatus, bool organicOwnTrip)
    {
        return travelStatus && organicOwnTrip;
    }

    // Non-combat engine = travel runs; any other engine pauses the budget.
    inline bool PausesInEngine(bool nonCombatEngine)
    {
        return !nonCombatEngine;
    }

    // ---- runtime (TravelMgr.cpp) ----
    TriggerIndex const& GetTriggerIndex();
    // Relays one involvedrelation trigger to the core handler when the bot is
    // in its volume (core delta) and the quest still takes the credit. Used by
    // Credit() and by the travel-target relay. Returns true when relayed.
    bool RelayQuestAreaTrigger(PlayerbotAI* ai, Player* bot, std::uint32_t triggerId, CreditState& state);
    // Called from PlayerbotAI::UpdateAI (cheap when nothing is due).
    void Credit(PlayerbotAI* ai, Player* bot, CreditState& state);
}
}

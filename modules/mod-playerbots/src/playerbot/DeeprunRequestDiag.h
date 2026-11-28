#pragma once

// TEMP DRT_REQ_DIAG_20261127: travel request diagnostics for at most three
// pre-selected solo TESTBOTs on the Deeprun Tram (map 369).
//
// LOGGING ONLY. Nothing here changes travel, AI priorities, value caches,
// route safety or rescue. Every entry point first compares the bot guid with
// kWatch (three integer compares); every other bot leaves right there.
//
// Output (LOG_BOT_DIAG, botdiag.log), tag [DrtReq]:
//   status  one line per status change of the bot's own travel target, with
//           the request gates, the executed actions and the queue/trigger
//           counts collected since the previous status change.
//   open    the same summary when a status lasts longer than kOpenFlushMs
//           (at most once per kOpenFlushMs).
//   search  one line per consumed destination search (ChooseTravelTargetAction).
//   refuse  a chosen destination refused in setNewTarget (watchdog, member taker).
//   probe   GetPartitions filter counts for one request search (worker thread).
//   suppressed  lines dropped by the per-bot cap in the previous window.
// Cap: kMaxLinesPerWindow lines per bot per kWindowMs.
//
// Remove this file and every block marked DRT_REQ_DIAG_20261127 when done.

#include "playerbot/playerbot.h"
#include "playerbot/QuestLevelingDiag.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>

namespace drt_req_diag
{
    // The three solo TESTBOTs selected on map 369 (Codex, 2026-11-27 15:18).
    constexpr uint32_t kWatch[3] = { 48675, 48780, 48986 }; // Midario 19, Raymond 18, Ganlann 17

    constexpr uint32_t kWindowMs = 10 * 60 * 1000;
    constexpr uint32_t kMaxLinesPerWindow = 200;
    constexpr uint32_t kOpenFlushMs = 30 * 1000;
    constexpr std::size_t kMaxKeys = 16;

    inline int SlotIndex(uint32_t guid)
    {
        if (!guid)
            return -1;
        for (int i = 0; i < 3; ++i)
            if (kWatch[i] == guid)
                return i;
        return -1;
    }

    inline bool Watched(uint32_t guid) { return SlotIndex(guid) >= 0; }
    inline bool Watched(Player const* bot) { return bot && Watched(bot->GetGUIDLow()); }

    inline char const* StatusName(uint32_t status)
    {
        static char const* const names[] = { "NONE", "PREPARE", "READY", "TRAVEL", "WORK", "COOLDOWN", "EXPIRED" };
        return status < 7 ? names[status] : "?";
    }

    struct Slot
    {
        std::mutex lock;
        // Since the last status change.
        std::map<std::string, std::map<std::string, uint32_t>> evals; // request key -> gate -> count
        std::map<std::string, uint32_t> exec;                          // "action:ok|fail" -> count
        std::map<std::string, uint32_t> pushed;                        // request key -> ticks pushed by a trigger
        uint32_t ticks = 0;
        uint32_t minimalTicks = 0;
        uint32_t stunnedTicks = 0;
        uint32_t transitionTicks = 0;
        uint32_t execTicks = 0;
        uint32_t status = 0;
        bool statusKnown = false;
        uint32_t statusSinceMs = 0;
        uint32_t lastOpenFlushMs = 0;
        // Output cap.
        uint32_t windowStartMs = 0;
        uint32_t lines = 0;
        uint32_t suppressed = 0;
    };

    inline Slot* SlotFor(uint32_t guid)
    {
        static Slot slots[3];
        int const i = SlotIndex(guid);
        return i < 0 ? nullptr : &slots[i];
    }

    // The action whose Execute is running on this thread ("by" of a status change).
    inline std::string& By()
    {
        static thread_local std::string by;
        return by;
    }

    struct ByScope
    {
        bool active;
        std::string previous;
        ByScope(bool on, std::string const& name) : active(on)
        {
            if (active)
            {
                previous = By();
                By() = name;
            }
        }
        ~ByScope()
        {
            if (active)
                By() = previous;
        }
        ByScope(ByScope const&) = delete;
        ByScope& operator=(ByScope const&) = delete;
    };

    // Caller holds slot.lock.
    inline bool AllowLine(Slot& slot, uint32_t now)
    {
        if (!slot.windowStartMs || WorldTimer::getMSTimeDiff(slot.windowStartMs, now) >= kWindowMs)
        {
            if (slot.suppressed)
                Log::Instance().out(LOG_BOT_DIAG, "[DrtReq] suppressed lines=%u window_ms=%u", slot.suppressed, kWindowMs);
            slot.windowStartMs = now;
            slot.lines = 0;
            slot.suppressed = 0;
        }
        if (slot.lines >= kMaxLinesPerWindow)
        {
            ++slot.suppressed;
            return false;
        }
        ++slot.lines;
        return true;
    }

    inline void Bump(std::map<std::string, uint32_t>& counts, std::string const& key)
    {
        if (counts.size() >= kMaxKeys && counts.find(key) == counts.end())
        {
            ++counts["other"];
            return;
        }
        ++counts[key];
    }

    inline std::string JoinCounts(std::map<std::string, uint32_t> const& counts)
    {
        std::string out;
        for (auto const& [key, n] : counts)
        {
            if (!out.empty())
                out += ", ";
            out += key + "x" + std::to_string(n);
        }
        return out.empty() ? "none" : out;
    }

    inline std::string JoinEvals(std::map<std::string, std::map<std::string, uint32_t>> const& evals)
    {
        std::string out;
        for (auto const& [key, gates] : evals)
        {
            if (!out.empty())
                out += ", ";
            out += key + "=";
            bool first = true;
            for (auto const& [gate, n] : gates)
            {
                if (!first)
                    out += "|";
                first = false;
                out += gate + "x" + std::to_string(n);
            }
        }
        return out.empty() ? "none" : out;
    }

    // Caller holds slot.lock. Writes the summary of the period that ends now.
    inline void WriteSummary(Player* bot, Slot& slot, char const* kind, uint32_t now, std::string const& change)
    {
        // A COOLDOWN period whose requests only stopped at "active" carries no
        // information beyond the status change itself.
        bool onlyActive = true;
        for (auto const& [key, gates] : slot.evals)
            for (auto const& [gate, n] : gates)
                if (gate != "active")
                    onlyActive = false;
        bool const showEvals = !(slot.statusKnown && slot.status == 5 && onlyActive);

        if (AllowLine(slot, now))
        {
            Log::Instance().out(LOG_BOT_DIAG,
                "[DrtReq] %s bot=%s guid=%u map=%u pos=%.1f,%.1f,%.1f %s dur_ms=%u ticks=%u minimal=%u stunned=%u transition=%u exec_ticks=%u "
                "pushed={%s} evals={%s} exec={%s}",
                kind, bot->GetName(), bot->GetGUIDLow(), bot->GetMapId(),
                bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), change.c_str(),
                slot.statusSinceMs ? WorldTimer::getMSTimeDiff(slot.statusSinceMs, now) : 0u,
                slot.ticks, slot.minimalTicks, slot.stunnedTicks, slot.transitionTicks, slot.execTicks,
                JoinCounts(slot.pushed).c_str(), showEvals ? JoinEvals(slot.evals).c_str() : "active_only",
                JoinCounts(slot.exec).c_str());
        }

        slot.evals.clear();
        slot.exec.clear();
        slot.pushed.clear();
        slot.ticks = slot.minimalTicks = slot.stunnedTicks = slot.transitionTicks = slot.execTicks = 0;
        slot.lastOpenFlushMs = now;
    }

    // RequestTravelTargetAction::isUseful (and the named/quest variants):
    // the gate that answered, "ok" when the request was useful.
    inline void NoteEval(Player* bot, std::string const& key, char const* gate)
    {
        Slot* slot = bot ? SlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        auto& gates = slot->evals[key];
        if (slot->evals.size() > kMaxKeys)
        {
            slot->evals.erase(key);
            ++slot->evals["other"][gate];
            return;
        }
        ++gates[gate];
    }

    // Engine: what happened to an action after isUseful. outcome: "ok" and
    // "fail" (Execute returned true / false) for every action; "impossible"
    // (isPossible false or a multiplier made it 0) and "backoff" (failure
    // back-off skipped Execute) for request actions only.
    inline void NoteExec(Player* bot, std::string const& key, char const* outcome)
    {
        Slot* slot = bot ? SlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        Bump(slot->exec, key + ":" + outcome);
    }

    inline bool IsRequestKey(std::string const& name)
    {
        return name.find("request") == 0 && name.find("travel target") != std::string::npos;
    }

    // Engine: end of one DoNextAction. requestPushes = request baskets pushed
    // by a trigger in this tick.
    template <class Candidates>
    inline void NoteTick(Player* bot, bool minimal, bool stunned, bool transition, bool executed, Candidates const& requestPushes)
    {
        Slot* slot = bot ? SlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        ++slot->ticks;
        if (minimal)
            ++slot->minimalTicks;
        if (stunned)
            ++slot->stunnedTicks;
        if (transition)
            ++slot->transitionTicks;
        if (executed)
            ++slot->execTicks;
        for (auto const& candidate : requestPushes)
            Bump(slot->pushed, candidate.first);

        uint32_t const now = WorldTimer::getMSTime();
        if (slot->statusKnown && slot->lastOpenFlushMs &&
            WorldTimer::getMSTimeDiff(slot->lastOpenFlushMs, now) >= kOpenFlushMs)
            WriteSummary(bot, *slot, "open", now, std::string("status=") + StatusName(slot->status));
    }

    // TravelTarget::SetStatus of the bot's own travel target.
    inline void OnStatus(Player* bot, uint32_t oldStatus, uint32_t newStatus, char const* source, char const* reason,
        std::string const& destination, uint32_t retry)
    {
        Slot* slot = bot ? SlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        uint32_t const now = WorldTimer::getMSTime();
        std::string const& by = By();
        std::string change = std::string("from=") + StatusName(oldStatus) + " to=" + StatusName(newStatus) +
            " by=\"" + (by.empty() ? "outside_engine" : by) + "\" source=" + (source ? source : "-") +
            " reason=" + (reason ? reason : "-") + " retry=" + std::to_string(retry) +
            " dest=\"" + destination + "\"";
        WriteSummary(bot, *slot, "status", now, change);
        slot->status = newStatus;
        slot->statusKnown = true;
        slot->statusSinceMs = now;
    }

    inline void Line(Player* bot, std::string const& text)
    {
        Slot* slot = bot ? SlotFor(bot->GetGUIDLow()) : nullptr;
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        if (AllowLine(*slot, WorldTimer::getMSTime()))
            Log::Instance().out(LOG_BOT_DIAG, "[DrtReq] %s bot=%s guid=%u map=%u", text.c_str(), bot->GetName(), bot->GetGUIDLow(), bot->GetMapId());
    }

    // GetPartitions filter counts (QuestLevelingDiag partition probe) of one search.
    inline std::string ProbeText(std::string const& key, ai::QuestLevelingDiag::PartitionStats const& p, std::size_t ranges)
    {
        char buf[640];
        std::snprintf(buf, sizeof(buf),
            "key=%s ranges=%u dests=%u impossible=%u first_impossible=%s unreachable=%u dest_range=%u no_partition=%u "
            "level=%u level_unknown=%u distance=%u unsafe=%u kept=%u nearest_kept=%.0f@%u nearest_reject=%.0f@%u",
            key.c_str(), uint32_t(ranges), p.destinations, p.impossible, p.firstImpossible ? p.firstImpossible : "none",
            p.unreachable, p.destRange, p.noPartition, p.rejectLevel, p.rejectLevelUnknown, p.rejectDistance,
            p.rejectUnsafe, p.kept, p.nearestKept, p.nearestKeptMap, p.nearestReject, p.nearestRejectMap);
        return buf;
    }

    // Worker thread (no Player access): one probe line for one search.
    inline void ProbeLine(uint32_t guid, std::string const& text)
    {
        Slot* slot = SlotFor(guid);
        if (!slot)
            return;
        std::lock_guard<std::mutex> guard(slot->lock);
        if (AllowLine(*slot, WorldTimer::getMSTime()))
            Log::Instance().out(LOG_BOT_DIAG, "[DrtReq] probe guid=%u %s", guid, text.c_str());
    }
}

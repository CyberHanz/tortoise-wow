/*
 * AI_MAP_SLACK_BUDGET_20261106: pure rules for the idle-AI batch budget.
 *
 * The world tick waits for every map job of the update phase
 * (MapManager::Update -> runBatch). A map that finishes before the slowest
 * map leaves its owner idle for the rest of the phase. This header decides how
 * much of that idle time a continent may add to its background-AI batch
 * (AdaptiveLoad.BotBudgetMs) without becoming the slowest map itself.
 *
 * Measurement (world thread, after the phase join), per updated map:
 *   finish = time from phase start until the map's DoUpdate returned
 *   base   = finish - extra   (extra = batch time spent above BotBudgetMs
 *                              because of a slack grant; 0 without grant)
 * Using the base removes the map's own grant from the comparison, so a map
 * that uses its slack does not shrink its own slack (no oscillation), and a
 * grant can never raise the critical path that the slack is measured against.
 *
 * Grant for the next tick (continents only, 0 when switched off/overloaded):
 *   slack = min(critEwma - ownEwma, critTick - ownTick) - margin, clamped to
 *   [0, SlackBudgetMaxMs]. Both the smoothed and the last tick must leave room.
 *   The slowest map always gets 0.
 *
 * Percentage rule (fix of the adaptive count cap): the old rule lowered the
 * percentage whenever cost >= budget. The batch only leaves pass 2 after the
 * budget is spent, so every budget break counted as overload and the
 * percentage stayed at its floor (25 %). It is now lowered only on real
 * overload (average world diff >= 250 ms, the existing threshold). It
 * recovers as before (average diff <= 120 ms for BotRecoveryTicks batches) or
 * when the count cap, not the time budget, ended the batch.
 *
 * Header-only, no allocation, no lock, no game types: unit-tested in
 * tests/architecture/AiSlackBudgetTest.cpp.
 */
#ifndef MANGOS_AI_SLACK_BUDGET_H
#define MANGOS_AI_SLACK_BUDGET_H

#include <algorithm>
#include <cstdint>

namespace AiSlackBudget
{
    constexpr uint32_t kOverloadDiffMs = 250;  // unchanged threshold of the old rule
    constexpr uint32_t kRecoverDiffMs = 120;   // unchanged threshold of the old rule
    constexpr uint32_t kPercentFloor = 25;
    constexpr uint32_t kPercentStepDown = 25;
    constexpr uint32_t kPercentStepUp = 10;

    // EWMA with weight 1/8 for the new sample; the first sample initializes.
    inline uint64_t Ewma(uint64_t previous, uint64_t sample, bool initialized)
    {
        if (!initialized)
            return sample;
        return previous - previous / 8 + sample / 8;
    }

    // Phase finish time without the time this map's own slack grant added.
    inline uint64_t BaseFinishUs(uint64_t finishUs, uint64_t extraUs)
    {
        return finishUs > extraUs ? finishUs - extraUs : 0;
    }

    struct SlackInput
    {
        bool eligible = false;        // continent with a background batch
        uint32_t maxMs = 0;           // AdaptiveLoad.SlackBudgetMaxMs, 0 = off
        uint32_t marginMs = 0;        // AdaptiveLoad.SlackBudgetMarginMs
        uint32_t averageDiffMs = 0;   // World::GetAverageDiff()
        uint32_t baseBudgetMs = 0;    // AdaptiveLoad.BotBudgetMs; 0 = no time budget
        uint64_t critEwmaUs = 0, ownEwmaUs = 0;
        uint64_t critTickUs = 0, ownTickUs = 0;
    };

    inline uint64_t RoomUs(uint64_t crit, uint64_t own, uint64_t marginUs)
    {
        return crit > own + marginUs ? crit - own - marginUs : 0;
    }

    // Extra batch budget (ms) for the next tick of this map.
    inline uint32_t SlackMs(SlackInput const& in)
    {
        if (!in.eligible || !in.maxMs || !in.baseBudgetMs || in.averageDiffMs >= kOverloadDiffMs)
            return 0;
        uint64_t const marginUs = uint64_t(in.marginMs) * 1000;
        uint64_t const room = std::min(RoomUs(in.critEwmaUs, in.ownEwmaUs, marginUs),
                                       RoomUs(in.critTickUs, in.ownTickUs, marginUs));
        uint64_t const ms = room / 1000;
        return ms >= in.maxMs ? in.maxMs : uint32_t(ms);
    }

    // One update phase: all maps the world tick waited for (continents and
    // instances). Filled by MapManager after the join; grants are written back.
    struct MapSample
    {
        uint64_t finishUs = 0;     // phase start -> DoUpdate returned
        uint64_t extraUs = 0;      // batch time charged to this map's grant
        bool eligible = false;     // continent (only continents run idle batches)
        uint64_t ownEwmaUs = 0;    // in/out: EWMA of the base finish
        bool haveEwma = false;     // in/out
        uint64_t baseUs = 0;       // out: finish - extra
        uint32_t grantMs = 0;      // out: extra budget for the next phase
    };

    struct PhaseState
    {
        uint64_t critEwmaUs = 0;   // EWMA of the slowest base finish
        bool haveCrit = false;
        uint64_t critTickUs = 0;   // slowest base finish of the last phase
    };

    inline void ComputeGrants(PhaseState& phase, MapSample* maps, size_t count, uint32_t maxMs,
        uint32_t marginMs, uint32_t averageDiffMs, uint32_t baseBudgetMs)
    {
        if (!count)
            return;
        uint64_t critTick = 0;
        for (size_t i = 0; i < count; ++i)
        {
            maps[i].baseUs = BaseFinishUs(maps[i].finishUs, maps[i].extraUs);
            critTick = std::max(critTick, maps[i].baseUs);
            maps[i].ownEwmaUs = Ewma(maps[i].ownEwmaUs, maps[i].baseUs, maps[i].haveEwma);
            maps[i].haveEwma = true;
        }
        phase.critEwmaUs = Ewma(phase.critEwmaUs, critTick, phase.haveCrit);
        phase.haveCrit = true;
        phase.critTickUs = critTick;
        for (size_t i = 0; i < count; ++i)
        {
            SlackInput in;
            in.eligible = maps[i].eligible;
            in.maxMs = maxMs;
            in.marginMs = marginMs;
            in.averageDiffMs = averageDiffMs;
            in.baseBudgetMs = baseBudgetMs;
            in.critEwmaUs = phase.critEwmaUs;
            in.ownEwmaUs = maps[i].ownEwmaUs;
            in.critTickUs = critTick;
            in.ownTickUs = maps[i].baseUs;
            maps[i].grantMs = SlackMs(in);
        }
    }

    // Batch time spent above the base budget, attributed to the slack grant
    // (never more than the grant; 0 without a grant).
    inline uint64_t ExtraUsedUs(uint64_t costUs, uint32_t baseBudgetMs, uint32_t slackMs)
    {
        if (!slackMs || !baseBudgetMs)
            return 0;
        uint64_t const baseUs = uint64_t(baseBudgetMs) * 1000;
        if (costUs <= baseUs)
            return 0;
        return std::min<uint64_t>(costUs - baseUs, uint64_t(slackMs) * 1000);
    }

    enum class PercentChange { None, Down, Up };

    // Adaptive count-cap percentage. 'budgetMs' is the time budget actually in
    // force (0 = none: the percentage is never lowered, as before).
    inline PercentChange UpdatePercent(uint32_t& percent, uint32_t& streak, uint32_t budgetMs,
        uint32_t averageDiffMs, bool cappedByCount, uint32_t recoveryTicks)
    {
        if (budgetMs && averageDiffMs >= kOverloadDiffMs)
        {
            percent = std::max<uint32_t>(kPercentFloor, percent - std::min<uint32_t>(kPercentStepDown, percent));
            streak = 0;
            return PercentChange::Down;
        }
        if (averageDiffMs <= kRecoverDiffMs || (cappedByCount && averageDiffMs < kOverloadDiffMs))
        {
            if (++streak >= recoveryTicks)
            {
                uint32_t const before = percent;
                percent = std::min<uint32_t>(100, percent + kPercentStepUp);
                streak = 0;
                return percent != before ? PercentChange::Up : PercentChange::None;
            }
        }
        return PercentChange::None;
    }
}

#endif

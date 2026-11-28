/*
 * AI_SCHED_DIAG_20261019: diagnostics only for Map::UpdatePlayerAI's idle-AI
 * scheduler. Header-only, no allocation, no lock. One instance is a Map
 * member and is only touched by that map's owner thread or by the IdleBotAI
 * batch that the owner thread waits for (future.get()), so plain counters
 * are enough. It never influences scheduling.
 */
#ifndef MANGOS_AI_SCHED_DIAG_H
#define MANGOS_AI_SCHED_DIAG_H

#include <cstdint>
#include <cstddef>
#include "BgAiMeasure.h" // AI_BATCH_PROFILE_20261105
#include "PlayerbotPhase0.h" // PLAYERBOT_RUNTIME_V2_PHASE0_20261111

struct AiSchedDiag
{
    static constexpr uint32_t kIntervalMs = 60000;
    static constexpr int kBuckets = 6; // <1s, 1-5s, 5-30s, 30-120s, 120-600s, >600s

    static int Bucket(uint32_t ms)
    {
        return ms < 1000 ? 0 : ms < 5000 ? 1 : ms < 30000 ? 2 :
            ms < 120000 ? 3 : ms < 600000 ? 4 : 5;
    }

    struct Histogram
    {
        uint32_t n[kBuckets] = {};
        uint32_t maxMs = 0;
        void Add(uint32_t ms)
        {
            ++n[Bucket(ms)];
            if (ms > maxMs) maxMs = ms;
        }
    };

    uint32_t windowStart = 0;
    bool started = false;

    uint64_t ticks = 0;           // UpdatePlayerAI calls past the diff gate
    uint64_t foreground = 0;      // foreground requests executed (attempted)
    uint64_t batches = 0;         // calls with a non-empty background list
    uint64_t waitingSum = 0;      // sum of background.size() over batches
    uint32_t waitingMax = 0;
    uint64_t execPass1 = 0, execPass2 = 0;
    uint64_t budgetBreak = 0;     // pass 2 left by the time-budget break
    uint64_t pass2Skipped = 0;    // ... without executing a single request
    uint64_t countCap = 0;        // pass 2 ended because processed reached count
    uint64_t costOver = 0;        // batch cost >= effective budget (no longer a reduction trigger, AI_MAP_SLACK_BUDGET_20261106)
    uint64_t pass1Over = 0;       // pass 1 alone took >= budget
    uint32_t pctMin = 0, pctMax = 0;
    uint32_t cursorFirst = 0, cursorLast = 0, cursorMin = 0, cursorMax = 0;
    uint64_t cursorMoves = 0, wraps = 0;
    bool haveCursor = false;
    uint32_t p1GuidMin = 0, p1GuidMax = 0;
    bool haveP1 = false;
    Histogram execWait;           // dueAge of executed background requests
    uint64_t batchUsSum = 0;      // wall time of the idle batches (pass 1 + pass 2), us
    uint32_t batchUsMax = 0, p1UsMax = 0;
    uint32_t worldMaxDiff = 0;    // max of World::GetMaxDiff() samples, ms
    uint64_t fairBatches = 0;     // batches whose cursor advanced to the furthest bot run
    // AI_MAP_SLACK_BUDGET_20261106: slack grant per batch (ms), effective
    // budget, time used above the base budget, and percentage changes.
    uint64_t slackBatches = 0;    // batches that ran with a grant > 0
    uint64_t slackMsSum = 0;      // sum of the grant over all batches
    uint32_t slackMsMax = 0;
    uint64_t effBudgetMsSum = 0;  // sum of base budget + grant over all batches
    uint64_t slackExtraUsSum = 0; // batch time above the base budget charged to the grant
    uint64_t pctDown = 0, pctUp = 0;
    // AI_PASS_SPLIT_DIAG_20261107: owner-thread time of UpdatePlayerAI outside
    // the idle batch, per pass type (full / responsive-only). Diagnostics only.
    //   scan: player snapshot + classification + due checks (+ GUID sort, full)
    //   fg:   foreground (immediate) AI executions
    // fgHist buckets one foreground execution: <20us, 20-200us, 200us-2ms, >=2ms.
    static constexpr int kFgBuckets = 4;
    uint64_t fullPasses = 0, respPasses = 0;
    uint64_t fullScanUs = 0, fullSortUs = 0, fullFgUs = 0, fullFgN = 0;
    uint64_t respScanUs = 0, respFgUs = 0, respFgN = 0;
    uint64_t fullPassUs = 0, respPassUs = 0; // whole pass incl. batch hand-off/join
    uint32_t fgHist[kFgBuckets] = {};
    uint32_t fgMaxUs = 0;

    // First call only arms the window.
    bool Due(uint32_t nowMs)
    {
        if (!started)
        {
            started = true;
            windowStart = nowMs;
            return false;
        }
        return uint32_t(nowMs - windowStart) >= kIntervalMs;
    }

    uint32_t WindowMs(uint32_t nowMs) const { return uint32_t(nowMs - windowStart); }

    void OnExec(uint32_t dueAge, uint32_t guid, bool pass1)
    {
        execWait.Add(dueAge);
        if (!pass1)
        {
            ++execPass2;
            return;
        }
        ++execPass1;
        if (!haveP1) { p1GuidMin = p1GuidMax = guid; haveP1 = true; }
        else
        {
            if (guid < p1GuidMin) p1GuidMin = guid;
            if (guid > p1GuidMax) p1GuidMax = guid;
        }
    }

    void OnBatch(uint32_t cursorBefore, uint32_t cursorAfter, size_t waiting,
        size_t pass2Executed, bool timeBreak, bool cappedByCount, bool costHit,
        bool pass1Hit, uint32_t pct)
    {
        ++batches;
        waitingSum += waiting;
        if (waiting > waitingMax) waitingMax = uint32_t(waiting);
        if (timeBreak)
        {
            ++budgetBreak;
            if (!pass2Executed) ++pass2Skipped;
        }
        if (cappedByCount) ++countCap;
        if (costHit) ++costOver;
        if (pass1Hit) ++pass1Over;
        if (!haveCursor)
        {
            haveCursor = true;
            cursorFirst = cursorBefore;
            cursorMin = cursorMax = cursorAfter;
            pctMin = pctMax = pct;
        }
        if (cursorAfter != cursorBefore)
        {
            ++cursorMoves;
            if (cursorAfter < cursorBefore) ++wraps; // GUID order went past the end
        }
        cursorLast = cursorAfter;
        if (cursorAfter < cursorMin) cursorMin = cursorAfter;
        if (cursorAfter > cursorMax) cursorMax = cursorAfter;
        if (pct < pctMin) pctMin = pct;
        if (pct > pctMax) pctMax = pct;
    }

    // Durations measured by the batch itself (steady_clock, already computed).
    void OnBatchTime(uint64_t batchUs, uint64_t pass1Us)
    {
        batchUsSum += batchUs;
        uint32_t const b = batchUs > 0xFFFFFFFFu ? 0xFFFFFFFFu : uint32_t(batchUs);
        uint32_t const p = pass1Us > 0xFFFFFFFFu ? 0xFFFFFFFFu : uint32_t(pass1Us);
        if (b > batchUsMax) batchUsMax = b;
        if (p > p1UsMax) p1UsMax = p;
    }

    void OnFair(bool fair) { if (fair) ++fairBatches; } // AI_SCHED_FAIR_20261019

    // AI_MAP_SLACK_BUDGET_20261106
    void OnSlack(uint32_t slackMs, uint32_t effBudgetMs, uint64_t extraUs, int pctChange)
    {
        if (slackMs) ++slackBatches;
        slackMsSum += slackMs;
        if (slackMs > slackMsMax) slackMsMax = slackMs;
        effBudgetMsSum += effBudgetMs;
        slackExtraUsSum += extraUs;
        if (pctChange < 0) ++pctDown;
        else if (pctChange > 0) ++pctUp;
    }

    void OnWorldMaxDiff(uint32_t ms) { if (ms > worldMaxDiff) worldMaxDiff = ms; }

    // AI_BATCH_PROFILE_20261105: owner-only minute totals from background batches.
    BgAi::MinuteAgg bgProfile;
    PlayerbotPhase0::Minute phase0;
    void OnBgProfile(BgAi::BatchResult const& r, uint64_t join_ns) { bgProfile.Add(r, join_ns); }

    // AI_PASS_SPLIT_DIAG_20261107
    void OnFgExec(uint64_t us)
    {
        int const b = us < 20 ? 0 : us < 200 ? 1 : us < 2000 ? 2 : 3;
        ++fgHist[b];
        if (us > fgMaxUs) fgMaxUs = uint32_t(us > 0xffffffffull ? 0xffffffffull : us);
    }
    void OnPassSplit(bool responsiveOnly, uint64_t scanUs, uint64_t sortUs, uint64_t fgUs, uint64_t fgN, uint64_t passUs)
    {
        if (responsiveOnly)
        {
            ++respPasses; respScanUs += scanUs + sortUs; respFgUs += fgUs; respFgN += fgN; respPassUs += passUs;
        }
        else
        {
            ++fullPasses; fullScanUs += scanUs; fullSortUs += sortUs; fullFgUs += fgUs; fullFgN += fgN; fullPassUs += passUs;
        }
    }

    void Reset(uint32_t nowMs)
    {
        *this = AiSchedDiag();
        started = true;
        windowStart = nowMs;
    }
};

#endif

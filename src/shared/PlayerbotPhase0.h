#pragma once

#include "BgAiMeasure.h"
#include <array>

// PLAYERBOT_RUNTIME_V2_PHASE0_20261111: passive measurements of the V1 path.
// One map owner merges worker results only after the existing batch join.
namespace PlayerbotPhase0
{
inline std::atomic<bool> enabled{false};

enum Metric
{
    Batches, InlineBatches, ValidP1, ValidP2, SampleP1, SampleP2,
    EngineTurns, EarlyReturns, EngineEntries, NoCommitTurns,
    Attempts, Successes, OutsideCommitAttempts,
    CpuSamples, CpuInvalid, CpuReads, ClockPairs, ClockPairNs,
    TotalCpuNs, WallNs, MissingNs, OverlapNs, PureCalls, PureTimed, PureNs,
    Prepare, Setup, Triggers, CandidateBefore, CandidateAfter, Commit, Tail, Count
};

inline constexpr char const* names[] = {
    "batches", "inline_batches", "valid_p1", "valid_p2", "sample_p1", "sample_p2",
    "engine_turns", "early_returns", "engine_entries", "no_commit_turns",
    "attempts", "successes", "outside_commit_attempts",
    "cpu_samples", "cpu_invalid", "cpu_reads", "clock_pairs", "clock_pair_ns",
    "total_cpu_ns", "wall_ns", "missing_ns", "overlap_ns", "pure_calls", "pure_timed", "pure_ns",
    "prepare_ns", "setup_ns", "trigger_ns", "candidate_before_ns", "candidate_after_ns", "commit_ns", "tail_ns"
};
static_assert(sizeof(names) / sizeof(names[0]) == Count);

struct Totals
{
    uint64_t n[Count] = {};
    void Add(Totals const& other)
    {
        for (unsigned i = 0; i < Count; ++i)
            n[i] += other.n[i];
    }
};

struct Batch
{
    Totals totals;
    std::thread::id worker;
};

struct Minute
{
    Totals total;
    // World inline + max MapOwners (32) + max IdleBotAI (8).
    // Retain the map total even if worker identities churn within a window.
    std::array<Batch, 41> workers;
    uint64_t workerOverflowBatches = 0;

    void Add(Batch const& batch)
    {
        total.Add(batch.totals);
        for (Batch& slot : workers)
        {
            if (!slot.totals.n[Batches])
                slot.worker = batch.worker;
            if (slot.worker == batch.worker)
            {
                slot.totals.Add(batch.totals);
                return;
            }
        }
        ++workerOverflowBatches;
    }
};

class Turn;
inline thread_local Turn* current = nullptr;

class Turn
{
public:
    Turn(Batch* batch, bool pass1)
    {
        if (!batch)
            return;
        ++batch->totals.n[pass1 ? ValidP1 : ValidP2];
        // Private sampler, independent of gameplay RNG and player identifiers.
        static thread_local uint32_t sequence = uint32_t(BgAi::SteadyNs());
        sequence = sequence * 1664525u + 1013904223u;
        if (sequence >> 24)
            return;

        totals = &batch->totals;
        ++totals->n[pass1 ? SampleP1 : SampleP2];
        slices.fill(0);
        uint64_t first, second;
        if (Read(first) && Read(second) && second >= first)
        {
            ++totals->n[ClockPairs];
            totals->n[ClockPairNs] += second - first;
        }
        wallStart = BgAi::SteadyNs();
        if (Read(cpuStart))
            Read(last);
        previous = current;
        current = this;
    }

    ~Turn()
    {
        if (!totals)
            return;
        current = previous;
        Accrue();
        uint64_t end;
        bool const valid = Read(end) && end >= last && end >= cpuStart;
        totals->n[WallNs] += BgAi::SteadyNs() - wallStart;
        ++totals->n[enteredEngine ? EngineTurns : EarlyReturns];
        if (enteredEngine && !attemptedCommit)
            ++totals->n[NoCommitTurns];
        if (!valid)
        {
            ++totals->n[CpuInvalid];
            return;
        }
        ++totals->n[CpuSamples];
        uint64_t const cpu = end - cpuStart;
        totals->n[TotalCpuNs] += cpu;
        uint64_t sum = 0;
        for (unsigned i = Prepare; i <= Tail; ++i)
        {
            uint64_t const ns = slices[i - Prepare];
            totals->n[i] += ns;
            sum += ns;
        }
        totals->n[MissingNs] += cpu > sum ? cpu - sum : 0;
        totals->n[OverlapNs] += sum > cpu ? sum - cpu : 0;
        totals->n[PureTimed] += pureTimed;
        totals->n[PureNs] += pureNs;
    }

    Turn(Turn const&) = delete;
    Turn& operator=(Turn const&) = delete;

    void Mark(Metric next)
    {
        if (phase != next)
        {
            Accrue();
            phase = next;
        }
    }

    bool EnterEngine()
    {
        enteredEngine = true;
        ++totals->n[EngineEntries];
        if (engineActive)
            return false;
        engineActive = true;
        Mark(Setup);
        return true;
    }

    void LeaveEngine()
    {
        Mark(Tail);
        engineActive = false;
    }

    void Attempt()
    {
        ++totals->n[Attempts];
        if (phase == Commit)
            attemptedCommit = true;
        else
            ++totals->n[OutsideCommitAttempts];
    }

    void Success() { ++totals->n[Successes]; }

    bool StartPure(uint64_t& start)
    {
        ++totals->n[PureCalls];
        // The allowlisted leaf is very small. Time only a subset, and report
        // the gross bracket cost alongside the empty clock-pair calibration.
        static thread_local uint32_t sequence = 1;
        sequence = sequence * 1664525u + 1013904223u;
        return !(sequence >> 27) && Read(start);
    }

    void FinishPure(uint64_t start)
    {
        uint64_t end;
        if (Read(end) && end >= start)
        {
            ++pureTimed;
            pureNs += end - start;
        }
    }

private:
    bool Read(uint64_t& ns)
    {
        if (!clockOk)
            return false;
        ++totals->n[CpuReads];
        clockOk = BgAi::ThreadCpuNs(ns);
        return clockOk;
    }

    void Accrue()
    {
        uint64_t now;
        if (Read(now))
        {
            if (now < last)
            {
                clockOk = false;
                return;
            }
            slices[phase - Prepare] += now - last;
            last = now;
        }
    }

    Totals* totals = nullptr;
    Turn* previous = nullptr;
    std::array<uint64_t, Tail - Prepare + 1> slices;
    Metric phase = Prepare;
    bool clockOk = true, enteredEngine = false, engineActive = false, attemptedCommit = false;
    uint64_t cpuStart = 0, last = 0, wallStart = 0, pureTimed = 0, pureNs = 0;
};

class EngineScope
{
public:
    EngineScope()
    {
        if (current && current->EnterEngine())
            turn = current;
    }
    ~EngineScope() { if (turn) turn->LeaveEngine(); }
    EngineScope(EngineScope const&) = delete;
    EngineScope& operator=(EngineScope const&) = delete;
    void Mark(Metric phase) { if (turn) turn->Mark(phase); }

private:
    Turn* turn = nullptr;
};

class PureScope
{
public:
    PureScope()
    {
        if (current && current->StartPure(start))
            turn = current;
    }
    ~PureScope() { if (turn) turn->FinishPure(start); }
    PureScope(PureScope const&) = delete;
    PureScope& operator=(PureScope const&) = delete;

private:
    Turn* turn = nullptr;
    uint64_t start;
};
}

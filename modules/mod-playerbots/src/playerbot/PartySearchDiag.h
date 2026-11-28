#pragma once

#include "BgAiMeasure.h"

class Player;

// Temporary BG-only profiling. No sample data survives a search.
namespace ai::party_search_diag
{
enum Phase { Group, Nearby, NearbyScan, Classify, Heal, Tank, Contains, EngineContains, Talent, Predicate, Aura, Dispel, PhaseCount };

struct Timing
{
    uint64_t calls;
    uint64_t cpuNs;
};

struct Sample
{
    Timing timings[PhaseCount];
    bool cpuOk;
    bool grouped;
    uint64_t groupRefs, groupGuids, nearbyGuids, nearbyUsed, candidateGuids, classified;
    uint64_t playerChecks, petChecks, rpgChecks;
    uint64_t talentUnder10, auraHolders, dispelHolders;
};

inline std::atomic<bool> enabled{false};
inline thread_local Sample* current = nullptr;

class Scope
{
public:
    Scope(Player const& bot, char const* value);
    ~Scope();
    Scope(Scope const&) = delete;
    Scope& operator=(Scope const&) = delete;

private:
    Sample* const previous = current;
    Sample sample;
    char const* value = nullptr;
    uint32_t map, instance;
    uint64_t wallStart, cpuStart;
};

class Timer
{
public:
    explicit Timer(Phase phase) : sample(current), phase(phase)
    {
        if (sample)
        {
            ++sample->timings[phase].calls;
            if (sample->cpuOk)
                sample->cpuOk = BgAi::ThreadCpuNs(start);
        }
    }

    ~Timer() { Stop(); }
    Timer(Timer const&) = delete;
    Timer& operator=(Timer const&) = delete;

    void Stop()
    {
        if (!sample)
            return;
        uint64_t end;
        if (sample->cpuOk)
        {
            sample->cpuOk = BgAi::ThreadCpuNs(end);
            if (sample->cpuOk)
                sample->timings[phase].cpuNs += end - start;
        }
        sample = nullptr;
    }

private:
    Sample* sample;
    Phase phase;
    uint64_t start = 0;
};
}

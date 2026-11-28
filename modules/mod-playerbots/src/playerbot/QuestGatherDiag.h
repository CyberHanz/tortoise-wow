#pragma once

#include <cstdint>

// Process-wide counts for quest chest/goober gathering. Increments are
// relaxed atomics on the quest path only. Flush() is one world-thread
// check and writes one line per 60s, including an all-zero minute.
namespace QuestGatherDiag
{
    enum Reason : uint8_t
    {
        NoObject = 0,
        Empty,
        Impossible,
        Height,
        Range,
        Hostile,
        Bags,
        MasterLoot,
        Excluded,
        Duplicate,
        CantUse,
        ReasonCount
    };

    void CountChecked();
    void CountActive();
    void CountScanned();
    void CountFound();
    void CountAdded();
    void CountReject(Reason reason);
    void CountMoveFailed();
    void CountCollected();
    void Flush();
}

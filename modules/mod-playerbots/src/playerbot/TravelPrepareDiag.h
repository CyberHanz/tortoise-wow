#pragma once

#include <cstdint>

// TRAVEL_PREPARE_DIAG_20261122 (tmp/ANALYSE_TRAVEL_PREPARE_20261122.md F3).
// Pure text rules for "debug stuck" while a travel target is in PREPARE, so
// tests/TravelPrepareDiagTest.cpp builds this standalone.
//  - PREPARE has no deadline (statusTime 1): GetTimeLeft() is minus the time
//    since PREPARE began, not an exceeded deadline.
//  - A request action sets PREPARE but keeps the destination and conditions
//    of the previous trip; they are not the search result.
//  - The async destination search is running, ready (not yet consumed by
//    ChooseTravelTargetAction) or absent (consumed, or never started).
namespace ai::travel_prepare_diag
{
    enum class SearchState : std::uint8_t
    {
        None,    // future not valid: consumed by "choose travel target" or never started
        Running, // future valid, result not ready yet
        Ready    // future valid, result ready, not yet consumed
    };

    inline SearchState ClassifySearch(bool futureValid, bool futureReady)
    {
        if (!futureValid)
            return SearchState::None;
        return futureReady ? SearchState::Ready : SearchState::Running;
    }

    inline char const* SearchStateText(SearchState state)
    {
        switch (state)
        {
            case SearchState::Running: return "running (async)";
            case SearchState::Ready: return "ready, not yet consumed";
            default: return "none (consumed or not started)";
        }
    }

    // Seconds since PREPARE began, from GetTimeLeft() (ms, <= 0 in PREPARE).
    inline std::uint32_t PrepareElapsedSec(std::int32_t timeLeftMs)
    {
        return timeLeftMs < 0 ? std::uint32_t(-(std::int64_t)timeLeftMs / 1000) : 0u;
    }

    // In PREPARE the stored destination is the one of the previous trip.
    inline char const* DestinationLabel(bool prepare, bool emptyTarget)
    {
        return prepare && !emptyTarget ? "Previous destination (previous trip, not the search result): " : "Destination: ";
    }
}

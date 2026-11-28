#pragma once

#include <cstdint>
#include <ctime>

// Duel watchdog: the decision only, no game types, so it can be tested alone.
//
// Nothing in the core's duel code times a duel out. A request (DuelInfo exists,
// startTime is 0) and a started duel both live until someone wins, forfeits,
// cancels, logs out, leaves the map, or stays 10 seconds out of range of the
// flag. A bot that waits near the flag for an opponent who never accepts, or
// stands in a started duel nobody fights, therefore keeps that duel for as
// long as both stay there.
//
// The watchdog bounds both. It only says when a duel has lasted too long; the
// caller ends it through the client's own cancel/forfeit path
// (PlayerbotAI::CancelDuel), so the core does all the cleanup.

namespace ai
{
    // Seconds a duel has been running. 0 for a duel that has not started
    // (startTime == 0) and for a start time that is not in the past.
    inline std::uint32_t DuelRunningSeconds(std::time_t startTime, std::time_t now)
    {
        if (startTime == 0 || now <= startTime)
            return 0;

        return static_cast<std::uint32_t>(now - startTime);
    }

    enum class DuelWatchVerdict : std::uint8_t
    {
        KEEP,
        CANCEL_UNSTARTED,   // requested, still not started after the timeout
        CANCEL_OVERDUE      // started, running longer than the maximum
    };

    // watchedId / watchedSince are the bot's own record of the duel it is in:
    // which one (the flag's guid; every request spawns a new flag) and when
    // the bot first saw it. The core keeps no request time, so the age of a
    // request can only be measured from here. The caller zeroes both when the
    // bot has no duel.
    //
    // startTime and countingDown come from the core's DuelInfo: startTime is 0
    // until the duel starts, countingDown is true between accept and start.
    // A timeout or maximum of 0 switches that check off.
    inline DuelWatchVerdict EvaluateDuelWatch(std::uint64_t& watchedId, std::time_t& watchedSince,
        std::uint64_t duelId, std::time_t startTime, bool countingDown, std::time_t now,
        std::uint32_t unstartedTimeout, std::uint32_t maxDuration)
    {
        if (watchedId != duelId || watchedSince == 0)
        {
            watchedId = duelId;
            watchedSince = now;
        }

        if (startTime != 0)
        {
            if (maxDuration && DuelRunningSeconds(startTime, now) > maxDuration)
                return DuelWatchVerdict::CANCEL_OVERDUE;

            return DuelWatchVerdict::KEEP;
        }

        // Accepted: the core starts it within seconds.
        if (countingDown)
            return DuelWatchVerdict::KEEP;

        if (unstartedTimeout && now > watchedSince && static_cast<std::uint64_t>(now - watchedSince) > unstartedTimeout)
            return DuelWatchVerdict::CANCEL_UNSTARTED;

        return DuelWatchVerdict::KEEP;
    }
}

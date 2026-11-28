#include "../../modules/mod-playerbots/src/playerbot/DuelWatchdog.h"

#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using ai::DuelWatchVerdict;

namespace
{
    struct Bot
    {
        std::uint64_t id = 0;
        std::time_t since = 0;

        DuelWatchVerdict See(std::uint64_t duelId, std::time_t startTime, bool countingDown, std::time_t now,
            std::uint32_t unstartedTimeout = 60, std::uint32_t maxDuration = 300)
        {
            return ai::EvaluateDuelWatch(id, since, duelId, startTime, countingDown, now, unstartedTimeout, maxDuration);
        }
    };
}

int main()
{
    const std::time_t t0 = 1790000000;

    // Running time: the direction the old checks had reversed.
    CHECK(ai::DuelRunningSeconds(0, t0) == 0);              // only requested
    CHECK(ai::DuelRunningSeconds(t0, t0) == 0);
    CHECK(ai::DuelRunningSeconds(t0 - 901, t0) == 901);     // started 901 s ago
    CHECK(ai::DuelRunningSeconds(t0 + 50, t0) == 0);        // start in the future: never "running long"

    // A request nobody accepts: kept up to the timeout, cancelled after it.
    {
        Bot bot;
        CHECK(bot.See(11, 0, false, t0) == DuelWatchVerdict::KEEP);
        CHECK(bot.id == 11 && bot.since == t0);
        CHECK(bot.See(11, 0, false, t0 + 30) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(11, 0, false, t0 + 60) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(11, 0, false, t0 + 61) == DuelWatchVerdict::CANCEL_UNSTARTED);
        CHECK(bot.since == t0);     // seeing it again does not restart the clock
    }

    // Accepted just before the timeout: the countdown is left alone, and the
    // started duel is then measured from its own start time.
    {
        Bot bot;
        CHECK(bot.See(12, 0, false, t0) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(12, 0, true, t0 + 59) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(12, 0, true, t0 + 61) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(12, t0 + 62, false, t0 + 62) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(12, t0 + 62, false, t0 + 362) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(12, t0 + 62, false, t0 + 363) == DuelWatchVerdict::CANCEL_OVERDUE);
    }

    // A started duel the bot only notices late (its AI was not updating) is
    // still judged by the core's start time, not by when the bot first looked.
    {
        Bot bot;
        CHECK(bot.See(13, t0 - 3600, false, t0) == DuelWatchVerdict::CANCEL_OVERDUE);
    }

    // A new duel right after the old one, same opponent or not: a new flag is
    // a new duel, the request clock starts again.
    {
        Bot bot;
        CHECK(bot.See(21, 0, false, t0) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(22, 0, false, t0 + 500) == DuelWatchVerdict::KEEP);
        CHECK(bot.id == 22 && bot.since == t0 + 500);
        CHECK(bot.See(22, 0, false, t0 + 560) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(22, 0, false, t0 + 561) == DuelWatchVerdict::CANCEL_UNSTARTED);
    }

    // The caller zeroes the record when the bot has no duel; the next duel
    // starts clean even if its flag guid were reused.
    {
        Bot bot;
        CHECK(bot.See(31, 0, false, t0) == DuelWatchVerdict::KEEP);
        bot.id = 0;
        bot.since = 0;
        CHECK(bot.See(31, 0, false, t0 + 1000) == DuelWatchVerdict::KEEP);
        CHECK(bot.since == t0 + 1000);
    }

    // 0 switches a check off; the other one keeps working.
    {
        Bot bot;
        CHECK(bot.See(41, 0, false, t0, 0, 300) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(41, 0, false, t0 + 86400, 0, 300) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(41, t0, false, t0 + 86400, 0, 300) == DuelWatchVerdict::CANCEL_OVERDUE);

        Bot other;
        CHECK(other.See(42, t0, false, t0 + 86400, 60, 0) == DuelWatchVerdict::KEEP);
        CHECK(other.See(43, 0, false, t0 + 86400, 60, 0) == DuelWatchVerdict::KEEP);
        CHECK(other.See(43, 0, false, t0 + 86461, 60, 0) == DuelWatchVerdict::CANCEL_UNSTARTED);
    }

    // A clock that steps backwards never produces a cancel.
    {
        Bot bot;
        CHECK(bot.See(51, 0, false, t0) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(51, 0, false, t0 - 5000) == DuelWatchVerdict::KEEP);
        CHECK(bot.See(51, t0, false, t0 - 5000) == DuelWatchVerdict::KEEP);
    }

    std::cout << "DuelWatchdogTest passed\n";
    return 0;
}

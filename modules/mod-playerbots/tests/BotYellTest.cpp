// NO_BOT_YELL_20261018 standalone test for BotYell.h.
// g++ -std=c++17 -I src modules/mod-playerbots/tests/BotYellTest.cpp -o /tmp/BotYellTest
#include "playerbot/BotYell.h"
#include <cstdio>

using namespace ai::bot_yell;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    // Decide
    CHECK(Decide(MODE_DROP, Origin::AUTONOMOUS) == Outcome::DROP);
    CHECK(Decide(MODE_DROP, Origin::REPLY) == Outcome::SAY);
    CHECK(Decide(MODE_DROP, Origin::ORDERED) == Outcome::YELL);
    CHECK(Decide(MODE_SAY, Origin::AUTONOMOUS) == Outcome::SAY);
    CHECK(Decide(MODE_SAY, Origin::REPLY) == Outcome::SAY);
    CHECK(Decide(MODE_SAY, Origin::ORDERED) == Outcome::YELL);
    CHECK(Decide(MODE_ALLOW, Origin::AUTONOMOUS) == Outcome::YELL);
    CHECK(Decide(MODE_ALLOW, Origin::REPLY) == Outcome::YELL);
    CHECK(Decide(MODE_ALLOW, Origin::ORDERED) == Outcome::YELL);
    CHECK(Decide(7, Origin::AUTONOMOUS) == Outcome::DROP); // unknown mode: strict
    CHECK(PolicyActive(0) && PolicyActive(1) && !PolicyActive(2));

    ReplyLimiter L;
    auto acc = [&](uint32_t mode, bool self, bool fromBot, uint64_t bot, time_t now, bool mentioned,
                   uint32_t cd = 60, uint32_t gmax = 3, uint32_t win = 10)
    {
        return AcceptIncomingYell(mode, self, fromBot, bot, now, cd, gmax, win, mentioned, L) == IncomingYell::PROCESS;
    };

    // bot-originated yells are always ignored, never consume the cap
    for (uint64_t b = 1; b <= 500; ++b)
        CHECK(!acc(0, false, true, b, 1000, false));
    CHECK(!acc(1, false, true, 1, 1000, true));
    // legacy mode: everything processed, limiter untouched
    CHECK(acc(2, false, true, 1, 1000, false));
    CHECK(acc(2, false, false, 1, 1000, false));
    // self always processed (context only)
    CHECK(acc(0, true, true, 1, 1000, false));

    // real player yell: 300 bots in range, only 3 accepted in the window
    int accepted = 0;
    for (uint64_t b = 1; b <= 300; ++b)
        accepted += acc(0, false, false, b, 1000, false);
    CHECK(accepted == 3);
    // mentioned bot bypasses global cap
    CHECK(acc(0, false, false, 400, 1001, true));
    // but not its own cooldown
    CHECK(!acc(0, false, false, 400, 1002, true));
    // new window: next bots may react; bot 1 still in cooldown
    CHECK(!acc(0, false, false, 1, 1010, false));
    accepted = 0;
    for (uint64_t b = 1; b <= 300; ++b)
        accepted += acc(0, false, false, b, 1010, false);
    CHECK(accepted == 3);
    // cooldown expiry for bot 1 (accepted at 1000)
    CHECK(acc(0, false, false, 1, 1060, false));
    // gmax 0: never react, even if mentioned
    L.Reset();
    CHECK(!acc(0, false, false, 1, 5000, true, 60, 0, 10));
    // cooldown 0: same bot may react again in a new window
    L.Reset();
    CHECK(acc(0, false, false, 1, 6000, false, 0, 1, 10));
    CHECK(!acc(0, false, false, 1, 6001, false, 0, 1, 10)); // global cap 1
    CHECK(acc(0, false, false, 1, 6010, false, 0, 1, 10));
    // window 0: cap per second-less window resets every call -> only cooldown limits
    L.Reset();
    CHECK(acc(0, false, false, 1, 7000, false, 60, 1, 0));
    CHECK(acc(0, false, false, 2, 7000, false, 60, 1, 0));
    CHECK(!acc(0, false, false, 1, 7001, false, 60, 1, 0));
    // clock going backwards resets the window, does not wedge
    L.Reset();
    CHECK(acc(0, false, false, 1, 9000, false, 0, 1, 10));
    CHECK(acc(0, false, false, 2, 8000, false, 0, 1, 10));
    // prune path: >4096 bots
    L.Reset();
    for (uint64_t b = 1; b <= 5000; ++b)
        acc(0, false, false, b, 10000 + time_t(b), true, 1, 3, 10);
    CHECK(acc(0, false, false, 1, 20000, false, 1, 3, 10));

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

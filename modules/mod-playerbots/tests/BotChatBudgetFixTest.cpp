// BOT_CHAT_BUDGET_FIX_20261019 standalone test for BotChatBudget.h.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/BotChatBudgetFixTest.cpp -o /tmp/BotChatBudgetFixTest -lpthread
#include "playerbot/BotChatBudget.h"
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

using namespace ai::bot_chat;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    // bot recognition: same addresses as PlayerbotAI::IsRealPlayer()
    CHECK(IsBotSessionAddress("<BOT>"));
    CHECK(IsBotSessionAddress("disconnected/bot"));
    CHECK(!IsBotSessionAddress("10.13.130.178"));
    CHECK(!IsBotSessionAddress(""));

    // reservation: background max 2, real players may use all 4
    {
        Budget b;
        CHECK(b.TryAcquire(1, false));
        CHECK(b.TryAcquire(2, false));
        CHECK(!b.TryAcquire(3, false));            // background share full
        CHECK(b.TryAcquire(4, true));
        CHECK(b.TryAcquire(5, true));               // 4 total
        CHECK(!b.TryAcquire(6, true));
        CHECK(b.InFlight() == 4 && b.BackgroundInFlight() == 2);
        b.Release(1);
        CHECK(b.BackgroundInFlight() == 1);
        CHECK(b.TryAcquire(3, true));               // freed slot goes to a real player
        CHECK(!b.TryAcquire(7, false));             // total full
        b.Release(4);
        CHECK(b.TryAcquire(7, false));
        CHECK(b.BackgroundInFlight() == 2);
        b.Release(999);                             // unknown key: no effect
        CHECK(b.InFlight() == 4);
        CHECK(b.Holds(7) && !b.Holds(1));
        b.Release(7); b.Release(7);                 // double release harmless
        CHECK(b.BackgroundInFlight() == 1 && b.InFlight() == 3);
        // four real players while two bots chat: real players keep 2 slots
        Budget c;
        CHECK(c.TryAcquire(10, false) && c.TryAcquire(11, false));
        CHECK(c.TryAcquire(20, true) && c.TryAcquire(21, true));
    }

    // defer of a real-player line, bounded
    {
        Budget b;
        CHECK(b.AllowDefer(42, 1000));
        CHECK(b.AllowDefer(42, 1029));
        CHECK(!b.AllowDefer(42, 1030));
        b.ClearDefer(42);
        CHECK(b.AllowDefer(42, 2000));
    }

    // claim / commit / cancel, window not consumed by a cancelled claim
    {
        Budget b;
        CHECK(!b.TryClaimGroup(0, 1, 2, 1000, false));         // no group
        CHECK(b.TryClaimGroup(7, 1, 2, 1000, false));
        CHECK(!b.TryClaimGroup(7, 3, 2, 1000, false));         // another bot holds claim
        CHECK(b.HasGroupClaim(7, 1, 1000));
        CHECK(!b.HasGroupClaim(7, 3, 1000));
        b.CancelGroupClaim(7, 1);
        CHECK(!b.HasGroupClaim(7, 1, 1000));
        CHECK(b.TryClaimGroup(7, 3, 2, 1001, false));          // window untouched
        CHECK(!b.CommitGroup(7, 1, 1001));                     // not the claimer
        CHECK(b.CommitGroup(7, 3, 1001));
        CHECK(!b.HasGroupClaim(7, 3, 1001));
        CHECK(!b.TryClaimGroup(7, 2, 3, 1045, false));         // party window 45s
        CHECK(b.TryClaimGroup(7, 2, 3, 1046, false));
        // claim expiry
        CHECK(!b.HasGroupClaim(7, 2, 1046 + 30));
        CHECK(!b.CommitGroup(7, 2, 1046 + 30));
        CHECK(b.TryClaimGroup(7, 4, 3, 1046 + 30, false));     // stale claim no longer blocks
        // dungeon window 30s
        CHECK(b.TryClaimGroup(8, 1, 2, 5000, true) && b.CommitGroup(8, 1, 5000));
        CHECK(!b.TryClaimGroup(8, 2, 1, 5029, true));
        CHECK(b.TryClaimGroup(8, 2, 1, 5030, true));
    }

    // conversation: 6 lines then 120 s cooldown, max 4 participants
    {
        Budget b;
        time_t t = 10000;
        uint64_t speakers[] = {1, 2, 1, 2, 1, 2};
        for (int i = 0; i < 6; ++i)
        {
            uint64_t bot = speakers[i], sender = speakers[i] == 1 ? 2 : 1;
            CHECK(b.TryClaimGroup(9, bot, sender, t, true));
            CHECK(b.CommitGroup(9, bot, t));
            t += 30;
        }
        // 6 lines used: cooldown until (t-30)+120
        time_t lastCommit = t - 30;
        CHECK(!b.TryClaimGroup(9, 1, 2, t, true));
        CHECK(!b.TryClaimGroup(9, 1, 2, lastCommit + 119, true));
        CHECK(b.TryClaimGroup(9, 1, 2, lastCommit + 120, true)); // new conversation
        b.CancelGroupClaim(9, 1);

        Budget p;
        t = 20000;
        CHECK(p.TryClaimGroup(5, 1, 2, t, false) && p.CommitGroup(5, 1, t));   // {1,2}
        t += 45;
        CHECK(p.TryClaimGroup(5, 3, 1, t, false) && p.CommitGroup(5, 3, t));   // {1,2,3}
        t += 45;
        CHECK(p.TryClaimGroup(5, 4, 3, t, false) && p.CommitGroup(5, 4, t));   // {1,2,3,4}
        t += 45;
        CHECK(!p.TryClaimGroup(5, 6, 4, t, false));                            // 5th bot
        CHECK(!p.TryClaimGroup(5, 1, 6, t, false));                            // 5th sender
        CHECK(p.TryClaimGroup(5, 2, 4, t, false));                             // existing members ok
        p.CancelGroupClaim(5, 2);
        // idle 180s resets the conversation
        t += 180;
        CHECK(p.TryClaimGroup(5, 6, 7, t, false));
    }

    // a bot-to-bot chain can never exceed 6 LLM lines per 120 s+ in one group
    {
        Budget b;
        int lines = 0;
        for (time_t t = 0; t < 600; ++t)
        {
            uint64_t bot = 1 + (t % 4), sender = 1 + ((t + 1) % 4);
            if (b.TryClaimGroup(11, bot, sender, t, true) && b.CommitGroup(11, bot, t))
                ++lines;
        }
        // per cycle: 6 lines in 150 s (5 x 30 s windows) + 120 s cooldown = 270 s
        CHECK(lines <= 6 * 3);
        std::printf("chain lines in 600 s: %d\n", lines);
    }

    // old one-step API still behaves
    {
        Budget b;
        CHECK(b.TryAdmitGroup(7, 1, 1000, false));
        CHECK(!b.TryAdmitGroup(7, 2, 1044, false));
        CHECK(b.TryAdmitGroup(7, 2, 1045, false));
    }

    // threads: invariants hold under contention
    {
        Budget& b = Budget::Instance();
        b.Reset();
        std::atomic<int> maxAll{0}, maxBg{0}, bad{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 12; ++t)
            threads.emplace_back([t, &b, &maxAll, &maxBg, &bad]
            {
                for (int i = 0; i < 20000; ++i)
                {
                    uint64_t key = uint64_t(t) * 1000000 + i;
                    bool prio = (i % 3) == 0;
                    if (b.TryAcquire(key, prio))
                    {
                        int all = int(b.InFlight()), bg = int(b.BackgroundInFlight());
                        if (all > 4 || bg > 2) ++bad;
                        int m = maxAll; while (all > m && !maxAll.compare_exchange_weak(m, all)) {}
                        m = maxBg; while (bg > m && !maxBg.compare_exchange_weak(m, bg)) {}
                        b.Release(key);
                    }
                    uint32_t g = uint32_t(i % 50) + 1;
                    if (b.TryClaimGroup(g, key, key + 1, i / 20, (i & 1) != 0))
                    {
                        if (i & 2) b.CommitGroup(g, key, i / 20); else b.CancelGroupClaim(g, key);
                    }
                    b.AllowDefer(key % 700, i / 20);
                }
            });
        for (auto& th : threads) th.join();
        CHECK(bad == 0);
        CHECK(b.InFlight() == 0 && b.BackgroundInFlight() == 0);
        std::printf("threads: max inflight %d, max background %d\n", int(maxAll), int(maxBg));
    }

    std::printf("BotChatBudgetFix %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

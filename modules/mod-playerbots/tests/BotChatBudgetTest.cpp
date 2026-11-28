// BOT_CHAT_BUDGET_20261019 standalone test for BotChatBudget.h.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/BotChatBudgetTest.cpp -o /tmp/BotChatBudgetTest
#include "playerbot/BotChatBudget.h"
#include <cstdio>

using namespace ai::bot_chat;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static Facts Bot(Channel channel, bool combat, bool dungeon, bool grouped)
{
    Facts facts;
    facts.senderIsBot = true;
    facts.inCombat = combat;
    facts.inDungeon = dungeon;
    facts.sameGroup = grouped;
    facts.channel = channel;
    return facts;
}

int main()
{
    Facts playerSay;
    playerSay.channel = Channel::Say;
    CHECK(Decide(playerSay) == Verdict::Reply);

    Facts playerWhisper;
    playerWhisper.directed = true;
    playerWhisper.channel = Channel::Whisper;
    playerWhisper.inCombat = true;
    CHECK(Decide(playerWhisper) == Verdict::Reply);

    Facts playerPartyCombat;
    playerPartyCombat.channel = Channel::Party;
    playerPartyCombat.inCombat = true;
    playerPartyCombat.inDungeon = true;
    CHECK(Decide(playerPartyCombat) == Verdict::Reply);

    CHECK(Decide(Bot(Channel::Say, false, false, false)) == Verdict::Ignore);
    CHECK(Decide(Bot(Channel::Guild, false, false, false)) == Verdict::Ignore);
    CHECK(Decide(Bot(Channel::Public, false, false, true)) == Verdict::Ignore);

    CHECK(Decide(Bot(Channel::Party, false, false, true)) == Verdict::Reply);
    CHECK(Decide(Bot(Channel::Party, false, true, true)) == Verdict::Reply);
    CHECK(Decide(Bot(Channel::Say, false, true, true)) == Verdict::Reply);

    CHECK(Decide(Bot(Channel::Party, true, false, true)) == Verdict::ContextOnly);
    CHECK(Decide(Bot(Channel::Say, true, true, true)) == Verdict::ContextOnly);
    CHECK(Decide(Bot(Channel::Say, true, false, false)) == Verdict::Ignore);

    Budget budget;
    CHECK(budget.TryAcquire(1));
    CHECK(budget.TryAcquire(2));
    CHECK(budget.TryAcquire(3));
    CHECK(budget.TryAcquire(4));
    CHECK(!budget.TryAcquire(5));
    CHECK(!budget.TryAcquire(1));
    CHECK(budget.InFlight() == 4);
    budget.Release(1);
    CHECK(budget.TryAcquire(5));
    CHECK(budget.InFlight() == 4);

    Budget crowd;
    for (uint64_t bot = 1; bot <= 4; ++bot)
        CHECK(crowd.TryAdmitCrowd(42, bot, 1000));
    CHECK(!crowd.TryAdmitCrowd(42, 5, 1000));
    CHECK(crowd.TryAdmitCrowd(42, 1, 1000));
    CHECK(crowd.TryAdmitCrowd(99, 5, 1000));

    Budget group;
    CHECK(!group.TryAdmitGroup(0, 1, 1000, false));
    CHECK(group.TryAdmitGroup(7, 1, 1000, false));
    CHECK(!group.TryAdmitGroup(7, 2, 1000 + 44, false));
    CHECK(group.TryAdmitGroup(7, 2, 1000 + 45, false));
    CHECK(group.TryAdmitGroup(8, 3, 2000, true));
    CHECK(!group.TryAdmitGroup(8, 4, 2000 + 29, true));
    CHECK(group.TryAdmitGroup(8, 4, 2000 + 30, true));

    std::printf("BotChatBudget %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

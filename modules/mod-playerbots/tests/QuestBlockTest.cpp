#include "playerbot/QuestBlock.h"

#include <cstdint>
#include <iostream>

// QUEST_BLOCK_20261018: standalone test of the quest refusal rules that
// AcceptAllQuestsAction::ProcessQuest, QuestRelationTravelDestination
// (IsPossible / IsActive, quest giver only) and RpgStartQuestTrigger share.
// No core needed. From modules/mod-playerbots:
//   g++ -std=c++17 -Wall -Wextra -I src tests/QuestBlockTest.cpp -o /tmp/QuestBlockTest && /tmp/QuestBlockTest
// Exit code 0 and "QuestBlockTest: all N checks passed" on success.

namespace
{
    int failures = 0;
    int checks = 0;

    void Check(bool condition, const char* what, std::uint32_t questId, std::uint32_t level)
    {
        ++checks;
        if (!condition)
        {
            ++failures;
            std::cout << "FAIL: " << what << " quest=" << questId << " level=" << level << "\n";
        }
    }

    struct FakeBot
    {
        std::uint32_t level;
        std::uint32_t GetLevel() const { return level; }
    };
}

int main()
{
    using namespace ai::quest_block;

    // Starting zone breadcrumbs: refused below level 5 ("GetLevel() < 5"), allowed from 5.
    const std::uint32_t breadcrumbs[] = { 2158, 1656, 2159, 8, 2160, 2161 };
    for (std::uint32_t quest : breadcrumbs)
    {
        Check(IsStartingZoneBreadcrumb(quest), "listed as breadcrumb", quest, 0);
        Check(IsQuestBlocked(quest, 1), "breadcrumb blocked at level 1", quest, 1);
        Check(IsQuestBlocked(quest, 4), "breadcrumb blocked at level 4", quest, 4);
        Check(!IsQuestBlocked(quest, 5), "breadcrumb allowed at level 5", quest, 5);
        Check(!IsQuestBlocked(quest, 60), "breadcrumb allowed at level 60", quest, 60);
    }

    // Always refused, whatever the level.
    const std::uint32_t always[] = { 3861, 50000, 50003 };
    for (std::uint32_t quest : always)
        for (std::uint32_t level : { 1u, 4u, 5u, 60u })
            Check(IsQuestBlocked(quest, level), "always blocked", quest, level);

    // Normal local quests stay available (Shadowglen: 456 Ilthalaine, 458 Melithar;
    // 457 the follow-up; 364 Deathknell; 0 = no quest).
    const std::uint32_t normal[] = { 456, 457, 458, 364, 783, 0 };
    for (std::uint32_t quest : normal)
        for (std::uint32_t level : { 1u, 4u, 5u, 60u })
            Check(!IsQuestBlocked(quest, level), "normal quest not blocked", quest, level);

    // Neighbouring ids are not caught by accident.
    for (std::uint32_t quest : { 7u, 9u, 1655u, 1657u, 2157u, 2162u, 3860u, 3862u, 49999u, 50001u, 50002u, 50004u })
        Check(!IsQuestBlocked(quest, 1), "neighbour id not blocked", quest, 1);

    // The Player wrapper uses the bot's own level; no bot means not blocked.
    FakeBot level1{ 1 }, level4{ 4 }, level5{ 5 };
    Check(IsQuestBlockedForBot(&level1, 2159), "wrapper level 1 blocks 2159", 2159, 1);
    Check(IsQuestBlockedForBot(&level4, 8), "wrapper level 4 blocks 8", 8, 4);
    Check(!IsQuestBlockedForBot(&level5, 2159), "wrapper level 5 allows 2159", 2159, 5);
    Check(IsQuestBlockedForBot(&level5, 3861), "wrapper level 5 blocks 3861", 3861, 5);
    Check(!IsQuestBlockedForBot(&level1, 456), "wrapper level 1 allows 456", 456, 1);
    Check(!IsQuestBlockedForBot(&level1, 458), "wrapper level 1 allows 458", 458, 1);
    Check(!IsQuestBlockedForBot(static_cast<FakeBot const*>(nullptr), 2159), "wrapper null bot", 2159, 0);

    if (failures)
    {
        std::cout << "QuestBlockTest: " << failures << " of " << checks << " checks failed\n";
        return 1;
    }

    std::cout << "QuestBlockTest: all " << checks << " checks passed\n";
    return 0;
}

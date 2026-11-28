#pragma once

#include <cstdint>

// MINE_ROUTE_M5_20261025
// Pure rules for the way back to quest takers (organic TESTBOTs only).
// QUEST_CYCLE_20261022 kept a bot on "a started objective that can still be
// worked" instead of handing in. The check counted every destination of an
// objective with some credit, also objectives already done and destinations
// the bot can never use (level, route). A bot with a finished quest (e.g.
// 41169) then never got the turn-in search. Here, for organic bots:
//   - an objective that is already complete is not "open";
//   - a destination only counts when IsPossible for the bot;
//   - a quest that is long overdue (bot level >= quest level + 4) is handed
//     in first even with a started objective elsewhere.
// Other bots keep the old rule exactly.

namespace ai
{
namespace quest_return
{
    constexpr std::uint32_t kStaleTurnInLevels = 4;

    inline bool StaleTurnIn(std::uint32_t botLevel, std::uint32_t questLevel)
    {
        return botLevel >= questLevel + kStaleTurnInLevels;
    }

    // STALE_TURNIN_LEVEL_N4_20261025: +4 levels is a long time at low level
    // (41169, quest level 5: only from level 9; live 108 organic holders at
    // levels 4-11, 85 of them below 9). Below quest level 10 a hand-in counts
    // as overdue from +2 already; from quest level 10 the M5 rule (+4) stays.
    // Only the priority changes: the taker still has to pass every check of
    // the normal search (IsPossible, IsActive, zone level, enemy zone,
    // suppression and back-off).
    constexpr std::uint32_t kLowQuestLevel = 10;
    constexpr std::uint32_t kLowStaleTurnInLevels = 2;

    inline bool OverdueTurnIn(std::uint32_t botLevel, std::uint32_t questLevel)
    {
        // Quest level -1/0 (scales with the player, -1 arrives here as a huge
        // uint32 and wrapped "+4" to 3) is never overdue.
        if (questLevel == 0 || questLevel > 255)
            return false;
        if (questLevel < kLowQuestLevel && botLevel >= questLevel + kLowStaleTurnInLevels)
            return true;
        return StaleTurnIn(botLevel, questLevel);
    }

    // Objective with credit: does it still count as open work?
    inline bool ObjectiveCountsAsOpen(bool organic, bool objectiveDone, bool destinationPossible)
    {
        if (!organic)
            return true;            // old rule: any credit, any destination
        return !objectiveDone && destinationPossible;
    }

    inline bool ObjectiveDone(std::uint32_t itemHave, std::uint32_t itemNeed, std::uint32_t killHave, std::uint32_t killNeed)
    {
        return itemHave >= itemNeed && killHave >= killNeed;
    }

    // QUEST_CYCLE_20261022 rule plus the organic stale hand-in.
    inline bool KeepOwnTurnIn(bool organic, bool ownTurnIn, bool startedObjective, bool logFull, bool staleTurnIn)
    {
        if (!ownTurnIn)
            return false;
        if (!startedObjective || logFull)
            return true;
        return organic && staleTurnIn;
    }
}
}

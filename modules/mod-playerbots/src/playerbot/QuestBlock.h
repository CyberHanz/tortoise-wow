#pragma once

#include <cstdint>

// QUEST_BLOCK_20261018: the quests bots refuse to pick up on their own.
//
// The rules used to live only in AcceptAllQuestsAction::ProcessQuest
// (AcceptQuestAction.cpp). Quest travel and the rpg "start quest" trigger did
// not know them, so a level 1 bot walked to Porthannius for "Dolanaar
// Delivery" (2159), could not accept it, and picked the same giver again
// (bot_events.csv 2026-10-18: 988 trips, 2 accepts, both at level 5).
// One place now, used by:
//   - AcceptAllQuestsAction::ProcessQuest (the accept itself, unchanged rules)
//   - QuestRelationTravelDestination::IsPossible / IsActive (quest giver only;
//     turning a quest in is never blocked)
//   - RpgStartQuestTrigger::IsActive (a giver whose only takeable quests are
//     blocked is no "start quest" target)
// Explicit accepts (AcceptQuestAction: a player's "accept" command or quest
// share) are not affected, as before.
//
// Value-only: no Player, Quest or database access, so it can be unit tested
// on its own (tests/QuestBlockTest.cpp).
namespace ai::quest_block
{
    // Breadcrumbs that lead out of the starting zone are refused below this
    // level ("bot->GetLevel() < 5" in the old code).
    constexpr std::uint32_t BREADCRUMB_MIN_LEVEL = 5;

    // Breadcrumb quests that lead bots out of the starting zone into dangerous territory.
    inline bool IsStartingZoneBreadcrumb(std::uint32_t questId)
    {
        switch (questId)
        {
            case 2158: // Rest and Relaxation    (Human      -> Goldshire inn)
            case 1656: // A Task Unfinished      (Tauren     -> Mulgore)
            case 2159: // Dolanaar Delivery      (NElf       -> Dolanaar inn)
            case 8:    // A Rogue's Deal         (Undead     -> Deathknell)
            case 2160: // Supplies to Tannok     (Dwarf/Gnome -> Dun Morogh)
            case 2161: // A Peon's Burden        (Orc        -> Durotar)
                return true;
            default:
                return false;
        }
    }

    // Refused at every level.
    inline bool IsAlwaysBlocked(std::uint32_t questId)
    {
        switch (questId)
        {
            case 3861:  // CLUCK! - a novelty quest bots can't meaningfully complete
            case 50000: // Professor Malkovich (Tortoise-wow rogue-only, excessive walking, poor reward)
            case 50003: // Professor Papucho   (Tortoise-wow rogue-only, excessive walking, poor reward)
                return true;
            default:
                return false;
        }
    }

    // Does a bot of this level refuse to pick this quest up on its own?
    inline bool IsQuestBlocked(std::uint32_t questId, std::uint32_t botLevel)
    {
        if (IsStartingZoneBreadcrumb(questId) && botLevel < BREADCRUMB_MIN_LEVEL)
            return true;

        return IsAlwaysBlocked(questId);
    }

    // Thin wrapper for the callers: the level is the bot's own (GetLevel()),
    // as in the old AcceptAllQuestsAction::ProcessQuest.
    template <class PlayerT>
    inline bool IsQuestBlockedForBot(PlayerT const* bot, std::uint32_t questId)
    {
        return bot && IsQuestBlocked(questId, bot->GetLevel());
    }
}

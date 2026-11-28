#pragma once
#include <cstdint>

namespace ai
{
    namespace resurrection_sickness
    {
        // Alive, not a ghost, and the aura is actually present. A ghost and a
        // corpse reclaim never carry this block. Levels 1-10 have no aura, so
        // the block ends by itself when the holder expires.
        inline bool ActivityBlocked(bool alive, bool ghost, bool auraPresent)
        {
            return alive && !ghost && auraPresent;
        }

        // A sick bot does not join a group or quest pull. Combat starts only
        // when an enemy is actually targeting this bot. Without the aura the
        // ordinary attacker list is unchanged.
        inline bool CombatStartAllowed(bool activityBlocked, bool targetedByEnemy, bool hasAttackers)
        {
            if (activityBlocked)
                return targetedByEnemy;
            return hasAttackers;
        }

        // Offensive and quest targets stay refused. The unit hitting this bot
        // remains a valid defensive target.
        inline bool DefensiveTargetAllowed(bool activityBlocked, bool targetAttacksBot)
        {
            return !activityBlocked || targetAttacksBot;
        }

        // Retreat uses the existing flee action and only outranks combat while
        // this bot is the one being attacked. Panic and outnumbered are untouched.
        inline bool RetreatHasPriority(bool activityBlocked, bool targetedByEnemy)
        {
            return activityBlocked && targetedByEnemy;
        }

        // SICKNESS_GRAVEYARD_HOLD_20261121: a sick bot stays put. An enemy that
        // is already hitting it may still flee or fight; that movement is the
        // defensive path and is not cleared.
        inline bool VoluntaryMoveSuppressed(bool activityBlocked, bool inCombat, bool targetedByEnemy)
        {
            return activityBlocked && !inCombat && !targetedByEnemy;
        }

        // Bits match TravelDestinationPurpose. Quest, grind, boss, gather and
        // explore are the dangerous purposes. The graveyard hold refuses every
        // travel purpose, including trainer, vendor and generic RPG.
        constexpr bool TravelPurposeBlocked(std::uint32_t purpose)
        {
            constexpr std::uint32_t quest =
                (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5);
            constexpr std::uint32_t grind = 1u << 12;
            constexpr std::uint32_t boss = 1u << 13;
            constexpr std::uint32_t gather = (1u << 14) | (1u << 15) | (1u << 16) | (1u << 17);
            constexpr std::uint32_t explore = 1u << 18;
            return (purpose & (quest | grind | boss | gather | explore)) != 0;
        }
    }
}

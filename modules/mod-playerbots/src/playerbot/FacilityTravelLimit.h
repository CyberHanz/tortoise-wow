#ifndef MANGOS_FACILITY_TRAVEL_LIMIT_H
#define MANGOS_FACILITY_TRAVEL_LIMIT_H

// FACILITY_TRAVEL_LIMIT_20261030
//
// Optional facility trips of low level organic TESTBOTs (class / trade / pet /
// mount trainer, auction house, mailbox, generic rpg) stay within reach.
//
// Measured before (live realm, level 1-10, 30 Oct 2026): "train cost" and
// "available trainers" cover every trainer in the world, so once the local
// trainer has taught what it has, only city trainers remain and the bot
// travels 6,000-9,000 yards for them. Trips over 1,000 yards: trainer 8%
// reached / 55% died on the way, auction house 2% / 58%, mail -/61%,
// generic rpg -/95%. The destination search already takes a maximum distance
// (TravelMgr::GetPartitions maxDistance, default 10,000); it is lowered here
// for these searches, and a search that comes back empty backs the request
// off for a while the way the ammo vendor search does (AmmoRestockPolicy.h),
// so the trigger does not search for the same unreachable facility again
// every AI cycle.
//
// Never limited: quest travel (givers, objectives, hand-ins), repair, vendor
// (full bags), ammo and reagent vendors, grind, gathering, city, pvp, guild
// meeting / guild order (forced), and group copies of a leader's target.
// Only organic TESTBOTs without an active player master, up to MaxLevel.
// TESTBOT_LEVELING_V1_20261031: above MaxLevel up to HighLevelMaxLevel with
// HighLevelMaxDistance (EffectiveConfig).
//
// Standalone: no server headers, see tmp/facility-travel-limit-20261030/tests.

#include <algorithm>
#include <cstdint>
#include <string>

namespace ai
{
namespace facility_travel
{
    struct FacilityTravelConfig
    {
        bool enabled = true;
        uint32_t maxLevel = 10;          // limit applies up to and including this level
        float maxDistance = 1500.0f;     // yards from the search centre
        uint32_t backoffSeconds = 10 * 60; // no new search for this key after an empty one
        // TESTBOT_LEVELING_V1_20261031: second tier above maxLevel up to and
        // including highLevelMaxLevel, with its own (wider) distance. 0 = off.
        uint32_t highLevelMaxLevel = 30;
        float highLevelMaxDistance = 3000.0f;
    };

    // TravelDestinationPurpose bits (strategy/values/TravelValues.h, checked
    // there with static_assert). A generic purpose request carries its purpose
    // as a decimal qualifier ("1024" = AH).
    constexpr uint32_t PurposeGenericRpg = 1u << 6;
    constexpr uint32_t PurposeTrainer = 1u << 7;
    constexpr uint32_t PurposeAH = 1u << 10;
    constexpr uint32_t PurposeMail = 1u << 11;

    // The search key is the request action's qualifier, the same string the
    // search stores as "future travel purpose".
    inline bool IsLimitedSearch(std::string const& key)
    {
        if (key == "trainer class" || key == "trainer trade" || key == "trainer pet" || key == "trainer mount")
            return true;

        if (key.empty() || key.size() > 10 || !std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; }))
            return false;

        uint64_t const purpose = std::stoull(key);
        return purpose == PurposeGenericRpg || purpose == PurposeTrainer || purpose == PurposeAH || purpose == PurposeMail;
    }

    inline bool LimitApplies(bool organic, bool hasActivePlayerMaster, uint32_t level, FacilityTravelConfig const& cfg)
    {
        return cfg.enabled && organic && !hasActivePlayerMaster && cfg.maxDistance > 0.0f && level <= cfg.maxLevel;
    }

    // TESTBOT_LEVELING_V1_20261031: the config for a bot of this level. Up to
    // maxLevel: cfg itself. Above it, up to highLevelMaxLevel: a copy whose
    // maxLevel is the bot's level and whose distance is highLevelMaxDistance,
    // so LimitApplies / SearchMaxDistance keep their meaning. Hand this to
    // both, never mix it with the base cfg.
    inline FacilityTravelConfig EffectiveConfig(uint32_t level, FacilityTravelConfig const& cfg)
    {
        if (level <= cfg.maxLevel || level > cfg.highLevelMaxLevel || cfg.highLevelMaxDistance <= 0.0f)
            return cfg;
        FacilityTravelConfig high = cfg;
        high.maxLevel = level;
        high.maxDistance = cfg.highLevelMaxDistance;
        return high;
    }

    // Max distance for the destination search; defaultMax is what the search
    // would use without the limit.
    inline float SearchMaxDistance(bool limited, float defaultMax, FacilityTravelConfig const& cfg)
    {
        return limited ? std::min(defaultMax, cfg.maxDistance) : defaultMax;
    }

    inline bool BackoffActive(uint32_t failedAt, uint32_t now, FacilityTravelConfig const& cfg)
    {
        return cfg.backoffSeconds && failedAt != 0 && now >= failedAt && now - failedAt < cfg.backoffSeconds;
    }

    // "manual int" value holding the time the last limited search for this
    // key came back without a target (0 = none / found one).
    inline std::string BackoffValueName(std::string const& key)
    {
        return "facility travel failed at " + key;
    }
}
}

#endif

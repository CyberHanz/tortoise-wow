#ifndef MANGOS_TESTBOT_LEVELING_H
#define MANGOS_TESTBOT_LEVELING_H

// TESTBOT_LEVELING_V1_20261031
//
// Leveling pace of organic TESTBOTs (no RNDBOT, no real / active player
// master). Audit 31 Oct 2026 (Ichni, Knismun, Izhnobidat, Anridel):
//   1. stuck travel: the same far destination is chosen again and again
//      without getting closer (Anridel 415x "Continuing 8253y to Ironforge"),
//      facility limit ends at level 10 so trainer trips cross continents;
//   2. grey content: grey quests (Lazy Peons loop), grey mobs pulled (level
//      1-3 at level 9+, rabbits skinned at 14), followers of a lower leader
//      sit on COMPLETE quests;
//   3. deaths: pulls above level+2, pulls into packs, pulls at low HP/mana,
//      scattered deaths that DeathLoopGuard (one spot) does not see.
//
// This header is the pure part: config, decisions and the per-bot memory
// ("testbot leveling" value). No server headers; the hooks live in
// TestbotLevelingWiring.h and at the existing gates. XP rates, teleports and
// the database are not touched.

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>

namespace ai
{
namespace testbot_leveling
{
    constexpr char const* Marker = "TESTBOT_LEVELING_V1_20261031";

    struct Config
    {
        bool enabled = true;

        // 1. travel watchdog: the same destination picked again (new search,
        // refresh, reset) without progress. Progress = got closer than the
        // best distance by watchdogProgressYards, or within watchdogNearYards
        // of the destination (working there is no loop). V1b: XP and plain
        // movement do not count; a map change re-anchors at most twice.
        bool watchdog = true;
        uint32_t watchdogRepeats = 4;           // picks without progress ...
        uint32_t watchdogMinSeconds = 300;      // ... spread over at least this long
        float watchdogProgressYards = 40.0f;
        float watchdogNearYards = 120.0f;
        uint32_t blacklistSeconds = 30 * 60;    // first strike, doubles per strike
        uint32_t blacklistMaxSeconds = 4 * 3600;
        uint32_t routeDeaths = 2;               // deaths heading for one destination ...
        uint32_t routeDeathWindowSeconds = 3600; // ... within this window blacklist it

        // 2. grey content and groups.
        bool greySkip = true;
        uint32_t greyQuestMinDiff = 6;          // grey quest: <= grey level AND this far below
        float greyQuestTravelMaxDistance = 600.0f; // grey quest already in the log: only near trips
        uint32_t greyQuestKeepPermille = 500;   // keep a grey quest from this progress on
        // V1b: a grey COMPLETE quest whose taker is farther than
        // greyQuestTravelMaxDistance can never be handed in (no trip); it is
        // dropped once the log has this many free slots or fewer. 0 = never.
        uint32_t greyCompleteDropFreeSlots = 3;
        bool followerLeave = true;
        uint32_t followerLeaveLevelDiff = 3;    // follower this many levels above the bot leader
        uint32_t followerLeaveCompleteQuests = 2; // own COMPLETE quests the leader has not
        uint32_t followerRejoinSeconds = 20 * 60; // no bot group invite accepted after leaving

        // 3. deaths.
        bool pullGuard = true;
        int32_t maxPullLevelDiff = 2;           // voluntary pulls up to level + this
        uint32_t maxAdds = 1;                   // hostile mobs near the target (+1 per group member near)
        float addRadius = 15.0f;
        uint32_t restHealthPct = 60;            // no voluntary pull below this
        uint32_t restManaPct = 40;
        uint32_t deathsPerHour = 4;             // scattered deaths in the last hour ...
        uint32_t cautiousSeconds = 30 * 60;     // ... switch to cautious limits this long
        int32_t cautiousMaxPullLevelDiff = 0;
        uint32_t cautiousMaxAdds = 0;
        uint32_t cautiousRestHealthPct = 80;
        uint32_t cautiousRestManaPct = 60;

        uint32_t logIntervalSeconds = 60;       // per bot and event kind in bot_events.csv
        // V1b: one rest hold before a pull lasts at most this long (no regen,
        // debuff); then one pull is allowed and a new hold starts. 0 = no cap.
        uint32_t restMaxSeconds = 120;
    };

    // The common gate. Same rule as the other organic TESTBOT changes.
    inline bool Applies(bool enabled, bool organic, bool hasRealPlayerMaster, bool hasActivePlayerMaster)
    {
        return enabled && organic && !hasRealPlayerMaster && !hasActivePlayerMaster;
    }

    // Vanilla grey level (Formulas.h MaNGOS::XP::GetGrayLevel, 1.12 table).
    inline uint32_t GreyLevel(uint32_t level)
    {
        if (level <= 5)
            return 0;
        if (level <= 39)
            return level - 5 - level / 10;
        return level - 1 - level / 5;
    }

    inline bool IsGreyLevel(uint32_t botLevel, uint32_t otherLevel)
    {
        return otherLevel <= GreyLevel(botLevel);
    }

    // Quest XP share by level difference (Quest::XPValue, vanilla).
    inline uint32_t QuestXpPercent(uint32_t botLevel, uint32_t questLevel)
    {
        if (botLevel <= questLevel + 5)
            return 100;
        uint32_t const diff = botLevel - questLevel;
        if (diff == 6) return 80;
        if (diff == 7) return 60;
        if (diff == 8) return 40;
        if (diff == 9) return 20;
        return 10;
    }

    // questLevel is Player::GetQuestLevelForPlayer (scaling quests = bot level).
    inline bool IsGreyQuest(uint32_t botLevel, uint32_t questLevel, Config const& cfg)
    {
        if (!questLevel || questLevel >= botLevel)
            return false;
        return IsGreyLevel(botLevel, questLevel) && botLevel - questLevel >= cfg.greyQuestMinDiff;
    }

    // Grey mob as a new voluntary target. Kept: mobs attacking the bot or its
    // group (self defence / cohesion) and mobs a non-grey quest still needs.
    inline bool SkipGreyTarget(bool applies, Config const& cfg, bool targetIsGrey, bool attacksBotOrGroup, bool neededForNonGreyQuest)
    {
        return applies && cfg.greySkip && targetIsGrey && !attacksBotOrGroup && !neededForNonGreyQuest;
    }

    enum class GreyQuestTravel : uint8_t { Allow, SkipGiver, SkipFar };

    // Grey quest trips: never to pick one up; a grey quest already in the log
    // (objective / hand-in) only when it is near (cheap XP, frees the slot).
    inline GreyQuestTravel JudgeGreyQuestTravel(bool applies, Config const& cfg, bool greyQuest, bool isGiver, float distance)
    {
        if (!applies || !cfg.greySkip || !greyQuest)
            return GreyQuestTravel::Allow;
        if (isGiver)
            return GreyQuestTravel::SkipGiver;
        return distance > cfg.greyQuestTravelMaxDistance ? GreyQuestTravel::SkipFar : GreyQuestTravel::Allow;
    }

    // Grey quest drop in clean quest log. COMPLETE, failed and class quests
    // and quests with real progress >= greyQuestKeepPermille stay.
    inline bool DropGreyQuest(bool applies, Config const& cfg, bool greyQuest, bool complete, bool failed, bool classQuest, uint32_t progressPermille)
    {
        return applies && cfg.greySkip && greyQuest && !complete && !failed && !classQuest &&
            progressPermille < cfg.greyQuestKeepPermille;
    }

    // V1b: drop a grey COMPLETE quest only when the log is nearly full and no
    // taker is within greyQuestTravelMaxDistance (the turn-in trip is refused,
    // so the slot would stay blocked for good). Class quests stay.
    inline bool DropGreyCompleteQuest(bool applies, Config const& cfg, bool greyQuest, bool complete, bool classQuest,
        uint32_t freeSlots, bool takerNear)
    {
        return applies && cfg.greySkip && cfg.greyCompleteDropFreeSlots && greyQuest && complete && !classQuest &&
            freeSlots <= cfg.greyCompleteDropFreeSlots && !takerNear;
    }

    enum class FollowerDecision : uint8_t { Stay, LeaveLevel, LeaveTurnIns };

    // safe: out of combat, alive, not in a dungeon / battleground, the group
    // has no real player. leaderIsBot: leader is a bot without a real master.
    inline FollowerDecision JudgeFollower(bool applies, Config const& cfg, bool isFollower, bool leaderIsBot, bool safe,
        uint32_t botLevel, uint32_t leaderLevel, uint32_t completeNotLeader)
    {
        if (!applies || !cfg.followerLeave || !isFollower || !leaderIsBot || !safe)
            return FollowerDecision::Stay;
        if (cfg.followerLeaveLevelDiff && botLevel >= leaderLevel + cfg.followerLeaveLevelDiff)
            return FollowerDecision::LeaveLevel;
        if (cfg.followerLeaveCompleteQuests && completeNotLeader >= cfg.followerLeaveCompleteQuests)
            return FollowerDecision::LeaveTurnIns;
        return FollowerDecision::Stay;
    }

    inline bool RejoinBlocked(bool applies, Config const& cfg, bool inviterIsBot, std::time_t leftAt, std::time_t now)
    {
        return applies && cfg.followerLeave && inviterIsBot && leftAt && now >= leftAt &&
            uint32_t(now - leftAt) < cfg.followerRejoinSeconds;
    }

    enum class PullVerdict : uint8_t { Allow, NeedRest, LevelTooHigh, TooManyAdds };

    struct PullLimits
    {
        bool cautious = false;
        int32_t maxLevelDiff = 2;
        uint32_t maxAdds = 1;
        uint32_t restHealthPct = 60;
        uint32_t restManaPct = 40;
    };

    inline PullLimits LimitsFor(bool cautious, Config const& cfg)
    {
        PullLimits l;
        l.cautious = cautious;
        l.maxLevelDiff = cautious ? cfg.cautiousMaxPullLevelDiff : cfg.maxPullLevelDiff;
        l.maxAdds = cautious ? cfg.cautiousMaxAdds : cfg.maxAdds;
        l.restHealthPct = cautious ? cfg.cautiousRestHealthPct : cfg.restHealthPct;
        l.restManaPct = cautious ? cfg.cautiousRestManaPct : cfg.restManaPct;
        return l;
    }

    // Voluntary pull only; defending = the target attacks the bot or its group.
    inline PullVerdict JudgeRest(bool applies, Config const& cfg, bool defending, uint32_t healthPct, bool usesMana, uint32_t manaPct, PullLimits const& l)
    {
        if (!applies || !cfg.pullGuard || defending)
            return PullVerdict::Allow;
        if (healthPct < l.restHealthPct || (usesMana && manaPct < l.restManaPct))
            return PullVerdict::NeedRest;
        return PullVerdict::Allow;
    }

    // levelDiff = target - bot. A quest creature may be up to the old +4
    // (GrindTargetValue) outside cautious mode; adds are allowed per group
    // member near the bot (groupNear = other alive members nearby).
    inline PullVerdict JudgeTarget(bool applies, Config const& cfg, bool defending, int32_t levelDiff, bool neededForQuest,
        uint32_t adds, uint32_t groupNear, PullLimits const& l)
    {
        if (!applies || !cfg.pullGuard || defending)
            return PullVerdict::Allow;
        if (levelDiff > l.maxLevelDiff && (l.cautious || !neededForQuest))
            return PullVerdict::LevelTooHigh;
        if (adds > l.maxAdds + groupNear)
            return PullVerdict::TooManyAdds;
        return PullVerdict::Allow;
    }

    enum class LogKind : uint8_t
    {
        WatchdogBlacklist, WatchdogSkip, TravelRepick, RouteDeathBlacklist,
        GreyTargetSkip, GreyTravelSkip, GreyPickupBlocked, GreyQuestDrop,
        PullRejectLevel, PullRejectAdds, RestBeforePull, DeathsPerHour,
        FollowerLeave, RejoinDeclined, Count
    };

    inline char const* EventName(LogKind kind)
    {
        switch (kind)
        {
            case LogKind::WatchdogBlacklist: return "TestbotTravelWatchdogBlacklist";
            case LogKind::WatchdogSkip: return "TestbotTravelBlacklistSkip";
            case LogKind::TravelRepick: return "TestbotTravelRepick";
            case LogKind::RouteDeathBlacklist: return "TestbotTravelRouteDeathBlacklist";
            case LogKind::GreyTargetSkip: return "TestbotGreyTargetSkip";
            case LogKind::GreyTravelSkip: return "TestbotGreyTravelSkip";
            case LogKind::GreyPickupBlocked: return "TestbotGreyPickupBlocked";
            case LogKind::GreyQuestDrop: return "TestbotGreyQuestDrop";
            case LogKind::PullRejectLevel: return "TestbotPullRejectLevel";
            case LogKind::PullRejectAdds: return "TestbotPullRejectAdds";
            case LogKind::RestBeforePull: return "TestbotRestBeforePull";
            case LogKind::DeathsPerHour: return "TestbotDeathsPerHour";
            case LogKind::FollowerLeave: return "TestbotFollowerLeave";
            case LogKind::RejoinDeclined: return "TestbotRejoinDeclined";
            default: return "TestbotLeveling";
        }
    }

    enum class PickResult : uint8_t { Ignored, First, Progress, Repeat, Blacklisted };

    // Per-bot memory, kept for the session ("testbot leveling" value, like
    // "death loop"). Destinations are compared by address only (TravelMgr
    // owns them for the server's lifetime).
    class State
    {
    public:
        // One pick of dest. Returns Blacklisted when this pick crosses the
        // watchdog threshold (dest is then blacklisted); outSeconds = length.
        PickResult NotePick(void const* dest, std::time_t now, uint32_t mapId, float x, float y, float distToDest,
            uint64_t progressKey, Config const& cfg, uint32_t* outSeconds = nullptr, uint32_t* outCount = nullptr)
        {
            if (!dest || !cfg.watchdog || !cfg.watchdogRepeats)
                return PickResult::Ignored;

            Pick* slot = nullptr;
            Pick* oldest = &picks[0];
            for (Pick& p : picks)
            {
                if (p.dest == dest)
                    slot = &p;
                if (p.last < oldest->last)
                    oldest = &p;
            }

            if (!slot)
            {
                *oldest = Pick{ dest, now, now, 1, mapId, x, y, distToDest, progressKey };
                if (outCount) *outCount = 1;
                return PickResult::First;
            }

            // V1b: only real progress toward the destination resets the
            // count: WatchdogProgressYards closer than the best distance seen
            // (ratchet; walking back and forth or circling does not count),
            // or within WatchdogNearYards (working there). XP / level gained
            // and plain movement no longer count: a bot killing mobs or
            // exploring next to a stuck route kept resetting it. A map change
            // (boat, tram, instance portal) re-anchors the distance at most
            // MaxSoftResets times per stretch without real progress.
            (void)x; (void)y; (void)progressKey;
            float const py = cfg.watchdogProgressYards;
            bool const sameMap = slot->mapId == mapId;
            bool const closer = sameMap && distToDest >= 0.0f && slot->dist >= 0.0f && slot->dist - distToDest > py;
            bool const near = distToDest >= 0.0f && distToDest <= cfg.watchdogNearYards;
            if (closer || near)
            {
                *slot = Pick{ dest, now, now, 1, mapId, x, y, distToDest, progressKey };
                if (outCount) *outCount = 1;
                return PickResult::Progress;
            }
            if (!sameMap && slot->softResets < MaxSoftResets)
            {
                uint8_t const soft = uint8_t(slot->softResets + 1);
                *slot = Pick{ dest, now, now, 1, mapId, x, y, distToDest, progressKey };
                slot->softResets = soft;
                if (outCount) *outCount = 1;
                return PickResult::Progress;
            }
            if (!sameMap)
                slot->mapId = mapId; // keep counting; compare distances on this map from now on
            if (!sameMap || slot->dist < 0.0f)
                slot->dist = distToDest;

            ++slot->count;
            slot->last = now;
            if (outCount) *outCount = slot->count;
            if (slot->count >= cfg.watchdogRepeats && now >= slot->first && uint32_t(now - slot->first) >= cfg.watchdogMinSeconds)
            {
                uint32_t const seconds = Blacklist(dest, now, cfg);
                if (outSeconds) *outSeconds = seconds;
                *slot = Pick{};
                return PickResult::Blacklisted;
            }
            return PickResult::Repeat;
        }

        bool IsBlacklisted(void const* dest, std::time_t now) const
        {
            if (!dest)
                return false;
            for (Entry const& e : blacklist)
                if (e.dest == dest && now < e.until)
                    return true;
            return false;
        }

        // Escalating: blacklistSeconds << (strikes - 1), capped. A strike
        // older than the cap resets the escalation.
        uint32_t Blacklist(void const* dest, std::time_t now, Config const& cfg)
        {
            Entry* slot = nullptr;
            Entry* victim = &blacklist[0];
            for (Entry& e : blacklist)
            {
                if (e.dest == dest)
                    slot = &e;
                if (e.until < victim->until)
                    victim = &e;
            }
            if (!slot)
            {
                slot = victim;
                *slot = Entry{ dest, 0, 0, 0 };
            }
            if (slot->lastStrike && now >= slot->lastStrike && uint32_t(now - slot->lastStrike) > cfg.blacklistMaxSeconds + cfg.blacklistSeconds)
                slot->strikes = 0;
            if (slot->strikes < 16)
                ++slot->strikes;
            uint64_t seconds = uint64_t(cfg.blacklistSeconds) << (slot->strikes - 1);
            if (cfg.blacklistMaxSeconds && seconds > cfg.blacklistMaxSeconds)
                seconds = cfg.blacklistMaxSeconds;
            slot->lastStrike = now;
            slot->until = now + std::time_t(seconds);
            return uint32_t(seconds);
        }

        // A death while heading for dest. True when it is now blacklisted.
        bool NoteRouteDeath(void const* dest, std::time_t now, Config const& cfg, uint32_t* outSeconds = nullptr)
        {
            if (!dest || !cfg.routeDeaths)
                return false;
            RouteDeath* slot = nullptr;
            RouteDeath* oldest = &routeDeaths[0];
            for (RouteDeath& r : routeDeaths)
            {
                if (r.dest == dest)
                    slot = &r;
                if (r.first < oldest->first)
                    oldest = &r;
            }
            if (!slot || (now >= slot->first && uint32_t(now - slot->first) > cfg.routeDeathWindowSeconds))
            {
                slot = slot ? slot : oldest;
                *slot = RouteDeath{ dest, now, 0 };
            }
            if (++slot->count < cfg.routeDeaths)
                return false;
            uint32_t const seconds = Blacklist(dest, now, cfg);
            if (outSeconds) *outSeconds = seconds;
            *slot = RouteDeath{};
            return true;
        }

        // Every death of the bot. True when this death starts (or renews
        // from off) cautious mode.
        bool OnDeath(std::time_t now, Config const& cfg)
        {
            deaths[deathPos] = now;
            deathPos = (deathPos + 1) % deaths.size();
            if (!cfg.deathsPerHour || DeathsWithin(now, 3600) < cfg.deathsPerHour)
                return false;
            bool const fresh = !IsCautious(now);
            cautiousUntil = now + std::time_t(cfg.cautiousSeconds);
            return fresh;
        }

        uint32_t DeathsWithin(std::time_t now, uint32_t seconds) const
        {
            uint32_t n = 0;
            for (std::time_t t : deaths)
                if (t && now >= t && uint32_t(now - t) < seconds)
                    ++n;
            return n;
        }

        bool IsCautious(std::time_t now) const { return now < cautiousUntil; }

        // Counts every occurrence; true when a line is due for this kind.
        // force: one-shot decisions (blacklist, drop, leave, cautious) are
        // always written.
        bool LogDue(LogKind kind, std::time_t now, Config const& cfg, bool force = false)
        {
            size_t const i = size_t(kind);
            if (i >= counts.size())
                return false;
            ++counts[i];
            if (!force && lastLog[i] && now >= lastLog[i] && uint32_t(now - lastLog[i]) < cfg.logIntervalSeconds)
                return false;
            lastLog[i] = now;
            return true;
        }

        uint32_t Count(LogKind kind) const
        {
            size_t const i = size_t(kind);
            return i < counts.size() ? counts[i] : 0;
        }

        // V1b: rest hold before a voluntary pull. need: JudgeRest said
        // NeedRest. True = keep resting. A hold ends when rest is no longer
        // needed, after restMaxSeconds (one pull allowed, *timedOut set), or
        // when the last check is more than 30 s ago (bot was busy / fighting).
        bool RestHold(bool need, std::time_t now, Config const& cfg, bool* timedOut = nullptr)
        {
            if (timedOut) *timedOut = false;
            if (!need)
            {
                restSince = 0;
                return false;
            }
            if (!restSince || now < restLastCheck || now - restLastCheck > 30)
                restSince = now;
            restLastCheck = now;
            if (cfg.restMaxSeconds && now >= restSince && uint32_t(now - restSince) >= cfg.restMaxSeconds)
            {
                restSince = 0;
                if (timedOut) *timedOut = true;
                return false;
            }
            return true;
        }

        void NoteLeftGroup(std::time_t now) { leftGroupAt = now; }
        std::time_t LeftGroupAt() const { return leftGroupAt; }

    private:
        struct Pick
        {
            void const* dest = nullptr;
            std::time_t first = 0;
            std::time_t last = 0;
            uint32_t count = 0;
            uint32_t mapId = 0;
            float x = 0.0f, y = 0.0f;
            float dist = -1.0f;
            uint64_t progressKey = 0;
            uint8_t softResets = 0; // V1b: map-change re-anchors without real progress
        };
        static constexpr uint8_t MaxSoftResets = 2;
        struct Entry
        {
            void const* dest = nullptr;
            std::time_t until = 0;
            uint32_t strikes = 0;
            std::time_t lastStrike = 0;
        };
        struct RouteDeath
        {
            void const* dest = nullptr;
            std::time_t first = 0;
            uint32_t count = 0;
        };

        std::array<Pick, 4> picks{};
        std::array<Entry, 8> blacklist{};
        std::array<RouteDeath, 4> routeDeaths{};
        std::array<std::time_t, 8> deaths{};
        size_t deathPos = 0;
        std::time_t cautiousUntil = 0;
        std::array<std::time_t, size_t(LogKind::Count)> lastLog{};
        std::array<uint32_t, size_t(LogKind::Count)> counts{};
        std::time_t leftGroupAt = 0;
        std::time_t restSince = 0;
        std::time_t restLastCheck = 0;
    };
}
}

#endif

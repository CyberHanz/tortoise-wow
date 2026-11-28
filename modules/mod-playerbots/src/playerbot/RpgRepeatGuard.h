#pragma once
// RPG_REPEAT_GUARD_20261122 (tmp/IMPL_RPG_REPEAT_20261122.md).
// Pure rules against the repeating rpg visit loop (no engine includes, so the
// contract is testable standalone):
//  1. a database gossip menu that only offers service options (vendor,
//     trainer, taxi, banker, ...) is no conversation: those services have
//     their own rpg triggers that check usefulness (rpg train/buy/sell/...).
//  2. a target the bot just left after an idle visit is not chosen again as
//     an idle target for RpgRevisitDelay seconds (bounded, time-limited).
//  3. idle sub actions (stay, work, emote) at one target end after
//     RpgMaxIdleTime seconds with "rpg cancel".
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ai
{
namespace rpg_repeat
{
    // GossipDef.h: GOSSIP_OPTION_NONE = 0, GOSSIP_OPTION_GOSSIP = 1. Every
    // other option id is a service (2 questgiver ... 18 guild banker).
    inline bool IsConversationGossipOption(uint32_t optionId)
    {
        return optionId <= 1;
    }

    // Rpg action names (RpgSubActions.h GetRpgActionName) and the base
    // trigger name that are flavour only; nothing in the bot's state changes.
    inline bool IsIdleRpgReason(std::string const& reason)
    {
        return reason.empty() || reason == "rpg" || reason == "idling near" || reason == "working next to" ||
            reason == "chatting with" || reason == "gossiping with" || reason == "ai talking with" ||
            reason == "leaving" || reason == "generic rpg action";
    }

    // A recent target is skipped only when its best reason is idle and it is
    // not the bot's travel target. Quest steps, hand-ins, training, buying,
    // selling, repairs and other useful reasons always stay candidates.
    inline bool BlocksRevisit(bool recent, bool isTravelTarget, std::string const& reason)
    {
        return recent && !isTravelTarget && IsIdleRpgReason(reason);
    }

    static constexpr std::size_t RecentTargetsCap = 32;

    // Per bot. guid: raw ObjectGuid value; times in seconds (time(nullptr)).
    struct RecentTargets
    {
        std::vector<std::pair<uint64_t, uint32_t>> entries; // guid, expires at

        void Prune(uint32_t now)
        {
            std::size_t keep = 0;
            for (std::size_t i = 0; i < entries.size(); ++i)
                if (entries[i].second > now)
                    entries[keep++] = entries[i];
            entries.resize(keep);
        }

        // delaySec 0: feature off, nothing is stored.
        void Note(uint64_t guid, uint32_t now, uint32_t delaySec, std::size_t cap = RecentTargetsCap)
        {
            if (!delaySec || !guid || !cap)
                return;
            Prune(now);
            uint32_t const expires = now + delaySec;
            for (auto& e : entries)
            {
                if (e.first == guid)
                {
                    e.second = expires;
                    return;
                }
            }
            if (entries.size() >= cap) // drop the entry that expires first
            {
                std::size_t oldest = 0;
                for (std::size_t i = 1; i < entries.size(); ++i)
                    if (entries[i].second < entries[oldest].second)
                        oldest = i;
                entries.erase(entries.begin() + oldest);
            }
            entries.emplace_back(guid, expires);
        }

        bool IsRecent(uint64_t guid, uint32_t now) const
        {
            for (auto const& e : entries)
                if (e.first == guid)
                    return e.second > now;
            return false;
        }
    };

    // Idle budget at one rpg target. idleTarget/idleSince are the stored
    // values (0 = none). Returns the values to store and whether the visit
    // should end now. maxIdleSec 0: off.
    struct IdleStep
    {
        uint32_t target = 0;
        uint32_t since = 0;
        bool cancel = false;
    };

    inline IdleStep NoteIdleAction(uint32_t storedTarget, uint32_t storedSince, uint32_t target, uint32_t now, uint32_t maxIdleSec)
    {
        IdleStep step;
        step.target = target;
        if (!maxIdleSec)
            return step;
        // Another target, nothing stored, a clock step back or a stale value
        // (a visit long ago that was not ended through rpg cancel): restart.
        if (storedTarget != target || !storedSince || storedSince > now || now - storedSince > maxIdleSec * 4u)
        {
            step.since = now ? now : 1;
            return step;
        }
        step.since = storedSince;
        step.cancel = now - storedSince >= maxIdleSec;
        return step;
    }
}
}

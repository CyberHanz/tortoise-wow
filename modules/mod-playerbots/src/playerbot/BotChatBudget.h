#pragma once

// BOT_CHAT_BUDGET_20261019
//
// Scene policy for autonomous LLM chat. Yell handling stays in BotYell.h.
//
// Decide() only looks at the facts the caller already has. It does not read
// the map, the group, or any creature data, and it does not invent tactics.
//
// At most kMaxInFlight bots may hold an LLM generation at the same time.
// A public or guild line from a real player is offered to at most
// kMaxCrowd bots. A bot-to-bot line inside one group is offered to one bot
// per window (party 45s, dungeon 30s).
//
// BOT_CHAT_BUDGET_FIX_20261019:
//  - IsBotSessionAddress() is the same test as PlayerbotAI::IsRealPlayer(),
//    so ".bot add" alts count as bots too, not only random/free alt bots.
//  - Of the kMaxInFlight slots, bot-to-bot and NPC lines (background) may
//    hold at most kMaxBackgroundInFlight. Real-player replies may use all.
//    A real-player line that finds no slot is deferred, for at most
//    kMaxDeferSec, instead of being dropped.
//  - Bot-to-bot replies in a group are a "conversation": a reply is first
//    claimed when the line is received (TryClaimGroup) and only counted
//    when the LLM call is really started (CommitGroup). A dropped claim is
//    cancelled and does not use the group window. A conversation has at
//    most kMaxParticipants bots and kMaxConversationLines bot replies; then
//    the group gets kConversationCooldownSec of silence.

#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace ai
{
namespace bot_chat
{
    enum class Channel : uint8_t
    {
        Whisper = 0,
        Party,
        Say,
        Yell,
        Emote,
        Guild,
        Public,
        Other,
    };

    enum class Verdict : uint8_t
    {
        Ignore = 0,      // no queue, no generation
        ContextOnly = 1, // keep the line, do not start an LLM reply
        Reply = 2,       // may start an LLM reply, still subject to admission
    };

    struct Facts
    {
        bool senderIsBot = false;
        bool directed = false;   // whisper, or this bot's name is in the message
        bool inCombat = false;
        bool inDungeon = false;  // instance map the bot is standing in
        bool sameGroup = false;  // sender is in this bot's group
        Channel channel = Channel::Other;
    };

    // BOT_CHAT_BUDGET_FIX_20261019: same addresses as PlayerbotAI::IsRealPlayer().
    inline bool IsBotSessionAddress(std::string const& addr)
    {
        return addr == "disconnected/bot" || addr == "<BOT>";
    }

    inline Verdict Decide(Facts const& facts)
    {
        if (!facts.senderIsBot)
        {
            // A real player is answered in every scene, including combat.
            // Public and guild lines are still crowd-capped by the caller.
            return Verdict::Reply;
        }

        if (facts.inCombat)
        {
            if (facts.channel == Channel::Party || facts.inDungeon)
                return Verdict::ContextOnly;
            return Verdict::Ignore;
        }

        // Open world, not in this bot's group: no spontaneous bot LLM.
        if (!facts.sameGroup)
            return Verdict::Ignore;

        if (facts.channel == Channel::Party || facts.inDungeon)
            return Verdict::Reply;

        return Verdict::Ignore;
    }

    class Budget
    {
    public:
        static constexpr uint32_t kMaxInFlight = 4;
        static constexpr uint32_t kMaxBackgroundInFlight = 2; // BOT_CHAT_BUDGET_FIX_20261019
        static constexpr uint32_t kMaxCrowd = 4;
        static constexpr uint32_t kPartyWindowSec = 45;
        static constexpr uint32_t kDungeonWindowSec = 30;
        // BOT_CHAT_BUDGET_FIX_20261019: conversation limits
        static constexpr uint32_t kMaxParticipants = 4;
        static constexpr uint32_t kMaxConversationLines = 6;
        static constexpr uint32_t kConversationCooldownSec = 120;
        static constexpr uint32_t kConversationIdleSec = 180;
        static constexpr uint32_t kClaimTtlSec = 30;
        static constexpr uint32_t kMaxDeferSec = 30;

        bool TryAdmitCrowd(uint64_t messageKey, uint64_t botKey, time_t now)
        {
            std::lock_guard<std::mutex> guard(lock);

            CrowdSlot& slot = crowd[messageKey];
            if (slot.bots.count(botKey))
                return true;

            if (slot.bots.size() >= kMaxCrowd)
                return false;

            slot.bots.insert(botKey);
            slot.when = now;

            if (crowd.size() > 1024)
                PruneCrowd(now);

            return true;
        }

        // BOT_CHAT_BUDGET_FIX_20261019: receive side. Reserves the group's
        // next bot reply for botKey without starting the window. groupId 0
        // is not a group. senderKey 0 = unknown sender (not counted).
        bool TryClaimGroup(uint32_t groupId, uint64_t botKey, uint64_t senderKey, time_t now, bool dungeon)
        {
            if (!groupId)
                return false;

            std::lock_guard<std::mutex> guard(lock);

            GroupSlot& slot = groups[groupId];
            slot.dungeon = dungeon;

            if (slot.cooldownUntil && now < slot.cooldownUntil &&
                slot.cooldownUntil <= now + time_t(kConversationCooldownSec))
                return false;

            uint32_t const window = dungeon ? kDungeonWindowSec : kPartyWindowSec;
            if (slot.lastCommit && now >= slot.lastCommit && now < slot.lastCommit + time_t(window))
                return false;

            if (slot.pendingBot && slot.pendingBot != botKey &&
                now >= slot.pendingAt && now < slot.pendingAt + time_t(kClaimTtlSec))
                return false;

            if (slot.lastCommit && (now >= slot.lastCommit + time_t(kConversationIdleSec) || now < slot.lastCommit))
            {
                slot.lines = 0;
                slot.members.clear();
            }

            if (slot.lines >= kMaxConversationLines)
            {
                slot.cooldownUntil = now + time_t(kConversationCooldownSec);
                slot.lines = 0;
                slot.members.clear();
                return false;
            }

            size_t extra = slot.members.count(botKey) ? 0 : 1;
            if (senderKey && senderKey != botKey && !slot.members.count(senderKey))
                ++extra;
            if (slot.members.size() + extra > kMaxParticipants)
                return false;

            slot.pendingBot = botKey;
            slot.pendingSender = senderKey;
            slot.pendingAt = now;

            if (groups.size() > 1024)
                PruneGroups(now);

            return true;
        }

        bool HasGroupClaim(uint32_t groupId, uint64_t botKey, time_t now)
        {
            if (!groupId)
                return false;

            std::lock_guard<std::mutex> guard(lock);
            auto it = groups.find(groupId);
            return it != groups.end() && ClaimAlive(it->second, botKey, now);
        }

        // Called when the bot-to-bot LLM call has really started.
        bool CommitGroup(uint32_t groupId, uint64_t botKey, time_t now)
        {
            if (!groupId)
                return false;

            std::lock_guard<std::mutex> guard(lock);
            auto it = groups.find(groupId);
            if (it == groups.end() || !ClaimAlive(it->second, botKey, now))
                return false;

            GroupSlot& slot = it->second;
            slot.members.insert(botKey);
            if (slot.pendingSender && slot.pendingSender != botKey)
                slot.members.insert(slot.pendingSender);
            slot.pendingBot = 0;
            slot.pendingSender = 0;
            slot.pendingAt = 0;
            slot.lastCommit = now;
            if (++slot.lines >= kMaxConversationLines)
            {
                slot.cooldownUntil = now + time_t(kConversationCooldownSec);
                slot.lines = 0;
                slot.members.clear();
            }
            return true;
        }

        // A claimed reply that was not started. Leaves window and counters alone.
        void CancelGroupClaim(uint32_t groupId, uint64_t botKey)
        {
            if (!groupId)
                return;

            std::lock_guard<std::mutex> guard(lock);
            auto it = groups.find(groupId);
            if (it != groups.end() && it->second.pendingBot == botKey)
            {
                it->second.pendingBot = 0;
                it->second.pendingSender = 0;
                it->second.pendingAt = 0;
            }
        }

        // Old one-step form (claim + commit), kept for callers/tests.
        bool TryAdmitGroup(uint32_t groupId, uint64_t botKey, time_t now, bool dungeon)
        {
            return TryClaimGroup(groupId, botKey, 0, now, dungeon) && CommitGroup(groupId, botKey, now);
        }

        // priority = reply to a real player. Background (bot-to-bot, NPC)
        // may hold at most kMaxBackgroundInFlight of the kMaxInFlight slots.
        bool TryAcquire(uint64_t botKey, bool priority = true)
        {
            std::lock_guard<std::mutex> guard(lock);

            if (inFlight.count(botKey))
                return false;

            if (inFlight.size() >= kMaxInFlight)
                return false;

            if (!priority && backgroundInFlight >= kMaxBackgroundInFlight)
                return false;

            inFlight[botKey] = priority;
            if (!priority)
                ++backgroundInFlight;
            return true;
        }

        void Release(uint64_t botKey)
        {
            std::lock_guard<std::mutex> guard(lock);
            auto it = inFlight.find(botKey);
            if (it == inFlight.end())
                return;
            if (!it->second && backgroundInFlight)
                --backgroundInFlight;
            inFlight.erase(it);
        }

        bool Holds(uint64_t botKey)
        {
            std::lock_guard<std::mutex> guard(lock);
            return inFlight.count(botKey) != 0;
        }

        uint32_t InFlight()
        {
            std::lock_guard<std::mutex> guard(lock);
            return static_cast<uint32_t>(inFlight.size());
        }

        uint32_t BackgroundInFlight()
        {
            std::lock_guard<std::mutex> guard(lock);
            return backgroundInFlight;
        }

        // A real-player line found no slot. True while it may wait longer.
        bool AllowDefer(uint64_t deferKey, time_t now)
        {
            std::lock_guard<std::mutex> guard(lock);
            auto it = deferred.find(deferKey);
            if (it == deferred.end())
            {
                if (deferred.size() > 512)
                    PruneDeferred(now);
                deferred[deferKey] = now;
                return true;
            }
            return now >= it->second && now < it->second + time_t(kMaxDeferSec);
        }

        void ClearDefer(uint64_t deferKey)
        {
            std::lock_guard<std::mutex> guard(lock);
            deferred.erase(deferKey);
        }

        void Reset()
        {
            std::lock_guard<std::mutex> guard(lock);
            crowd.clear();
            groups.clear();
            inFlight.clear();
            deferred.clear();
            backgroundInFlight = 0;
        }

        static Budget& Instance()
        {
            static Budget instance;
            return instance;
        }

    private:
        struct CrowdSlot
        {
            std::unordered_set<uint64_t> bots;
            time_t when = 0;
        };

        struct GroupSlot
        {
            time_t lastCommit = 0;
            uint64_t pendingBot = 0;
            uint64_t pendingSender = 0;
            time_t pendingAt = 0;
            uint32_t lines = 0;
            std::unordered_set<uint64_t> members;
            time_t cooldownUntil = 0;
            bool dungeon = false;
        };

        static bool ClaimAlive(GroupSlot const& slot, uint64_t botKey, time_t now)
        {
            return slot.pendingBot == botKey && botKey &&
                now >= slot.pendingAt && now < slot.pendingAt + time_t(kClaimTtlSec);
        }

        void PruneCrowd(time_t now)
        {
            for (auto it = crowd.begin(); it != crowd.end();)
            {
                if (!it->second.when || now >= it->second.when + 15)
                    it = crowd.erase(it);
                else
                    ++it;
            }
        }

        void PruneGroups(time_t now)
        {
            time_t const keep = time_t(kConversationIdleSec);
            for (auto it = groups.begin(); it != groups.end();)
            {
                GroupSlot const& g = it->second;
                bool const stale = (!g.lastCommit || now >= g.lastCommit + keep) &&
                    (!g.pendingAt || now >= g.pendingAt + time_t(kClaimTtlSec)) &&
                    (!g.cooldownUntil || now >= g.cooldownUntil);
                if (stale)
                    it = groups.erase(it);
                else
                    ++it;
            }
        }

        void PruneDeferred(time_t now)
        {
            for (auto it = deferred.begin(); it != deferred.end();)
            {
                if (now >= it->second + time_t(kMaxDeferSec) || now < it->second)
                    it = deferred.erase(it);
                else
                    ++it;
            }
        }

        std::mutex lock;
        std::unordered_map<uint64_t, CrowdSlot> crowd;
        std::unordered_map<uint32_t, GroupSlot> groups;
        std::unordered_map<uint64_t, bool> inFlight; // value: priority
        std::unordered_map<uint64_t, time_t> deferred;
        uint32_t backgroundInFlight = 0;
    };
}
}

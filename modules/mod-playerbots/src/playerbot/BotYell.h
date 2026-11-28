#pragma once

// NO_BOT_YELL_20261018
//
// Central yell policy for autonomous PlayerBots. It covers both sides:
//
//  Send side:    PlayerbotAI::Yell() asks Decide() what to do with a yell.
//                EmoteAction and the LLM ChatReplyDo() packet path ask the
//                same function, so nothing in mod-playerbots yells around it.
//  Receive side: PlayerbotAI::HandleBotOutgoingPacket(SMSG_MESSAGECHAT) asks
//                AcceptIncomingYell() right after parsing the header and
//                before any sender lookup, reply rolls or LLM work.
//
// AiPlayerbot.BotYellMode:
//   0 (default) autonomous yells are dropped.
//   1           autonomous yells are downgraded to /say.
//   2           legacy behaviour; this whole policy is switched off.
// In modes 0 and 1:
//   - replies to a yell go out as /say;
//   - a yell a real player explicitly ordered ("speak /y ...") is still a yell;
//   - bots ignore yells from other bots completely;
//   - a real player's yell is processed by at most
//     AiPlayerbot.BotYellReplyGlobalMax bots per
//     AiPlayerbot.BotYellReplyGlobalWindow seconds (server-wide), and by each
//     bot at most once per AiPlayerbot.BotYellReplyCooldown seconds.
//     A bot whose name is in the yell skips the global cap but not its own
//     cooldown.
//
// The functions below only use standard types, so tests/BotYellTest.cpp can
// compile this header on its own.

#include <cstdint>
#include <ctime>
#include <mutex>
#include <unordered_map>

namespace ai
{
namespace bot_yell
{
    enum Mode : uint32_t
    {
        MODE_DROP  = 0,
        MODE_SAY   = 1,
        MODE_ALLOW = 2,
    };

    enum class Origin : uint8_t
    {
        AUTONOMOUS = 0, // broadcasts, bot texts, emote reactions, anything else
        REPLY      = 1, // answer to a received chat message or emote
        ORDERED    = 2, // explicit chat command from a real player
    };

    enum class Outcome : uint8_t
    {
        DROP = 0,
        SAY  = 1,
        YELL = 2,
    };

    inline bool PolicyActive(uint32_t mode) { return mode != MODE_ALLOW; }

    inline Outcome Decide(uint32_t mode, Origin origin)
    {
        if (!PolicyActive(mode))
            return Outcome::YELL;

        switch (origin)
        {
        case Origin::ORDERED:
            return Outcome::YELL;
        case Origin::REPLY:
            return Outcome::SAY;
        case Origin::AUTONOMOUS:
        default:
            return mode == MODE_SAY ? Outcome::SAY : Outcome::DROP;
        }
    }

    // Per-bot cooldown plus a server-wide window cap for processing a real
    // player's yell. This only runs for yells that already passed the cheap
    // "sender is a bot" check, so the mutex is not on the hot path.
    class ReplyLimiter
    {
    public:
        bool TryAcquire(uint64_t botKey, time_t now, uint32_t cooldown,
                        uint32_t globalMax, uint32_t globalWindow, bool mentioned)
        {
            if (!globalMax)
                return false; // 0 = bots never react to yells

            std::lock_guard<std::mutex> guard(lock);

            auto it = lastAccepted.find(botKey);
            if (cooldown && it != lastAccepted.end() && now < it->second + time_t(cooldown))
                return false;

            if (!globalWindow || now >= windowStart + time_t(globalWindow) || now < windowStart)
            {
                windowStart = now;
                windowCount = 0;
            }

            if (!mentioned && windowCount >= globalMax)
                return false;

            ++windowCount;
            lastAccepted[botKey] = now;

            if (lastAccepted.size() > 4096)
                Prune(now, cooldown);

            return true;
        }

        void Reset()
        {
            std::lock_guard<std::mutex> guard(lock);
            lastAccepted.clear();
            windowStart = 0;
            windowCount = 0;
        }

        static ReplyLimiter& Instance()
        {
            static ReplyLimiter instance;
            return instance;
        }

    private:
        void Prune(time_t now, uint32_t cooldown)
        {
            for (auto it = lastAccepted.begin(); it != lastAccepted.end();)
            {
                if (now >= it->second + time_t(cooldown))
                    it = lastAccepted.erase(it);
                else
                    ++it;
            }
        }

        std::mutex lock;
        std::unordered_map<uint64_t, time_t> lastAccepted;
        time_t windowStart = 0;
        uint32_t windowCount = 0;
    };

    enum class IncomingYell : uint8_t
    {
        PROCESS = 0, // continue with the normal chat handling
        IGNORE  = 1, // stop here, no further work for this bot
    };

    // senderIsBot: true when the sender has no player or a bot session.
    // Self yells (an ordered yell) keep the old path, which only records
    // LLM context.
    inline IncomingYell AcceptIncomingYell(uint32_t mode, bool fromSelf, bool senderIsBot,
                                           uint64_t botKey, time_t now, uint32_t cooldown,
                                           uint32_t globalMax, uint32_t globalWindow,
                                           bool mentioned, ReplyLimiter& limiter)
    {
        if (!PolicyActive(mode) || fromSelf)
            return IncomingYell::PROCESS;

        if (senderIsBot)
            return IncomingYell::IGNORE;

        return limiter.TryAcquire(botKey, now, cooldown, globalMax, globalWindow, mentioned)
            ? IncomingYell::PROCESS : IncomingYell::IGNORE;
    }
}
}

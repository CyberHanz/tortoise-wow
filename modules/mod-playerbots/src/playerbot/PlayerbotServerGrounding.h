#ifndef _PLAYERBOT_SERVERGROUNDING_H
#define _PLAYERBOT_SERVERGROUNDING_H

#include <string>

class Player;

// Server date/time and Guild MOTD for the LLM chat pipeline. Core is
// read-only via existing getters; this helper copies tm/MOTD immediately
// and returns a plain string. Facts are injected only when the current
// user message is actually about them. The only call site is
// PlayerbotChatAI.cpp.
class PlayerbotServerGrounding
{
public:
    // Date/time and Guild MOTD are independent NL/EN phrase gates. Each is
    // included only when `message` is about that topic. MOTD also requires
    // that this bot currently has a guild. Returns "" when neither gate
    // matches (caller must not append).
    static std::string BuildContextBlock(Player* bot, std::string const& message);
};

#endif

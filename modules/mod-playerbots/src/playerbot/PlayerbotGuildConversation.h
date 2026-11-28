#pragma once

#include "ObjectGuid.h"
#include "playerbot/PlayerbotAI.h"

#include <string>
#include <vector>

class Player;

namespace PlayerbotGuildConversation
{
    // Named-address / last-target / human-human pause / guild interjection.
    // Returns true when this bot already queued a reply or context-only
    // stand-down and the caller must return from HandleBotOutgoingPacket.
    // namedOtherGuildMemberGuids is filled for the generic-path empty check.
    bool TryHandleNamedOutgoing(PlayerbotAI* ai, Player* bot,
        ChatChannelSource chatChannelSource, bool isAiChat, bool isFromFreeBot,
        bool isMentioned, uint32 msgtype, ObjectGuid guid1,
        std::string const& message, std::string const& chanName, std::string const& name,
        std::vector<ObjectGuid>& namedOtherGuildMemberGuids);

    // Generic guild path: addressing pause, short follow-up routing, then
    // existing GuildMaxResponders. Returns true when this bot queued
    // context-only and the caller must return; false means fall through to
    // the ordinary QueueChatResponse.
    bool TryHandleGenericOutgoing(PlayerbotAI* ai, Player* bot,
        bool isAiChat, bool isFromFreeBot, bool isMentioned, bool wonInterjection,
        ChatChannelSource chatChannelSource, uint32 msgtype, ObjectGuid guid1,
        std::string const& message, std::string const& chanName, std::string const& name,
        std::vector<ObjectGuid> const& namedOtherGuildMemberGuids);
}

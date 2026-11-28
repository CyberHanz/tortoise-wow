#include "PlayerbotGuildConversation.h"

#include "playerbot/playerbot.h"
#include "playerbot/ChatHelper.h"
#include "playerbot/PlayerbotChatRegistry.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "Guild/Guild.h"
#include "Guild/GuildMgr.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <string>
#include <vector>

namespace
{
    bool IsShortGuildFollowUp(std::string const& message)
    {
        std::string normalized;
        normalized.reserve(message.size());
        bool pendingSpace = false;
        for (unsigned char c : message)
        {
            if (std::isalpha(c) != 0)
            {
                if (pendingSpace && !normalized.empty())
                    normalized.push_back(' ');
                normalized.push_back(static_cast<char>(std::tolower(c)));
                pendingSpace = false;
            }
            else if (!normalized.empty())
                pendingSpace = true;
        }

        return normalized == "wat" || normalized == "huh" || normalized == "waarom"
            || normalized == "what" || normalized == "why";
    }
}

bool PlayerbotGuildConversation::TryHandleNamedOutgoing(PlayerbotAI* ai, Player* bot,
    ChatChannelSource chatChannelSource, bool isAiChat, bool isFromFreeBot,
    bool isMentioned, uint32 msgtype, ObjectGuid guid1,
    std::string const& message, std::string const& chanName, std::string const& name,
    std::vector<ObjectGuid>& namedOtherGuildMemberGuids)
{
    namedOtherGuildMemberGuids.clear();

    if (!ai || !bot || !isAiChat || isFromFreeBot ||
        chatChannelSource != ChatChannelSource::SRC_GUILD)
        return false;

    uint32 const guildId = bot->GetGuildId();
    if (!guildId)
        return false;

    std::vector<ObjectGuid> guildMemberGuids;
    if (!sGuildMgr.GetGuildMemberGuidsSnapshot(
            guildId, guildMemberGuids))
        return false;

    auto collectNamedGuildMember = [&](Player* member)
    {
        if (!member || member->GetObjectGuid() == guid1)
            return;
        if (isMentioned && member == bot)
            return;

        if (ChatHelper::isNameMentioned(message, member->GetName()))
            namedOtherGuildMemberGuids.push_back(member->GetObjectGuid());
    };

    for (ObjectGuid const& memberGuid : guildMemberGuids)
    {
        if (memberGuid == bot->GetObjectGuid())
            continue;

        HashMapHolder<Player>::ReadGuard guard(
            HashMapHolder<Player>::GetLock());

        auto& players = HashMapHolder<Player>::GetContainer();
        auto itr = players.find(memberGuid);

        if (itr == players.end() || !itr->second)
            continue;

        // Player cannot disappear while collectNamedGuildMember uses it.
        collectNamedGuildMember(itr->second);
    }

    if (isMentioned)
    {
        if (namedOtherGuildMemberGuids.empty() &&
            !PlayerbotChatRegistry::IsRegistered(guid1))
        {
            PlayerbotChatRegistry::NoteGuildLastBotTarget(
                guildId, guid1.GetCounter(), bot->GetObjectGuid().GetCounter());
        }
        return false;
    }

    if (namedOtherGuildMemberGuids.size() == 1)
    {
        ObjectGuid guildAddressedGuid = namedOtherGuildMemberGuids.front();

        if (!PlayerbotChatRegistry::IsRegistered(guid1) &&
            PlayerbotChatRegistry::IsRegistered(guildAddressedGuid))
        {
            PlayerbotChatRegistry::NoteGuildLastBotTarget(
                guildId, guid1.GetCounter(), guildAddressedGuid.GetCounter());
        }

        if (!PlayerbotChatRegistry::IsRegistered(guid1) &&
            !PlayerbotChatRegistry::IsRegistered(guildAddressedGuid))
        {
            PlayerbotChatRegistry::NoteGuildAddressing(guildId, guid1, guildAddressedGuid);
        }

        bool wonGuildInterjection = false;
        std::vector<ObjectGuid> guildCandidateGuids;

        auto collectGuildCandidate = [&](Player* member)
        {
            if (!member || !GetBotAI(member))
                return;

            if (member->GetObjectGuid() == guid1 ||
                member->GetObjectGuid() == guildAddressedGuid)
                return;

            guildCandidateGuids.push_back(member->GetObjectGuid());
        };

        for (ObjectGuid const& memberGuid : guildMemberGuids)
        {
            HashMapHolder<Player>::ReadGuard guard(
                HashMapHolder<Player>::GetLock());

            auto& players = HashMapHolder<Player>::GetContainer();
            auto itr = players.find(memberGuid);

            if (itr == players.end() || !itr->second)
                continue;

            // Player cannot disappear while collectGuildCandidate uses it.
            collectGuildCandidate(itr->second);
        }

        if (!guildCandidateGuids.empty())
        {
            const time_t messageEpoch = time(nullptr);

            std::string gateKey =
                std::to_string(guid1.GetCounter()) + "|" + message + "|" +
                std::to_string(static_cast<uint32>(chatChannelSource)) + "|" +
                std::to_string(messageEpoch) + "|guildgate";

            uint32 gateRoll =
                static_cast<uint32>(std::hash<std::string>()(gateKey) % 100);

            if (gateRoll < sPlayerbotAIConfig.partyInterjectionChance)
            {
                ObjectGuid winnerGuid = guildCandidateGuids.front();

                std::string firstWinnerKey =
                    std::to_string(guid1.GetCounter()) + "|" + message + "|" +
                    std::to_string(static_cast<uint32>(chatChannelSource)) + "|" +
                    std::to_string(messageEpoch) + "|" +
                    std::to_string(winnerGuid.GetCounter()) + "|guildwinner";

                uint64 bestScore = std::hash<std::string>()(firstWinnerKey);

                for (size_t i = 1; i < guildCandidateGuids.size(); ++i)
                {
                    ObjectGuid const& candidate = guildCandidateGuids[i];

                    std::string winnerKey =
                        std::to_string(guid1.GetCounter()) + "|" + message + "|" +
                        std::to_string(static_cast<uint32>(chatChannelSource)) + "|" +
                        std::to_string(messageEpoch) + "|" +
                        std::to_string(candidate.GetCounter()) + "|guildwinner";

                    uint64 score = std::hash<std::string>()(winnerKey);
                    if (score > bestScore)
                    {
                        bestScore = score;
                        winnerGuid = candidate;
                    }
                }

                if (winnerGuid == bot->GetObjectGuid())
                {
                    time_t lastInterjection =
                        ai->GetAiObjectContext()->GetValue<time_t>(
                            "last said", "interjection")->Get();

                    if (time(0) >= lastInterjection)
                    {
                        ai->GetAiObjectContext()->GetValue<time_t>(
                            "last said", "interjection")->Set(
                                time(0) + urand(45, 90));

                        wonGuildInterjection = true;
                    }
                }
            }
        }

        if (!wonGuildInterjection)
        {
            ai->QueueChatContext(msgtype, guid1, message, chanName, name);
            return true;
        }

        MANGOS_ASSERT(!message.empty());
        ai->QueueChatResponse(msgtype, guid1, guildAddressedGuid, message, chanName, name, isAiChat, true);
        ai->GetAiObjectContext()->GetValue<time_t>("last said", "chat")->Set(time(0) + urand(5, 25));
        return true;
    }

    if (!namedOtherGuildMemberGuids.empty())
    {
        ai->QueueChatContext(msgtype, guid1, message, chanName, name);
        return true;
    }

    return false;
}

bool PlayerbotGuildConversation::TryHandleGenericOutgoing(PlayerbotAI* ai, Player* bot,
    bool isAiChat, bool isFromFreeBot, bool isMentioned, bool wonInterjection,
    ChatChannelSource chatChannelSource, uint32 msgtype, ObjectGuid guid1,
    std::string const& message, std::string const& chanName, std::string const& name,
    std::vector<ObjectGuid> const& namedOtherGuildMemberGuids)
{
    if (!ai || !bot || !isAiChat || isFromFreeBot || isMentioned ||
        chatChannelSource != ChatChannelSource::SRC_GUILD ||
        wonInterjection || !namedOtherGuildMemberGuids.empty())
        return false;

    PlayerbotChatRegistry::GuildResponderSnapshot snapshot =
        PlayerbotChatRegistry::GetGuildResponders(
            bot->GetObjectGuid().GetCounter(), sPlayerbotAIConfig.llmEnabled);

    if (PlayerbotChatRegistry::IsGuildAddressingPaused(snapshot.guildId, guid1.GetCounter()))
    {
        ai->QueueChatContext(msgtype, guid1, message, chanName, name);
        return true;
    }

    bool routedShortFollowUp = false;
    if (IsShortGuildFollowUp(message))
    {
        uint32 const lastBot = PlayerbotChatRegistry::GetGuildLastBotTarget(
            snapshot.guildId, guid1.GetCounter());
        bool lastBotEligible = false;
        if (lastBot)
        {
            for (uint32 candidateCounter : snapshot.candidates)
            {
                if (candidateCounter == lastBot)
                {
                    lastBotEligible = true;
                    break;
                }
            }
        }

        if (lastBotEligible)
        {
            if (lastBot != bot->GetObjectGuid().GetCounter())
            {
                ai->QueueChatContext(msgtype, guid1, message, chanName, name);
                return true;
            }
            routedShortFollowUp = true;
        }
    }

    if (!routedShortFollowUp && sPlayerbotAIConfig.guildMaxResponders &&
        snapshot.candidates.size() > sPlayerbotAIConfig.guildMaxResponders)
    {
        std::vector<std::pair<uint64, uint32>> scored;
        scored.reserve(snapshot.candidates.size());
        for (uint32 candidateCounter : snapshot.candidates)
        {
            std::string key =
                std::to_string(guid1.GetCounter()) + "|" + message + "|" +
                chanName + "|" + std::to_string(snapshot.guildId) + "|" +
                std::to_string(candidateCounter) + "|guildresponder";
            scored.emplace_back(std::hash<std::string>()(key), candidateCounter);
        }

        std::partial_sort(scored.begin(),
            scored.begin() + sPlayerbotAIConfig.guildMaxResponders, scored.end(),
            [](std::pair<uint64, uint32> const& a, std::pair<uint64, uint32> const& b)
            {
                if (a.first != b.first)
                    return a.first > b.first;
                return a.second > b.second;
            });

        bool selected = false;
        for (size_t i = 0; i < sPlayerbotAIConfig.guildMaxResponders; ++i)
        {
            if (scored[i].second == bot->GetObjectGuid().GetCounter())
            {
                selected = true;
                break;
            }
        }

        if (!selected)
        {
            ai->QueueChatContext(msgtype, guid1, message, chanName, name);
            return true;
        }
    }

    return false;
}

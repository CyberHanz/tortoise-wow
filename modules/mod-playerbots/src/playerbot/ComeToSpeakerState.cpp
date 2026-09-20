#include "playerbot/playerbot.h"
#include "ComeToSpeakerState.h"
#include "playerbot/PlayerbotAI.h"
#include "playerbot/strategy/AiObjectContext.h"

#include <sstream>

using namespace ai;

namespace
{
    // Single combined AI_VALUE name -- the "::" qualifier is embedded
    // directly, exactly like PlayerbotChatAI.cpp's existing
    // "manual string::llmcontext_lastitem" convention. One slot per bot: a
    // bot can only have one pending "come to speaker" travel at a time, so
    // unlike the item/quest caches this needs no further per-conversation
    // qualifier.
    const std::string STATE_KEY = "manual string::come_to_speaker";

    std::string Encode(const ComeToSpeakerState::Pending& pending)
    {
        std::ostringstream out;
        out << pending.speakerGuid << '|' << (int64)pending.expiresAt << '|' << pending.failedAttempts;
        return out.str();
    }

    bool Decode(const std::string& raw, ComeToSpeakerState::Pending& out)
    {
        if (raw.empty())
            return false;

        size_t p1 = raw.find('|');
        if (p1 == std::string::npos)
            return false;

        size_t p2 = raw.find('|', p1 + 1);
        if (p2 == std::string::npos)
            return false;

        try
        {
            out.speakerGuid = std::stoull(raw.substr(0, p1));
            out.expiresAt = (time_t)std::stoll(raw.substr(p1 + 1, p2 - p1 - 1));
            out.failedAttempts = (uint32)std::stoul(raw.substr(p2 + 1));
        }
        catch (const std::exception&)
        {
            // Malformed/foreign content in the slot -- treat as "nothing
            // pending" rather than propagating a parse exception into the
            // bot's tick.
            return false;
        }

        return true;
    }
}

void ComeToSpeakerState::Set(PlayerbotAI* ai, uint64 speakerGuid, time_t expiresAt)
{
    Pending pending;
    pending.speakerGuid = speakerGuid;
    pending.expiresAt = expiresAt;
    pending.failedAttempts = 0;

    ai->GetAiObjectContext()->GetValue<std::string>(STATE_KEY)->Set(Encode(pending));
}

bool ComeToSpeakerState::Get(PlayerbotAI* ai, Pending& out)
{
    std::string raw = ai->GetAiObjectContext()->GetValue<std::string>(STATE_KEY)->Get();
    return Decode(raw, out);
}

void ComeToSpeakerState::SetFailedAttempts(PlayerbotAI* ai, uint32 failedAttempts)
{
    Pending pending;
    if (!Get(ai, pending))
        return;

    pending.failedAttempts = failedAttempts;
    ai->GetAiObjectContext()->GetValue<std::string>(STATE_KEY)->Set(Encode(pending));
}

void ComeToSpeakerState::Clear(PlayerbotAI* ai)
{
    ai->GetAiObjectContext()->GetValue<std::string>(STATE_KEY)->Reset();
}

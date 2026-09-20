#include "playerbot/playerbot.h"
#include "ComeToPlayerAction.h"
#include "playerbot/ComeToSpeakerState.h"
#include "playerbot/ComeToSpeakerChecks.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/PlayerbotAIConfig.h"

using namespace ai;

namespace
{
    // After this many consecutive Follow()/MoveTo() failures the
    // destination is treated as unreachable -- "geen geldige route / ...
    // ontoegankelijk => opdracht netjes annuleren en melden" (Hans).
    // ComeToOnceStrategy's only trigger ("often") fires roughly every few
    // ticks rather than every single one, so this is a small number of real
    // movement attempts, not a tight per-tick budget.
    const uint32 MAX_FAILED_ATTEMPTS = 5;
}

bool ComeToPlayerAction::isUseful()
{
    if (!ai->CanMove())
        return false;

    ComeToSpeakerState::Pending pending;
    if (!ComeToSpeakerState::Get(ai, pending))
        return false; // nothing pending for this bot

    if (time(nullptr) > pending.expiresAt)
    {
        Stop(); // timeout -- state wissen, no message (speaker may be long gone)
        return false;
    }

    Player* speaker = ComeToSpeakerChecks::ResolveSpeaker(pending.speakerGuid);
    if (!speaker)
    {
        Stop(); // offline -- state wissen
        return false;
    }

    ComeToSpeakerChecks::Verdict verdict = ComeToSpeakerChecks::Evaluate(bot, speaker);
    if (verdict != ComeToSpeakerChecks::Verdict::Allowed)
    {
        Tell(speaker, ComeToSpeakerChecks::ReasonText(verdict));
        Stop();
        return false;
    }

    if (sServerFacade.GetDistance2d(bot, speaker) <= sPlayerbotAIConfig.contactDistance)
    {
        Stop(); // arrived -- close enough, stop and clear state
        return false;
    }

    if (pending.failedAttempts >= MAX_FAILED_ATTEMPTS)
    {
        Tell(speaker, "Ik kan geen weg naar je vinden.");
        Stop();
        return false;
    }

    return true;
}

bool ComeToPlayerAction::Execute(Event& event)
{
    ComeToSpeakerState::Pending pending;
    if (!ComeToSpeakerState::Get(ai, pending))
        return false;

    Player* speaker = ComeToSpeakerChecks::ResolveSpeaker(pending.speakerGuid);
    if (!speaker)
        return false; // cleaned up on the next isUseful() pass

    bool moved = Follow(speaker);
    ComeToSpeakerState::SetFailedAttempts(ai, moved ? 0 : pending.failedAttempts + 1);
    return moved;
}

void ComeToPlayerAction::Stop()
{
    ComeToSpeakerState::Clear(ai);

    if (ai->HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))
        ai->ChangeStrategy("-come to once", BotState::BOT_STATE_NON_COMBAT);
}

void ComeToPlayerAction::Tell(Player* speaker, const std::string& text)
{
    if (!text.empty())
        ai->TellPlayerNoFacing(speaker, text, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
}

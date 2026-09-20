#include "playerbot/playerbot.h"
#include "ComeToSpeakerCommand.h"
#include "ComeToSpeakerState.h"
#include "ChatHelper.h"
#include "ObjectAccessor.h"

#include <boost/algorithm/string.hpp>
#include <vector>

using namespace ai;

namespace
{
    // How long a "kom naar mij toe" request stays valid from the moment it
    // is accepted -- ComeToPlayerAction::isUseful() (strategy/actions/)
    // clears the state and stops once this elapses, even mid-journey.
    const uint32 COME_TO_SPEAKER_TIMEOUT_SECONDS = 600; // 10 minutes

    const std::vector<std::string>& TriggerPhrases()
    {
        static const std::vector<std::string> phrases = { "kom naar mij toe", "kom hierheen", "zoek me op" };
        return phrases;
    }

    bool ContainsTriggerPhrase(const std::string& msg)
    {
        for (const std::string& phrase : TriggerPhrases())
            if (ChatHelper::isNameMentioned(msg, phrase))
                return true;
        return false;
    }

    // Cancel phrases for TryHandleCancel() below (2026-09-19, Hans). None of
    // these is a substring of any phrase in TriggerPhrases() above (in
    // particular "kom niet meer naar mij toe" does NOT contain "kom naar mij
    // toe" as a contiguous phrase -- isNameMentioned() requires an exact
    // contiguous match, so the "niet meer" in the middle already keeps the
    // two trigger sets apart without any extra guard here).
    const std::vector<std::string>& CancelTriggerPhrases()
    {
        static const std::vector<std::string> phrases = { "stop met volgen", "kom niet meer naar mij toe", "laat maar" };
        return phrases;
    }

    bool ContainsCancelTriggerPhrase(const std::string& msg)
    {
        for (const std::string& phrase : CancelTriggerPhrases())
            if (ChatHelper::isNameMentioned(msg, phrase))
                return true;
        return false;
    }

    // Party guard for TryHandle() below (2026-09-19, Hans). Existing
    // Group + PlayerbotAI::IsRealPlayer() checks only, nothing new:
    //  - bot has no group at all -> false (existing behaviour, unaffected).
    //  - bot's group has no OTHER real player (e.g. an all-bot group, or
    //    the bot's only real member is the sender) -> false, never blocks.
    //  - bot's group has another real player AND `sender` is not a member
    //    of that same group -> true, TryHandle() refuses with a short
    //    reply. Sender being IN the group (even alongside other real
    //    players) is always allowed.
    bool BotMustStayWithGroup(PlayerbotAI* ai, Player* bot, Player* sender)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return false;

        if (group->IsMember(sender->GetObjectGuid()))
            return false;

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot)
                continue;

            if (ai->IsRealPlayer(member))
                return true;
        }

        return false;
    }

    // Strips a single optional leading vocative address ("Naam, "/"Naam: ")
    // and returns the captured word, or an empty string if none was
    // present. This is a deliberate, small, self-contained copy of the same
    // logic ChatHelper::detectMemoryTrigger() (ChatHelper.cpp) already uses
    // for its own addressedName -- kept local to this file rather than
    // factored out of ChatHelper, so this feature's chat-command scope adds
    // nothing to ChatHelper.cpp/.h.
    std::string ExtractLeadingVocative(const std::string& message)
    {
        std::string working = message;
        boost::trim(working);

        size_t commaPos = working.find_first_of(",:");
        if (commaPos == std::string::npos || commaPos == 0 || commaPos > 24)
            return std::string();

        std::string lead = working.substr(0, commaPos);
        bool leadIsWord = std::all_of(lead.begin(), lead.end(), [](unsigned char c) { return std::isalpha(c) != 0 || c == '\''; });
        if (!leadIsWord)
            return std::string();

        return lead;
    }
}

bool ComeToSpeakerCommand::TryHandle(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name)
{
    if (!ContainsTriggerPhrase(msg))
        return false;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai)
        return false;

    // ABSOLUTE GUARD 1 (who): re-derive the sender from guid1 independently
    // of whatever already let this message reach ChatReplyDo(), and require
    // a real player -- bot-authored chat can never start a travel command.
    Player* sender = sObjectAccessor.FindPlayer(ObjectGuid(HIGHGUID_PLAYER, guid1));
    if (!sender || !ai->IsRealPlayer(sender) || sender == bot)
        return false;

    // ABSOLUTE GUARD 2 (which bot): a broadcast-channel message (party/
    // guild/raid/say/yell) independently reaches every bot's own
    // ChatReplyDo() call for the exact same text. Without an addressing
    // check every such bot would treat "kom naar mij toe" as addressed to
    // itself and ALL of them would leave. So, for every channel except
    // whisper (already bot-specific by construction), this bot's own name
    // must exactly match the message's leading vocative -- never a scan for
    // the bot's name anywhere in the message. A message with no leading
    // vocative at all is left unhandled for every bot -- conservative by
    // design, never guessed.
    if (chatChannelSource != ChatChannelSource::SRC_WHISPER)
    {
        std::string addressedName = ExtractLeadingVocative(msg);
        if (addressedName.empty() || !boost::iequals(addressedName, bot->GetName()))
            return false;
    }

    // ABSOLUTE GUARD 3 (party, 2026-09-19, Hans): bot + sender in the same
    // party -> allowed. Bot and sender both partyless -> allowed (existing
    // behaviour, BotMustStayWithGroup() returns false with no group). Bot
    // partied with another REAL player while sender is outside that party
    // -> refuse with a short reply; the command is otherwise valid (guards
    // 1-2 passed) so, unlike those silent guards, this one does answer.
    // Deliberately only in TryHandle() -- the cancel path is untouched.
    //
    // Returns true (not false) on refusal: TryHandle()'s caller
    // (ChatReplyDo() in strategy/actions/PlayerbotChatAI.cpp) treats a true
    // return as "fully handled, don't also run the ordinary LLM reply for
    // this turn" -- exactly like a successful accept just below. `false`
    // here would (and, before this fix, did) let ChatReplyDo() fall through
    // into the LLM path right after this refusal already answered. No
    // ComeToSpeakerState is set and no strategy is (de)activated either way
    // -- only the reply-suppression semantics of the return value change.
    if (BotMustStayWithGroup(ai, bot, sender))
    {
        ai->TellPlayerNoFacing(sender, "Ik blijf bij mijn groep.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }

    ComeToSpeakerState::Set(ai, sender->GetObjectGuid().GetRawValue(), time(nullptr) + COME_TO_SPEAKER_TIMEOUT_SECONDS);

    if (!ai->HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))
        ai->ChangeStrategy("+come to once", BotState::BOT_STATE_NON_COMBAT);

    ai->TellPlayerNoFacing(sender, "Ik kom naar je toe.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

    return true;
}

bool ComeToSpeakerCommand::TryHandleCancel(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name)
{
    if (!ContainsCancelTriggerPhrase(msg))
        return false;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai)
        return false;

    // Checked BEFORE either guard below, and deliberately first: "laat maar"
    // is an everyday Dutch phrase used for all sorts of unrelated things, so
    // this must be a strict no-op -- not even the sender/addressing guards
    // run -- whenever this bot has no pending come-to-speaker travel to
    // begin with. This is what keeps normal chat/party/follow AI completely
    // unaffected by this feature.
    ComeToSpeakerState::Pending pending;
    if (!ComeToSpeakerState::Get(ai, pending))
        return false;

    // ABSOLUTE GUARD 1 (who): identical to TryHandle() above -- re-derive
    // the sender independently of whatever already let this message reach
    // ChatReplyDo(), and require a real player.
    Player* sender = sObjectAccessor.FindPlayer(ObjectGuid(HIGHGUID_PLAYER, guid1));
    if (!sender || !ai->IsRealPlayer(sender) || sender == bot)
        return false;

    // ABSOLUTE GUARD 2 (which bot): identical addressing-scope rule as
    // TryHandle() -- whisper is already bot-specific by construction; every
    // other channel requires this bot's own name as the message's exact
    // leading vocative, never a scan for the name anywhere in the message.
    if (chatChannelSource != ChatChannelSource::SRC_WHISPER)
    {
        std::string addressedName = ExtractLeadingVocative(msg);
        if (addressedName.empty() || !boost::iequals(addressedName, bot->GetName()))
            return false;
    }

    // Only this feature's own state is touched here -- mirrors exactly what
    // ComeToPlayerAction::Stop() (strategy/actions/ComeToPlayerAction.cpp)
    // does, kept as a small local duplicate rather than exposing Stop()
    // across files, so normal party/follow AI (which never went through
    // ComeToSpeakerState/"come to once" to begin with) is untouched.
    ComeToSpeakerState::Clear(ai);

    if (ai->HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))
        ai->ChangeStrategy("-come to once", BotState::BOT_STATE_NON_COMBAT);

    ai->TellPlayerNoFacing(sender, "Oké, ik kom niet meer.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

    return true;
}

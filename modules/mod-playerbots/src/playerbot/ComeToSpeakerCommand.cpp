#include "playerbot/playerbot.h"
#include "ComeToSpeakerCommand.h"
#include "ComeToSpeakerState.h"
#include "ObjectAccessor.h"
#include "Group/Group.h"
#include "SocialMgr.h"
#include "World.h"

#include <boost/algorithm/string.hpp>
#include <cctype>
#include <initializer_list>
#include <vector>

using namespace ai;

namespace
{
    // How long a "kom naar mij toe" request stays valid from the moment it
    // is accepted -- ComeToPlayerAction::isUseful() (strategy/actions/)
    // clears the state and stops once this elapses, even mid-journey.
    const uint32 COME_TO_SPEAKER_TIMEOUT_SECONDS = 600; // 10 minutes

    enum class GroupHandoffResult : uint32
    {
        None = 0,
        Success = 1,
        NotLeader = 2,
        GroupFull = 3,
        Battleground = 4,
        MustStay = 5,
        Faction = 6,
        Hardcore = 7,
        Ignored = 8,
        Failed = 9,
        SuccessJoined = 10
    };

    enum class LeaveHandoffResult : uint32
    {
        None = 0,
        Success = 1,
        Skipped = 2
    };

    // Lowercase letters kept; everything else (spaces, digits, ?!.,) becomes
    // a single space so "Kom je naar me toe, Dolo?" tokenises the same as
    // "kom je naar me toe dolo".
    std::string NormalizeChatWords(const std::string& text)
    {
        std::string out;
        out.reserve(text.size());
        bool pendingSpace = false;
        for (unsigned char c : text)
        {
            if (std::isalpha(c) != 0 || c == '\'')
            {
                if (pendingSpace && !out.empty())
                    out.push_back(' ');
                out.push_back(static_cast<char>(std::tolower(c)));
                pendingSpace = false;
            }
            else
                pendingSpace = !out.empty();
        }
        return out;
    }

    std::vector<std::string> ChatWords(const std::string& text)
    {
        std::vector<std::string> words;
        std::string normalized = NormalizeChatWords(text);
        if (!normalized.empty())
            boost::split(words, normalized, boost::is_any_of(" "), boost::token_compress_on);
        return words;
    }

    bool SequenceAt(const std::vector<std::string>& words, size_t i, std::initializer_list<const char*> sequence)
    {
        const size_t n = sequence.size();
        if (!n || i + n > words.size())
            return false;

        size_t j = 0;
        for (const char* token : sequence)
        {
            if (words[i + j] != token)
                return false;
            ++j;
        }
        return true;
    }

    bool ContainsWordSequence(const std::vector<std::string>& words, std::initializer_list<const char*> sequence)
    {
        const size_t n = sequence.size();
        if (!n || words.size() < n)
            return false;

        for (size_t i = 0; i + n <= words.size(); ++i)
        {
            if (SequenceAt(words, i, sequence))
                return true;
        }
        return false;
    }

    // English "come to me" is a suffix of "don't come to me". Skip a match
    // whose previous token is don't/dont so a cancel cannot start travel.
    bool ContainsEnglishComeRequest(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (i > 0 && (words[i - 1] == "don't" || words[i - 1] == "dont"))
                continue;
            if (SequenceAt(words, i, { "come", "over", "to", "me" })
                || SequenceAt(words, i, { "come", "to", "me" }))
                return true;
        }
        return false;
    }

    bool IsDutchComeAlongVerb(const std::string& word)
    {
        return word == "ga" || word == "kom" || word == "wil" || word == "kan" || word == "kun";
    }

    bool IsDutchPluralComeAlongVerb(const std::string& word)
    {
        return word == "gaan" || word == "komen" || word == "willen" || word == "kunnen";
    }

    bool IsDutchComeAlongFiller(const std::string& word)
    {
        return word == "toch" || word == "weer" || word == "even" || word == "eens"
            || word == "alsjeblieft" || word == "wel" || word == "ook";
    }

    bool MatchComeAlongTail(const std::vector<std::string>& words, size_t k)
    {
        while (k < words.size() && IsDutchComeAlongFiller(words[k]))
            ++k;
        if (k + 1 < words.size() && words[k] == "met" && (words[k + 1] == "me" || words[k + 1] == "mij"))
        {
            k += 2;
            while (k < words.size() && IsDutchComeAlongFiller(words[k]))
                ++k;
        }
        return k < words.size() && (words[k] == "mee" || words[k] == "meekomen");
    }

    // Singular: "kom/ga/wil/kan/kun (je) [fillers] [met me/mij] mee".
    // Plural: "gaan/komen/willen/kunnen jullie [fillers] [met me/mij] mee".
    // "jullie" is required after a plural verb so "gaan morgen mee" stays a
    // statement. Fillers are only toch/weer/even/eens/alsjeblieft/wel/ook --
    // "vaak"/"morgen"/"hem" stay in the way. "gaat" is not a request verb.
    bool ContainsDutchComeAlongRequest(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (IsDutchPluralComeAlongVerb(words[i]))
            {
                size_t k = i + 1;
                if (k >= words.size() || words[k] != "jullie")
                    continue;
                if (MatchComeAlongTail(words, k + 1))
                    return true;
                continue;
            }

            if (!IsDutchComeAlongVerb(words[i]))
                continue;

            size_t k = i + 1;
            if (k < words.size() && words[k] == "je")
                ++k;
            if (MatchComeAlongTail(words, k))
                return true;
        }
        return false;
    }

    bool IsDutchHoeftNietFiller(const std::string& word)
    {
        return word == "toch" || word == "even" || word == "eens" || word == "alsjeblieft" || word == "ook";
    }

    bool MatchComeToSpeakerCancelMeaning(const std::vector<std::string>& words, size_t k)
    {
        if (k >= words.size())
            return false;
        if (words[k] == "mee" || words[k] == "meekomen" || words[k] == "komen")
            return true;
        if (k + 1 < words.size() && words[k] == "te" && words[k + 1] == "komen")
            return true;
        if (k + 3 < words.size()
            && words[k] == "naar"
            && (words[k + 1] == "me" || words[k + 1] == "mij")
            && words[k + 2] == "toe")
        {
            if (k + 3 < words.size() && words[k + 3] == "komen")
                return true;
            if (k + 4 < words.size() && words[k + 3] == "te" && words[k + 4] == "komen")
                return true;
        }
        return false;
    }

    // "je hoeft [toch] niet [meer] ..." / "jullie hoeven [toch] niet [meer] ...".
    // "je"/"jullie" is required so "hij hoeft niet mee" cannot cancel. "wel"
    // is not skipped here -- "je hoeft wel mee" is not a cancel.
    bool ContainsDutchHoeftNietCancel(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i + 2 < words.size(); ++i)
        {
            size_t k = i;
            if (words[i] == "je" && words[i + 1] == "hoeft")
                k = i + 2;
            else if (words[i] == "jullie" && words[i + 1] == "hoeven")
                k = i + 2;
            else
                continue;

            while (k < words.size() && IsDutchHoeftNietFiller(words[k]))
                ++k;
            if (k >= words.size() || words[k] != "niet")
                continue;
            ++k;
            if (k < words.size() && words[k] == "meer")
                ++k;
            if (MatchComeToSpeakerCancelMeaning(words, k))
                return true;
        }
        return false;
    }

    // Imperative "blijf [maar] weg/daar/hier/waar je bent" and
    // "blijf daar/hier maar". "blijf je ..." is a question, not a cancel.
    bool ContainsDutchBlijfCancel(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (words[i] != "blijf")
                continue;

            size_t k = i + 1;
            if (k >= words.size())
                continue;

            if (k + 1 < words.size() && (words[k] == "daar" || words[k] == "hier") && words[k + 1] == "maar")
                return true;

            if (words[k] == "maar")
                ++k;
            if (k >= words.size())
                continue;
            if (words[k] == "weg" || words[k] == "daar" || words[k] == "hier")
                return true;
            if (k + 2 < words.size() && words[k] == "waar" && words[k + 1] == "je" && words[k + 2] == "bent")
                return true;
        }
        return false;
    }

    bool IsKnownPlayerbotAddressee(const std::string& token, const std::string& selfName);

    bool IsDutchWegCancelFiller(const std::string& word)
    {
        return word == "ook" || word == "maar";
    }

    bool MatchWegAfterFillers(const std::vector<std::string>& words, size_t k)
    {
        while (k < words.size() && IsDutchWegCancelFiller(words[k]))
            ++k;
        return k < words.size() && words[k] == "weg";
    }

    // "ga [ook|maar]* weg" -- "ga weg" / "ga maar weg" / "ga ook weg" /
    // "ga ook maar weg". Not "ga je weg?" (je is not a filler). "allemaal"
    // is handled separately so this does not become a guild-wide command.
    bool ContainsDutchGaWegCancel(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (words[i] != "ga")
                continue;
            if (MatchWegAfterFillers(words, i + 1))
                return true;
        }
        return false;
    }

    // "blijf/ga allemaal [ook|maar]* weg". No bot name required -- each bot
    // that already has ComeToSpeaker for THIS speaker handles it via the
    // existing per-bot cancel path. "blijf maar weg" without "allemaal"
    // stays ordinary chat (addressing still requires a name).
    bool ContainsDutchAllemaalWegCancel(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i < words.size(); ++i)
        {
            if (words[i] != "blijf" && words[i] != "ga")
                continue;
            size_t k = i + 1;
            if (k >= words.size() || words[k] != "allemaal")
                continue;
            if (MatchWegAfterFillers(words, k + 1))
                return true;
        }
        return false;
    }

    // "dolo ook weg" / "dolo ook maar weg" after an explicit bot-name prefix.
    // "dolo is ook weg" does not match: "is" ends the name list before "ook".
    bool ContainsDutchNamedOokWegCancel(const std::vector<std::string>& words)
    {
        size_t i = 0;
        bool sawName = false;
        while (i < words.size())
        {
            if (words[i] == "en")
            {
                if (!sawName)
                    break;
                ++i;
                continue;
            }
            if (!IsKnownPlayerbotAddressee(words[i], std::string()))
                break;
            sawName = true;
            ++i;
        }
        if (!sawName || i >= words.size() || words[i] != "ook")
            return false;
        ++i;
        if (i < words.size() && words[i] == "maar")
            ++i;
        return i < words.size() && words[i] == "weg";
    }

    // "kom niet" -- not "kom je niet mee" (je sits between kom and niet).
    bool ContainsDutchKomNietCancel(const std::vector<std::string>& words)
    {
        for (size_t i = 0; i + 1 < words.size(); ++i)
        {
            if (words[i] == "kom" && words[i + 1] == "niet")
                return true;
        }
        return false;
    }

    // Come-request phrases. Consecutive tokens only -- "kom niet meer naar
    // mij toe" does not contain "kom naar mij toe" as a contiguous sequence,
    // so cancel stays distinct. Optional "je" covers "kom je naar me toe".
    // "can you come (over) to me" is covered by the English sequences.
    bool ContainsTriggerPhrase(const std::string& msg)
    {
        const std::vector<std::string> words = ChatWords(msg);
        return ContainsWordSequence(words, { "kom", "naar", "mij", "toe" })
            || ContainsWordSequence(words, { "kom", "naar", "me", "toe" })
            || ContainsWordSequence(words, { "kom", "je", "naar", "mij", "toe" })
            || ContainsWordSequence(words, { "kom", "je", "naar", "me", "toe" })
            || ContainsWordSequence(words, { "kom", "hierheen" })
            || ContainsWordSequence(words, { "zoek", "me", "op" })
            || ContainsDutchComeAlongRequest(words)
            || ContainsEnglishComeRequest(words);
    }

    bool ContainsCancelTriggerPhrase(const std::string& msg)
    {
        const std::vector<std::string> words = ChatWords(msg);
        return ContainsWordSequence(words, { "stop", "met", "volgen" })
            || ContainsWordSequence(words, { "stop", "met", "komen" })
            || ContainsWordSequence(words, { "stop", "met", "naar", "me", "toe", "komen" })
            || ContainsWordSequence(words, { "stop", "met", "naar", "mij", "toe", "komen" })
            || ContainsWordSequence(words, { "stop", "naar", "me", "toe", "te", "komen" })
            || ContainsWordSequence(words, { "stop", "naar", "mij", "toe", "te", "komen" })
            || ContainsWordSequence(words, { "kom", "niet", "meer", "naar", "mij", "toe" })
            || ContainsWordSequence(words, { "kom", "niet", "meer", "naar", "me", "toe" })
            || ContainsDutchHoeftNietCancel(words)
            || ContainsDutchBlijfCancel(words)
            || ContainsDutchGaWegCancel(words)
            || ContainsDutchAllemaalWegCancel(words)
            || ContainsDutchNamedOokWegCancel(words)
            || ContainsDutchKomNietCancel(words)
            || ContainsWordSequence(words, { "stop" })
            || ContainsWordSequence(words, { "laat", "maar" })
            || ContainsWordSequence(words, { "stop", "following" })
            || ContainsWordSequence(words, { "stop", "coming" })
            || ContainsWordSequence(words, { "stop", "coming", "to", "me" })
            || ContainsWordSequence(words, { "stop", "coming", "over", "to", "me" })
            || ContainsWordSequence(words, { "don't", "come", "to", "me" })
            || ContainsWordSequence(words, { "dont", "come", "to", "me" })
            || ContainsWordSequence(words, { "don't", "come", "over", "to", "me" })
            || ContainsWordSequence(words, { "dont", "come", "over", "to", "me" })
            || ContainsWordSequence(words, { "never", "mind" });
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

    bool IsBattlegroundGroup(Group* group)
    {
        return group && group->isBGGroup();
    }

    bool InSameOrdinaryGroup(Player* bot, Player* requester)
    {
        Group* group = bot->GetGroup();
        if (!group || IsBattlegroundGroup(group))
            return false;
        if (requester->GetGroup() != group)
            return false;
        return group->IsMember(requester->GetObjectGuid());
    }

    const char* FailureText(GroupHandoffResult result)
    {
        switch (result)
        {
            case GroupHandoffResult::NotLeader:     return "Ik kan je groep niet joinen, je mag niet uitnodigen.";
            case GroupHandoffResult::GroupFull:     return "Je groep is vol.";
            case GroupHandoffResult::Battleground:  return "Ik kan niet naar een slagveld of arena komen.";
            case GroupHandoffResult::MustStay:      return "Ik blijf bij mijn groep.";
            case GroupHandoffResult::Faction:       return "We kunnen geen groep vormen.";
            case GroupHandoffResult::Hardcore:      return "We kunnen geen groep vormen.";
            case GroupHandoffResult::Ignored:       return "Ik kan je groep niet joinen.";
            default:                                return "Ik kon geen groep maken.";
        }
    }

    void WhisperToRequester(PlayerbotAI* ai, Player* requester, char const* text)
    {
        if (!ai || !requester || !text)
            return;

        Player* bot = ai->GetBot();
        if (!bot)
            return;

        bot->Whisper(text, LANG_UNIVERSAL, requester->GetObjectGuid());
    }

    void WhisperFailure(PlayerbotAI* ai, Player* requester, GroupHandoffResult result)
    {
        WhisperToRequester(ai, requester, FailureText(result));
    }

    uint64 ComeToSpeakerOwnerGuid(PlayerbotAI* ai, bool hasTravel, const ComeToSpeakerState::Pending& pending)
    {
        if (hasTravel)
            return pending.requesterGuid ? pending.requesterGuid : pending.speakerGuid;
        return ai->PeekComeToSpeakerGroupRequest();
    }

    bool ComeToSpeakerBelongsToSender(PlayerbotAI* ai, Player* sender, bool hasTravel, const ComeToSpeakerState::Pending& pending)
    {
        if (!ai || !sender)
            return false;
        uint64 const owner = ComeToSpeakerOwnerGuid(ai, hasTravel, pending);
        return owner && owner == sender->GetObjectGuid().GetRawValue();
    }

    // Starts travel and sends the party confirmation. Caller must already
    // have verified bot and speaker share the same ordinary group.
    // autoGrouped is true only when ComeToSpeaker created or joined that group.
    void StartComeToSpeaker(PlayerbotAI* ai, Player* speaker, bool autoGrouped)
    {
        uint64 speakerGuid = speaker->GetObjectGuid().GetRawValue();
        ComeToSpeakerState::Set(ai, speakerGuid, time(nullptr) + COME_TO_SPEAKER_TIMEOUT_SECONDS, autoGrouped, speakerGuid);

        if (!ai->HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("+come to once", BotState::BOT_STATE_NON_COMBAT);

        ai->TellPlayerNoFacing(speaker, "Ik kom naar je toe.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }

    // True when `token` is this bot's own name or an online playerbot's
    // name (GetBotAI). Real-player names and ordinary words are not
    // addressees -- "dolo en ravanne" can name two bots, "dolo denkt dat"
    // stops at "denkt".
    bool IsKnownPlayerbotAddressee(const std::string& token, const std::string& selfName)
    {
        if (token.empty() || token == "en")
            return false;
        if (token == selfName)
            return true;

        Player* other = sObjectAccessor.FindPlayerByName(token.c_str());
        return other && GetBotAI(other);
    }

    // Non-whisper addressing: the bot's name as first or last word
    // ("dolo kom naar me toe" / "kom naar me toe dolo?"), OR in a leading
    // explicit addressee list of known playerbot names separated by "en"
    // (commas already became spaces): "dolo en ravanne gaan jullie mee".
    // Each bot only checks its own name against that prefix -- Malurith is
    // not in {dolo, ravanne} and does not handle the command. Not a scan
    // for the name anywhere in the message.
    bool MessageAddressesBot(const std::string& message, const char* botName)
    {
        const std::vector<std::string> words = ChatWords(message);
        if (words.empty() || !botName || !*botName)
            return false;

        const std::string name = NormalizeChatWords(botName);
        if (words.front() == name || words.back() == name)
            return true;

        for (size_t i = 0; i < words.size(); ++i)
        {
            if (words[i] == "en")
                continue;
            if (words[i] == name)
                return true;
            if (!IsKnownPlayerbotAddressee(words[i], name))
                break;
        }
        return false;
    }

    // Map-thread only. After a successful auto-group leave, drop the
    // requester-as-master / follow that DoNextAction+ResetStrategies
    // installed when the free bot joined. Same SetMaster(nullptr) that
    // DoNextAction already does for ungrouped free bots, plus -follow so
    // this tick's engine cannot keep walking toward the requester.
    // Alts that already had a real-player master keep that master/follow.
    void RestoreAfterAutoGroupLeave(PlayerbotAI* ai, uint64 requesterGuid)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || bot->GetGroup())
            return;

        if (!sRandomPlayerbotMgr.IsFreeBot(bot) || ai->IsRealPlayer())
            return;

        Player* master = ai->GetMaster();
        if (!master || master->GetObjectGuid().GetRawValue() != requesterGuid)
            return;

        ai->SetMaster(nullptr);

        if (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("-follow", BotState::BOT_STATE_NON_COMBAT);
        if (ai->HasStrategy("follow", BotState::BOT_STATE_COMBAT))
            ai->ChangeStrategy("-follow", BotState::BOT_STATE_COMBAT);

        std::string movement = ai->GetDefaultMovementStrategy();
        if (!movement.empty() && !ai->HasStrategy(movement, BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("+" + movement, BotState::BOT_STATE_NON_COMBAT);

        ai->StopMoving();
    }
}

bool ComeToSpeakerCommand::TryHandle(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name)
{
    // ChatReplyDo() calls TryHandle before TryHandleCancel. English cancel
    // phrases contain "come to me" as a suffix, so they must not start travel.
    if (ContainsCancelTriggerPhrase(msg) || !ContainsTriggerPhrase(msg))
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
    // itself and ALL of them would leave. Whisper is already bot-specific.
    // On every other channel this bot must be explicitly addressed: name as
    // first or last word, or in a leading list of known playerbot names
    // ("dolo en ravanne gaan jullie mee"). Never a scan for the name
    // anywhere in the text, and never a match for a bot that was not named.
    if (chatChannelSource != ChatChannelSource::SRC_WHISPER)
    {
        if (!MessageAddressesBot(msg, bot->GetName()))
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
        WhisperFailure(ai, sender, GroupHandoffResult::MustStay);
        return true;
    }

    if (IsBattlegroundGroup(sender->GetGroup()) || IsBattlegroundGroup(bot->GetGroup()))
    {
        WhisperFailure(ai, sender, GroupHandoffResult::Battleground);
        return true;
    }

    if (InSameOrdinaryGroup(bot, sender))
    {
        StartComeToSpeaker(ai, sender, false);
        return true;
    }

    // Group mutation is needed: enqueue requester GUID for the world thread.
    // No Group writes, no ComeToSpeakerState, no confirmation chat here --
    // party confirmation is sent only when the next map tick consumes SUCCESS
    // and re-checks that both are in the same ordinary group.
    ai->RequestComeToSpeakerGroup(sender->GetObjectGuid().GetRawValue());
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
    // run -- whenever this bot has no pending come-to-speaker travel AND no
    // in-flight group handoff. A cancel during the create/join window must
    // still abort that request.
    ComeToSpeakerState::Pending pending;
    bool const hasTravel = ComeToSpeakerState::Get(ai, pending);
    bool const hasGroupHandoff = ai->PeekComeToSpeakerGroupRequest() || ai->PeekComeToSpeakerGroupResultCode();
    if (!hasTravel && !hasGroupHandoff)
        return false;

    // ABSOLUTE GUARD 1 (who): identical to TryHandle() above -- re-derive
    // the sender independently of whatever already let this message reach
    // ChatReplyDo(), and require a real player.
    Player* sender = sObjectAccessor.FindPlayer(ObjectGuid(HIGHGUID_PLAYER, guid1));
    if (!sender || !ai->IsRealPlayer(sender) || sender == bot)
        return false;

    std::vector<std::string> const words = ChatWords(msg);
    bool const allemaalWeg = ContainsDutchAllemaalWegCancel(words);
    bool const namedOokWeg = ContainsDutchNamedOokWegCancel(words);

    // "blijf/ga allemaal weg": no bot name, but only bots whose pending
    // ComeToSpeaker belongs to THIS speaker. Named "dolo ook weg" still
    // needs the name, plus the same requester match. Other cancels keep
    // the ordinary first/last/name-list addressing rule.
    if (allemaalWeg || namedOokWeg)
    {
        if (!ComeToSpeakerBelongsToSender(ai, sender, hasTravel, pending))
            return false;
    }

    if (chatChannelSource != ChatChannelSource::SRC_WHISPER && !allemaalWeg)
    {
        if (!MessageAddressesBot(msg, bot->GetName()))
            return false;
    }

    // Drop any unconsumed create/join request or result first so a late
    // world-thread ProcessPendingGroupRequest cannot still mutate groups.
    uint32 discardedResultCode = 0;
    uint64 discardedRequesterGuid = 0;
    ai->InvalidateComeToSpeakerGroupHandoff(discardedResultCode, discardedRequesterGuid);

    bool autoGrouped = false;
    uint64 leaveRequesterGuid = 0;
    if (hasTravel)
    {
        autoGrouped = pending.autoGrouped;
        leaveRequesterGuid = pending.requesterGuid ? pending.requesterGuid : pending.speakerGuid;
        ComeToSpeakerState::Clear(ai);

        if (ai->HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("-come to once", BotState::BOT_STATE_NON_COMBAT);
    }

    if (autoGrouped && leaveRequesterGuid)
        ai->RequestComeToSpeakerLeave(leaveRequesterGuid);
    else if (discardedResultCode == static_cast<uint32>(GroupHandoffResult::SuccessJoined) && discardedRequesterGuid)
        ai->RequestComeToSpeakerLeave(discardedRequesterGuid);

    WhisperToRequester(ai, sender, "Oké, ik kom niet meer.");

    return true;
}

void ComeToSpeakerCommand::ProcessPendingGroupRequest(Player* bot)
{
    if (!bot)
        return;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || !ai->PeekComeToSpeakerGroupRequest())
        return;

    if (!bot->IsInWorld() || bot->IsBeingTeleported())
        return;

    uint32 const epoch = ai->GetComeToSpeakerGroupEpoch();
    uint64 requesterGuid = ai->TakeComeToSpeakerGroupRequest();
    if (!requesterGuid)
        return;
    auto cancelled = [ai, epoch]() { return ai->GetComeToSpeakerGroupEpoch() != epoch; };
    auto finish = [ai, requesterGuid, epoch, cancelled](GroupHandoffResult result)
    {
        if (cancelled())
            return;
        ai->NotifyComeToSpeakerGroupResult(requesterGuid, static_cast<uint32>(result), epoch);
    };

    Player* requester = sObjectAccessor.FindPlayer(ObjectGuid(requesterGuid));
    if (!requester || !requester->IsInWorld() || !ai->IsRealPlayer(requester) || requester == bot)
    {
        finish(GroupHandoffResult::Failed);
        return;
    }

    if (IsBattlegroundGroup(requester->GetGroup()) || IsBattlegroundGroup(bot->GetGroup()))
    {
        finish(GroupHandoffResult::Battleground);
        return;
    }

    if (BotMustStayWithGroup(ai, bot, requester))
    {
        finish(GroupHandoffResult::MustStay);
        return;
    }

    if (InSameOrdinaryGroup(bot, requester))
    {
        finish(GroupHandoffResult::Success);
        return;
    }

    if (bot->GetSocial() && bot->GetSocial()->HasIgnore(requester->GetObjectGuid()))
    {
        finish(GroupHandoffResult::Ignored);
        return;
    }

    if (!sWorld.getConfig(CONFIG_BOOL_ALLOW_TWO_SIDE_INTERACTION_GROUP) && bot->GetTeam() != requester->GetTeam())
    {
        finish(GroupHandoffResult::Faction);
        return;
    }

    if (requester->HandleHardcoreInteraction(bot, true) != Player::HardcoreInteractionResult::Allowed)
    {
        finish(GroupHandoffResult::Hardcore);
        return;
    }

    if (requester->GetMapId() > 1 && requester->GetInstanceId() && bot->GetInstanceId() &&
        requester->GetInstanceId() != bot->GetInstanceId() && requester->GetMapId() == bot->GetMapId())
    {
        finish(GroupHandoffResult::Failed);
        return;
    }

    Group* group = requester->GetGroup();
    Group* created = nullptr;

    if (group)
    {
        if (!group->IsLeader(requester->GetObjectGuid()) && !group->IsAssistant(requester->GetObjectGuid()))
        {
            finish(GroupHandoffResult::NotLeader);
            return;
        }
        if (group->IsFull())
        {
            finish(GroupHandoffResult::GroupFull);
            return;
        }
        if (!group->HandleHardcoreInteraction(bot))
        {
            finish(GroupHandoffResult::Hardcore);
            return;
        }
    }

    if (cancelled())
        return;

    if (bot->GetGroup() && bot->GetGroup() != group)
        bot->RemoveFromGroup();

    if (bot->GetGroupInvite())
        bot->UninviteFromGroup();

    if (cancelled())
        return;

    if (!group)
    {
        if (requester->GetGroupInvite())
            requester->UninviteFromGroup();

        created = new Group;
        if (!created->Create(requester->GetObjectGuid(), requester->GetName()))
        {
            delete created;
            finish(GroupHandoffResult::Failed);
            return;
        }
        sObjectMgr.AddGroup(created);
        group = created;
    }

    if (group->IsMember(bot->GetObjectGuid()))
    {
        finish(GroupHandoffResult::Success);
        return;
    }

    if (!group->AddMember(bot->GetObjectGuid(), bot->GetName()))
    {
        if (created)
            requester->RemoveFromGroup();
        finish(GroupHandoffResult::Failed);
        return;
    }

    group->BroadcastGroupUpdate();
    finish(GroupHandoffResult::SuccessJoined);
}

void ComeToSpeakerCommand::ConsumePendingGroupResult(PlayerbotAI* ai)
{
    if (!ai)
        return;

    uint64 requesterGuid = 0;
    uint32 resultCode = 0;
    uint32 resultEpoch = 0;
    if (!ai->TakeComeToSpeakerGroupResult(requesterGuid, resultCode, resultEpoch))
        return;

    if (resultEpoch != ai->GetComeToSpeakerGroupEpoch())
        return;

    Player* bot = ai->GetBot();
    Player* requester = sObjectAccessor.FindPlayer(ObjectGuid(requesterGuid));
    GroupHandoffResult result = static_cast<GroupHandoffResult>(resultCode);

    if (result == GroupHandoffResult::Success || result == GroupHandoffResult::SuccessJoined)
    {
        if (!bot || !requester || !ai->IsRealPlayer(requester) || requester == bot || !InSameOrdinaryGroup(bot, requester))
        {
            if (requester && ai->IsRealPlayer(requester) && requester != bot)
                WhisperFailure(ai, requester, GroupHandoffResult::Failed);
            return;
        }

        StartComeToSpeaker(ai, requester, result == GroupHandoffResult::SuccessJoined);
        return;
    }

    if (!requester || !ai->IsRealPlayer(requester) || requester == bot)
        return;

    WhisperFailure(ai, requester, result);
}

void ComeToSpeakerCommand::ProcessPendingLeaveRequest(Player* bot)
{
    if (!bot)
        return;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || !ai->PeekComeToSpeakerLeaveRequest())
        return;

    if (!bot->IsInWorld() || bot->IsBeingTeleported())
        return;

    uint64 requesterGuid = ai->TakeComeToSpeakerLeaveRequest();
    if (!requesterGuid)
        return;

    auto finish = [ai, requesterGuid](LeaveHandoffResult result)
    {
        ai->NotifyComeToSpeakerLeaveResult(requesterGuid, static_cast<uint32>(result));
    };

    Player* requester = sObjectAccessor.FindPlayer(ObjectGuid(requesterGuid));
    if (!requester || requester == bot)
    {
        finish(LeaveHandoffResult::Skipped);
        return;
    }

    if (IsBattlegroundGroup(bot->GetGroup()) || IsBattlegroundGroup(requester->GetGroup()))
    {
        finish(LeaveHandoffResult::Skipped);
        return;
    }

    if (!InSameOrdinaryGroup(bot, requester))
    {
        finish(LeaveHandoffResult::Skipped);
        return;
    }

    bot->RemoveFromGroup();
    finish(LeaveHandoffResult::Success);
}

void ComeToSpeakerCommand::ConsumePendingLeaveResult(PlayerbotAI* ai)
{
    if (!ai)
        return;

    uint64 requesterGuid = 0;
    uint32 resultCode = 0;
    if (!ai->TakeComeToSpeakerLeaveResult(requesterGuid, resultCode))
        return;

    if (static_cast<LeaveHandoffResult>(resultCode) != LeaveHandoffResult::Success)
        return;

    RestoreAfterAutoGroupLeave(ai, requesterGuid);
}

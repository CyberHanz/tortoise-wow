#pragma once

#include <string>
#include "playerbot/PlayerbotAI.h"

class Player;

namespace ai
{
    // "kom naar mij/me toe" / "kom je mee" / "ga je mee" /
    // "je hoeft niet mee" / "blijf maar weg" /
    // "come to me" / "come over to me" -- the whole
    // detection + addressing-scope decision for this chat command lives
    // here, deliberately NOT inside ChatHelper.cpp/PlayerbotChatAI.cpp.
    // PlayerbotChatAI.cpp's ChatReplyDo() only calls TryHandle() below,
    // exactly the way it already calls the unrelated HandleMemoryCommand()
    // for the "onthoud"/"remember" command -- this is the file's only tie
    // into the existing chat pipeline.
    namespace ComeToSpeakerCommand
    {
        // Parses `msg` for one of the trigger phrases and, if this bot is
        // the one actually being addressed, either starts (or restarts) the
        // "come to speaker" travel for `bot`, or -- if `bot` is partied with
        // another real player and `sender` is not in that same party --
        // refuses with its own short reply instead (2026-09-19, Hans). Both
        // outcomes return true: this is "fully handled, don't also run the
        // ordinary LLM reply for this turn", not "travel started".
        //
        // When requester and bot are already in the same ordinary (non-BG)
        // group, travel starts immediately. When a group mutation is needed,
        // TryHandle only enqueues botGuid+requesterGuid for the world thread
        // (no Group writes, no ComeToSpeakerState, no confirmation chat) and
        // still returns true so ChatReplyDo() does not also fire an LLM reply.
        //
        // Returns false (does nothing, no reply sent) when: no trigger
        // phrase is present; the sender re-derived from `guid1` is not a
        // real player (a bot-authored message can never trigger this, same
        // hard guard HandleMemoryCommand() uses); or -- on any channel
        // except whisper -- the message is not addressed BY NAME to this
        // specific bot (name as first or last word, or in a leading list of
        // known playerbot names: "dolo en ravanne gaan jullie mee"). An
        // undirected broadcast ("kom naar mij toe" with no bot name) is left
        // unhandled for every bot that sees it, never guessed.
        bool TryHandle(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name);

        // "stop met volgen" / "stop met komen" / "stop met naar me/mij toe komen" /
        // "stop naar me/mij toe te komen" / "je hoeft niet (meer) mee" /
        // "je hoeft niet (meer) te komen" / "je hoeft niet (meer) naar me/mij toe te komen" /
        // "blijf (maar) weg/daar/hier" / "blijf daar/hier maar" / "blijf maar waar je bent" /
        // "stop" / "ga weg" / "ga ook maar weg" / "dolo ook weg" /
        // "blijf/ga allemaal (maar) weg" / "kom niet" /
        // "don't come to me" / "laat maar" / "never mind" --
        // cancels a PENDING "kom naar mij toe" travel for this bot (2026-09-19,
        // Hans). Clears this feature's own state (ComeToSpeakerState) and
        // detaches "come to once". If ComeToSpeaker itself created or joined
        // a group for this request (autoGrouped), cancel also enqueues a
        // world-thread leave for that membership. A bot that was already in
        // the requester's party is left in that party; normal follow AI is
        // not touched in that case.
        //
        // Same two absolute guards as TryHandle() above (real-player sender,
        // identical whisper/leading-vocative addressing scope), PLUS one more
        // that only applies here: this bot must actually have a pending
        // come-to-speaker state, checked FIRST, before either guard. Without
        // that check "laat maar" / "never mind" -- everyday phrases used for
        // unrelated things -- would fire on ordinary chat all the time; scoping
        // them to "only when a travel is actually pending for this bot" is what
        // makes reusing those phrases here safe.
        //
        // Returns true only when it actually cleared a pending state (and
        // sent its own short confirmation reply to the sender).
        bool TryHandleCancel(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name);

        // World-thread consumer (PlayerbotHolder::UpdateSessions, after map
        // jobs have joined). Re-resolves both players from GUIDs, applies
        // native group rules, and stores a GUID+result-code for the next
        // PlayerbotAI tick. Never keeps a Player* or Group* across threads.
        void ProcessPendingGroupRequest(Player* bot);

        // Map-thread consumer (top of PlayerbotAI::UpdateAI). On SUCCESS,
        // re-checks that bot and requester share the same ordinary group
        // before ComeToSpeakerState::Set / +come to once / party confirmation.
        void ConsumePendingGroupResult(PlayerbotAI* ai);

        // World-thread consumer for auto-group leave (same UpdateSessions
        // site as ProcessPendingGroupRequest). Leaves only when bot and the
        // stored requester still share that ordinary group.
        void ProcessPendingLeaveRequest(Player* bot);

        // Map-thread consumer (top of PlayerbotAI::UpdateAI). On a successful
        // auto-group leave, drops requester-as-master / follow that grouping
        // installed -- no ResetStrategies, no world-thread AI writes.
        void ConsumePendingLeaveResult(PlayerbotAI* ai);
    }
}

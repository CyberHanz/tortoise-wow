#pragma once

#include <string>
#include "playerbot/PlayerbotAI.h"

class Player;

namespace ai
{
    // "kom naar mij toe" / "kom hierheen" / "zoek me op" -- the whole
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
        // Returns false (does nothing, no reply sent) when: no trigger
        // phrase is present; the sender re-derived from `guid1` is not a
        // real player (a bot-authored message can never trigger this, same
        // hard guard HandleMemoryCommand() uses); or -- on any channel
        // except whisper -- the message is not addressed BY NAME to this
        // specific bot. An undirected broadcast message ("kom naar mij toe"
        // with no leading "<Naam>, ") is left unhandled for every bot that
        // sees it, never guessed -- this mirrors the exact fix already
        // applied to HandleMemoryCommand() for the same class of bug (a
        // guild message once made two different bots both act on it).
        bool TryHandle(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name);

        // "stop met volgen" / "kom niet meer naar mij toe" / "laat maar" --
        // cancels a PENDING "kom naar mij toe" travel for this bot (2026-09-19,
        // Hans). Clears ONLY this feature's own state (ComeToSpeakerState) and
        // detaches "come to once" -- normal party/follow AI is never touched,
        // since it never went through this feature to begin with.
        //
        // Same two absolute guards as TryHandle() above (real-player sender,
        // identical whisper/leading-vocative addressing scope), PLUS one more
        // that only applies here: this bot must actually have a pending
        // come-to-speaker state, checked FIRST, before either guard. Without
        // that check "laat maar" -- a common, otherwise entirely unrelated
        // Dutch phrase -- would fire on ordinary chat all the time; scoping it
        // to "only when a travel is actually pending for this bot" is what
        // makes reusing that phrase here safe.
        //
        // Returns true only when it actually cleared a pending state (and
        // sent its own short confirmation reply to the sender).
        bool TryHandleCancel(Player* bot, ChatChannelSource chatChannelSource, const std::string& msg, uint32 guid1, const std::string& name);
    }
}

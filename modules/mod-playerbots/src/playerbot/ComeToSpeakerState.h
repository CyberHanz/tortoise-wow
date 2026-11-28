#pragma once

#include <string>

// PlayerbotAI is declared at GLOBAL scope in PlayerbotAI.h (namespace ai
// there only wraps a couple of forward-declares and MinValueCalculator,
// closing well before the real class) -- so the forward declaration has to
// live here, outside namespace ai, not inside it. A `class PlayerbotAI;`
// placed inside `namespace ai { ... }` below would declare a second,
// unrelated, permanently-incomplete `ai::PlayerbotAI` that shadows the real
// global one for every unqualified use inside that namespace, which is
// exactly the build error this comment is here to prevent someone from
// reintroducing.
class PlayerbotAI;

namespace ai
{
    // Transient per-bot state for the "kom naar mij toe" / "kom hierheen" /
    // "zoek me op" chat command (see ComeToSpeakerCommand.h for the chat
    // detection that writes it, and strategy/actions/ComeToPlayerAction.h
    // for the per-tick action that reads/clears it).
    //
    // Deliberately NOT a new PlayerbotAI.h member -- this is stored through
    // the existing "manual string" AI_VALUE channel (the exact mechanism
    // PlayerbotChatAI.cpp already uses for its item/quest follow-up caches,
    // e.g. "manual string::llmcontext_lastitem"), so this whole feature adds
    // zero new fields to PlayerbotAI itself.
    //
    // Only ever holds a raw ObjectGuid (as uint64) + an expiry timestamp + a
    // small consecutive-failure counter + autoGrouped/requesterGuid for a
    // membership this command itself created -- NEVER a Player*, per Hans's
    // explicit requirement ("speaker-GUID als target, geen Player*
    // bewaren"). The live Player* is resolved fresh from that raw GUID on
    // every single use -- see ComeToSpeakerChecks::ResolveSpeaker() -- and
    // is never cached anywhere, including here.
    namespace ComeToSpeakerState
    {
        struct Pending
        {
            uint64 speakerGuid = 0;
            time_t expiresAt = 0;
            uint32 failedAttempts = 0;
            bool autoGrouped = false;
            uint64 requesterGuid = 0;
        };

        // Starts (or restarts -- e.g. the player repeats the command) a
        // pending "come to speaker" travel for this bot. Always resets
        // failedAttempts to 0. autoGrouped is true only when ComeToSpeaker
        // itself created or joined a group for this request; requesterGuid
        // is the real player that membership belongs to.
        void Set(PlayerbotAI* ai, uint64 speakerGuid, time_t expiresAt, bool autoGrouped = false, uint64 requesterGuid = 0);

        // Fills `out` and returns true if this bot currently has a pending
        // "come to speaker" state. Returns false (leaves `out` untouched) if
        // none is set.
        bool Get(PlayerbotAI* ai, Pending& out);

        // Persists an updated failure counter without touching guid/expiry.
        // No-op if nothing is currently pending.
        void SetFailedAttempts(PlayerbotAI* ai, uint32 failedAttempts);

        // Removes the pending state entirely.
        void Clear(PlayerbotAI* ai);
        // Expire on the bot's AI owner even when the noncombat action is idle.
        bool Expire(PlayerbotAI* ai, time_t now);
    }
}

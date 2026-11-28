#ifndef PLAYERBOT_CHAT_REGISTRY_H
#define PLAYERBOT_CHAT_REGISTRY_H

#include "ObjectGuid.h"
#include <vector>

// Module-local, pointer-free registry of "does this bot have an active
// PlayerbotAI, what guild is it in, and is its ai-chat strategy currently
// active". Deliberately kept out of core (Guild/GuildMgr/Player/Map) --
// this feature is a self-contained addition to mod-playerbots, not a core
// change. Include this header only in translation units that actually call
// into the registry (currently just PlayerbotAI.cpp) -- do not add it to
// PlayerbotAI.h.
//
// Why this exists: the generic GUILD top-N responder gate (PlayerbotAI.cpp)
// runs on whatever thread is broadcasting a GUILD chat message -- typically
// a DB-query worker thread, never the target bot's own tick thread -- and
// has to decide, for every OTHER bot in the guild, whether that bot would
// answer. Reaching that answer by dereferencing another bot's
// Player*/PlayerbotAI* is a cross-thread use-after-free risk: the AI is
// deleted (RemoveBotAI() in HostHooks.cpp, or PlayerbotHelpMgr's temporary
// AI) fully unsynchronized with a concurrent reader that may have already
// loaded the pointer -- no amount of atomic pointer publishing closes that
// race, only never handing out the pointer does. This registry sidesteps
// the whole class of bug: every function here takes and returns plain value
// data only (ObjectGuid/uint32/bool), never a Player*, PlayerbotAI*, Guild*
// or Engine*.
//
// Storage: one entry per currently-active PlayerbotAI, keyed by the owning
// character's ObjectGuid counter (HIGHGUID_PLAYER carries no entry field,
// so the counter already is the full low guid). Guarded by a single
// module-local std::shared_mutex, entirely internal to the .cpp: reads
// (GetGuildResponders) take it shared and return copies; every
// lifecycle/strategy/guild write takes it unique. Presence in the registry
// IS "active bot" -- there is no separate active/inactive flag to keep in
// sync with map membership.
//
// What's deliberately NOT stored here: the global AiPlayerbot.LLMEnabled
// config value. That is a server-wide setting, not per-bot state, so it is
// passed into GetGuildResponders() by the caller (which already has
// sPlayerbotAIConfig available) rather than cached in this registry.
//
// Write sites (all on the owning bot's own safe thread -- the same
// mutation surface audited for llmChatStrategyCache in Task 1):
//   - PlayerbotAI(Player*) constructor: RegisterBot(), once the AI is fully
//     built and its ai-chat strategy state is already known.
//   - PlayerbotAI::~PlayerbotAI(): UnregisterBot(), as the very first thing
//     the destructor does (guarded on bot != nullptr) -- this covers every
//     deletion path uniformly, including PlayerbotHelpMgr's temporary
//     debug AI, which never goes through RemoveBotAI().
//   - ResetStrategies() / ChangeStrategy() / ClearStrategies(): whenever
//     they can touch BOT_STATE_NON_COMBAT -> UpdateAiChatStrategy(), with
//     the exact same boolean already computed for llmChatStrategyCache
//     (never re-derive it independently here).
//   - A throttled (~5s) check on the bot's own tick thread comparing
//     bot->GetGuildId() against the guildId last published -> UpdateGuild(),
//     only called when the value actually changed.
namespace PlayerbotChatRegistry
{
    // Publishes this bot into the registry. Called only from the owning
    // bot's own safe thread, once its ai-chat strategy state is already
    // known (mirrors llmChatStrategyCache's ordering guarantee: fully
    // built, not yet visible to anyone else).
    void RegisterBot(ObjectGuid const& guid, uint32 guildId, bool aiChatStrategyActive);

    // Removes this GUID's entry, if present. Called only from the owning
    // bot's own safe thread, as the first action of ~PlayerbotAI() --
    // before any other teardown.
    void UnregisterBot(ObjectGuid const& guid);

    // Updates the published guildId for an already-registered bot. A no-op
    // if the bot isn't currently registered (e.g. a call racing
    // UnregisterBot on the same bot) -- treated as harmless staleness, same
    // reasoning as the rest of this registry.
    void UpdateGuild(ObjectGuid const& guid, uint32 guildId);

    // Updates the published ai-chat-strategy-active flag for an
    // already-registered bot. Pass the same boolean already computed for
    // llmChatStrategyCache -- never re-derive it independently here.
    void UpdateAiChatStrategy(ObjectGuid const& guid, bool active);

    // Value-only result of a single, consistent registry read: the calling
    // bot's own currently-published guildId, and the GUID counters of every
    // bot (its own counter included, if eligible) this registry currently
    // considers an eligible responder in that same guild. No pointer of any
    // kind is ever included.
    struct GuildResponderSnapshot
    {
        uint32 guildId = 0;
        std::vector<uint32> candidates; // GUID counters (HIGHGUID_PLAYER)
    };

    // Takes the registry's shared lock exactly once, looks up
    // `currentBotGuidCounter`'s own published guildId, and collects every
    // registered entry with a matching guildId that counts as eligible for
    // `llmEnabled` (the current value of sPlayerbotAIConfig.llmEnabled,
    // passed in by the caller -- this registry never reads config itself):
    //
    //   llmEnabled <= 0  -> nobody is eligible (empty candidates)
    //   llmEnabled == 3  -> every active bot in the guild is eligible,
    //                       regardless of aiChatStrategyActive
    //   otherwise        -> only entries with aiChatStrategyActive == true
    //
    // Returns an empty-candidates snapshot if the calling bot isn't
    // registered, or its published guildId is 0.
    GuildResponderSnapshot GetGuildResponders(uint32 currentBotGuidCounter, uint32 llmEnabled);

    // Value-only bot-presence check: true if `guid` currently has an active
    // PlayerbotAI registered (RegisterBot has run and UnregisterBot hasn't
    // yet). Used as a pointer-free stand-in for "is this a bot" -- e.g. to
    // decide whether a guild-chat sender/addressee pair is a human-to-human
    // exchange (neither side registered) worth pausing bot responses for,
    // without touching sObjectMgr.GetPlayer()/IsRealPlayer() in the
    // cross-thread chat-handling path (see GetGuildResponders' doc comment
    // for why that path avoids touching anything but this registry).
    bool IsRegistered(ObjectGuid const& guid);

    // --- Guild addressing pause -------------------------------------------
    //
    // Turn-taking for guild chat: when a real player A explicitly names
    // another real player B in a guild message, this records the pair
    // {A,B} for a rolling 15s window. While that window is active, a
    // GENERIC (not directly-addressed-to-this-bot) guild message from
    // either A or B should be limited to QueueChatContext() -- context
    // only, no reply, no top-N candidacy -- so bots don't crowd a
    // back-and-forth between two people who are talking to each other, not
    // to the bots. A message that directly names THIS bot is never subject
    // to this (or any of the sibling gates) -- see the !isMentioned
    // discussion in PlayerbotAI.cpp.
    //
    // Storage is separate from the bot registry above (own mutex, own map):
    // different concern, different access pattern (rare writes on an
    // addressing event, one lookup-and-extend per eligible generic guild
    // message), no reason to couple their locking.
    //
    // Keyed directly by GUID counter, one entry per side of the pair, each
    // entry naming its partner and the guildId it was recorded under and a
    // shared expiry. A GUID holds at most one active pause at a time in
    // this design: NoteGuildAddressing() replacing an existing pair also
    // erases the OLD partner's own reciprocal entry (if that entry still
    // points back), so the map never holds a one-sided stale pointer -- see
    // the .cpp for the exact bookkeeping. No pointers of any kind, ever.
    void NoteGuildAddressing(uint32 guildId, ObjectGuid const& a, ObjectGuid const& b);

    // True if `counter` is currently paused for GENERIC guild messages in
    // `guildId` (a mismatch against the guildId the pause was recorded
    // under -- e.g. the pair's guild membership changed -- is treated as
    // "not paused", same harmless-staleness reasoning as the rest of this
    // registry). A hit also counts as the pair's "activity": it extends
    // both this entry's and its partner's expiry together, keeping the
    // pair's window shared and symmetric, per NoteGuildAddressing's
    // contract.
    bool IsGuildAddressingPaused(uint32 guildId, uint32 counter);

    // --- Human -> bot last conversational target --------------------------
    //
    // When a real player explicitly names exactly one guild bot, remember
    // that pair for 45s. A later
    // short follow-up from that player with no bot name ("wat?", "huh?")
    // should go to that bot only. Value-only IDs, own mutex/map, same
    // unique-lock write style as NoteGuildAddressing. One target per
    // speaker: a new explicit bot name overwrites the old one.
    void NoteGuildLastBotTarget(uint32 guildId, uint32 speakerCounter, uint32 botCounter);

    // Returns the remembered bot GUID counter, or 0 if missing, expired,
    // recorded under a different guild, or the bot is no longer a
    // registered member of that guild. A valid hit refreshes the 45s
    // window, same activity-extend as IsGuildAddressingPaused.
    uint32 GetGuildLastBotTarget(uint32 guildId, uint32 speakerCounter);
}

#endif

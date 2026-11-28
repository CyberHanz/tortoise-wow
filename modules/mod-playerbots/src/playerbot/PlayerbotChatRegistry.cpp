#include "PlayerbotChatRegistry.h"

#include <ctime>
#include <shared_mutex>
#include <unordered_map>

namespace
{
    struct Entry
    {
        uint32 guildId = 0;
        bool aiChatStrategyActive = false;
    };

    // Module-local state, not visible outside this translation unit. Every
    // access goes through the functions below, each of which takes
    // g_mutex for its full duration.
    std::shared_mutex g_mutex;
    std::unordered_map<uint32 /*GUID counter*/, Entry> g_registry;

    // Guild addressing pause state -- deliberately separate mutex/map from
    // the bot registry above (different concern, different access
    // pattern). See IsGuildAddressingPaused/NoteGuildAddressing in the
    // header for the full contract.
    struct AddressingPause
    {
        uint32 otherCounter = 0;
        uint32 guildId = 0;
        time_t expiresAt = 0;
    };

    std::shared_mutex g_addressingMutex;
    std::unordered_map<uint32 /*GUID counter*/, AddressingPause> g_addressingPauses;

    constexpr time_t GUILD_ADDRESSING_PAUSE_SECONDS = 45;
    constexpr time_t GUILD_LAST_BOT_TARGET_SECONDS = 45;

    struct LastBotTarget
    {
        uint32 botCounter = 0;
        uint32 guildId = 0;
        time_t expiresAt = 0;
    };

    std::shared_mutex g_lastBotTargetMutex;
    std::unordered_map<uint32 /*speaker GUID counter*/, LastBotTarget> g_lastBotTargets;

    // See PlayerbotChatRegistry.h's GetGuildResponders() doc comment for the
    // llmEnabled contract this implements.
    bool IsEligible(Entry const& entry, uint32 llmEnabled)
    {
        if (llmEnabled <= 0)
            return false;
        if (llmEnabled == 3)
            return true;

        return entry.aiChatStrategyActive;
    }
}

void PlayerbotChatRegistry::RegisterBot(ObjectGuid const& guid, uint32 guildId, bool aiChatStrategyActive)
{
    std::unique_lock<std::shared_mutex> guard(g_mutex);

    Entry& entry = g_registry[guid.GetCounter()];
    entry.guildId = guildId;
    entry.aiChatStrategyActive = aiChatStrategyActive;
}

void PlayerbotChatRegistry::UnregisterBot(ObjectGuid const& guid)
{
    std::unique_lock<std::shared_mutex> guard(g_mutex);

    g_registry.erase(guid.GetCounter());
}

void PlayerbotChatRegistry::UpdateGuild(ObjectGuid const& guid, uint32 guildId)
{
    std::unique_lock<std::shared_mutex> guard(g_mutex);

    auto itr = g_registry.find(guid.GetCounter());
    if (itr == g_registry.end())
        return; // Not registered (e.g. racing UnregisterBot) -- nothing to update.

    itr->second.guildId = guildId;
}

void PlayerbotChatRegistry::UpdateAiChatStrategy(ObjectGuid const& guid, bool active)
{
    std::unique_lock<std::shared_mutex> guard(g_mutex);

    auto itr = g_registry.find(guid.GetCounter());
    if (itr == g_registry.end())
        return; // Not registered (e.g. racing UnregisterBot) -- nothing to update.

    itr->second.aiChatStrategyActive = active;
}

PlayerbotChatRegistry::GuildResponderSnapshot PlayerbotChatRegistry::GetGuildResponders(uint32 currentBotGuidCounter, uint32 llmEnabled)
{
    GuildResponderSnapshot snapshot;

    std::shared_lock<std::shared_mutex> guard(g_mutex);

    auto selfItr = g_registry.find(currentBotGuidCounter);
    if (selfItr == g_registry.end() || selfItr->second.guildId == 0)
        return snapshot; // Not registered, or not currently in a guild: no candidates.

    snapshot.guildId = selfItr->second.guildId;

    if (llmEnabled <= 0)
        return snapshot; // Feature globally off: candidates stay empty, skip the scan.

    // O(n) over every registered bot, not just this guild's members -- kept
    // deliberately simple (no secondary guildId -> members index) since a
    // single guild chat message triggering one shared-lock scan over the
    // server's active bot population is expected to be cheap in practice.
    for (auto const& [counter, entry] : g_registry)
    {
        if (entry.guildId != snapshot.guildId)
            continue;
        if (!IsEligible(entry, llmEnabled))
            continue;

        snapshot.candidates.push_back(counter);
    }

    return snapshot;
}

bool PlayerbotChatRegistry::IsRegistered(ObjectGuid const& guid)
{
    std::shared_lock<std::shared_mutex> guard(g_mutex);

    return g_registry.find(guid.GetCounter()) != g_registry.end();
}

void PlayerbotChatRegistry::NoteGuildAddressing(uint32 guildId, ObjectGuid const& a, ObjectGuid const& b)
{
    uint32 const aCounter = a.GetCounter();
    uint32 const bCounter = b.GetCounter();

    std::unique_lock<std::shared_mutex> guard(g_addressingMutex);

    time_t const expiresAt = time(nullptr) + GUILD_ADDRESSING_PAUSE_SECONDS;

    // Replacing either side's existing partner: drop that ex-partner's own
    // reciprocal entry too, if it still points back at `counter` -- so the
    // map never keeps a one-sided stale entry pointing at a GUID that has
    // since moved on to a new pair. Every entry that survives this always
    // has its partner's entry pointing back, symmetrically.
    auto dropStaleReciprocal = [](uint32 counter, uint32 newPartner)
    {
        auto itr = g_addressingPauses.find(counter);
        if (itr == g_addressingPauses.end())
            return; // No existing entry for this side -- nothing to clean up.

        if (itr->second.otherCounter == newPartner)
            return; // Same pair as before -- nothing stale to drop.

        uint32 const exPartner = itr->second.otherCounter;
        auto exItr = g_addressingPauses.find(exPartner);
        if (exItr != g_addressingPauses.end() && exItr->second.otherCounter == counter)
            g_addressingPauses.erase(exItr);
    };

    dropStaleReciprocal(aCounter, bCounter);
    dropStaleReciprocal(bCounter, aCounter);

    g_addressingPauses[aCounter] = AddressingPause{ bCounter, guildId, expiresAt };
    g_addressingPauses[bCounter] = AddressingPause{ aCounter, guildId, expiresAt };
}

bool PlayerbotChatRegistry::IsGuildAddressingPaused(uint32 guildId, uint32 counter)
{
    // Unique, not shared: a hit also extends the window, so every call is
    // potentially a write.
    std::unique_lock<std::shared_mutex> guard(g_addressingMutex);

    auto itr = g_addressingPauses.find(counter);
    if (itr == g_addressingPauses.end())
        return false;

    if (itr->second.guildId != guildId || itr->second.expiresAt <= time(nullptr))
        return false; // Recorded under a different guild (stale), or expired.

    // Activity extends the shared window -- refresh both sides together so
    // the pair's pause stays symmetric. The partner-entry guard mirrors
    // NoteGuildAddressing's symmetry invariant; it should always hold, but
    // costs nothing to check defensively.
    time_t const newExpiry = time(nullptr) + GUILD_ADDRESSING_PAUSE_SECONDS;
    itr->second.expiresAt = newExpiry;

    auto partnerItr = g_addressingPauses.find(itr->second.otherCounter);
    if (partnerItr != g_addressingPauses.end() && partnerItr->second.otherCounter == counter)
        partnerItr->second.expiresAt = newExpiry;

    return true;
}

void PlayerbotChatRegistry::NoteGuildLastBotTarget(uint32 guildId, uint32 speakerCounter, uint32 botCounter)
{
    if (!guildId || !speakerCounter || !botCounter || speakerCounter == botCounter)
        return;

    std::unique_lock<std::shared_mutex> guard(g_lastBotTargetMutex);
    g_lastBotTargets[speakerCounter] = LastBotTarget{
        botCounter, guildId, time(nullptr) + GUILD_LAST_BOT_TARGET_SECONDS };
}

uint32 PlayerbotChatRegistry::GetGuildLastBotTarget(uint32 guildId, uint32 speakerCounter)
{
    if (!guildId || !speakerCounter)
        return 0;

    uint32 botCounter = 0;
    {
        std::unique_lock<std::shared_mutex> guard(g_lastBotTargetMutex);

        auto itr = g_lastBotTargets.find(speakerCounter);
        if (itr == g_lastBotTargets.end())
            return 0;

        if (itr->second.guildId != guildId || itr->second.expiresAt <= time(nullptr) || !itr->second.botCounter)
        {
            g_lastBotTargets.erase(itr);
            return 0;
        }

        itr->second.expiresAt = time(nullptr) + GUILD_LAST_BOT_TARGET_SECONDS;
        botCounter = itr->second.botCounter;
    }

    std::shared_lock<std::shared_mutex> registryGuard(g_mutex);
    auto botItr = g_registry.find(botCounter);
    if (botItr == g_registry.end() || botItr->second.guildId != guildId)
        return 0;

    return botCounter;
}

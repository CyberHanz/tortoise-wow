#pragma once

// LOOT_SOURCE_DIAG_20261108: diagnostics only, no behaviour change.
//
// Logs (botdiag.log, "[LootSourceDiag]") what happens to a creature corpse
// that drops a ReqSourceId item an incomplete quest of this bot still misses
// (the QUEST_REQSOURCE_TRAVEL_FIX_20261107 rule, QuestSourceDropEntries):
//   refresh  - LootObject::Refresh: LOOTABLE, IsTappedBy, CanLoot, quest loot
//   addloot  - AddAllLootAction::AddLoot: added or the reject reason
//   select   - LootAction::Execute: chosen or skipped
//   open     - OpenLootAction::Execute: result of the loot attempt
//   response - StoreLootAction::Execute: server answer, source item present
// One line per bot, corpse, stage and outcome; the same outcome again only
// after LOG_INTERVAL_MS. No quest, item or creature ids in the code.
//
// The throttle below is pure (standalone test: tests/LootSourceDiagTest.cpp).
// The log functions are defined in LootObjectStack.cpp.

#include <cstddef>
#include <cstdint>
#include <unordered_map>

class Player;
class Creature;
class ObjectGuid;

namespace ai
{
namespace loot_source_diag
{
    constexpr std::uint32_t LOG_INTERVAL_MS = 30000;   // same outcome per bot/corpse/stage
    constexpr std::uint32_t GATE_TTL_MS = 30000;       // cached "is a source corpse" answer
    constexpr std::uint32_t ENTRY_TTL_MS = 120000;     // pruned when the map is full
    constexpr std::size_t MAX_ENTRIES = 4096;

    enum Stage : std::uint8_t
    {
        StageRefresh = 0,
        StageAddLoot,
        StageSelect,
        StageOpen,
        StageResponse,
        StageCount
    };

    inline char const* StageName(Stage stage)
    {
        switch (stage)
        {
            case StageRefresh:  return "refresh";
            case StageAddLoot:  return "addloot";
            case StageSelect:   return "select";
            case StageOpen:     return "open";
            case StageResponse: return "response";
            default:            return "?";
        }
    }

    inline std::uint32_t OutcomeHash(char const* text)
    {
        std::uint32_t h = 2166136261u;
        for (; text && *text; ++text)
            h = (h ^ std::uint8_t(*text)) * 16777619u;
        return h;
    }

    inline std::uint64_t Key(std::uint32_t botLow, std::uint32_t corpseLow)
    {
        return (std::uint64_t(botLow) << 32) | corpseLow;
    }

    // Elapsed ms with getMSTime wrap-around.
    inline std::uint32_t Since(std::uint32_t now, std::uint32_t then)
    {
        return now - then;
    }

    struct Entry
    {
        bool gateValid = false;
        bool source = false;
        std::uint32_t gateMs = 0;
        std::uint32_t questId = 0;
        std::uint32_t itemId = 0;
        std::uint32_t touchMs = 0;
        bool logged[StageCount] = {};
        std::uint32_t lastMs[StageCount] = {};
        std::uint32_t lastOutcome[StageCount] = {};
    };

    class Throttle
    {
    public:
        Entry& Get(std::uint64_t key, std::uint32_t now)
        {
            if (entries.size() >= MAX_ENTRIES && !entries.count(key))
                Prune(now);
            Entry& entry = entries[key];
            entry.touchMs = now;
            return entry;
        }

        static bool GateFresh(Entry const& entry, std::uint32_t now)
        {
            return entry.gateValid && Since(now, entry.gateMs) < GATE_TTL_MS;
        }

        static void SetGate(Entry& entry, bool source, std::uint32_t questId, std::uint32_t itemId, std::uint32_t now)
        {
            entry.gateValid = true;
            entry.gateMs = now;
            entry.source = source;
            entry.questId = source ? questId : 0;
            entry.itemId = source ? itemId : 0;
        }

        // First line, a changed outcome, or the same outcome after the interval.
        static bool ShouldLog(Entry& entry, Stage stage, std::uint32_t outcome, std::uint32_t now)
        {
            if (stage >= StageCount)
                return false;
            if (entry.logged[stage] && entry.lastOutcome[stage] == outcome && Since(now, entry.lastMs[stage]) < LOG_INTERVAL_MS)
                return false;
            entry.logged[stage] = true;
            entry.lastOutcome[stage] = outcome;
            entry.lastMs[stage] = now;
            return true;
        }

        void Prune(std::uint32_t now)
        {
            for (auto it = entries.begin(); it != entries.end(); )
            {
                if (Since(now, it->second.touchMs) >= ENTRY_TTL_MS)
                    it = entries.erase(it);
                else
                    ++it;
            }
            if (entries.size() >= MAX_ENTRIES)
                entries.clear();
        }

        std::size_t Size() const { return entries.size(); }

    private:
        std::unordered_map<std::uint64_t, Entry> entries;
    };

    // Game side (LootObjectStack.cpp). Each call is a no-op unless the corpse
    // is a source corpse for this bot and the throttle lets the line through.
    void LogRefresh(Player* bot, Creature* creature, char const* result);
    void LogAddLoot(Player* bot, ObjectGuid const& guid, char const* result);
    void LogSelect(Player* bot, ObjectGuid const& guid, char const* result);
    void LogOpen(Player* bot, ObjectGuid const& guid, char const* result);
    // sourceSlot: loot slot type of the source item in the response, -1 = not in it.
    void LogResponse(Player* bot, ObjectGuid const& guid, char const* result, std::uint32_t gold, std::uint32_t items, int sourceSlot);
    // Source item of the corpse for this bot, 0 = not a source corpse (cached gate).
    std::uint32_t SourceItemOf(Player* bot, ObjectGuid const& guid);
}
}

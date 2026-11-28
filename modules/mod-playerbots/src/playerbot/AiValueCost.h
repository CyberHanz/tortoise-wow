#pragma once

// AI_VALUE_COST_20261106
// Cheaper evaluation of the four most expensive AI values in AI_BG_VALUE_TOP
// (perf.log 2026-11-06 17:30-18:30, maps 0 and 1). Every change returns the
// same result as before for every bot; only work whose outcome is fixed is
// skipped. No quest or movement logic changes, no new state that can go stale.
//
// 1. "need for quest" (0.9-1.4 ms per calculation): GetDestinations(info,
//    QuestAllObjective, {questId}, false, 0) walked every quest key of four
//    purposes in both destination maps (EntryFilterAccepts per key), once per
//    needed objective, after building a full PlayerTravelInfo. With
//    onlyPossible=false and maxDistance=0 the only filter left was
//    "DistanceTo(center) == FLT_MAX", and DistanceTo is sqrt(sqDistance): it
//    is never FLT_MAX (sqrt(FLT_MAX) ~ 1.8e19, sqrt(inf) = inf). The result is
//    therefore exactly the destination lists of that quest under
//    QuestObjective1..4 (+ the organic-only map for organic TESTBOTs), which
//    GetQuestDestinations / GetOrganicOnlyQuestDestinations return by a hash
//    lookup. Those maps are filled once in LoadQuestTravelTable and read-only
//    afterwards, so there is nothing to invalidate. The live quest state
//    ("need quest objective", status, counts, money) is still read on every
//    calculation, as before.
//    QUEST_ACTIVITY_20261125: runtime callers now match the entry only in
//    the open objective's slot; the old quest-wide lookup kept finished mobs.
// 2. "trainable spells": with DisableProfessions active, profession trainer
//    spells were dropped after GetTrainerSpellState. The profession test only
//    depends on static spell data, so it is computed once per trainer spell
//    and applied first (whole skill lists that only hold profession spells
//    are skipped at once). All filters are pure conjunctions: same result.
// 3. "attackers": the share-targets path built its value name as
//    "attackers" + !q.empty() ? "::" + q : "" which, by operator precedence,
//    is always "::" + q. No context ever holds that value, so the path never
//    shared anything, but every calculation still fetched "nearest friendly
//    players" and walked all nearby players. The path is skipped; enabling
//    real sharing would change combat behaviour and is not done here.
// 4. "nearest friendly players": the friendly-unit search returns creatures
//    too (guards, vendors); each got a line-of-sight raycast before the cheap
//    "is a player, not me" test. That test now runs before the raycast.
//
// Everything in this header is pure and covered by tests/AiValueCostTest.cpp.

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Player;

namespace ai
{
namespace value_cost
{
    constexpr char const* Marker = "AI_VALUE_COST_20261106";

    // ---- 1. need for quest ----
    constexpr std::uint32_t kQuestObjectivePurposes = 4; // QuestObjective1..4

    // The old filter "destDistance == FLT_MAX" with destDistance = sqrt(x):
    // never true for any float x (kept as a function so the test proves it).
    inline bool OldUnreachableFilter(float sqDistance, float fltMax)
    {
        return std::sqrt(sqDistance) == fltMax;
    }

    // lookup(purposeIndex 0..3, organicOnlyMap) -> const List* (nullptr when
    // none); entryOf(element) -> int32. True when any QuestObjective1..4
    // destination of the quest has this entry. organic: the organic-only map
    // is visible (template_range::DestinationVisible(true, organic)).
    template <class Lookup, class EntryOf>
    bool QuestObjectiveHasEntry(Lookup&& lookup, EntryOf&& entryOf, bool organic, std::int32_t entry)
    {
        for (int pass = 0; pass < (organic ? 2 : 1); ++pass)
            for (std::uint32_t p = 0; p < kQuestObjectivePurposes; ++p)
                if (auto const* list = lookup(p, pass == 1))
                    for (auto const& dest : *list)
                        if (entryOf(dest) == entry)
                            return true;
        return false;
    }

    // ---- 2. trainable spells: profession pre-filter ----
    // Built once from the shared trainable spell map (tradeskill lists only).
    template <class SpellPtr>
    struct ProfessionFilter
    {
        void const* source = nullptr;                 // map it was built from
        std::unordered_set<std::uint32_t> allProfessionLists; // requirement keys
        std::unordered_set<SpellPtr> professionSpells;
        std::uint32_t lists = 0, spells = 0;          // for the log line

        bool SkipList(std::uint32_t requirement) const { return allProfessionLists.count(requirement) != 0; }
        bool SkipSpell(SpellPtr spell) const { return professionSpells.count(spell) != 0; }
    };

    // lists: iterable of (requirement, spellList) where spellList iterates
    // (SpellPtr, trainers). isProfession(SpellPtr) is the static test.
    template <class SpellPtr, class Lists, class IsProfession>
    ProfessionFilter<SpellPtr> BuildProfessionFilter(void const* source, Lists const& lists, IsProfession&& isProfession)
    {
        ProfessionFilter<SpellPtr> f;
        f.source = source;
        for (auto const& [requirement, spellList] : lists)
        {
            ++f.lists;
            bool all = true;
            for (auto const& entry : spellList)
            {
                ++f.spells;
                if (isProfession(entry.first))
                    f.professionSpells.insert(entry.first);
                else
                    all = false;
            }
            if (all)
                f.allProfessionLists.insert(std::uint32_t(requirement));
        }
        return f;
    }

    // ---- 3. attackers: the share path's value name ----
    // Exactly the old expression. Never "attackers" or "attackers::<q>".
    inline std::string OldShareValueName(std::string const& qualifier)
    {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wstring-plus-int"
#pragma clang diagnostic ignored "-Wparentheses"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Waddress"
#endif
        std::string valueName = "attackers" + !qualifier.empty() ? "::" + qualifier : "";
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
        return valueName;
    }
    // The old path only did something when another bot held a value with that
    // name, which only the old path itself could create: never.
    constexpr bool kShareAttackersReachable = false;

    // ---- 4. nearest friendly players: cheap test before line of sight ----
    // Old: IsSafe && (ignoreLos || LOS) && Accept. New: IsSafe && PreAccept &&
    // (ignoreLos || LOS) && Accept, PreAccept being a pure part of Accept.
    template <class Safe, class Pre, class Los, class Accept>
    bool KeepUnit(Safe&& safe, Pre&& pre, bool ignoreLos, Los&& los, Accept&& accept)
    {
        return safe() && pre() && (ignoreLos || los()) && accept();
    }

    // ---- runtime (QuestValues.cpp) ----
    // PlayerTravelInfo's organic flag, without building a PlayerTravelInfo.
    bool OrganicTravelBot(Player* bot);
    // Match only the requested objective, not another slot of the same quest.
    bool QuestObjectiveHasEntry(std::uint32_t questId, std::uint32_t objective, std::int32_t entry, bool organic);
}
}

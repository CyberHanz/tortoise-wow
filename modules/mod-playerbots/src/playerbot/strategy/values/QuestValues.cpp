
#include "playerbot/playerbot.h"
#include "QuestValues.h"
#include "SharedValueContext.h"
#include "ItemUsageValue.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/QuestGoTravel.h"
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "ScriptMgr.h"
#include "playerbot/QuestChainFix.h" // QUEST_CHAIN_FIX_20261102
#include "playerbot/QuestRewardUnique.h" // STALL_UNIQUE_REWARD_20261123
#include "playerbot/ExplorationQuestTravel.h" // EXPLORATION_QUEST_TRAVEL_FIX_20261106
#include "playerbot/AiValueCost.h" // AI_VALUE_COST_20261106
#include "playerbot/TemplateRange.h" // AI_VALUE_COST_20261106
#include "playerbot/strategy/deathknight/DKActions.h"
#include "playerbot/TravelDeadlockRecovery.h" // QUEST_ITEM_USE_20261122
#include "playerbot/GroupObjectiveProgressWiring.h" // QUEST_ITEM_KILL_HANDOFF_20261122
#include "Maps/CellImpl.h"
#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"

#include <algorithm>
#include <ctime>
#include <cstdio>
#include <limits>
#include <mutex>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

using namespace ai;

namespace
{
    struct NearbySpell
    {
        uint32 go = 0;
        float range = 0.f;
        bool known = false;
    };

    // One lookup per spell. A missing script is not cached: the relation map
    // can be built before scripts are registered.
    NearbySpell const* NearbySpellRule(uint32 spellId)
    {
        static std::unordered_map<uint32, NearbySpell> known;
        auto found = known.find(spellId);
        if (found != known.end())
            return &found->second;

        SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
        if (!spell || !spell->ScriptId)
        {
            NearbySpell empty;
            empty.known = true;
            known[spellId] = empty;
            return &known[spellId];
        }

        std::unique_ptr<SpellScript> script(sScriptMgr.GetSpellScript(spell));
        if (!script)
            return nullptr;

        NearbySpell rule;
        rule.go = script->RequiredNearbyGameObject();
        rule.range = script->RequiredNearbyRange();
        rule.known = true;
        known[spellId] = rule;
        return &known[spellId];
    }

    uint32 RequiredNearbyGameObject(uint32 spellId)
    {
        NearbySpell const* rule = NearbySpellRule(spellId);
        return rule ? rule->go : 0;
    }

    float RequiredNearbyRange(uint32 spellId)
    {
        NearbySpell const* rule = NearbySpellRule(spellId);
        return rule ? rule->range : 0.f;
    }

    float SpellReach(SpellEntry const* spell)
    {
        if (!spell)
            return 0.f;
        SpellRangeEntry const* range = sServerFacade.LookupSpellRangeEntry(spell->rangeIndex);
        float reach = range ? range->maxRange : 0.f;
        if (reach <= 0.f && spell->EffectImplicitTargetA[0] != TARGET_UNIT_CASTER)
            reach = INTERACTION_DISTANCE;
        return reach;
    }
}

// QUEST_ITEM_CHAIN_M2_20261025: the chain map. One pass over the quest
// templates (their SrcItem/ReqSource items and those items' spells) and one
// over the gameobject templates (spell focus objects). Built once, on the
// first call (thread safe static), never changed afterwards.
namespace
{
    struct QuestItemChainRegistry
    {
        std::unordered_map<uint32, quest_item_chain::Link> byObjective; // questId * 4 + objective
        std::unordered_map<uint32, std::vector<uint32>> focusObjects;   // focus id -> gameobject entries
        std::unordered_map<uint32, std::pair<uint32, float>> objectFocus; // entry -> focus id, radius
        // QUEST_LOCK_KEY_USE_20261107
        std::unordered_map<uint32, quest_lock_key::Link> lockKeyByObjective;     // questId * 4 + objective
        std::unordered_map<uint32, std::vector<quest_lock_key::Link>> lockKeyByObject; // gameobject entry -> links
    };

    QuestItemChainRegistry BuildQuestItemChains()
    {
        QuestItemChainRegistry registry;

        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;

            uint32 candidates[1 + QUEST_SOURCE_ITEM_IDS_COUNT];
            uint32 candidateCount = 0;
            candidates[candidateCount++] = quest->GetSrcItemId();
            for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
                candidates[candidateCount++] = quest->ReqSourceId[i];

            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
            {
                uint32 const created = quest->ReqItemId[objective];
                if (!created || !quest->ReqItemCount[objective])
                    continue;

                for (uint32 c = 0; c < candidateCount; ++c)
                {
                    uint32 const source = candidates[c];
                    if (!quest_item_chain::IsSourceCandidate(source, created))
                        continue;
                    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(source);
                    if (!proto)
                        continue;

                    bool found = false;
                    for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS && !found; ++k)
                    {
                        uint32 const spellId = proto->Spells[k].SpellId;
                        SpellEntry const* spell = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
                        if (!spell)
                            continue;
                        uint32 effects[MAX_EFFECT_INDEX];
                        uint32 itemTypes[MAX_EFFECT_INDEX];
                        for (int e = 0; e < MAX_EFFECT_INDEX; ++e)
                        {
                            effects[e] = uint32(spell->Effect[e]);
                            itemTypes[e] = uint32(spell->EffectItemType[e]);
                        }
                        if (!quest_item_chain::SpellCreates(effects, itemTypes, MAX_EFFECT_INDEX, created))
                            continue;

                        quest_item_chain::Link link;
                        link.sourceItem = source;
                        link.spellId = spellId;
                        link.focusId = spell->RequiresSpellFocus;
                        link.createdItem = created;
                        if (link.Valid())
                        {
                            registry.byObjective[questId * 4 + objective] = link;
                            found = true;
                        }
                    }
                    if (found)
                        break;
                }
            }
        }

        for (auto const& [goEntry, info] : sObjectMgr.GetGameObjectInfoMap())
        {
            if (info.type != GAMEOBJECT_TYPE_SPELL_FOCUS || !goEntry || !info.spellFocus.focusId)
                continue;
            if (goEntry > uint32(std::numeric_limits<int32>::max()))
                continue;
            registry.focusObjects[info.spellFocus.focusId].push_back(goEntry);
            registry.objectFocus[goEntry] = { info.spellFocus.focusId, float(info.spellFocus.dist) };
        }

        // QUEST_LOCK_KEY_USE_20261107: a carried key item whose use spell is the
        // objective's ReqSpellCast, opens a gameobject lock, and that lock (of
        // the objective gameobject) takes exactly this item. Every link is
        // checked; anything missing leaves the objective out.
        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;

            uint32 candidates[1 + QUEST_SOURCE_ITEM_IDS_COUNT];
            uint32 candidateCount = 0;
            candidates[candidateCount++] = quest->GetSrcItemId();
            for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
                candidates[candidateCount++] = quest->ReqSourceId[i];

            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
            {
                int32 const reqGo = quest->ReqCreatureOrGOId[objective];
                uint32 const reqSpell = quest->ReqSpell[objective];
                if (reqGo >= 0 || !reqSpell || !quest->ReqCreatureOrGOCount[objective])
                    continue;

                uint32 const goEntry = quest_go_travel::GameObjectEntryFromSigned(reqGo);
                GameObjectInfo const* goInfo = goEntry ? sObjectMgr.GetGameObjectInfo(goEntry) : nullptr;
                uint32 const lockId = goInfo ? goInfo->GetLockId() : 0;
                LockEntry const* lock = lockId ? sLockStore.LookupEntry(lockId) : nullptr;
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(reqSpell);
                if (!lock || !spell || goEntry > uint32(std::numeric_limits<int32>::max()))
                    continue;

                uint32 lockTypes[MAX_LOCK_CASE];
                uint32 lockIndexes[MAX_LOCK_CASE];
                for (int i = 0; i < MAX_LOCK_CASE; ++i)
                {
                    lockTypes[i] = uint32(lock->Type[i]);
                    lockIndexes[i] = uint32(lock->Index[i]);
                }

                uint32 effects[MAX_EFFECT_INDEX];
                uint32 targetsA[MAX_EFFECT_INDEX];
                for (int e = 0; e < MAX_EFFECT_INDEX; ++e)
                {
                    effects[e] = uint32(spell->Effect[e]);
                    targetsA[e] = uint32(spell->EffectImplicitTargetA[e]);
                }
                bool const opensLock = quest_lock_key::SpellOpensGameObjectLock(effects, targetsA, MAX_EFFECT_INDEX);

                SpellRangeEntry const* spellRange = sServerFacade.LookupSpellRangeEntry(spell->rangeIndex);
                float const range = quest_lock_key::KeyUseRange(spellRange ? spellRange->maxRange : 0.f, INTERACTION_DISTANCE);

                bool found = false;
                for (uint32 c = 0; c < candidateCount && !found; ++c)
                {
                    uint32 const source = candidates[c];
                    ItemPrototype const* proto = source ? sObjectMgr.GetItemPrototype(source) : nullptr;
                    if (!proto)
                        continue;
                    bool const accepts = quest_lock_key::LockAcceptsKeyItem(lockTypes, lockIndexes, MAX_LOCK_CASE, source);
                    for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS && !found; ++k)
                    {
                        auto const& spellData = proto->Spells[k];
                        if (spellData.SpellId != reqSpell)
                            continue;
#ifdef MANGOSBOT_ZERO
                        bool const onUse = spellData.SpellTrigger == ITEM_SPELLTRIGGER_ON_USE || spellData.SpellTrigger == ITEM_SPELLTRIGGER_ON_NO_DELAY_USE;
#else
                        bool const onUse = spellData.SpellTrigger == ITEM_SPELLTRIGGER_ON_USE;
#endif
                        if (!quest_lock_key::IsLockKeyObjective(reqGo, reqSpell, source, spellData.SpellId, onUse, opensLock, lockId, accepts))
                            continue;

                        quest_lock_key::Link link;
                        link.questId = questId;
                        link.objective = objective;
                        link.sourceItem = source;
                        link.spellId = reqSpell;
                        link.goEntry = goEntry;
                        link.range = range;
                        if (!link.Valid())
                            continue;
                        registry.lockKeyByObjective[questId * 4 + objective] = link;
                        registry.lockKeyByObject[goEntry].push_back(link);
                        found = true;
                    }
                }
            }
        }

        sLog.outString("QuestLockKeyUse: %u quest objectives with a key item gameobject use.",
            uint32(registry.lockKeyByObjective.size()));

        sLog.outString("QuestItemChainM2: %u quest objectives with a source item chain, %u spell focus objects.",
            uint32(registry.byObjective.size()), uint32(registry.objectFocus.size()));
        return registry;
    }

    QuestItemChainRegistry const& QuestItemChains()
    {
        static QuestItemChainRegistry const registry = BuildQuestItemChains();
        return registry;
    }

    bool IsOrganicTestbot(Player* bot)
    {
        return bot && bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    }

    // QUEST_RITUAL_SUMMON_20261121: one registry for every quest whose carried
    // item sends an event that temp-summons the kill objective. Spawns are
    // scored later from the entry guid map that LoadQuestTravelTable already
    // holds. Nothing here walks the world per bot.
    struct RitualLink
    {
        uint32 questId = 0;
        uint8 objective = 0;
        uint32 sourceItem = 0;
        uint32 goEntry = 0;
        float eventX = 0.f;
        float eventY = 0.f;
        float eventZ = 0.f;
        uint32 mapId = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        float bestDist2 = 0.f;
        bool haveBest = false;
        bool judged = false;
        bool circle = false;
    };

    struct RitualRegistry
    {
        std::unordered_map<uint64, std::vector<uint32>> objectsByObjective;
        std::unordered_map<uint32, std::vector<RitualLink>> byGo;
        std::vector<int32> candidates;
    };

    void AddUnique(std::vector<uint32>& ids, uint32 id)
    {
        if (!id)
            return;
        for (uint32 existing : ids)
            if (existing == id)
                return;
        ids.push_back(id);
    }

    RitualRegistry BuildRituals()
    {
        RitualRegistry registry;
        struct Raw
        {
            uint32 questId = 0;
            uint8 objective = 0;
            uint32 sourceItem = 0;
            uint32 focusId = 0;
            float eventX = 0.f;
            float eventY = 0.f;
            float eventZ = 0.f;
            std::vector<uint32> allowed;
        };
        std::vector<Raw> raws;

        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;

            uint32 candidates[1 + QUEST_SOURCE_ITEM_IDS_COUNT];
            uint32 candidateCount = 0;
            candidates[candidateCount++] = quest->GetSrcItemId();
            for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
                candidates[candidateCount++] = quest->ReqSourceId[i];

            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
            {
                int32 const reqId = quest->ReqCreatureOrGOId[objective];
                uint32 const reqCount = quest->ReqCreatureOrGOCount[objective];
                bool matched = false;
                for (uint32 c = 0; c < candidateCount && !matched; ++c)
                {
                    uint32 const source = candidates[c];
                    if (!source)
                        continue;
                    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(source);
                    if (!proto)
                        continue;
                    for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS && !matched; ++k)
                    {
                        uint32 const spellId = proto->Spells[k].SpellId;
                        if (!quest_ritual::OnUseSpell(proto->Spells[k].SpellTrigger, spellId))
                            continue;
                        SpellEntry const* spell = sSpellMgr.GetSpellEntry(spellId);
                        if (!spell)
                            continue;
                        uint32 effects[MAX_EFFECT_INDEX];
                        int32 misc[MAX_EFFECT_INDEX];
                        for (int e = 0; e < MAX_EFFECT_INDEX; ++e)
                        {
                            effects[e] = spell->Effect[e];
                            misc[e] = spell->EffectMiscValue[e];
                        }
                        uint32 eventId = 0;
                        if (!quest_ritual::SendEventId(spell->RequiresSpellFocus, effects, misc, uint8(MAX_EFFECT_INDEX), &eventId))
                            continue;
                        auto const event = sEventScripts.find(eventId);
                        if (event == sEventScripts.end())
                            continue;
                        for (auto const& row : event->second)
                        {
                            quest_ritual::SummonAt summon;
                            if (!quest_ritual::TempSummon(row.second.command, row.second.summonCreature.creatureEntry,
                                    row.second.x, row.second.y, row.second.z, &summon))
                                continue;
                            if (!quest_ritual::KillObjective(reqId, reqCount, summon.creature))
                                continue;

                            Raw raw;
                            raw.questId = questId;
                            raw.objective = uint8(objective);
                            raw.sourceItem = source;
                            raw.focusId = spell->RequiresSpellFocus;
                            raw.eventX = summon.x;
                            raw.eventY = summon.y;
                            raw.eventZ = summon.z;
                            SpellScriptTargetBounds const bounds = sSpellMgr.GetSpellScriptTargetBounds(spellId);
                            for (auto it = bounds.first; it != bounds.second; ++it)
                                if (it->second.type == SPELL_TARGET_TYPE_GAMEOBJECT)
                                    AddUnique(raw.allowed, it->second.targetEntry);
                            raws.push_back(std::move(raw));
                            matched = true;
                            break;
                        }
                    }
                }
            }
        }

        bool needFocusTemplates = false;
        for (Raw const& raw : raws)
            if (raw.allowed.empty() && raw.focusId)
                needFocusTemplates = true;
        if (needFocusTemplates)
        {
            std::unordered_map<uint32, std::vector<uint32>> byFocus;
            for (auto const& [goEntry, info] : sObjectMgr.GetGameObjectInfoMap())
            {
                if (info.type != GAMEOBJECT_TYPE_SPELL_FOCUS || !goEntry || !info.spellFocus.focusId)
                    continue;
                byFocus[info.spellFocus.focusId].push_back(goEntry);
            }
            for (Raw& raw : raws)
                if (raw.allowed.empty())
                    raw.allowed = byFocus[raw.focusId];
        }

        for (Raw const& raw : raws)
        {
            std::vector<uint32> objects;
            for (uint32 goEntry : raw.allowed)
            {
                if (!goEntry || goEntry > uint32(std::numeric_limits<int32>::max()))
                    continue;
                AddUnique(objects, goEntry);
                RitualLink link;
                link.questId = raw.questId;
                link.objective = raw.objective;
                link.sourceItem = raw.sourceItem;
                link.goEntry = goEntry;
                link.eventX = raw.eventX;
                link.eventY = raw.eventY;
                link.eventZ = raw.eventZ;
                registry.byGo[goEntry].push_back(link);
                int32 const signedEntry = -int32(goEntry);
                bool known = false;
                for (int32 existing : registry.candidates)
                    if (existing == signedEntry)
                        known = true;
                if (!known)
                    registry.candidates.push_back(signedEntry);
            }
            if (!objects.empty())
                registry.objectsByObjective[uint64(raw.questId) * 4 + raw.objective] = std::move(objects);
        }
        return registry;
    }

    RitualRegistry& Rituals()
    {
        static RitualRegistry registry = BuildRituals();
        return registry;
    }
}

std::vector<uint32> const* ai::QuestRitualObjects(uint32 questId, uint8 objective)
{
    if (!questId || objective >= 4)
        return nullptr;
    auto const& map = Rituals().objectsByObjective;
    auto const found = map.find(uint64(questId) * 4 + objective);
    if (found == map.end() || found->second.empty())
        return nullptr;
    return &found->second;
}

std::vector<int32> const& ai::QuestRitualCandidateEntries()
{
    return Rituals().candidates;
}

void ai::QuestRitualBeginResolve()
{
    for (auto& entry : Rituals().byGo)
        for (RitualLink& link : entry.second)
        {
            link.haveBest = false;
            link.bestDist2 = 0.f;
            link.judged = false;
            link.circle = false;
        }
}

void ai::QuestRitualNoteSpawn(int32 signedEntry, uint32 mapId, float x, float y, float z)
{
    if (signedEntry >= 0)
        return;
    auto const found = Rituals().byGo.find(uint32(-signedEntry));
    if (found == Rituals().byGo.end())
        return;
    float const max2 = quest_ritual::kCircleMatchYards * quest_ritual::kCircleMatchYards;
    for (RitualLink& link : found->second)
    {
        float const dist2 = quest_ritual::Dist2(x, y, z, link.eventX, link.eventY, link.eventZ);
        if (dist2 > max2)
            continue;
        if (link.haveBest && dist2 >= link.bestDist2)
            continue;
        link.haveBest = true;
        link.bestDist2 = dist2;
        link.mapId = mapId;
        link.x = x;
        link.y = y;
        link.z = z;
    }
}

void ai::QuestRitualChooseCircles()
{
    struct Winner
    {
        uint32 go = 0;
        size_t index = 0;
        float dist2 = 0.f;
    };
    std::unordered_map<uint64, Winner> winners;
    for (auto& entry : Rituals().byGo)
    {
        for (size_t i = 0; i < entry.second.size(); ++i)
        {
            RitualLink& link = entry.second[i];
            link.judged = true;
            link.circle = false;
            if (!link.haveBest)
                continue;
            uint64 const key = uint64(link.questId) * 4 + link.objective;
            auto const found = winners.find(key);
            if (found != winners.end() && found->second.dist2 <= link.bestDist2)
                continue;
            winners[key] = Winner{ entry.first, i, link.bestDist2 };
        }
    }

    uint32 chosen = 0;
    for (auto const& winner : winners)
    {
        RitualLink& link = Rituals().byGo[winner.second.go][winner.second.index];
        link.circle = true;
        ++chosen;
        sLog.outString("Quest ritual circle: quest %u objective %u go %u map %u (%.1f, %.1f, %.1f)",
            link.questId, uint32(link.objective), link.goEntry, link.mapId, link.x, link.y, link.z);
    }
    sLog.outString("Quest ritual summon circles: %u", chosen);
}

bool ai::QuestRitualTravelPointAllowed(uint32 questId, int32 entry, uint32 mapId, float x, float y, float z)
{
    if (entry >= 0)
        return true;
    auto const found = Rituals().byGo.find(uint32(-entry));
    if (found == Rituals().byGo.end())
        return true;
    bool constrains = false;
    for (RitualLink const& link : found->second)
    {
        if (link.questId != questId)
            continue;
        constrains = true;
        if (link.circle && quest_ritual::PointIsCircle(mapId, x, y, z, link.mapId, link.x, link.y, link.z))
            return true;
    }
    return !constrains;
}

bool ai::QuestRitualUsableAt(Player* bot, uint32 itemId, uint32 goEntry, uint32 mapId, float x, float y, float z, bool checkPosition, float* range)
{
    if (!bot || !goEntry)
        return false;
    auto const found = Rituals().byGo.find(goEntry);
    if (found == Rituals().byGo.end())
        return false;
    for (RitualLink const& link : found->second)
    {
        if (!link.circle)
            continue;
        if (itemId && itemId != link.sourceItem)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(link.questId);
        if (!quest)
            continue;
        auto const status = bot->getQuestStatusMap().find(link.questId);
        bool const incomplete = status != bot->getQuestStatusMap().end() && !status->second.m_rewarded &&
            status->second.m_status == QUEST_STATUS_INCOMPLETE;
        uint32 const have = incomplete ? status->second.m_creatureOrGOcount[link.objective] : 0;
        uint32 const need = quest->ReqCreatureOrGOCount[link.objective];
        uint32 const carried = bot->GetItemCount(link.sourceItem, false);
        bool const atCircle = !checkPosition || quest_ritual::PointIsCircle(mapId, x, y, z, link.mapId, link.x, link.y, link.z);
        if (!quest_ritual::ShouldUse(incomplete, carried, have, need, atCircle))
            continue;
        if (range)
            *range = quest_ritual::kUseRangeYards;
        return true;
    }
    return false;
}

// ---- QUEST_ITEM_USE_20261122 ----------------------------------------------
// spell_script_target links, item reservation, start items and failure memory.
// Pure rules in QuestItemUse.h. No quest, item, spell or creature ids.
namespace
{
    bool ItemSpellOnUse(uint32 trigger)
    {
#ifdef MANGOSBOT_ZERO
        return trigger == ITEM_SPELLTRIGGER_ON_USE || trigger == ITEM_SPELLTRIGGER_ON_NO_DELAY_USE;
#else
        return trigger == ITEM_SPELLTRIGGER_ON_USE;
#endif
    }

    uint64 PairKey(uint32 questId, int32 entry)
    {
        return (uint64(questId) << 32) | uint64(uint32(entry));
    }

    struct ScriptUseRegistry
    {
        std::vector<quest_item_use::ScriptLink> links;
        std::vector<char> active;                                   // per link
        std::unordered_map<uint64, std::vector<size_t>> byObjective; // quest * 4 + objective
        std::unordered_map<int32, std::vector<size_t>> byTarget;     // signed entry
        std::unordered_map<uint32, std::vector<size_t>> byItem;
        std::unordered_map<uint64, std::vector<int32>> indirectTargets; // quest * 4 + objective
        // quest-item reservation: item -> quests whose giver/taker/objective is
        // a script target of one of its on-use spells (all quest-class items).
        std::unordered_map<uint32, std::vector<uint32>> relatedQuests;
        bool resolved = false;
    };

    ScriptUseRegistry BuildScriptUse()
    {
        ScriptUseRegistry registry;
        uint32 direct = 0, indirect = 0, skippedCovered = 0;

        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;

            std::vector<uint32> items;
            auto addItem = [&items](uint32 id)
            {
                if (!id)
                    return;
                for (uint32 known : items)
                    if (known == id)
                        return;
                items.push_back(id);
            };
            addItem(quest->GetSrcItemId());
            for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
                addItem(quest->ReqSourceId[i]);
            for (uint32 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
                addItem(quest->ReqItemId[i]);
            if (items.empty())
                continue;

            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
            {
                int32 const reqId = quest->ReqCreatureOrGOId[objective];
                if (!reqId || !quest->ReqCreatureOrGOCount[objective])
                    continue;

                bool const covered = QuestRitualObjects(questId, uint8(objective)) != nullptr ||
                    QuestLockKeyFor(questId, uint8(objective)) != nullptr;

                for (uint32 itemId : items)
                {
                    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
                    if (!proto)
                        continue;
                    for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
                    {
                        uint32 const spellId = proto->Spells[k].SpellId;
                        if (!spellId || !ItemSpellOnUse(proto->Spells[k].SpellTrigger))
                            continue;
                        SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
                        if (!spell)
                            continue;

                        SpellScriptTargetBounds const bounds = sSpellMgr.GetSpellScriptTargetBounds(spellId);
                        for (auto it = bounds.first; it != bounds.second; ++it)
                        {
                            uint8 const type = uint8(it->second.type);
                            int32 const target = quest_item_use::SignedTarget(type, it->second.targetEntry);
                            if (!target)
                                continue;
                            if (covered)
                            {
                                ++skippedCovered;
                                continue;
                            }

                            quest_item_use::ScriptLink link;
                            link.questId = questId;
                            link.objective = uint8(objective);
                            link.itemId = itemId;
                            link.spellId = spellId;
                            link.target = target;
                            link.type = type;
                            link.direct = quest_item_use::ScriptTargetMatches(type, it->second.targetEntry, reqId);
                            link.range = quest_item_use::ScriptUseRange(SpellReach(spell), INTERACTION_DISTANCE);
                            if (!link.Valid())
                                continue;

                            size_t const index = registry.links.size();
                            registry.links.push_back(link);
                            // Direct links need no spawn check: the objective's own
                            // destination already exists. Indirect ones wait for Resolve.
                            registry.active.push_back(link.direct ? 1 : 0);
                            registry.byObjective[uint64(questId) * 4 + objective].push_back(index);
                            registry.byTarget[target].push_back(index);
                            registry.byItem[itemId].push_back(index);
                            if (link.direct)
                                ++direct;
                            else
                            {
                                ++indirect;
                                std::vector<int32>& targets = registry.indirectTargets[uint64(questId) * 4 + objective];
                                bool known = false;
                                for (int32 t : targets)
                                    known = known || t == target;
                                if (!known)
                                    targets.push_back(target);
                            }
                        }
                    }
                }
            }
        }

        // Reservation only: quest-class items whose spell names a creature
        // or object that gives, takes or is an objective of some quest.
        std::unordered_map<int32, std::vector<uint32>> questsOfEntry;
        QuestObjectMgr* questObjectMgr = (QuestObjectMgr*)&sObjectMgr;
        for (auto const& [entry, questId] : questObjectMgr->GetCreatureQuestRelationsMap())
            questsOfEntry[int32(entry)].push_back(questId);
        for (auto const& [entry, questId] : questObjectMgr->GetCreatureQuestInvolvedRelationsMap())
            questsOfEntry[int32(entry)].push_back(questId);
        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
            if (Quest const* quest = questPtr.get())
                for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
                    if (quest->ReqCreatureOrGOId[objective])
                        questsOfEntry[quest->ReqCreatureOrGOId[objective]].push_back(questId);

        for (uint32 itemId = 1; itemId < sItemStorage.GetMaxEntry(); ++itemId)
        {
            ItemPrototype const* proto = sItemStorage.LookupEntry<ItemPrototype>(itemId);
            if (!proto || proto->Class != ITEM_CLASS_QUEST)
                continue;
            for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
            {
                uint32 const spellId = proto->Spells[k].SpellId;
                if (!spellId || !ItemSpellOnUse(proto->Spells[k].SpellTrigger))
                    continue;
                SpellScriptTargetBounds const bounds = sSpellMgr.GetSpellScriptTargetBounds(spellId);
                for (auto it = bounds.first; it != bounds.second; ++it)
                {
                    int32 const target = quest_item_use::SignedTarget(uint8(it->second.type), it->second.targetEntry);
                    auto const found = target ? questsOfEntry.find(target) : questsOfEntry.end();
                    if (found == questsOfEntry.end())
                        continue;
                    std::vector<uint32>& quests = registry.relatedQuests[itemId];
                    for (uint32 questId : found->second)
                        if (std::find(quests.begin(), quests.end(), questId) == quests.end())
                            quests.push_back(questId);
                }
            }
        }

        sLog.outString("QuestItemUse: %u script-target links (%u direct, %u indirect, %u left to ritual/lock key), %u reserved quest items.",
            uint32(registry.links.size()), direct, indirect, skippedCovered, uint32(registry.relatedQuests.size()));
        return registry;
    }

    ScriptUseRegistry& ScriptUse()
    {
        static ScriptUseRegistry registry = BuildScriptUse();
        return registry;
    }

    // Pairs (quest, entry) the relation map holds only because of an
    // indirect link. Filled while the relation map is built.
    std::mutex scriptPairMutex;
    std::unordered_set<uint64> scriptOnlyPairs;

    // Failure memory, per bot (guid counter). Bots of one map may run on
    // different worker threads, so every access takes the lock; an access
    // is one hash lookup and happens only around an actual item use.
    std::mutex useMemoryMutex;
    std::unordered_map<uint32, std::unordered_map<uint64, quest_item_use::Attempt>> useMemory;

    bool LinkObjectiveOpen(Player* bot, quest_item_use::ScriptLink const& link)
    {
        Quest const* quest = sObjectMgr.GetQuestTemplate(link.questId);
        if (!quest)
            return false;
        auto const status = bot->getQuestStatusMap().find(link.questId);
        if (status == bot->getQuestStatusMap().end() || status->second.m_rewarded ||
            status->second.m_status != QUEST_STATUS_INCOMPLETE)
            return false;
        return status->second.m_creatureOrGOcount[link.objective] < quest->ReqCreatureOrGOCount[link.objective];
    }

    void LogItemUse(Player* bot, char const* what, uint32 questId, uint8 objective, uint32 itemId, char const* detail)
    {
        if (!bot)
            return;
        Log::Instance().out(LOG_BOT_DIAG, "[QuestItemUse] bot=%s guid=%u level=%u event=%s quest=%u objective=%u item=%u %s",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), what, questId, uint32(objective), itemId, detail ? detail : "");
    }
}

std::vector<int32> const* ai::QuestScriptUseTargets(uint32 questId, uint8 objective)
{
    if (!questId || objective >= 4)
        return nullptr;
    auto const& map = ScriptUse().indirectTargets;
    auto const found = map.find(uint64(questId) * 4 + objective);
    if (found == map.end() || found->second.empty())
        return nullptr;
    return &found->second;
}

void ai::QuestScriptUseResolve(std::function<bool(int32)> const& hasSpawns)
{
    ScriptUseRegistry& registry = ScriptUse();
    uint32 kept = 0, dropped = 0;
    for (size_t i = 0; i < registry.links.size(); ++i)
    {
        quest_item_use::ScriptLink const& link = registry.links[i];
        Quest const* quest = sObjectMgr.GetQuestTemplate(link.questId);
        int32 const objectiveEntry = quest ? quest->ReqCreatureOrGOId[link.objective] : 0;
        bool const keep = quest_item_use::KeepLink(link.direct, objectiveEntry && hasSpawns(objectiveEntry),
            hasSpawns(link.target), false);
        registry.active[i] = keep ? 1 : 0;
        if (link.direct)
            continue;
        if (keep)
            ++kept;
        else
            ++dropped;
    }
    registry.resolved = true;
    sLog.outString("QuestItemUse: %u indirect script targets kept as travel points, %u dropped (objective has spawns or target has none).",
        kept, dropped);
}

bool ai::QuestScriptUseEntryInactive(uint32 questId, int32 entry)
{
    {
        std::lock_guard<std::mutex> lock(scriptPairMutex);
        if (scriptOnlyPairs.find(PairKey(questId, entry)) == scriptOnlyPairs.end())
            return false;
    }
    // The pair may also exist for another reason added later in the same
    // build (objective, giver or taker of this quest): never drop that.
    if (Quest const* quest = sObjectMgr.GetQuestTemplate(questId))
        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
            if (quest->ReqCreatureOrGOId[objective] == entry)
                return false;
    auto relationHas = [questId](QuestRelationsMapBounds bounds)
    {
        for (auto it = bounds.first; it != bounds.second; ++it)
            if (it->second == questId)
                return true;
        return false;
    };
    if (entry > 0 && (relationHas(sObjectMgr.GetCreatureQuestRelationsMapBounds(uint32(entry))) ||
            relationHas(sObjectMgr.GetCreatureQuestInvolvedRelationsMapBounds(uint32(entry)))))
        return false;
    if (entry < 0 && (relationHas(sObjectMgr.GetGOQuestRelationsMapBounds(uint32(-entry))) ||
            relationHas(sObjectMgr.GetGOQuestInvolvedRelationsMapBounds(uint32(-entry)))))
        return false;

    ScriptUseRegistry& registry = ScriptUse();
    auto const found = registry.byTarget.find(entry);
    if (found == registry.byTarget.end())
        return true;
    for (size_t index : found->second)
        if (registry.links[index].questId == questId && registry.active[index])
            return false;
    return true;
}

bool ai::QuestScriptUseUsableAt(Player* bot, uint32 itemId, int32 signedEntry, float* range, uint8* type)
{
    if (!bot || !signedEntry)
        return false;
    ScriptUseRegistry& registry = ScriptUse();
    auto const found = registry.byTarget.find(signedEntry);
    if (found == registry.byTarget.end())
        return false;
    for (size_t index : found->second)
    {
        if (!registry.active[index])
            continue;
        quest_item_use::ScriptLink const& link = registry.links[index];
        if (itemId && link.itemId != itemId)
            continue;
        if (!bot->HasItemCount(link.itemId, 1))
            continue;
        if (!LinkObjectiveOpen(bot, link))
            continue;
        if (QuestItemUseCoolingDown(bot, link.questId, link.objective, link.itemId))
            continue;
        if (range)
            *range = link.range;
        if (type)
            *type = link.type;
        return true;
    }
    return false;
}

bool ai::QuestScriptUseWantsCorpse(Player* bot, int32 signedEntry)
{
    uint8 type = quest_item_use::kTargetCreature;
    return signedEntry > 0 && QuestScriptUseUsableAt(bot, 0, signedEntry, nullptr, &type) &&
        quest_item_use::SearchCorpse(type);
}

bool ai::QuestUseItemReserved(Player* bot, uint32 itemId)
{
    if (!bot || !itemId)
        return false;
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
    if (!proto)
        return false;

    // A quest start item whose quest is still ahead of the bot.
    if (proto->StartQuest)
    {
        if (Quest const* quest = sObjectMgr.GetQuestTemplate(proto->StartQuest))
        {
            auto const status = bot->getQuestStatusMap().find(quest->GetQuestId());
            bool const inLog = bot->FindQuestSlot(quest->GetQuestId()) < MAX_QUEST_LOG_SIZE;
            bool const rewarded = status != bot->getQuestStatusMap().end() && status->second.m_rewarded;
            if (quest_item_use::StartItemReserved(quest->GetQuestId(), inLog, rewarded,
                    bot->SatisfyQuestClass(quest, false) && bot->SatisfyQuestRace(quest, false)))
                return true;
        }
    }

    ScriptUseRegistry& registry = ScriptUse();

    // A script-use link of an open objective.
    auto const byItem = registry.byItem.find(itemId);
    if (byItem != registry.byItem.end())
        for (size_t index : byItem->second)
            if (LinkObjectiveOpen(bot, registry.links[index]))
                return true;

    // The spell names a giver / taker / objective of a quest in the log
    // (an item carried over from an earlier step of the chain).
    auto const related = registry.relatedQuests.find(itemId);
    if (related != registry.relatedQuests.end())
        for (uint32 questId : related->second)
        {
            auto const status = bot->getQuestStatusMap().find(questId);
            if (status == bot->getQuestStatusMap().end() || status->second.m_rewarded)
                continue;
            if (status->second.m_status == QUEST_STATUS_INCOMPLETE || status->second.m_status == QUEST_STATUS_COMPLETE)
                return true;
        }

    return false;
}

bool ai::HasUsableQuestStartItem(Player* bot)
{
    PlayerbotAI* ai = bot ? GetBotAI(bot) : nullptr;
    if (!ai)
        return false;
    std::list<Item*> items = ai->GetAiObjectContext()->GetValue<std::list<Item*>>("inventory items", "quest")->Get();
    for (Item* item : items)
    {
        ItemPrototype const* proto = item ? item->GetProto() : nullptr;
        if (!proto || !proto->StartQuest)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(proto->StartQuest);
        if (!quest)
            continue;
        bool const cooling = QuestItemUseCoolingDown(bot, quest->GetQuestId(), quest_item_use::kStartObjective, proto->ItemId);
        if (quest_item_use::StartItemUsable(quest->GetQuestId(), bot->CanTakeQuest(quest, false),
                bot->CanAddQuest(quest, false), ai->HasActivePlayerMaster(), bot->IsInCombat(), cooling))
            return true;
    }
    return false;
}

bool ai::QuestItemUseCoolingDown(Player* bot, uint32 questId, uint8 objective, uint32 itemId)
{
    if (!bot)
        return false;
    uint32 const have = QuestObjectiveHave(bot, questId, objective);
    std::lock_guard<std::mutex> lock(useMemoryMutex);
    auto const perBot = useMemory.find(bot->GetGUIDLow());
    if (perBot == useMemory.end())
        return false;
    auto const found = perBot->second.find(quest_item_use::Key(questId, objective, itemId));
    if (found == perBot->second.end())
        return false;
    // Credit can arrive outside Record (loot, group credit, delayed script).
    // A changed native counter invalidates the old failure before its gate
    // can prevent the next attempt; a decreased counter is a new quest run.
    if (found->second.seen && have != found->second.lastHave)
    {
        perBot->second.erase(found);
        return false;
    }
    return quest_item_use::CoolingDown(found->second, time(nullptr));
}

uint32 ai::QuestObjectiveHave(Player* bot, uint32 questId, uint8 objective)
{
    if (!bot || objective >= 4)
        return 0;
    auto const status = bot->getQuestStatusMap().find(questId);
    if (status == bot->getQuestStatusMap().end())
        return 0;
    return status->second.m_creatureOrGOcount[objective] + status->second.m_itemcount[objective];
}

quest_item_use::Outcome ai::QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,
    bool castOk, char const* context)
{
    return QuestItemUseRecord(bot, questId, objective, itemId,
        castOk ? quest_item_use::UseReason::Cast : quest_item_use::UseReason::SpellFailed, 0, context);
}

quest_item_use::Outcome ai::QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,
    quest_item_use::UseReason reason, uint32 cooldownSeconds, char const* context, char const* extra)
{
    if (!bot)
        return quest_item_use::Outcome::Strike;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    bool const classQuest = quest && quest->GetRequiredClasses() != 0;
    uint32 const have = QuestObjectiveHave(bot, questId, objective);
    bool const castOk = reason == quest_item_use::UseReason::Cast;
    quest_item_use::Outcome outcome;
    quest_item_use::Attempt snapshot;
    std::time_t const now = time(nullptr);
    bool log = true;
    {
        std::lock_guard<std::mutex> lock(useMemoryMutex);
        quest_item_use::Attempt& attempt = useMemory[bot->GetGUIDLow()][quest_item_use::Key(questId, objective, itemId)];
        outcome = quest_item_use::Record(attempt, reason, have, now, classQuest, cooldownSeconds);
        if (outcome == quest_item_use::Outcome::Waiting)
            log = quest_item_use::LogWaiting(attempt, reason, now);
        else
            attempt.lastWaitReason = 0xFF;
        snapshot = attempt;
    }
    if (!log)
        return outcome;
    char detail[256];
    snprintf(detail, sizeof(detail),
        "context=%s cast=%u reason=%s have=%u outcome=%s strikes=%u interrupts=%u cycle=%u cooldown=%u class=%u%s%s",
        context ? context : "-", castOk ? 1u : 0u, quest_item_use::ReasonName(reason), have,
        quest_item_use::OutcomeName(outcome), snapshot.strikes, snapshot.interrupts, snapshot.cycle,
        uint32(snapshot.until > now ? snapshot.until - now : 0), classQuest ? 1u : 0u,
        extra ? " " : "", extra ? extra : "");
    LogItemUse(bot, "attempt", questId, objective, itemId, detail);
    return outcome;
}

quest_item_use::UseReason ai::QuestItemUseReasonFor(bool itemCooldown, int32 castResult)
{
    using quest_item_use::UseReason;
    if (itemCooldown)
        return UseReason::ItemCooldown;
    if (castResult < 0)
        return UseReason::SpellFailed; // refused before any cast (not owned, not usable ...)
    switch (SpellCastResult(castResult))
    {
        case SPELL_CAST_OK:
            return UseReason::Cast;
        case SPELL_FAILED_MOVING:
            return UseReason::Moving;
        case SPELL_FAILED_SPELL_IN_PROGRESS:
            return UseReason::InProgress;
        case SPELL_FAILED_NOT_READY:
        case SPELL_FAILED_ITEM_NOT_READY:
            return UseReason::NotReady;
        case SPELL_FAILED_INTERRUPTED:
        case SPELL_FAILED_INTERRUPTED_COMBAT:
            return UseReason::Interrupted;
        default:
            return UseReason::SpellFailed;
    }
}

uint32 ai::QuestItemCooldownSeconds(uint32 itemId)
{
    ItemPrototype const* proto = itemId ? sObjectMgr.GetItemPrototype(itemId) : nullptr;
    if (!proto)
        return 0;
    int32 longest = 0;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        if (proto->Spells[i].SpellTrigger != ITEM_SPELLTRIGGER_ON_USE || proto->Spells[i].SpellId <= 0)
            continue;
        SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(proto->Spells[i].SpellId);
        int32 own = proto->Spells[i].SpellCooldown;
        if (own < 0 && spellInfo)
            own = int32(spellInfo->RecoveryTime);
        int32 category = proto->Spells[i].SpellCategoryCooldown;
        if (category < 0 && spellInfo)
            category = int32(spellInfo->CategoryRecoveryTime);
        longest = std::max(longest, std::max(own, category));
    }
    return longest > 0 ? uint32(longest / 1000) : 0;
}

// QUEST_ITEM_KILL_HANDOFF_20261122: reuse the resolved ritual/script registries.
// An indirect item's cast belongs at its use point, never on the resulting kill.
bool ai::QuestItemUseIsIndirect(uint32 questId, uint8 objective, uint32 itemId)
{
    if (objective >= QUEST_OBJECTIVES_COUNT)
        return false;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest || quest->ReqCreatureOrGOId[objective] <= 0 || quest->ReqSpell[objective] ||
        !quest->ReqCreatureOrGOCount[objective])
        return false; // Cast/corpse objectives must keep their item-use contract.
    if (auto const* objects = QuestRitualObjects(questId, objective))
        for (uint32 go : *objects)
            for (RitualLink const& link : Rituals().byGo.at(go))
                if (link.circle && link.questId == questId && link.objective == objective &&
                    (!itemId || link.sourceItem == itemId))
                    return true;

    ScriptUseRegistry const& registry = ScriptUse();
    auto const found = registry.byObjective.find(uint64(questId) * 4 + objective);
    bool indirect = false;
    if (found != registry.byObjective.end())
        for (size_t index : found->second)
        {
            auto const& link = registry.links[index];
            if (!registry.active[index] || (itemId && link.itemId != itemId))
                continue;
            // A genuine direct-use/corpse link keeps its existing mechanism.
            if (link.direct)
                return false;
            indirect = true;
        }
    return indirect;
}

bool ai::QuestItemUseKnownTarget(uint32 itemId, int32 entry)
{
    if (entry < 0)
    {
        auto const found = Rituals().byGo.find(uint32(-entry));
        if (found != Rituals().byGo.end())
            for (auto const& link : found->second)
                if (link.sourceItem == itemId)
                    return true;
    }
    ScriptUseRegistry const& registry = ScriptUse();
    auto const found = registry.byItem.find(itemId);
    if (found != registry.byItem.end())
        for (size_t index : found->second)
            if (registry.links[index].target == entry)
                return true;
    return false;
}

bool ai::QuestItemUseObjectiveOpen(Player* bot, uint32 questId, uint8 objective)
{
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!bot || !quest || objective >= QUEST_OBJECTIVES_COUNT)
        return false;
    auto const status = bot->getQuestStatusMap().find(questId);
    return status != bot->getQuestStatusMap().end() && quest_item_use::ObjectiveOpen(
        status->second.m_status == QUEST_STATUS_INCOMPLETE, status->second.m_rewarded,
        status->second.m_itemcount[objective], quest->ReqItemCount[objective],
        status->second.m_creatureOrGOcount[objective], quest->ReqCreatureOrGOCount[objective]);
}

int32 ai::ActiveQuestKillEntry(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || ai->HasRealPlayerMaster() || bot->InBattleGround())
        return 0;
    AiObjectContext* context = ai->GetAiObjectContext();
    TravelTarget* followed = AI_VALUE(TravelTarget*, "leader travel target");
    if (!followed || (followed->GetStatus() != TravelStatus::TRAVEL_STATUS_TRAVEL &&
        followed->GetStatus() != TravelStatus::TRAVEL_STATUS_WORK))
        return 0;
    auto const* objective = dynamic_cast<QuestObjectiveTravelDestination*>(followed->GetDestination());
    if (!objective || objective->GetObjective() >= QUEST_OBJECTIVES_COUNT)
        return 0;
    Quest const* quest = sObjectMgr.GetQuestTemplate(objective->GetQuestId());
    if (!quest || (bot->GetGroup() && bot->GetGroup()->isRaidGroup() && !quest->IsAllowedInRaid()))
        return 0;
    uint8 const slot = objective->GetObjective();
    if (!QuestItemUseIsIndirect(quest->GetQuestId(), slot))
        return 0; // Ordinary creature/cast/loot trips keep their existing combat policy.
    bool needed = false;
    group_objective_progress::ForEachNearMember(bot, [&](Player* member)
    {
        auto const status = member->getQuestStatusMap().find(quest->GetQuestId());
        if (status != member->getQuestStatusMap().end() && quest_item_use::NeedsKill(
            status->second.m_status == QUEST_STATUS_INCOMPLETE, status->second.m_rewarded,
            quest->ReqCreatureOrGOId[slot], quest->ReqSpell[slot],
            status->second.m_creatureOrGOcount[slot], quest->ReqCreatureOrGOCount[slot]))
            needed = true;
    });
    return needed ? quest_item_use::ActiveKillEntry(objective->GetEntry(), quest->ReqCreatureOrGOId[slot]) : 0;
}

Unit* ai::QuestItemUseKillFirst(Player* bot, uint32 questId, uint8 objective, int32 destEntry, float range)
{
    if (!bot || objective >= QUEST_OBJECTIVES_COUNT || !(range > 0.f))
        return nullptr;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
        return nullptr;
    int32 const killEntry = quest->ReqCreatureOrGOId[objective];
    if (killEntry <= 0 || killEntry == destEntry)
        return nullptr;
    auto const status = bot->getQuestStatusMap().find(questId);
    bool const open = status != bot->getQuestStatusMap().end() && quest_item_use::NeedsKill(
        status->second.m_status == QUEST_STATUS_INCOMPLETE, status->second.m_rewarded,
        killEntry, quest->ReqSpell[objective], status->second.m_creatureOrGOcount[objective], quest->ReqCreatureOrGOCount[objective]);
    if (!open)
        return nullptr;
    // Filter before choosing the nearest: an outsider's nearer tagged summon
    // must not hide a free one. This is a loaded-cell, map-owner query.
    Creature* creature = nullptr;
    float nearest = range;
    auto check = [&](Creature* candidate)
    {
        if (candidate->GetEntry() != uint32(killEntry) || !candidate->IsAlive() ||
            sServerFacade.IsFriendlyTo(bot, candidate) ||
            (candidate->HasLootRecipient() && !candidate->IsTappedBy(bot)) ||
            !bot->IsWithinDistInMap(candidate, range))
            return false;
        float const distance = bot->GetDistance(candidate);
        if (distance > nearest)
            return false;
        nearest = distance;
        return true;
    };
    MaNGOS::CreatureLastSearcher<decltype(check)> searcher(creature, check);
    Cell::VisitAllObjects(bot, searcher, range, true);
    bool const free = creature != nullptr;
    if (!quest_item_use::KillSummonedFirst(destEntry, killEntry, open, free))
        return nullptr;
    return creature;
}

namespace
{
    // Per bot: the spell of the last quest-item cast it started.
    std::mutex questCastMutex;
    std::unordered_map<uint32, uint32> questCastSpell;
}

void ai::QuestItemCastStarted(Player* bot, uint32 spellId)
{
    if (!bot || !spellId)
        return;
    std::lock_guard<std::mutex> lock(questCastMutex);
    questCastSpell[bot->GetGUIDLow()] = spellId;
}

bool ai::QuestItemCastRunning(Player* bot)
{
    if (!bot)
        return false;
    Spell const* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!cast || !cast->m_spellInfo)
        return false;
    if (Item const* castItem = cast->GetCastItem())
        if (ItemPrototype const* proto = castItem->GetProto())
            if (proto->Class == ITEM_CLASS_QUEST || proto->Bonding == BIND_QUEST_ITEM)
                return true;
    std::lock_guard<std::mutex> lock(questCastMutex);
    auto const found = questCastSpell.find(bot->GetGUIDLow());
    return found != questCastSpell.end() && found->second == cast->m_spellInfo->Id;
}

void ai::QuestItemUseForget(Player* bot, uint32 questId, uint8 objective, uint32 itemId)
{
    if (!bot)
        return;
    std::lock_guard<std::mutex> lock(useMemoryMutex);
    auto const perBot = useMemory.find(bot->GetGUIDLow());
    if (perBot != useMemory.end())
        perBot->second.erase(quest_item_use::Key(questId, objective, itemId));
}

void ai::QuestItemUseNote(Player* bot, char const* event, uint32 questId, uint8 objective, uint32 itemId, char const* detail)
{
    LogItemUse(bot, event, questId, objective, itemId, detail);
}

bool ai::QuestItemUseGroupFollower(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group)
        return false;
    return travel_deadlock_recovery::IsLeashedFollower(true, group->IsLeader(bot->GetObjectGuid()),
        ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT),
        ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT),
        ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT),
        ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT));
}
// ---- end QUEST_ITEM_USE_20261122 -------------------------------------------

// ---- QUESTITEM_TAKER_20261122 ----------------------------------------------
// Taker activation links (QuestTakerWorkFocus.h part A). One pass over quest
// items and the relation/spawn maps on first use; no per-tick work.
namespace
{
    struct TakerActivationData
    {
        std::unordered_map<uint32, std::vector<ai::TakerActivationLink>> byEntry;
        std::unordered_map<uint32, std::vector<uint32>> requiredItems; // quest -> DEAD-link items of its takers
    };

    TakerActivationData BuildTakerActivation()
    {
        TakerActivationData data;
        QuestObjectMgr* questObjectMgr = (QuestObjectMgr*)&sObjectMgr;

        std::unordered_map<uint32, std::vector<uint32>> questsOfTaker;
        for (auto const& [entry, questId] : questObjectMgr->GetCreatureQuestInvolvedRelationsMap())
            questsOfTaker[entry].push_back(questId);

        for (uint32 itemId = 1; itemId < sItemStorage.GetMaxEntry(); ++itemId)
        {
            ItemPrototype const* proto = sItemStorage.LookupEntry<ItemPrototype>(itemId);
            if (!proto || proto->Class != ITEM_CLASS_QUEST)
                continue;
            for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
            {
                uint32 const spellId = proto->Spells[k].SpellId;
                if (!spellId || !ItemSpellOnUse(proto->Spells[k].SpellTrigger))
                    continue;
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
                if (!spell)
                    continue;
                SpellScriptTargetBounds const bounds = sSpellMgr.GetSpellScriptTargetBounds(spellId);
                for (auto it = bounds.first; it != bounds.second; ++it)
                {
                    uint8 const type = uint8(it->second.type);
                    if (type != quest_item_use::kTargetCreature && type != quest_item_use::kTargetDead)
                        continue;
                    if (questsOfTaker.find(it->second.targetEntry) == questsOfTaker.end())
                        continue;
                    ai::TakerActivationLink link;
                    link.itemId = itemId;
                    link.spellId = spellId;
                    link.type = type;
                    link.range = quest_item_use::ScriptUseRange(SpellReach(spell), INTERACTION_DISTANCE);
                    if (link.range > 0.f)
                        data.byEntry[it->second.targetEntry].push_back(link);
                }
            }
        }

        if (data.byEntry.empty())
            return data;

        // Spawns of the linked takers: all of them dead by default?
        std::unordered_map<uint32, std::pair<uint32, uint32>> spawns; // entry -> (total, dead)
        auto worker = [&data, &spawns](auto const& row)
        {
            for (uint32 id : row.second.creature_id)
            {
                if (!id || data.byEntry.find(id) == data.byEntry.end())
                    continue;
                std::pair<uint32, uint32>& count = spawns[id];
                ++count.first;
                if (row.second.spawn_flags & SPAWN_FLAG_DEAD)
                    ++count.second;
            }
            return false;
        };
        sObjectMgr.DoCreatureData(worker);

        std::unordered_set<uint32> goTakerQuests;
        for (auto const& [goEntry, questId] : questObjectMgr->GetGOQuestInvolvedRelationsMap())
            goTakerQuests.insert(questId);

        std::unordered_map<uint32, std::vector<uint32>> takersOfQuest;
        for (auto const& [entry, questId] : questObjectMgr->GetCreatureQuestInvolvedRelationsMap())
            takersOfQuest[questId].push_back(entry);

        for (auto const& [questId, takers] : takersOfQuest)
        {
            if (goTakerQuests.count(questId))
                continue;
            std::vector<uint32> items;
            bool every = !takers.empty();
            for (uint32 entry : takers)
            {
                auto const links = data.byEntry.find(entry);
                auto const spawn = spawns.find(entry);
                bool deadLink = false;
                if (links != data.byEntry.end())
                    for (ai::TakerActivationLink const& link : links->second)
                        if (link.type == quest_item_use::kTargetDead)
                        {
                            deadLink = true;
                            if (std::find(items.begin(), items.end(), link.itemId) == items.end())
                                items.push_back(link.itemId);
                        }
                if (!deadLink || spawn == spawns.end() || !spawn->second.first || spawn->second.first != spawn->second.second)
                {
                    every = false;
                    break;
                }
            }
            if (every && !items.empty())
                data.requiredItems[questId] = items;
        }

        sLog.outString("QuestItemTaker: %u quest takers with an item activation link, %u quests whose takers need it.",
            uint32(data.byEntry.size()), uint32(data.requiredItems.size()));
        return data;
    }

    TakerActivationData const& TakerActivation()
    {
        static TakerActivationData const data = BuildTakerActivation();
        return data;
    }
}

std::vector<ai::TakerActivationLink> const* ai::QuestTakerActivationLinks(uint32 creatureEntry)
{
    TakerActivationData const& data = TakerActivation();
    auto const found = data.byEntry.find(creatureEntry);
    return found == data.byEntry.end() ? nullptr : &found->second;
}

bool ai::QuestTakerActivationRequired(uint32 questId)
{
    return TakerActivation().requiredItems.count(questId) != 0;
}

bool ai::QuestTakerActivationCarried(Player* bot, uint32 questId)
{
    if (!bot)
        return false;
    TakerActivationData const& data = TakerActivation();
    auto const found = data.requiredItems.find(questId);
    if (found == data.requiredItems.end())
        return false;
    for (uint32 itemId : found->second)
        if (bot->HasItemCount(itemId, 1))
            return true;
    return false;
}
// ---- end QUESTITEM_TAKER_20261122 ------------------------------------------

std::vector<uint32> const* ai::class_quest_spell::ForwardTaughtSpells(uint32 questId)
{
    // CLASS_SPELL_GREY_PICKUP_20261121: one walk of the quest templates.
    // Later checks are a map lookup plus HasSpell on the stored list.
    static std::unordered_map<uint32, std::vector<uint32>> const index = []
    {
        std::unordered_map<uint32, ChainNode> nodes;
        auto nodeFor = [&nodes](uint32 id) -> ChainNode&
        {
            ChainNode& node = nodes[id];
            node.id = id;
            return node;
        };

        for (auto const& [id, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;
            uint32 taught[kMaxTaught] = {};
            uint8 taughtCount = 0;
            uint32 castEffects[kEffectCount] = {};
            uint32 castTriggers[kEffectCount] = {};
            uint32 rewEffects[kEffectCount] = {};
            uint32 rewTriggers[kEffectCount] = {};
            bool haveCast = false;
            bool haveRew = false;
            if (uint32 const castId = quest->GetRewSpellCast())
                if (SpellEntry const* spell = sSpellMgr.GetSpellEntry(castId))
                {
                    haveCast = true;
                    for (uint8 e = 0; e < kEffectCount; ++e)
                    {
                        castEffects[e] = spell->Effect[e];
                        castTriggers[e] = spell->EffectTriggerSpell[e];
                    }
                }
            if (uint32 const rewId = quest->GetRewSpell())
                if (SpellEntry const* spell = sSpellMgr.GetSpellEntry(rewId))
                {
                    haveRew = true;
                    for (uint8 e = 0; e < kEffectCount; ++e)
                    {
                        rewEffects[e] = spell->Effect[e];
                        rewTriggers[e] = spell->EffectTriggerSpell[e];
                    }
                }
            QuestTaughtSpells(quest->GetRewSpell(), quest->GetRewSpellCast(),
                haveCast ? castEffects : nullptr, haveCast ? castTriggers : nullptr,
                haveRew ? rewEffects : nullptr, haveRew ? rewTriggers : nullptr,
                taught, &taughtCount);

            bool const linked = taughtCount || quest->GetNextQuestInChain() || quest->GetNextQuestId() > 0 || quest->GetPrevQuestId() > 0;
            if (!linked)
                continue;
            ChainNode& self = nodeFor(id);
            self.taughtCount = taughtCount;
            for (uint8 t = 0; t < taughtCount; ++t)
                self.taught[t] = taught[t];
            if (quest->GetNextQuestInChain())
                AddFollower(&self, quest->GetNextQuestInChain());
            if (quest->GetNextQuestId() > 0)
                AddFollower(&self, uint32(quest->GetNextQuestId()));
            if (quest->GetPrevQuestId() > 0)
                AddFollower(&nodeFor(uint32(quest->GetPrevQuestId())), id);
        }

        std::unordered_map<uint32, std::vector<uint32>> out;
        for (auto const& entry : nodes)
        {
            uint32 spells[kMaxTaught] = {};
            uint8 count = 0;
            ForwardSpellsIndexed(entry.first, [&nodes](uint32 id) -> ChainNode const*
            {
                auto const found = nodes.find(id);
                return found == nodes.end() ? nullptr : &found->second;
            }, spells, &count);
            if (count)
                out.emplace(entry.first, std::vector<uint32>(spells, spells + count));
        }
        return out;
    }();

    auto const found = index.find(questId);
    return found == index.end() ? nullptr : &found->second;
}

quest_item_chain::Link const* ai::QuestItemChainFor(uint32 questId, uint8 objective)
{
    if (!questId || objective >= 4)
        return nullptr;
    auto const& map = QuestItemChains().byObjective;
    auto const found = map.find(questId * 4 + objective);
    return found == map.end() ? nullptr : &found->second;
}

std::vector<uint32> const* ai::SpellFocusObjects(uint32 focusId)
{
    auto const& map = QuestItemChains().focusObjects;
    auto const found = map.find(focusId);
    return found == map.end() ? nullptr : &found->second;
}

uint32 ai::SpellFocusOfObject(uint32 goEntry)
{
    auto const& map = QuestItemChains().objectFocus;
    auto const found = map.find(goEntry);
    return found == map.end() ? 0 : found->second.first;
}

bool ai::QuestChainItemUsableAt(Player* bot, uint32 itemId, uint32 goEntry, float* range)
{
    if (!IsOrganicTestbot(bot) || !itemId || !goEntry)
        return false;

    auto const& objects = QuestItemChains().objectFocus;
    auto const focus = objects.find(goEntry);
    if (focus == objects.end())
        return false;

    for (auto const& status : bot->getQuestStatusMap())
    {
        if (status.second.m_rewarded || status.second.m_status != QUEST_STATUS_INCOMPLETE)
            continue;
        for (uint8 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
        {
            quest_item_chain::Link const* link = QuestItemChainFor(status.first, objective);
            if (!link || link->sourceItem != itemId)
                continue;
            Quest const* quest = sObjectMgr.GetQuestTemplate(status.first);
            if (!quest)
                continue;
            bool const matches = quest_item_chain::FocusObjectMatches(quest_item_chain::kGameObjectTypeSpellFocus, focus->second.first, link->focusId);
            if (!quest_item_chain::ShouldUseAtFocus(true, matches, bot->GetItemCount(itemId, false),
                    status.second.m_itemcount[objective], quest->ReqItemCount[objective]))
                continue;
            if (range)
                *range = quest_item_chain::FocusUseRange(focus->second.second, INTERACTION_DISTANCE);
            return true;
        }
    }
    return false;
}

quest_lock_key::Link const* ai::QuestLockKeyFor(uint32 questId, uint8 objective)
{
    if (!questId || objective >= 4)
        return nullptr;
    auto const& map = QuestItemChains().lockKeyByObjective;
    auto const found = map.find(questId * 4 + objective);
    return found == map.end() ? nullptr : &found->second;
}

// QUEST_LOCK_KEY_USE_20261107: one hash lookup by object, then only the links
// of that object (usually one) against the bot's own quest status. Every bot
// population (TESTBOT and RNDBOT): the data rule, open objective and carried
// item are the gate, not the account.
bool ai::QuestLockKeyUsableAt(Player* bot, uint32 itemId, uint32 goEntry, float* range, uint32* keySpell)
{
    if (!bot || !goEntry)
        return false;

    auto const& objects = QuestItemChains().lockKeyByObject;
    auto const links = objects.find(goEntry);
    if (links == objects.end())
        return false;

    for (quest_lock_key::Link const& link : links->second)
    {
        if (itemId && link.sourceItem != itemId)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(link.questId);
        if (!quest)
            continue;
        auto const status = bot->getQuestStatusMap().find(link.questId);
        bool const incomplete = status != bot->getQuestStatusMap().end() && !status->second.m_rewarded &&
            status->second.m_status == QUEST_STATUS_INCOMPLETE;
        uint32 const have = incomplete ? status->second.m_creatureOrGOcount[link.objective] : 0;
        if (!quest_lock_key::ShouldUseKey(true, incomplete, bot->GetItemCount(link.sourceItem, false),
                have, quest->ReqCreatureOrGOCount[link.objective]))
            continue;
        if (range)
            *range = link.range;
        if (keySpell)
            *keySpell = link.spellId;
        return true;
    }
    return false;
}

// QUEST_REQSOURCE_TRAVEL_FIX_20261107: at most four ReqSource items with five
// spells each; no state, safe from the relation map build and from IsActive.
uint32 ai::QuestSourceItemFor(Quest const* quest, uint8 objective, uint32* count)
{
    if (!quest || objective >= QUEST_OBJECTIVES_COUNT || !quest->ReqSpell[objective] || !quest->ReqCreatureOrGOId[objective])
        return 0;

    for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
    {
        uint32 const sourceItem = quest->ReqSourceId[i];
        ItemPrototype const* proto = sourceItem ? sObjectMgr.GetItemPrototype(sourceItem) : nullptr;
        if (!proto)
            continue;
        uint32 spells[MAX_ITEM_PROTO_SPELLS];
        for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
            spells[k] = proto->Spells[k].SpellId;
        if (!quest_source::SourceItemServesObjective(quest->ReqCreatureOrGOId[objective], quest->ReqSpell[objective],
                sourceItem, quest->ReqSourceCount[i], spells, MAX_ITEM_PROTO_SPELLS))
            continue;
        if (count)
            *count = quest->ReqSourceCount[i];
        return sourceItem;
    }
    return 0;
}

// QUEST_REQSOURCE_TRAVEL_FIX_20261107: shared by IsActive and the focus quest
// path. One drop-list read, only for objectives that have a source item.
namespace
{
    struct SourceDropState
    {
        uint32 item = 0;
        int32 target = 0;
        bool needed = false;            // bag short of ReqSourceCount
        std::list<int32> drops;         // per-bot drop sources of the item
    };

    bool ReadSourceDrop(Player* bot, Quest const* quest, uint8 objective, SourceDropState& state)
    {
        if (!bot)
            return false;
        uint32 count = 0;
        state.item = QuestSourceItemFor(quest, objective, &count);
        if (!state.item)
            return false;
        state.target = quest->ReqCreatureOrGOId[objective];
        state.needed = quest_source::SourceDropActive(true, bot->GetItemCount(state.item, false), count);
        state.drops = template_range::ItemDropSources(bot, state.item);
        return true;
    }
}

std::vector<int32> ai::QuestSourceDropEntries(Player* bot, Quest const* quest, uint8 objective)
{
    std::vector<int32> entries;
    SourceDropState state;
    if (!ReadSourceDrop(bot, quest, objective, state) || !state.needed)
        return entries;
    for (int32 const entry : state.drops)
        if (quest_source::IsSourceDropEntry(entry, state.target, true))
            entries.push_back(entry);
    return entries;
}

bool ai::QuestSourceDropSatisfied(Player* bot, Quest const* quest, uint8 objective, int32 entry)
{
    if (!quest || objective >= QUEST_OBJECTIVES_COUNT || entry == quest->ReqCreatureOrGOId[objective])
        return false;
    SourceDropState state;
    if (!ReadSourceDrop(bot, quest, objective, state))
        return false;
    bool const dropsSource = std::find(state.drops.begin(), state.drops.end(), entry) != state.drops.end();
    return quest_source::IsSourceDropEntry(entry, state.target, dropsSource) && !state.needed;
}

// QUEST_SCRIPT_ITEM_SOURCE_20261108
quest_script_item::Source const* ai::NeededScriptItemSource(Player* bot, uint32 npcEntry)
{
    if (!bot || !npcEntry)
        return nullptr;
    for (quest_script_item::Source const& source : sPlayerbotAIConfig.questScriptItemSources)
        if (source.npcEntry == npcEntry && ItemUsageValue::IsNeededForQuest(bot, source.itemId))
            return &source;
    return nullptr;
}

// LOOT_SOURCE_DIAG_20261108: read-only lookup for the loot diagnostics; the
// same per-bot rule as the travel destinations (QuestSourceDropEntries).
bool ai::QuestSourceDropFor(Player* bot, int32 entry, uint32* questId, uint32* itemId)
{
    if (!bot || entry <= 0)
        return false;

    for (auto const& status : bot->getQuestStatusMap())
    {
        if (status.second.m_rewarded || status.second.m_status != QUEST_STATUS_INCOMPLETE)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(status.first);
        if (!quest)
            continue;
        for (uint8 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
        {
            std::vector<int32> const drops = QuestSourceDropEntries(bot, quest, objective);
            if (std::find(drops.begin(), drops.end(), entry) == drops.end())
                continue;
            if (questId)
                *questId = status.first;
            if (itemId)
                *itemId = QuestSourceItemFor(quest, objective);
            return true;
        }
    }
    return false;
}

// QUEST_GO_LOOT_CONFLICT_FIX_20261107: same link map and quest status as
// QuestLockKeyUsableAt, without the carried-item condition.
bool ai::QuestLockKeyObjectiveOpen(Player* bot, uint32 goEntry)
{
    if (!bot || !goEntry)
        return false;

    auto const& objects = QuestItemChains().lockKeyByObject;
    auto const links = objects.find(goEntry);
    if (links == objects.end())
        return false;

    for (quest_lock_key::Link const& link : links->second)
    {
        Quest const* quest = sObjectMgr.GetQuestTemplate(link.questId);
        if (!quest)
            continue;
        auto const status = bot->getQuestStatusMap().find(link.questId);
        bool const incomplete = status != bot->getQuestStatusMap().end() && !status->second.m_rewarded &&
            status->second.m_status == QUEST_STATUS_INCOMPLETE;
        uint32 const have = incomplete ? status->second.m_creatureOrGOcount[link.objective] : 0;
        if (quest_lock_key::ObjectiveNeedsKeyCast(true, incomplete, have, quest->ReqCreatureOrGOCount[link.objective]))
            return true;
    }
    return false;
}

float ai::QuestUseRange(Player* bot, int32 entry)
{
    if (!bot || entry == 0)
        return 0.f;

    uint32 const objectEntry = entry < 0 ? quest_go_travel::GameObjectEntryFromSigned(entry) : 0;
    float best = 0.f;

    auto keep = [&best](float reach)
    {
        if (reach > 0.f && (best <= 0.f || reach < best))
            best = reach;
    };

    // QUEST_ITEM_CHAIN_M2_20261025: a carried source item whose spell needs
    // this spell focus object (organic TESTBOTs only; the quest log is bounded).
    if (objectEntry && SpellFocusOfObject(objectEntry) && IsOrganicTestbot(bot))
    {
        for (auto const& status : bot->getQuestStatusMap())
        {
            if (status.second.m_rewarded || status.second.m_status != QUEST_STATUS_INCOMPLETE)
                continue;
            for (uint8 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
            {
                quest_item_chain::Link const* link = QuestItemChainFor(status.first, objective);
                if (!link || !link->focusId)
                    continue;
                float reach = 0.f;
                if (QuestChainItemUsableAt(bot, link->sourceItem, objectEntry, &reach))
                    keep(reach);
            }
        }
    }

    // QUEST_LOCK_KEY_USE_20261107: a carried key item whose use spell opens
    // this objective gameobject's lock (all bots).
    if (objectEntry)
    {
        float reach = 0.f;
        if (QuestLockKeyUsableAt(bot, 0, objectEntry, &reach))
            keep(reach);
    }

    // QUEST_RITUAL_SUMMON_20261121: the chosen summoning circle of a carried
    // ritual item (all bots). Position is checked when the object is in hand.
    if (objectEntry)
    {
        float reach = 0.f;
        if (QuestRitualUsableAt(bot, 0, objectEntry, 0, 0.f, 0.f, 0.f, false, &reach))
            keep(reach);
    }

    // QUEST_ITEM_USE_20261122: a carried item whose spell names this entry in
    // spell_script_target, for an open objective, not cooling down (all bots).
    {
        float reach = 0.f;
        if (QuestScriptUseUsableAt(bot, 0, entry, &reach))
            keep(reach);
    }

    for (auto const& status : bot->getQuestStatusMap())
    {
        if (status.second.m_rewarded || status.second.m_status != QUEST_STATUS_INCOMPLETE)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(status.first);
        if (!quest)
            continue;

        uint32 itemIds[1 + QUEST_OBJECTIVES_COUNT];
        uint32 itemCount = 0;
        if (quest->GetSrcItemId())
            itemIds[itemCount++] = quest->GetSrcItemId();
        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
        {
            if (quest->ReqItemId[objective])
                itemIds[itemCount++] = quest->ReqItemId[objective];
        }

        for (uint32 i = 0; i < itemCount; ++i)
        {
            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemIds[i]);
            if (!proto || !proto->Spells[0].SpellId)
                continue;
            SpellEntry const* spell = sServerFacade.LookupSpellInfo(proto->Spells[0].SpellId);
            if (!spell)
                continue;

            if (objectEntry)
            {
                if (RequiredNearbyGameObject(spell->Id) != objectEntry)
                    continue;
                float reach = RequiredNearbyRange(spell->Id);
                if (reach <= 0.f)
                    reach = SpellReach(spell);
                keep(reach);
                continue;
            }

            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
            {
                if (quest->ReqCreatureOrGOId[objective] <= 0 || uint32(quest->ReqCreatureOrGOId[objective]) != uint32(entry))
                    continue;
                if (quest->ReqCreatureOrGOCount[objective] <= status.second.m_creatureOrGOcount[objective])
                    continue;
                bool const carried = quest->GetSrcItemId() == itemIds[i] || quest->ReqItemId[objective] == itemIds[i];
                if (!carried)
                    continue;
                keep(SpellReach(spell));
            }
        }
    }

    return best;
}


//What kind of a relation does this entry have with this quest.
EntryQuestRelationMap EntryQuestRelationMapValue::Calculate()
{
	EntryQuestRelationMap rMap;

	// TEMPLATE_RANGE_C1_20261025: the full map (organic TESTBOTs) reads the lists
	// that include templates above the legacy RNDBOT range; the legacy map reads
	// exactly the lists it always did.
	char const* const dropListName = fullTemplateRange ? "item drop list full" : "item drop list";
	char const* const vendorListName = fullTemplateRange ? "item vendor list full" : "item vendor list";

	// QUEST_GO_TRAVEL_20261021: quest item objectives, so a goober with no loot
	// row can still become the place to collect the item.
	struct QuestItemUse
	{
		uint32 questId = 0;
		uint32 flag = 0;
		bool hasLootSource = false;
	};
	std::unordered_map<uint32, std::vector<QuestItemUse>> questItemUses;
	std::unordered_map<uint32, std::vector<QuestItemUse>> questItemsWithoutLoot;

	//Quest givers takers
	QuestObjectMgr* questObjectMgr = (QuestObjectMgr*)&sObjectMgr;

	for (auto [entry, questId] : questObjectMgr->GetCreatureQuestRelationsMap())
		rMap[entry][questId] |= (uint8)TravelDestinationPurpose::QuestGiver;

	for (auto [entry, questId] : questObjectMgr->GetCreatureQuestInvolvedRelationsMap())
		rMap[entry][questId] |= (uint8)TravelDestinationPurpose::QuestTaker;

	for (auto [entry, questId] : questObjectMgr->GetGOQuestRelationsMap())
		rMap[-(int32)entry][questId] |= (uint8)TravelDestinationPurpose::QuestGiver;

	for (auto [entry, questId] : questObjectMgr->GetGOQuestInvolvedRelationsMap())
		rMap[-(int32)entry][questId] |= (uint8)TravelDestinationPurpose::QuestTaker;

	//Quest objectives
	ObjectMgr::QuestMap const& questMap = sObjectMgr.GetQuestTemplates();

	for (auto& [questId, questPtr] : questMap)
	{
		Quest* quest = questPtr.get();

		for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; objective++)
		{
			uint32 relationFlag = 1 << (objective+1);

			//Kill objective
			if (quest->ReqCreatureOrGOId[objective])
				rMap[quest->ReqCreatureOrGOId[objective]][questId] |= relationFlag;

			// QUEST_RITUAL_SUMMON_20261121: the summoning circle is the place
			// the kill happens. Only the event's spawn is kept as a point.
			if (std::vector<uint32> const* ritualObjects = QuestRitualObjects(questId, uint8(objective)))
				for (uint32 const goEntry : *ritualObjects)
					rMap[-int32(goEntry)][questId] |= relationFlag;

			// QUEST_ITEM_USE_20261122: an objective without spawns of its own,
			// reached through the script target of a carried item's spell. Only
			// a pair that nothing else created is remembered as script-only, so
			// QuestScriptUseEntryInactive can drop it when Resolve rejects it.
			if (std::vector<int32> const* scriptTargets = QuestScriptUseTargets(questId, uint8(objective)))
				for (int32 const target : *scriptTargets)
				{
					auto const existingEntry = rMap.find(target);
					bool const existed = existingEntry != rMap.end() &&
						existingEntry->second.find(questId) != existingEntry->second.end() &&
						existingEntry->second.at(questId) != 0;
					rMap[target][questId] |= relationFlag;
					if (!existed)
					{
						std::lock_guard<std::mutex> lock(scriptPairMutex);
						scriptOnlyPairs.insert(PairKey(questId, target));
					}
				}

			//Loot objective
			if (quest->ReqItemId[objective])
			{
				uint32 const rootItemId = quest->ReqItemId[objective];
				bool rootHasLoot = false;
				uint32 itemId = rootItemId;
				while (itemId)
				{
					ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

					if (proto)
					{
						std::list<int32> const drops = GAI_VALUE2(std::list<int32>, dropListName, itemId);
						if (itemId == rootItemId && !drops.empty())
							rootHasLoot = true;

						bool const questClassItem = proto->Class == ITEM_CLASS_QUEST;
						for (int32 const entry : drops)
						{
							// Creature quest-class items do not need a chance lookup.
							// Gameobject entries do: a negative id used to miss the template.
							float chance = 0.0f;
							if (entry < 0 || !questClassItem)
							{
								std::string const chanceQualifier = std::to_string(entry) + " " + std::to_string(itemId);
								chance = GAI_VALUE2(float, "loot chance", chanceQualifier);
							}
							if (quest_go_travel::QuestItemDropQualifies(entry, questClassItem, chance))
								rMap[entry][questId] |= relationFlag;
						}
					}

					itemId = ItemUsageValue::ItemCreatedFrom(itemId);
				}

				if (rootItemId)
				{
					QuestItemUse use{ questId, relationFlag, rootHasLoot };
					questItemUses[rootItemId].push_back(use);
					if (!rootHasLoot)
						questItemsWithoutLoot[questId].push_back(use);
				}
			}

			// QUEST_ITEM_CHAIN_M2_20261025: the full map (organic TESTBOTs) also
			// gets the chain steps of an item objective: creatures/objects that
			// drop the source item, and the spell focus objects to use it at.
			if (fullTemplateRange && quest->ReqItemId[objective] && objective < 4)
			{
				if (quest_item_chain::Link const* link = QuestItemChainFor(questId, uint8(objective)))
				{
					for (int32 const entry : GAI_VALUE2(std::list<int32>, dropListName, link->sourceItem))
						rMap[entry][questId] |= relationFlag;

					if (link->focusId)
						if (std::vector<uint32> const* focusObjects = SpellFocusObjects(link->focusId))
							for (uint32 const goEntry : *focusObjects)
								rMap[-static_cast<int32>(goEntry)][questId] |= relationFlag;
				}
			}

			//Buy from vendor objective
			if (quest->ReqItemId[objective])
			{
				for (auto& entry : GAI_VALUE2(std::list<int32>, vendorListName, quest->ReqItemId[objective]))
					rMap[entry][questId] |= relationFlag;
			}

			// QUEST_SCRIPT_ITEM_SOURCE_20261108: npcs whose script gives this item
			// through gossip (AiPlayerbot.QuestScriptItemSources) are a source
			// like a vendor. Same objective flag; the rpg gossip trigger works it.
			if (quest->ReqItemId[objective])
			{
				for (quest_script_item::Source const& source : sPlayerbotAIConfig.questScriptItemSources)
					if (source.itemId == quest->ReqItemId[objective])
						rMap[int32(source.npcEntry)][questId] |= relationFlag;
			}

			// QUEST_REQSOURCE_TRAVEL_FIX_20261107: drop sources of the ReqSource
			// item this objective needs, with the same drop list and qualify rule
			// as the ReqItemId loot objective above. QuestObjectiveTravelDestination::
			// IsActive keeps them only while that item is missing.
			if (uint32 const sourceItem = QuestSourceItemFor(quest, uint8(objective)))
			{
				if (ItemPrototype const* proto = sObjectMgr.GetItemPrototype(sourceItem))
				{
					bool const questClassItem = proto->Class == ITEM_CLASS_QUEST;
					for (int32 const entry : GAI_VALUE2(std::list<int32>, dropListName, sourceItem))
					{
						float chance = 0.0f;
						if (entry < 0 || !questClassItem)
						{
							std::string const chanceQualifier = std::to_string(entry) + " " + std::to_string(sourceItem);
							chance = GAI_VALUE2(float, "loot chance", chanceQualifier);
						}
						if (quest_go_travel::QuestItemDropQualifies(entry, questClassItem, chance))
							rMap[entry][questId] |= relationFlag;
					}
				}
			}
		}

		//Target entry of source item of quest. 
		if (quest->GetSrcItemId())
		{
			ItemRequiredTargetMapBounds bounds = sObjectMgr.GetItemRequiredTargetMapBounds(quest->GetSrcItemId());

			if (bounds.first != bounds.second) //Add target of source item to second quest objective.
				for (ItemRequiredTargetMap::const_iterator itr = bounds.first; itr != bounds.second; ++itr)
					rMap[itr->second.m_uiTargetEntry][questId] |= (uint8)TravelDestinationPurpose::QuestObjective2;

			// A self-cast item spell that requires a nearby gameobject. The
			// spell reports the object; the quest only knows the item.
			ItemPrototype const* source = sObjectMgr.GetItemPrototype(quest->GetSrcItemId());
			uint32 const sourceSpell = source ? source->Spells[0].SpellId : 0;
			uint32 const nearbyGo = sourceSpell ? RequiredNearbyGameObject(sourceSpell) : 0;
			if (nearbyGo && nearbyGo <= uint32(std::numeric_limits<int32>::max()))
			{
				uint32 flag = (uint8)TravelDestinationPurpose::QuestObjective1;
				for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
				{
					if (quest->ReqCreatureOrGOId[objective])
					{
						flag = 1u << (objective + 1);
						break;
					}
				}
				rMap[-static_cast<int32>(nearbyGo)][questId] |= flag;
			}
		}
	}

	// QUEST_GO_TRAVEL_20261021: one pass over gameobject templates. A goober
	// whose spell creates the quest item, or whose quest id matches an item
	// objective that has no loot row, becomes a negative travel entry.
	for (auto const& [goEntry, info] : sObjectMgr.GetGameObjectInfoMap())
	{
		if (info.type != GAMEOBJECT_TYPE_GOOBER || goEntry == 0)
			continue;
		if (goEntry > uint32(std::numeric_limits<int32>::max()))
			continue;

		int32 const goQuestId = info.goober.questId;

		std::unordered_set<uint32> createdItems;
		if (uint32 const spellId = info.goober.spellId)
		{
			if (SpellEntry const* spell = sSpellMgr.GetSpellEntry(spellId))
			{
				for (int effect = 0; effect < MAX_EFFECT_INDEX; ++effect)
				{
					if (spell->Effect[effect] == SPELL_EFFECT_CREATE_ITEM && spell->EffectItemType[effect])
						createdItems.insert(spell->EffectItemType[effect]);
				}
			}
		}

		auto addGoober = [&](QuestItemUse const& use)
		{
			rMap[-static_cast<int32>(goEntry)][use.questId] |= use.flag;
		};

		for (uint32 const itemId : createdItems)
		{
			auto const found = questItemUses.find(itemId);
			if (found == questItemUses.end())
				continue;
			for (QuestItemUse const& use : found->second)
			{
				if (quest_go_travel::GooberGrantsQuestItem(goQuestId, use.questId, true, use.hasLootSource))
					addGoober(use);
			}
		}

		if (goQuestId > 0)
		{
			auto const found = questItemsWithoutLoot.find(uint32(goQuestId));
			if (found != questItemsWithoutLoot.end())
			{
				for (QuestItemUse const& use : found->second)
				{
					if (quest_go_travel::GooberGrantsQuestItem(goQuestId, use.questId, false, false))
						addGoober(use);
				}
			}
		}
	}

	// EXPLORATION_QUEST_TRAVEL_FIX_20261106: every areatrigger_involvedrelation
	// row becomes a QuestObjective1 destination at the trigger position (guidps
	// added in EntryGuidpsValue). No quest-id exceptions; scripts without a
	// trigger row get no invented destination.
	for (auto const& atPair : sObjectMgr.GetAreaTriggersMap())
	{
		uint32 const triggerId = atPair.first;
		if (!exploration_quest_travel::TriggerIdFitsEntry(triggerId))
			continue;
		uint32 const questId = sObjectMgr.GetQuestForAreaTrigger(triggerId);
		if (!questId || !sObjectMgr.GetQuestTemplate(questId))
			continue;
		rMap[exploration_quest_travel::EntryForAreaTrigger(triggerId)][questId] |= (uint8)TravelDestinationPurpose::QuestObjective1;
	}

	//Hard coded:
#ifdef MANGOSBOT_TWO
	rMap[28406][12733] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Death Knight Initiate][Death's Challenge]
	rMap[28605][12680] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Havenshire Stallion][Grand Theft Palomino]
	rMap[28606][12680] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Havenshire Mare][Grand Theft Palomino]
	rMap[28607][12680] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Havenshire Cotl][Grand Theft Palomino]
	rMap[28653][12680] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Salanar the Horseman][Grand Theft Palomino]	

	rMap[28909][12687] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Dark Rider of Acherus][Into the Realm of Shadows]	
	rMap[28782][12687] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Acherus Deathcharger][Into the Realm of Shadows]	
	rMap[29501][12687] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Scourge Gryphon][Into the Realm of Shadows]	
	
	rMap[28577][12678] |= (uint8)TravelDestinationPurpose::QuestObjective2; //[Citizen of Havenshire][If Chaos Drives, Let Suffering Hold The Reins]
	rMap[28576][12678] |= (uint8)TravelDestinationPurpose::QuestObjective2; //[Citizen of Havenshire][If Chaos Drives, Let Suffering Hold The Reins]

	rMap[28658][12698] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Gothic the Harvester][The Gift That Keeps On Giving]	
	rMap[28819][12698] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Scarlet Miner][The Gift That Keeps On Giving]	

	rMap[-190767][12701] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Inconspicuous mine car][Massacre At Light's Point]	
	rMap[28833][12701] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Scarlet Cannon][Massacre At Light's Point]	

	rMap[28941][12722] |= (uint8)TravelDestinationPurpose::QuestObjective2; //[Citizen of New Avalon][Lambs To The Slaughter]
    rMap[28942][12722] |= (uint8)TravelDestinationPurpose::QuestObjective2; //[Citizen of Havenshire][Lambs To The Slaughter]

	rMap[28912][12727] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Koltira Deathweaver][Bloody Breakout]

	rMap[28936][12754] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Scarlet Commander][Ambush At The Overlook]
    rMap[29076][12754] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Scarlet Courier][Ambush At The Overlook]    


	rMap[29102][12779] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[HearthglenCrusader][An End To All Things]    
	rMap[29103][12779] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Tirisfal Crusader][An End To All Things]    
	rMap[29104][12779] |= (uint8)TravelDestinationPurpose::QuestObjective2; //[Scarlet Ballista][An End To All Things]    

	rMap[29173][12801] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Highlord Darion Mograine][The Light of Dawn]    
	rMap[29175][12801] |= (uint8)TravelDestinationPurpose::QuestObjective1; //[Highlord Tirion Fordring][The Light of Dawn]    
	
#endif
	return rMap;
}


//Get all the objective entries for a specific quest.
void FindQuestObjectData::GetObjectiveEntries()
{
	relationMap = GAI_VALUE(EntryQuestRelationMap, "entry quest relation");
}

//Data worker. Checks for a specific creature what quest they are needed for and puts them in the proper place in the quest map.
bool FindQuestObjectData::operator()(CreatureDataPair const& dataPair)
{
	uint32 entry = dataPair.second.creature_id[0];

	for (auto& [questId, flag] : relationMap[entry])
	{
		data[questId][flag][entry].push_back(GuidPosition(&dataPair));
	}

	return false;
}

//GameObject data worker. Checks for a specific gameObject what quest they are needed for and puts them in the proper place in the quest map.
bool FindQuestObjectData::operator()(GameObjectDataPair const& dataPair)
{
	int32 entry = dataPair.second.id * -1;

	for (auto& [questId,flag] : relationMap[entry])
	{
		data[questId][flag][entry].push_back(GuidPosition(&dataPair));
	}

	return false;
}

//Goes past all creatures and gameobjects and creatures the full quest guid map.
questGuidpMap QuestGuidpMapValue::Calculate()
{
	FindQuestObjectData worker;
	sObjectMgr.DoCreatureData(worker);
	sObjectMgr.DoGOData(worker);
	return worker.GetResult();
}

//Selects all questgivers for a specific level (range).
questGiverMap QuestGiversValue::Calculate()
{
	uint32 level = 0;
	std::string q = getQualifier();
	bool hasQualifier = !q.empty();

	if (hasQualifier)
		level = stoi(q);

	questGuidpMap questMap = GAI_VALUE(questGuidpMap, "quest guidp map");

	questGiverMap guidps;

	for (auto& [questId, questRelationGuidps]: questMap)
	{
		for (auto& entry : questRelationGuidps[(uint8)TravelDestinationPurpose::QuestGiver])
		{
			for (auto& guidp : entry.second)
			{
				if (hasQualifier)
				{
					Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

					if (quest && (level < quest->GetMinLevel() || (int32)level > quest->GetQuestLevel() + 10))
						continue;
				}

				guidps[questId].push_back(guidp);
			}
		}
	}

	return guidps;
}

std::list<GuidPosition> ActiveQuestGiversValue::Calculate()
{
	questGiverMap qGivers = GAI_VALUE2(questGiverMap, "quest givers", bot->GetLevel());

	std::list<GuidPosition> retQuestGivers;

	for (auto& [questId, guidPs] :qGivers)
	{
		Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

		if (!quest || !quest->IsActive())
		{
			continue;
		}

		if (!bot->CanTakeQuest(quest, false))
			continue;

		QuestStatus status = bot->GetQuestStatus(questId);

		if (status != QUEST_STATUS_NONE)
			continue;

		for (auto& guidp : guidPs)
		{
			CreatureInfo const* creatureInfo = guidp.GetCreatureTemplate();

			if (creatureInfo)
			{
				if (!ai->IsFriendlyTo(creatureInfo->Faction))
					continue;
			}

			if (guidp.isDead(bot->GetInstanceId()))
				continue;

			retQuestGivers.push_back(guidp);
		}
	}

	return retQuestGivers;
}

std::list<GuidPosition> ActiveQuestTakersValue::Calculate()
{
	questGuidpMap questMap = GAI_VALUE(questGuidpMap, "quest guidp map");

	std::list<GuidPosition> retQuestTakers;

	QuestStatusMap& questStatusMap = bot->getQuestStatusMap();

	for (auto& [questId, questStatusData]: questStatusMap)
	{
		Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

		if (!quest || !quest->IsActive())
		{
			continue;
		}

		QuestStatus status = questStatusData.m_status;

		if ((status != QUEST_STATUS_COMPLETE || bot->GetQuestRewardStatus(questId)) && (!quest->IsAutoComplete() || !bot->CanTakeQuest(quest, false)))
			continue;

		auto q = questMap.find(questId);

		if (q == questMap.end())
			continue;

		auto qt = q->second.find((uint8)TravelDestinationPurpose::QuestTaker);

		if (qt == q->second.end())
			continue;		

		for (auto& [entry, guidps] : qt->second)
		{
			if (entry > 0)
			{
				CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(entry);

				if (info)
				{
					if (!ai->IsFriendlyTo(info->Faction))
						continue;
				}
			}

			for (auto& guidp : guidps)
			{
				if (guidp.isDead(bot->GetInstanceId()))
					continue;

				retQuestTakers.push_back(guidp);
			}
		}
	}

	return retQuestTakers;
}

std::list<GuidPosition> ActiveQuestObjectivesValue::Calculate()
{
	questGuidpMap questMap = GAI_VALUE(questGuidpMap, "quest guidp map");

	std::list<GuidPosition> retQuestObjectives;

	QuestStatusMap& questStatusMap = bot->getQuestStatusMap();

	for (auto& [questId, questStatusData] : questStatusMap)
	{		
		Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

		if (!quest || !quest->IsActive())
		{
			continue;
		}

		if (questStatusData.m_status != QUEST_STATUS_INCOMPLETE)
			continue;

		for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; objective++)
		{
			if (quest->ReqItemCount[objective])
			{
				uint32  reqCount = quest->ReqItemCount[objective];
				uint32  hasCount = questStatusData.m_itemcount[objective];

				if (!reqCount || hasCount >= reqCount)
					continue;
			}

			if (quest->ReqCreatureOrGOCount[objective])
			{
				uint32 reqCount = quest->ReqCreatureOrGOCount[objective];
				uint32 hasCount = questStatusData.m_creatureOrGOcount[objective];

				if (!reqCount || hasCount >= reqCount)
					continue;
			}

			auto q = questMap.find(questId);

			if (q == questMap.end())
				continue;

			auto qt = q->second.find((uint8)TravelDestinationPurpose(1<<(objective+1)));

			if (qt == q->second.end())
				continue;

			for (auto& entry : qt->second)
			{
				for (auto& guidp : entry.second)
				{
					if (guidp.isDead(bot->GetInstanceId()))
						continue;

					retQuestObjectives.push_back(guidp);
				}
			}
		}
	}

	return retQuestObjectives;
}

// AI_VALUE_COST_20261106: see AiValueCost.h (1). Same answer as the old
// GetDestinations(info, QuestAllObjective, {questId}, false, 0) loop, by a
// direct lookup of the quest's objective destinations.
bool ai::value_cost::OrganicTravelBot(Player* bot)
{
	// As PlayerTravelInfo::organic.
	return bot && bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
}

bool ai::value_cost::QuestObjectiveHasEntry(uint32 questId, uint32 objective, int32 entry, bool organic)
{
	static TravelDestinationPurpose const purposes[kQuestObjectivePurposes] = { TravelDestinationPurpose::QuestObjective1,
		TravelDestinationPurpose::QuestObjective2, TravelDestinationPurpose::QuestObjective3, TravelDestinationPurpose::QuestObjective4 };
	return QuestObjectiveHasEntry(
		[questId, objective](uint32 p, bool organicOnlyMap) -> DestinationList const*
		{
			if (p != objective)
				return nullptr;
			return organicOnlyMap ? sTravelMgr.GetOrganicOnlyQuestDestinations(purposes[p], questId) :
				sTravelMgr.GetQuestDestinations(purposes[p], questId);
		},
		[](TravelDestination const* dest) { return dest->GetEntry(); },
		template_range::DestinationVisible(true, organic), entry);
}

bool NeedForQuestValue::Calculate()
{
	if (!Qualified::isValidNumberString(getQualifier()))
		return false;

	int32 entry = stoi(getQualifier());

	// AI_VALUE_COST_20261106: no PlayerTravelInfo (only its organic flag was used).
	bool const organic = value_cost::OrganicTravelBot(bot);

	QuestStatusMap& questStatusMap = bot->getQuestStatusMap();

	for (auto& questStatus : questStatusMap)
	{
		uint32 questId = questStatus.first;

		Quest const* quest = sObjectMgr.GetQuestTemplate(questId);

		if (!quest || !quest->IsActive())
		{
			continue;
		}

		QuestStatusData const& statusData = questStatus.second;

		if (statusData.m_status != QUEST_STATUS_INCOMPLETE)
			continue;

		// QUEST_ITEM_KILL_HANDOFF_20261122: dynamic summons need no spawn /
		// travel destination of their own. The native kill counter is decisive.
		for (uint8 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
			if (quest->ReqCreatureOrGOId[objective] == entry && quest_item_use::NeedsKill(
				true, statusData.m_rewarded, entry, quest->ReqSpell[objective],
				statusData.m_creatureOrGOcount[objective], quest->ReqCreatureOrGOCount[objective]))
				return true;

		// QUEST_ACTIVITY_20261125: a mob belongs to an open objective of its
		// own. Another unfinished slot must not keep a finished slot's mobs.
		for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; objective++)
		{
			// Static entry membership first: unrelated mobs need no AI value
			// lookup or qualifier allocation for this objective.
			if (!value_cost::QuestObjectiveHasEntry(questId, objective, entry, organic))
				continue;
			std::vector<std::string> qualifier = { std::to_string(questId), std::to_string(objective) };
			if (AI_VALUE2(bool, "need quest objective", Qualified::MultiQualify(qualifier, ",")))
				return true;
		}
	}

	return false;
}

uint8 FreeQuestLogSlotValue::Calculate()
{
	uint8 numQuest = 0;
	for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
	{
		uint32 questId = bot->GetQuestSlotQuestId(slot);

		if (!questId)
			continue;

		Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
		if (!quest)
			continue;

		numQuest++;
	}

	return MAX_QUEST_LOG_SIZE - numQuest;
}

bool HasQuestToTurnInValue::Calculate()
{
    for (auto const& [questId, questStatus] : bot->getQuestStatusMap())
    {
        if (questStatus.m_rewarded)
            continue;

        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        // STALL_UNIQUE_REWARD_20261123: a reward the unique limit refuses is no turn-in now.
        if (quest && bot->CanRewardQuest(quest, false) && !quest_reward_unique::RewardBlocked(bot, quest))
            return true;
    }

    return false;
}

bool QuestLogFullValue::Calculate()
{
    return AI_VALUE(uint8, "free quest log slots") == 0;
}

uint32 DialogStatusValue::getDialogStatus(Player* bot, int32 questgiver, uint32 questId)
{
	uint32 dialogStatus = DIALOG_STATUS_NONE;

	QuestRelationsMapBounds rbounds;                        // QuestRelations (quest-giver)
	QuestRelationsMapBounds irbounds;                       // InvolvedRelations (quest-finisher)

	if (questgiver > 0)
	{
		rbounds = sObjectMgr.GetCreatureQuestRelationsMapBounds(questgiver);
		irbounds = sObjectMgr.GetCreatureQuestInvolvedRelationsMapBounds(questgiver);
	}
	else
	{
		rbounds = sObjectMgr.GetGOQuestRelationsMapBounds(questgiver * -1);
		irbounds = sObjectMgr.GetGOQuestInvolvedRelationsMapBounds(questgiver * -1);
	}

	// Check markings for quest-finisher
	for (QuestRelationsMap::const_iterator itr = irbounds.first; itr != irbounds.second; ++itr)
	{
		if (questId && itr->second != questId)
			continue;

		Quest const* pQuest = sObjectMgr.GetQuestTemplate(itr->second);

		uint32 dialogStatusNew = DIALOG_STATUS_NONE;

		if (!pQuest || !pQuest->IsActive())
		{
			continue;
		}

		QuestStatus status = bot->GetQuestStatus(itr->second);

		if ((status == QUEST_STATUS_COMPLETE && !bot->GetQuestRewardStatus(itr->second)) ||
			(pQuest->IsAutoComplete() && bot->CanTakeQuest(pQuest, false)))
		{
			if (pQuest->IsAutoComplete() && pQuest->IsRepeatable())
			{
				dialogStatusNew = DIALOG_STATUS_REWARD_REP;
			}
			else
			{
				dialogStatusNew = DIALOG_STATUS_REWARD2;
			}
		}
		else if (status == QUEST_STATUS_INCOMPLETE)
		{
			dialogStatusNew = DIALOG_STATUS_INCOMPLETE;
		}

		if (dialogStatusNew > dialogStatus)
		{
			dialogStatus = dialogStatusNew;
		}
	}

	// check markings for quest-giver
	for (QuestRelationsMap::const_iterator itr = rbounds.first; itr != rbounds.second; ++itr)
	{
		if (questId && itr->second != questId)
			continue;

		Quest const* pQuest = sObjectMgr.GetQuestTemplate(itr->second);

		uint32 dialogStatusNew = DIALOG_STATUS_NONE;

		if (!pQuest || !pQuest->IsActive())
		{
			continue;
		}

		QuestStatus status = bot->GetQuestStatus(itr->second);

		if (status == QUEST_STATUS_NONE)                    // For all other cases the mark is handled either at some place else, or with involved-relations already
		{
			if (bot->CanSeeStartQuest(pQuest))
			{
				if (bot->SatisfyQuestLevel(pQuest, false))
				{
					int32 lowLevelDiff = sWorld.getConfig(CONFIG_INT32_QUEST_LOW_LEVEL_HIDE_DIFF);
					if (pQuest->IsAutoComplete() || (pQuest->IsRepeatable() && bot->getQuestStatusMap()[itr->second].m_rewarded))
					{
						dialogStatusNew = DIALOG_STATUS_REWARD_REP;
					}
                    else if (lowLevelDiff < 0 || bot->GetLevel() <= bot->GetQuestLevelForPlayer(pQuest) + uint32(lowLevelDiff) || pQuest->GetRequiredClasses())
					{
						dialogStatusNew = DIALOG_STATUS_AVAILABLE;
					}
					else
					{
#ifndef MANGOSBOT_TWO
						dialogStatusNew = DIALOG_STATUS_CHAT;
#else
						dialogStatusNew = DIALOG_STATUS_LOW_LEVEL_AVAILABLE;
#endif
					}
				}
				else
				{
					dialogStatusNew = DIALOG_STATUS_UNAVAILABLE;
				}
			}
		}

		if (dialogStatusNew > dialogStatus)
		{
			dialogStatus = dialogStatusNew;
		}
	}

	return dialogStatus;
}

// ---- QUEST_SELECTION_FIX_20261018 ----
namespace
{
    bool CanAcceptQuestWithDialogStatus(Player* bot, std::string const& qualifier, uint32 wantedStatus)
    {
        int32 const giver = Qualified::getMultiQualifierInt(qualifier, 0, " ");
        uint32 const questId = uint32(Qualified::getMultiQualifierInt(qualifier, 1, " "));

        Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;
        if (!bot || !giver || !quest)
            return false;

        // The core's own rule for taking a quest, without client messages.
        if (!bot->CanTakeQuest(quest, false))
            return false;

        return DialogStatusValue::getDialogStatus(bot, giver, questId) == wantedStatus;
    }
}

bool CanAcceptQuestIdValue::Calculate()
{
    return CanAcceptQuestWithDialogStatus(bot, getQualifier(), DIALOG_STATUS_AVAILABLE);
}

bool CanAcceptQuestLowLevelIdValue::Calculate()
{
#ifndef MANGOSBOT_TWO
    return CanAcceptQuestWithDialogStatus(bot, getQualifier(), DIALOG_STATUS_CHAT);
#else
    return CanAcceptQuestWithDialogStatus(bot, getQualifier(), DIALOG_STATUS_LOW_LEVEL_AVAILABLE);
#endif
}

bool NeedQuestRewardValue::Calculate()
{
	uint32 questId = stoi(getQualifier());
	Quest const* pQuest = sObjectMgr.GetQuestTemplate(questId);

	if (pQuest->GetRequiredClasses()) //Always try to do class quests.
        return true;

	for (uint8 i = 0; i < pQuest->GetRewChoiceItemsCount(); ++i)
	{
		ItemUsage usage = AI_VALUE2_LAZY(ItemUsage, "item usage", pQuest->RewChoiceItemId[i]);
		if (usage == ItemUsage::ITEM_USAGE_EQUIP || usage == ItemUsage::ITEM_USAGE_BAD_EQUIP)
			return true;
	}

	return false;
}

bool NeedQuestObjectiveValue::CanGetItemSomewhere(const uint32 itemId, const uint32 reqCount, Player* bot)
{
    // TEMPLATE_RANGE_C1_20261025: organic TESTBOTs also count sources above the legacy range.
    if (!template_range::ItemDropSources(bot, itemId).empty()) //Can get it from drop.
        return true;

    if (template_range::ItemVendorSources(bot, itemId).empty()) //Can not get it from vendor.
        return true;

    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

    if (!proto)
        return true;

    if (bot->GetMoney() > proto->BuyPrice * reqCount) //Bot has money to buy item from vendor.
        return true;

	return false;
}

bool NeedQuestObjectiveValue::Calculate()
{
	uint32 questId = getMultiQualifierInt(getQualifier(),0,",");
	if (!bot->IsActiveQuest(questId))
	{
		// QUEST_CHAIN_FIX_20261102: an auto-complete chain step is never in
		// the log; its missing required item is still an objective for a bot
		// without a real master (vendor / loot destinations of the quest).
		if (getQualifier().find("reward") != std::string::npos)
			return false;
		int32 const objective = getQualifier().find(",") == std::string::npos ? -1 : int32(getMultiQualifierInt(getQualifier(), 1, ","));
		return quest_chain_fix::AutoStepNeedsObjective(bot, questId, objective);
	}

	QuestStatusData& questStatus = bot->getQuestStatusMap().at(questId);

	if (getQualifier().find("reward") != std::string::npos)
    {
        return !questStatus.m_rewarded; //Still need the reward
    }

	if (questStatus.m_status != QUEST_STATUS_INCOMPLETE)
		return false;

	if (getQualifier().find(",") == std::string::npos) //Status of entire quest.
		return true;

#ifdef MANGOSBOT_TWO        
		switch (questId) {
		case 12687: //Into the Realm of Shadows
			return true; //No objectives for this quest.
		}
#endif

	Quest const* pQuest = sObjectMgr.GetQuestTemplate(questId);

	uint32 objective = getMultiQualifierInt(getQualifier(), 1, ",");

	uint32  reqCount = pQuest->ReqItemCount[objective];
	uint32  hasCount = questStatus.m_itemcount[objective];

	bool needItems = false;
    bool needCreatures = false;

	if (reqCount && hasCount < reqCount)
	{
		uint32 itemId = pQuest->ReqItemId[objective];

        if (CanGetItemSomewhere(itemId, reqCount, bot))
            needItems = true;
	}

	reqCount = pQuest->ReqCreatureOrGOCount[objective];
	hasCount = questStatus.m_creatureOrGOcount[objective];

	if (reqCount && hasCount < reqCount)
        needCreatures = true;

	// EXPLORATION_QUEST_TRAVEL_FIX_20261106 / NEED_QUEST_OBJECTIVE_SPLIT_20261106:
	// explore/event is quest-wide (!m_explored). Do not OR it onto concrete
	// kill/item/GO indices — that left creature destinations active after
	// counts were met. Empty indices (explore-only) still use needExplore;
	// AT destinations are kept by IsActive via NeedsExploreObjective.
	bool const needExplore = pQuest && exploration_quest_travel::NeedsExploreObjective(
		pQuest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
		questStatus.m_status == QUEST_STATUS_INCOMPLETE,
		questStatus.m_explored);
	bool const hasConcrete = exploration_quest_travel::ObjectiveHasConcreteReq(
		pQuest && pQuest->ReqItemCount[objective] > 0,
		pQuest && pQuest->ReqCreatureOrGOCount[objective] > 0);

	return exploration_quest_travel::NeedQuestObjectiveIndex(
		needItems, needCreatures, needExplore, hasConcrete);
}

namespace
{
    // QUEST_ITEM_CAST_STOP_20261122: same test as UseAction::HasItemCooldown.
    bool QuestItemOnCooldown(Player* bot, uint32 itemId)
    {
        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
        if (!bot || !proto)
            return false;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            if (proto->Spells[i].SpellTrigger != ITEM_SPELLTRIGGER_ON_USE || proto->Spells[i].SpellId <= 0)
                continue;
            if (!sServerFacade.IsSpellReady(bot, proto->Spells[i].SpellId) ||
                !sServerFacade.IsSpellReady(bot, proto->Spells[i].SpellId, itemId))
                return true;
        }
        return false;
    }

    // Every effect of the spell lands on the caster and the spell needs a
    // spell focus: an object use point, never a creature target.
    bool SelfCastAtFocus(SpellEntry const* spellInfo)
    {
        if (!spellInfo || !spellInfo->RequiresSpellFocus)
            return false;
        for (uint8 i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (!spellInfo->Effect[i])
                continue;
            if (spellInfo->EffectImplicitTargetA[i] != TARGET_UNIT_CASTER || spellInfo->EffectImplicitTargetB[i] != 0)
                return false;
        }
        return true;
    }
}

bool CanUseItemOn::Calculate()
{
	uint32 itemId = getMultiQualifierInt(getQualifier(), 0, ",");
	std::string guidPString = getMultiQualifierStr(getQualifier(), 1, ",");
	GuidPosition guidP(guidPString);

	Unit* unit = nullptr;
	GameObject* gameObject = nullptr;

	if (!guidP)
		return false;

	switch (itemId)
    {
        case 17117:                                                                                                                 //Rat Catcher's Flute
            return guidP.IsCreature() && guidP.GetEntry() == 13016;                                                                 //Deeprun Rat
        case 52566:                                                                                                                 //Motivate-a-Tron (currently broken?)
            return guidP.IsCreature() && guidP.GetEntry() == 39623;                                                                 //Gnome Citizen
        case 38607:                                                                                                                 //Battle-worn Sword
            return guidP.IsGameObject() && (std::find(RUNEFORGES.begin(), RUNEFORGES.end(), guidP.GetEntry()) != RUNEFORGES.end()); //Runeforge
        case 39253:                                                                                                                 //Gift of the Harester
            return guidP.IsCreature() && guidP.GetEntry() == 28819;                                                                 //Scarlet Miner
        case 39645:                                                                                                                 //Makeshift Cover
            return guidP.IsCreature() && guidP.GetEntry() == 28936;                                                                 //Scarlet Commander
            /*        case 39700:                                                                                                                 //Horn of the Frostbrood
        
			switch (AI_VALUE(TravelTarget*, "travel target")->GetEntry())
            case 29102: //HearthglenCrusader
            case 29103: //Tirisfal Crusader
            case 29104: //Scarlet Ballista
		
            return !AI_VALUE2(bool, "trigger active", "in vehicle") && AI_VALUE2(bool, "need quest objective", "12779"); //Mount up!
		*/
    }

	if (guidP.IsUnit())
		unit = guidP.GetUnit(bot->GetInstanceId());
	else if (guidP.IsGameObject())
		gameObject = guidP.GetGameObject(bot->GetInstanceId());

	ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

	if (!proto)
		return false;

	bool tryRandomCast = !urand(0, 20);

	uint32 spellId = proto->Spells[0].SpellId;
	if (spellId)
	{
		SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);

		if (!spellInfo)
			return false;

		bool const targetsCaster = spellInfo->EffectImplicitTargetA[0] == TARGET_UNIT_CASTER;

		if (unit)
		{
			// QUEST_ITEM_USE_20261122: a spell_script_target of type DEAD wants
			// this creature's corpse (the core only accepts IsCorpse()). Living
			// spawns of the entry stay normal kills; the corpse is the use target.
			if (!unit->IsAlive())
			{
				float corpseRange = 0.f;
				uint8 corpseType = quest_item_use::kTargetCreature;
				bool const corpse = unit->GetTypeId() == TYPEID_UNIT && static_cast<Creature*>(unit)->IsCorpse();
				if (QuestScriptUseUsableAt(bot, itemId, int32(unit->GetEntry()), &corpseRange, &corpseType) &&
					quest_item_use::TargetStateOk(corpseType, false, corpse))
					return quest_go_travel::ObjectUseInRange(bot->GetDistance(unit), corpseRange);
				// No corpse link: the existing rules below decide, as before.
			}

			// Source or objective item whose spell belongs on this creature.
			// The quest log is bounded; this does not scan the world.
			// The cast check runs once, and only after an objective names this creature.
			bool castChecked = false;
			bool castOk = false;
			bool namedObjective = false;
			for (auto const& entry : bot->getQuestStatusMap())
			{
				if (entry.second.m_rewarded || entry.second.m_status != QUEST_STATUS_INCOMPLETE)
					continue;
				Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
				if (!quest)
					continue;
				bool const carried = quest->GetSrcItemId() == itemId;
				bool listed = carried;
				if (!listed)
				{
					for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
						listed = listed || quest->ReqItemId[objective] == itemId;
				}
				// QUEST_ITEM_USE_20261122: a ReqSource item is carried for this quest too.
				if (!listed)
				{
					for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
						listed = listed || quest->ReqSourceId[i] == itemId;
				}
				if (!listed)
					continue;
				for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
				{
					if (quest->ReqCreatureOrGOCount[objective] <= entry.second.m_creatureOrGOcount[objective])
						continue;
					if (quest->ReqCreatureOrGOId[objective] <= 0 || uint32(quest->ReqCreatureOrGOId[objective]) != unit->GetEntry())
						continue;
					namedObjective = true;
					if (!castChecked)
					{
						castChecked = true;
						Item* item = bot->GetItemByEntry(itemId);
						// QUEST_ITEM_CAST_STOP_20261122: an item on cooldown cannot
						// replace the attack, and a self-cast spell that needs a
						// spell focus is used at that focus, not on the creature
						// (the creature it summons is the kill).
						castOk = unit->IsAlive()
							&& !QuestItemOnCooldown(bot, itemId)
							&& !SelfCastAtFocus(spellInfo)
							&& !QuestItemUseIsIndirect(quest->GetQuestId(), uint8(objective), itemId)
							&& ai->CanCastSpell(spellId, unit, 0, false, item, false)
							&& sScriptMgr.SpellExtraTargetAllows(spellId, unit);
					}
					if (quest_go_travel::SpellItemInsteadOfAttack(true, quest->ReqCreatureOrGOId[objective],
						unit->GetEntry(), entry.second.m_creatureOrGOcount[objective], quest->ReqCreatureOrGOCount[objective], castOk))
						return true;
				}
			}

			// This creature is the objective. A failed cast is a normal attack,
			// not a random item use that would keep the bot from fighting.
			if (namedObjective)
				return false;

			if (ai->CanCastSpell(spellId, unit, 0, false, nullptr, true))
				return tryRandomCast;
		}
		else if (gameObject)
		{
			// QUEST_ITEM_CHAIN_M2_20261025: source item at its spell focus (organic only).
			float chainRange = 0.f;
			if (QuestChainItemUsableAt(bot, itemId, gameObject->GetEntry(), &chainRange))
				return quest_go_travel::ObjectUseInRange(bot->GetDistance(gameObject), chainRange);

			// QUEST_LOCK_KEY_USE_20261107: the key item for this object's lock,
			// needed by an open objective (all bots). The cast check runs
			// with the carried item as cast item, so CanOpenLock sees the key.
			float keyRange = 0.f;
			uint32 keySpell = 0;
			if (QuestLockKeyUsableAt(bot, itemId, gameObject->GetEntry(), &keyRange, &keySpell))
			{
				if (!quest_go_travel::ObjectUseInRange(bot->GetDistance(gameObject), keyRange))
					return false;
				Item* keyItem = bot->GetItemByEntry(itemId);
				return keyItem && ai->CanCastSpell(keySpell, gameObject, 0, false, true, false, false, nullptr, keyItem);
			}

			// QUEST_RITUAL_SUMMON_20261121: this instance is the circle the
			// event summons at. The existing self-cast uses the carried item.
			float ritualRange = 0.f;
			if (QuestRitualUsableAt(bot, itemId, gameObject->GetEntry(), gameObject->GetMapId(),
					gameObject->GetPositionX(), gameObject->GetPositionY(), gameObject->GetPositionZ(), true, &ritualRange))
				return quest_go_travel::ObjectUseInRange(bot->GetDistance(gameObject), ritualRange);

			// QUEST_ITEM_USE_20261122: the item's spell names this object in
			// spell_script_target (an open objective). The cast stays a self
			// cast; the core finds the object itself within its search radius.
			float scriptRange = 0.f;
			if (QuestScriptUseUsableAt(bot, itemId, -int32(gameObject->GetEntry()), &scriptRange))
				return quest_go_travel::ObjectUseInRange(bot->GetDistance(gameObject), scriptRange);

			// A known registry target was refused (done, wrong circle, missing
			// item, backoff). Do not fall through to random generic casting.
			if (QuestItemUseKnownTarget(itemId, -int32(gameObject->GetEntry())))
				return false;

			if (quest_go_travel::SelfCastItemTargetsObject(targetsCaster, RequiredNearbyGameObject(spellId), gameObject->GetEntry()))
			{
				float range = RequiredNearbyRange(spellId);
				if (range <= 0.f)
				{
					SpellRangeEntry const* spellRange = sServerFacade.LookupSpellRangeEntry(spellInfo->rangeIndex);
					range = spellRange ? spellRange->maxRange : 0.f;
				}
				if (quest_go_travel::ObjectUseInRange(bot->GetDistance(gameObject), range))
					return true;
			}

			if (ai->CanCastSpell(spellId, gameObject, 0, false, true))
				return tryRandomCast;
		}
	}

	return false;
};

bool HasNearbyQuestTakerValue::Calculate()
{
	std::list<ObjectGuid> possibleTargets = AI_VALUE(std::list<ObjectGuid>, "possible rpg targets");

	int32 travelEntry = AI_VALUE(TravelTarget*, "travel target")->GetEntry();
	
	for (auto& target : possibleTargets)
	{
		if (target.GetEntry() == travelEntry)
			continue;

		if(AI_VALUE2(bool, "can turn in quest npc", target.GetEntry()))
			return true;
	}

	std::list<ObjectGuid> possibleObjects = bot->GetMap()->IsDungeon() ? AI_VALUE(std::list<ObjectGuid>, "nearest game objects") : AI_VALUE(std::list<ObjectGuid>, "nearest game objects no los");

	for (auto& target : possibleObjects)
	{
		if (target.GetEntry() == (travelEntry * -1))
			continue;

		if (AI_VALUE2(bool, "can turn in quest npc", target.GetEntry()))
			return true;
	}

	return false;
};

bool NearbyClassQuestGiverValue::Calculate()
{
    if (AI_VALUE(uint8, "free quest log slots") < 1)
        return false;

    uint32 const classMask = bot->getClassMask();
    auto offers = [&](uint32 questgiver, bool gameObject)
    {
        QuestRelationsMapBounds const bounds = gameObject
            ? sObjectMgr.GetGOQuestRelationsMapBounds(questgiver)
            : sObjectMgr.GetCreatureQuestRelationsMapBounds(questgiver);
        for (QuestRelationsMap::const_iterator itr = bounds.first; itr != bounds.second; ++itr)
        {
            Quest const* quest = sObjectMgr.GetQuestTemplate(itr->second);
            if (!quest || !quest->IsActive() || !quest->GetRequiredClasses())
                continue;
            if ((quest->GetRequiredClasses() & classMask) == 0)
                continue;
            if (bot->CanTakeQuest(quest, false))
                return true;
        }
        return false;
    };

    for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "possible rpg targets"))
    {
        if (offers(guid.GetEntry(), false))
            return true;
    }

    std::list<ObjectGuid> const objects = bot->GetMap() && bot->GetMap()->IsDungeon()
        ? AI_VALUE(std::list<ObjectGuid>, "nearest game objects")
        : AI_VALUE(std::list<ObjectGuid>, "nearest game objects no los");
    for (ObjectGuid const& guid : objects)
    {
        if (offers(guid.GetEntry(), true))
            return true;
    }

    return false;
}

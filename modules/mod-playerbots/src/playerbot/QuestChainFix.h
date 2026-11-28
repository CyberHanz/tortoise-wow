#pragma once

// QUEST_CHAIN_FIX_20261102: general quest logic for every bot without a real
// (human) master: organic TESTBOTs and RNDBOTs alike (IsAutonomous). Bots with
// a real master keep the old behaviour. TESTBOT leveling rules (grey quests)
// only use IsChainStepFor through TestbotLevelingWiring.h.
// A quest Q is a chain step toward a quest A when
//   (a) Q needs A active (PrevQuestId < 0, kept in Quest::prevQuests), or
//   (b) Q's CompleteScript respawns a script-only gameobject
//       (quest_end_scripts command 9, spawntimesecs < 0) that ends A
//       (gameobject_involvedrelation), or
//   (c) Q is a prerequisite (PrevQuestId > 0) of a quest that is a step toward A.
// Built once from the loaded ObjectMgr / ScriptMgr data, no SQL. The bot side
// only counts A while it is in the bot's quest log and not rewarded.

#include "playerbot/playerbot.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/strategy/values/TravelValues.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "playerbot/QuestTakerCondition.h"
#include "ScriptMgr.h"
#include "ObjectMgr.h"
#include <algorithm>
#include <functional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ai
{
namespace quest_chain_fix
{
    struct ScriptGoSpawn
    {
        uint32 guid;
        uint32 mapId;
    };

    struct ChainData
    {
        // step quest -> quests it leads to (transitive)
        std::unordered_map<uint32, std::vector<uint32>> targets;
        // target quest -> its step quests (transitive)
        std::unordered_map<uint32, std::vector<uint32>> steps;
        // quest -> spawns of its gameobject takers, only filled when every
        // taker of the quest is a gameobject whose spawns are all script-only
        std::unordered_map<uint32, std::vector<ScriptGoSpawn>> scriptOnlyTakers;
        // required items of auto-complete chain steps (fast reject)
        std::unordered_set<uint32> stepItems;
    };

    inline ChainData BuildChainData()
    {
        ChainData data;
        QuestObjectMgr* questObjectMgr = (QuestObjectMgr*)&sObjectMgr; // same access as QuestValues.cpp
        std::unordered_map<uint32, std::unordered_set<uint32>> direct;
        std::unordered_map<uint32, std::vector<uint32>> followers; // Q -> quests that need Q rewarded

        // Gameobject entries that end a quest, with their spawns.
        std::unordered_map<uint32, std::vector<ScriptGoSpawn>> goSpawns;
        std::unordered_set<uint32> goWithNormalSpawn;
        std::unordered_set<uint32> enderGoEntries;
        for (auto const& [goEntry, questId] : questObjectMgr->GetGOQuestInvolvedRelationsMap())
            enderGoEntries.insert(goEntry);

        auto collect = [&](GameObjectDataPair const& pair) -> bool
        {
            if (enderGoEntries.find(pair.second.id) == enderGoEntries.end())
                return false;
            if (pair.second.spawntimesecsmin < 0)
                goSpawns[pair.second.id].push_back({ pair.first, pair.second.position.mapId });
            else
                goWithNormalSpawn.insert(pair.second.id);
            return false;
        };
        sObjectMgr.DoGOData(collect);

        for (auto const& [questId, questPtr] : sObjectMgr.GetQuestTemplates())
        {
            Quest const* quest = questPtr.get();
            if (!quest)
                continue;

            for (int32 const prev : quest->prevQuests)
            {
                if (prev < 0 && uint32(-prev) != questId)
                    direct[questId].insert(uint32(-prev));
                else if (prev > 0 && uint32(prev) != questId)
                    followers[uint32(prev)].push_back(questId);
            }

            if (uint32 const scriptId = quest->GetQuestCompleteScript())
            {
                auto const scripts = sQuestEndScripts.find(scriptId);
                if (scripts != sQuestEndScripts.end())
                {
                    for (auto const& [delay, info] : scripts->second)
                    {
                        if (info.command != SCRIPT_COMMAND_RESPAWN_GAMEOBJECT)
                            continue;
                        GameObjectData const* goData = sObjectMgr.GetGOData(info.respawnGo.goGuid);
                        if (!goData || goData->spawntimesecsmin >= 0)
                            continue;
                        auto const bounds = sObjectMgr.GetGOQuestInvolvedRelationsMapBounds(goData->id);
                        for (auto itr = bounds.first; itr != bounds.second; ++itr)
                            if (itr->second != questId)
                                direct[questId].insert(itr->second);
                    }
                }
            }
        }

        // Transitive closure over prerequisite links, depth limited.
        std::function<void(uint32, std::unordered_set<uint32>&, std::unordered_set<uint32>&, uint32)> walk =
            [&](uint32 q, std::unordered_set<uint32>& out, std::unordered_set<uint32>& seen, uint32 depth)
        {
            if (depth > 8 || !seen.insert(q).second)
                return;
            auto const d = direct.find(q);
            if (d != direct.end())
                out.insert(d->second.begin(), d->second.end());
            auto const f = followers.find(q);
            if (f != followers.end())
                for (uint32 const next : f->second)
                    walk(next, out, seen, depth + 1);
        };

        std::unordered_set<uint32> candidates;
        for (auto const& [q, unused] : direct)
            candidates.insert(q);
        for (auto const& [q, unused] : followers)
            candidates.insert(q);

        for (uint32 const q : candidates)
        {
            std::unordered_set<uint32> out, seen;
            walk(q, out, seen, 0);
            out.erase(q);
            if (out.empty())
                continue;
            std::vector<uint32>& t = data.targets[q];
            t.assign(out.begin(), out.end());
            for (uint32 const a : t)
                data.steps[a].push_back(q);

            Quest const* stepQuest = sObjectMgr.GetQuestTemplate(q);
            if (stepQuest && stepQuest->IsAutoComplete())
                for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
                    if (stepQuest->ReqItemId[i] && stepQuest->ReqItemCount[i])
                        data.stepItems.insert(stepQuest->ReqItemId[i]);
        }

        // Quests whose every taker is a script-only gameobject.
        std::unordered_map<uint32, std::vector<uint32>> goTakersOfQuest;
        for (auto const& [goEntry, questId] : questObjectMgr->GetGOQuestInvolvedRelationsMap())
            goTakersOfQuest[questId].push_back(goEntry);
        std::unordered_set<uint32> questsWithCreatureTaker;
        for (auto const& [creatureEntry, questId] : questObjectMgr->GetCreatureQuestInvolvedRelationsMap())
            questsWithCreatureTaker.insert(questId);

        for (auto const& [questId, goEntries] : goTakersOfQuest)
        {
            if (questsWithCreatureTaker.count(questId))
                continue;
            std::vector<ScriptGoSpawn> spawns;
            bool scriptOnly = true;
            for (uint32 const goEntry : goEntries)
            {
                if (goWithNormalSpawn.count(goEntry))
                {
                    scriptOnly = false;
                    break;
                }
                auto const s = goSpawns.find(goEntry);
                if (s != goSpawns.end())
                    spawns.insert(spawns.end(), s->second.begin(), s->second.end());
            }
            if (scriptOnly && !spawns.empty())
                data.scriptOnlyTakers[questId] = std::move(spawns);
        }

        return data;
    }

    inline ChainData const& Data()
    {
        static ChainData const data = BuildChainData(); // thread-safe lazy init
        return data;
    }

    // Any bot (TESTBOT or RNDBOT) without a real player master.
    inline bool IsAutonomous(Player* bot)
    {
        if (!bot)
            return false;
        PlayerbotAI* ai = GetBotAI(bot);
        return ai && !ai->HasRealPlayerMaster();
    }

    // A is in the log and not rewarded.
    inline bool HoldsOpenQuest(Player* bot, uint32 questId)
    {
        return bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE && !bot->GetQuestRewardStatus(questId);
    }

    // Q leads to a quest the bot holds (no organic gate: callers gate).
    inline bool IsChainStepFor(Player* bot, Quest const* quest)
    {
        if (!bot || !quest || bot->GetQuestRewardStatus(quest->GetQuestId()))
            return false;
        ChainData const& data = Data();
        auto const t = data.targets.find(quest->GetQuestId());
        if (t == data.targets.end())
            return false;
        for (uint32 const a : t->second)
            if (HoldsOpenQuest(bot, a))
                return true;
        return false;
    }

    // QUEST_TAKER_CONDITION_20261122 (F4a): A in the log still needs an
    // auto-complete chain step: not rewarded and not yet COMPLETE, unless A is
    // only ended by a script-spawned gameobject (rule (b)).
    inline bool TargetNeedsAutoStep(Player* bot, uint32 a)
    {
        // QUESTITEM_TAKER_20261122: a taker that needs a missing item counts like rule (b).
        bool const complete = bot->GetQuestStatus(a) == QUEST_STATUS_COMPLETE;
        return quest_taker_condition::AutoStepTargetNeedsStep(bot->GetQuestRewardStatus(a), complete,
            Data().scriptOnlyTakers.count(a) != 0 || (complete && quest_taker_condition::TakerActivationMissing(
                QuestTakerActivationRequired(a), QuestTakerActivationCarried(bot, a))));
    }

    // Q leads to a quest A the bot holds that still needs the step (F4a).
    inline bool IsNeededChainStepFor(Player* bot, Quest const* quest)
    {
        if (!bot || !quest || bot->GetQuestRewardStatus(quest->GetQuestId()))
            return false;
        ChainData const& data = Data();
        auto const t = data.targets.find(quest->GetQuestId());
        if (t == data.targets.end())
            return false;
        for (uint32 const a : t->second)
            if (HoldsOpenQuest(bot, a) && TargetNeedsAutoStep(bot, a))
                return true;
        return false;
    }

    // Auto-complete chain steps the bot can do now (not in log, not rewarded,
    // core CanTakeQuest) toward an A that still needs them (F4a).
    // fn(Quest const*); stops when fn returns true.
    template <typename Fn>
    inline bool ForEachOpenAutoStep(Player* bot, Fn fn)
    {
        ChainData const& data = Data();
        std::vector<uint32> done;
        for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 const a = bot->GetQuestSlotQuestId(slot);
            if (!a || !TargetNeedsAutoStep(bot, a))
                continue;
            auto const s = data.steps.find(a);
            if (s == data.steps.end())
                continue;
            for (uint32 const q : s->second)
            {
                if (std::find(done.begin(), done.end(), q) != done.end())
                    continue;
                done.push_back(q);
                Quest const* quest = sObjectMgr.GetQuestTemplate(q);
                if (!quest || !quest->IsAutoComplete() || bot->GetQuestRewardStatus(q) ||
                    bot->FindQuestSlot(q) < MAX_QUEST_LOG_SIZE || !bot->CanTakeQuest(quest, false))
                    continue;
                if (fn(quest))
                    return true;
            }
        }
        return false;
    }

    // Count of itemId the open auto-complete chain steps still need (0 = none).
    inline uint32 AutoStepItemStillNeeded(Player* bot, uint32 itemId)
    {
        if (!itemId || !Data().stepItems.count(itemId) || !IsAutonomous(bot))
            return 0;
        uint32 const have = bot->GetItemCount(itemId, false);
        uint32 needed = 0;
        ForEachOpenAutoStep(bot, [&](Quest const* quest)
        {
            for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
                if (quest->ReqItemId[i] == itemId && quest->ReqItemCount[i] > have)
                    needed = std::max(needed, quest->ReqItemCount[i] - have);
            return false;
        });
        return needed;
    }

    // itemId is required by an open auto-complete chain step (keep it).
    inline bool AutoStepUsesItem(Player* bot, uint32 itemId)
    {
        if (!itemId || !Data().stepItems.count(itemId) || !IsAutonomous(bot))
            return false;
        return ForEachOpenAutoStep(bot, [&](Quest const* quest)
        {
            for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
                if (quest->ReqItemId[i] == itemId && quest->ReqItemCount[i])
                    return true;
            return false;
        });
    }

    // "need quest objective" for a quest that is not in the log: an open
    // auto-complete chain step still missing the item of this objective
    // (objective < 0: any objective).
    inline bool AutoStepNeedsObjective(Player* bot, uint32 questId, int32 objective)
    {
        if (!questId || !Data().targets.count(questId) || !IsAutonomous(bot) ||
            bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE)
            return false;
        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest || !quest->IsAutoComplete() || !IsNeededChainStepFor(bot, quest) || !bot->CanTakeQuest(quest, false))
            return false;
        for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
        {
            if (objective >= 0 && i != objective)
                continue;
            if (quest->ReqItemId[i] && quest->ReqItemCount[i] &&
                bot->GetItemCount(quest->ReqItemId[i], false) < quest->ReqItemCount[i])
                return true;
        }
        return false;
    }

    // true only when it is certain that no taker of questId can be used now:
    // - any creature taker or any normally spawned (spawntimesecs >= 0)
    //   gameobject taker: false (never "unspawned");
    // - script-only gameobject (spawntimesecs < 0) spawn on another map than
    //   the bot's: unspawned for this bot (QUEST_CHAIN_FIX2_20261102). Its
    //   live state can not be read safely from the bot's map thread (maps
    //   update in parallel), and a script spawn lasts seconds (60 s barrel)
    //   so it can not be reached from another map anyway. Re-evaluated as
    //   soon as the bot is on that map;
    // - spawn in a loaded grid: live GameObject::isSpawned();
    // - spawn in a grid that is not loaded: unspawned. GameObject::LoadFromDB
    //   loads such a gameobject despawned (m_spawnedByDefault false,
    //   m_respawnTime 0) and SaveRespawnTime() never stores a respawn for it,
    //   so it cannot be spawned while its grid is unloaded and is despawned
    //   when the grid loads.
    // Main-thread callers only (map lookup on the bot's own map).
    inline bool TakerUnspawnedNow(Player* bot, uint32 questId)
    {
        if (!bot || !bot->IsInWorld())
            return false;
        ChainData const& data = Data();
        auto const t = data.scriptOnlyTakers.find(questId);
        if (t == data.scriptOnlyTakers.end())
            return false;
        Map* map = bot->GetMap();
        if (!map)
            return false;
        for (ScriptGoSpawn const& spawn : t->second)
        {
            // QUEST_CHAIN_FIX2_20261102: another map counts as unspawned.
            if (spawn.mapId != bot->GetMapId())
                continue;
            GameObjectData const* goData = sObjectMgr.GetGOData(spawn.guid);
            if (!goData || !map->IsLoaded(goData->position.x, goData->position.y))
                continue;
            GameObject* go = map->GetGameObject(ObjectGuid(HIGHGUID_GAMEOBJECT, goData->id, spawn.guid));
            if (go && go->isSpawned())
                return false;
        }
        return true;
    }

    // Fetches for the open auto-complete chain steps: the item objectives
    // still missing (vendor / drop destinations of the quest), otherwise the
    // taker (giver = ender for auto-complete quests). Returns how many.
    inline uint32 AppendAutoStepFetches(Player* bot, std::vector<std::tuple<uint32, int32, float>>& out, float range)
    {
        if (!IsAutonomous(bot))
            return 0;
        uint32 added = 0;
        ForEachOpenAutoStep(bot, [&](Quest const* quest)
        {
            uint32 flag = 0;
            for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT && i < 4; ++i)
                if (quest->ReqItemId[i] && quest->ReqItemCount[i] &&
                    bot->GetItemCount(quest->ReqItemId[i], false) < quest->ReqItemCount[i])
                    flag |= 1u << (i + 1);
            if (!flag)
                flag = (uint32)TravelDestinationPurpose::QuestTaker;
            out.push_back({ flag, int32(quest->GetQuestId()), range });
            ++added;
            return false;
        });
        return added;
    }
}
}

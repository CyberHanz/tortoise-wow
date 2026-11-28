
#include "playerbot/playerbot.h"
#include "TrainerValues.h"
#include "SharedValueContext.h"
#include "playerbot/PlayerbotHelpMgr.h"
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "playerbot/AiValueCost.h" // AI_VALUE_COST_20261106
#include "playerbot/AiValueCost2.h" // AI_VALUE_COST2_20261107
#include "PlayerbotPhase0.h" // PLAYERBOT_RUNTIME_V2_PHASE0_20261111
#include <atomic>
#include <cmath>
#include <mutex>
#include "playerbot/ClassQuestTrainerPlan.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include "BudgetValues.h" // CLASS_QUEST_TRAINER_PLAN_20261121

using namespace ai;

// DISABLE_PROFESSIONS_20261104: see DisableProfessions.h.
bool ai::disable_professions::IsProfessionTrainerSpell(TrainerSpell const* tSpell)
{
    if (!tSpell)
        return false;

    // DISABLE_PROFESSIONS_20261105: riding sits in the secondary skill category but
    // is mount training, not a profession.
    auto isProfessionSkill = [](uint32 skillId) -> bool
    {
        if (!skillId || skillId == SKILL_RIDING)
            return false;
        if (IsProfessionSkill(skillId))
            return true;
        SkillLineEntry const* skill = sSkillLineStore.LookupEntry(skillId);
        return skill && (skill->categoryId == SKILL_CATEGORY_PROFESSION || skill->categoryId == SKILL_CATEGORY_SECONDARY);
    };

    if (isProfessionSkill(tSpell->reqSkill))
        return true;

    // One spell: a profession skill spell, a spell of a profession skill line
    // (rank, recipe) or a spell that sets/raises a profession skill.
    auto spellIsProfession = [&isProfessionSkill](uint32 spellId) -> bool
    {
        if (!spellId)
            return false;

        if (sSpellMgr.IsProfessionSpell(spellId))
            return true;

        SkillLineAbilityMapBounds const bounds = sSpellMgr.GetSkillLineAbilityMapBoundsBySpellId(spellId);
        for (SkillLineAbilityMap::const_iterator itr = bounds.first; itr != bounds.second; ++itr)
            if (isProfessionSkill(itr->second->skillId))
                return true;

        SpellEntry const* info = sSpellMgr.GetSpellEntry(spellId);
        if (!info)
            return false;

        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if ((info->Effect[i] == SPELL_EFFECT_SKILL || info->Effect[i] == SPELL_EFFECT_SKILL_STEP) &&
                isProfessionSkill(uint32(info->EffectMiscValue[i])))
                return true;

        return false;
    };

#ifdef MANGOSBOT_ZERO
    uint32 const learned = tSpell->learnedSpell;
#else
    uint32 const learned = tSpell->learnedSpell.empty() ? 0 : tSpell->learnedSpell[0];
#endif
    if (!learned)
        return false;

    if (spellIsProfession(learned))
        return true;

    // DISABLE_PROFESSIONS_20261105: in this core TrainerSpell::learnedSpell is an
    // alias of TrainerSpell::spell (Creature.h), i.e. the trainer's teach spell
    // (Apprentice Cook 2551), not the spell it teaches (Cooking 2550). The teach
    // spell itself is LEARN_SPELL + SKILL_STEP and is no profession spell, so
    // every "Apprentice <profession>" passed. Check what it teaches as well.
    // Weapon masters teach weapon skills (Two-Handed Swords 15983 -> 202): no
    // profession skill, they stay trainable.
    if (SpellEntry const* teach = sSpellMgr.GetSpellEntry(learned))
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (teach->Effect[i] == SPELL_EFFECT_LEARN_SPELL && teach->EffectTriggerSpell[i] != learned &&
                spellIsProfession(teach->EffectTriggerSpell[i]))
                return true;
    }

    return false;
}


trainableSpellMap* TrainableSpellMapValue::Calculate()
{
    trainableSpellMap* spellMap = new trainableSpellMap;

    //           template, trainer
    std::unordered_map <uint32, std::vector<CreatureInfo const*>> trainerTemplateIds;

    //Select all trainer lists and their trainers.
    for (uint32 id = 0; id < sCreatureStorage.GetLegacyMaxEntry(); ++id) // TEMPLATE_RANGE_C1_20261025: legacy RNDBOT/shared range (not an organic limit)
    {
        CreatureInfo const* creatureInfo = sCreatureStorage.LookupEntry<CreatureInfo>(id);
        if (!creatureInfo)
            continue;

        if (!creatureInfo->TrainerType && !creatureInfo->TrainerClass)
            continue;

        if(creatureInfo->TrainerTemplateId)
            trainerTemplateIds[creatureInfo->TrainerTemplateId].push_back(creatureInfo);
        else
            trainerTemplateIds[id].push_back(creatureInfo);
    }

    for (auto& [templateOrEntryId, trainers] : trainerTemplateIds)
    {
        TrainerSpellData const* trainer_spells = sObjectMgr.GetNpcTrainerTemplateSpells(templateOrEntryId);
        if (!trainer_spells)
            trainer_spells = sObjectMgr.GetNpcTrainerSpells(templateOrEntryId);

        if (!trainer_spells)
            continue;

        CreatureInfo const* firstTrainer = trainers.front();

        TrainerType trainerType = (TrainerType)firstTrainer->TrainerType;

        uint32 spellRequirement;
        if (trainerType == TRAINER_TYPE_CLASS || trainerType == TRAINER_TYPE_PETS)
            spellRequirement = firstTrainer->TrainerClass;
        else if (trainerType == TRAINER_TYPE_MOUNTS)
            spellRequirement = firstTrainer->TrainerRace;

        for (auto& [id, trainerSpell] : trainer_spells->spellList)
        {
            const TrainerSpell* sameTrainerSpell = &trainerSpell;
            for (auto& [otherTrainerSpell, trainers] : (*spellMap)[trainerType][spellRequirement])
            {
                if (otherTrainerSpell->spell != trainerSpell.spell)
                    continue;

                if (otherTrainerSpell->spellCost != trainerSpell.spellCost)
                    continue;

                if (otherTrainerSpell->reqSkill != trainerSpell.reqSkill)
                    continue;

                if (otherTrainerSpell->reqSkillValue != trainerSpell.reqSkillValue)
                    continue;

                if (otherTrainerSpell->reqLevel != trainerSpell.reqLevel)
                    continue;

#ifndef MANGOSBOT_TWO
                if (otherTrainerSpell->learnedSpell != trainerSpell.learnedSpell)
#else
                if (otherTrainerSpell->learnedSpell[0] != trainerSpell.learnedSpell[0])
#endif
                    continue;

                if (otherTrainerSpell->conditionId != trainerSpell.conditionId)
                    continue;

                sameTrainerSpell = otherTrainerSpell;
                break;
            }

            if (trainerType == TRAINER_TYPE_TRADESKILLS)
            {
                if (trainerSpell.reqSkill)
                    spellRequirement = trainerSpell.reqSkill;
                else
                {
                    // exist, already checked at loading
#ifdef MANGOSBOT_ZERO
                    SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(trainerSpell.learnedSpell);
#else
                    SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(trainerSpell.learnedSpell[0]);
#endif

                    spellRequirement = spell->EffectMiscValue[1];
                }
            }

            for (auto& trainer : trainers)
                (*spellMap)[trainerType][spellRequirement][sameTrainerSpell].push_back(trainer->Entry);
        }
    }

    return spellMap;
}

// AI_VALUE_COST_20261106: see AiValueCost.h (2). The profession test of every
// tradeskill trainer spell (static spell data) is done once for the shared
// trainable spell map and then only looked up.
namespace
{
    using TradeskillFilter = value_cost::ProfessionFilter<TrainerSpell const*>;
    std::mutex tradeskillFilterMutex;
    std::atomic<TradeskillFilter const*> tradeskillFilter{ nullptr };

    TradeskillFilter const* GetTradeskillFilter(trainableSpellMap const* spellMap)
    {
        TradeskillFilter const* filter = tradeskillFilter.load(std::memory_order_acquire);
        if (filter && filter->source == spellMap)
            return filter;

        std::lock_guard<std::mutex> guard(tradeskillFilterMutex);
        filter = tradeskillFilter.load(std::memory_order_acquire);
        if (filter && filter->source == spellMap)
            return filter;

        static trainableSpellList const noLists;
        auto const it = spellMap->find(TRAINER_TYPE_TRADESKILLS);
        TradeskillFilter* built = new TradeskillFilter(value_cost::BuildProfessionFilter<TrainerSpell const*>(spellMap,
            it != spellMap->end() ? it->second : noLists,
            [](TrainerSpell const* tSpell) { return disable_professions::IsProfessionTrainerSpell(tSpell); }));
        // A replaced filter (only if the shared map were rebuilt) is kept: other
        // map threads may still read it.
        tradeskillFilter.store(built, std::memory_order_release);
        sLog.outString("AI_VALUE_COST_20261106: tradeskill profession filter built: %u lists (%u profession-only), %u spells (%u profession).",
            built->lists, uint32(built->allProfessionLists.size()), built->spells, uint32(built->professionSpells.size()));
        return built;
    }
}

// AI_VALUE_COST2_20261107: see AiValueCost2.h (1). Same lookups as
// Player::GetTrainerSpellState up to its level check; true only where that
// call cannot return GREEN.
namespace
{
    bool TrainerSpellAboveBotLevel(Player* bot, TrainerSpell const* tSpell)
    {
        if (!tSpell)
            return true; // core: RED
        value_cost2::TrainerLevelInput in;
        in.hasSpellId = tSpell->spell != 0;
        SpellEntry const* spell = in.hasSpellId ? sSpellMgr.GetSpellEntry(tSpell->spell) : nullptr;
        in.spellFound = spell != nullptr;
        SpellEntry const* trigger = spell ? sSpellMgr.GetSpellEntry(spell->EffectTriggerSpell[0]) : nullptr;
        in.triggerFound = trigger != nullptr;
        in.reqLevel = tSpell->reqLevel;
        in.triggerSpellLevel = trigger ? trigger->spellLevel : 0;
        in.botLevel = bot->GetLevel();
        PlayerbotPhase0::PureScope pure;
        return value_cost2::TrainerSpellBelowLevel(in);
    }
}

std::vector<TrainerSpell const*> TrainableSpellsValue::Calculate()
{
    std::vector<TrainerSpell const*> trainableSpells;

    int8 qualifierType = getQualifier().empty() ? -1 : stoi(getQualifier());

    trainableSpellMap* spellMap = GAI_VALUE(trainableSpellMap*, "trainable spell map");

    for (auto& [trainerType, spellReqList] : *spellMap)
    {
        if (trainerType >= 0 && trainerType != qualifierType)
            continue;

        // AI_VALUE_COST_20261106: the DISABLE_PROFESSIONS_20261104 filter below,
        // applied before GetTrainerSpellState instead of after it.
        TradeskillFilter const* professionFilter = (trainerType == TRAINER_TYPE_TRADESKILLS && disable_professions::Active(ai)) ?
            GetTradeskillFilter(spellMap) : nullptr;

        for (auto& [requirement, trainerSpellList] : spellReqList)
        {
            if (trainerType == TRAINER_TYPE_CLASS && requirement != bot->getClass())
                continue;
            if (trainerType == TRAINER_TYPE_MOUNTS && requirement != bot->getRace())
                continue;
            if (professionFilter && professionFilter->SkipList(requirement))
                continue;

            for (auto& [trainerSpell, trainers] : trainerSpellList)
            {
                if (professionFilter && professionFilter->SkipSpell(trainerSpell))
                    continue;

                // AI_VALUE_COST2_20261107: never GREEN above the bot's level.
                if (TrainerSpellAboveBotLevel(bot, trainerSpell))
                    continue;

                uint32 reqLevel = 0;

                reqLevel = trainerSpell->isProvidedReqLevel ? trainerSpell->reqLevel : std::max(reqLevel, trainerSpell->reqLevel);
                TrainerSpellState state = bot->GetTrainerSpellState(trainerSpell, reqLevel);
                if (state != TRAINER_SPELL_GREEN)
                    continue;

                //Skip initial profession training.
#ifdef MANGOSBOT_ZERO
                if (bot->GetLevel() < 10 && sSpellMgr.IsProfessionSpell(trainerSpell->learnedSpell) && sSpellMgr.GetSpellRank(trainerSpell->learnedSpell) == 1)
#else
                if (bot->GetLevel() < 10 && sSpellMgr.IsProfessionSpell(trainerSpell->learnedSpell[0]) && sSpellMgr.GetSpellRank(trainerSpell->learnedSpell[0]) == 1)
#endif
                    continue;

                // DISABLE_PROFESSIONS_20261104: profession spells are not trainable for this bot
                // (train cost, available trainers and trainer travel follow).
                // AI_VALUE_COST_20261106: done above by professionFilter (same test, cached).

                trainableSpells.push_back(trainerSpell);
            }
        }
    }   

    return trainableSpells;
}

std::string TrainableSpellsValue::Format()
{
    std::vector<std::string> vec;  
    for (auto t : value) {
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(t->spell);
        if (!spell)
            continue;
        vec.push_back(chat->formatSpell(spell));
    } 
    
    return sPlayerbotHelpMgr.makeList(vec, "[<part>]");
}

std::vector<int32> AvailableTrainersValue::Calculate()
{
    std::vector<TrainerSpell const*> trainableSpells = AI_VALUE2(std::vector<TrainerSpell const*>, "trainable spells", getQualifier());;
    std::vector<int32> retTrainers;

    int8 qualifierType = getQualifier().empty() ? -1 : stoi(getQualifier());

    trainableSpellMap* spellMap = GAI_VALUE(trainableSpellMap*, "trainable spell map");

    for (auto& [trainerType, spellReqList] : *spellMap)
    {
        if (trainerType >= 0 && trainerType != qualifierType)
            continue;

        for (auto& [requirement, trainerSpellList] : spellReqList)
        {
            if (trainerType == TRAINER_TYPE_CLASS && requirement != bot->getClass())
                continue;
            if (trainerType == TRAINER_TYPE_MOUNTS && requirement != bot->getRace())
                continue;

            for (auto& [trainerSpell, trainers] : trainerSpellList)
            {
                if (std::find(trainableSpells.begin(), trainableSpells.end(), trainerSpell) == trainableSpells.end())
                    continue;

                for (auto& trainer : trainers)
                {
                    if(std::find(retTrainers.begin(), retTrainers.end(), trainer) == retTrainers.end())
                        retTrainers.push_back(trainer);
                }
            }
        }
    }

    return retTrainers;
}

void ai::CountAffordableTrainerSpells(PlayerbotAI* ai, TrainerType type, uint32 moneyAfterReserves, uint32& affordableCount, uint32& cheapestCost)
{
    affordableCount = 0;
    cheapestCost = 0;
    if (!ai || !ai->GetAiObjectContext())
        return;

    AiObjectContext* context = ai->GetAiObjectContext();
    std::vector<TrainerSpell const*> spells = AI_VALUE2(std::vector<TrainerSpell const*>, "trainable spells", std::to_string(uint32(type)));
    for (TrainerSpell const* spell : spells)
    {
        if (!spell)
            continue;
        class_quest_trainer::NoteSpellCost(spell->spellCost, moneyAfterReserves, affordableCount, cheapestCost);
    }
}

bool NearbyClassTrainerValue::Calculate()
{
    if (ai->HasRealPlayerMaster())
        return false;

    uint32 const money = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::spells);
    std::list<ObjectGuid> npcs = AI_VALUE(std::list<ObjectGuid>, "possible rpg targets");
    for (ObjectGuid const& guid : npcs)
    {
        Unit* unit = ai->GetUnit(guid);
        if (!unit || unit->GetTypeId() != TYPEID_UNIT)
            continue;

        Creature* creature = static_cast<Creature*>(unit);
        if (!creature->IsTrainer() || !creature->IsAlive())
            continue;

        CreatureInfo const* info = creature->GetCreatureInfo();
        if (!info || info->TrainerType != TRAINER_TYPE_CLASS)
            continue;
        if (!creature->IsTrainerOf(bot, false))
            continue;

        float const discount = bot->GetReputationPriceDiscount(creature);
        auto affordable = [&](TrainerSpellData const* data)
        {
            if (!data)
                return false;
            for (auto const& entry : data->spellList)
            {
                TrainerSpell const& tSpell = entry.second;
                uint32 const reqLevel = tSpell.reqLevel;
                if (bot->GetTrainerSpellState(&tSpell, reqLevel) != TRAINER_SPELL_GREEN)
                    continue;
                uint32 const cost = uint32(floor(tSpell.spellCost * discount));
                if (cost <= money)
                    return true;
            }
            return false;
        };

        if (affordable(creature->GetTrainerSpells()) || affordable(creature->GetTrainerTemplateSpells()))
            return true;
    }

    return false;
}

uint32 TrainCostValue::Calculate()
{
    uint32 TotalCost = 0;

    for (auto& spells : AI_VALUE2(std::vector<TrainerSpell const*>, "trainable spells", getQualifier()))
        TotalCost += spells->spellCost;
   
    return TotalCost;
}

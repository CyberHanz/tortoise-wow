#pragma once
#include "playerbot/ServerFacade.h"

namespace ai
{
    // trainableSpellMap[TrainerType][required class/race/skill][TrainerSpell] = {trainer entry};
    typedef std::unordered_map<TrainerSpell const*, std::vector<int32>>  spellTrainerMap;
    typedef std::unordered_map<uint32, spellTrainerMap>          trainableSpellList;
    typedef std::unordered_map<TrainerType, trainableSpellList>         trainableSpellMap;

    class TrainableSpellMapValue : public SingleCalculatedValue<trainableSpellMap*>
    {
    public:
        TrainableSpellMapValue(PlayerbotAI* ai) : SingleCalculatedValue<trainableSpellMap*>(ai, "trainable spell map") {}

        virtual trainableSpellMap* Calculate() override;
        virtual ~TrainableSpellMapValue() override { delete value; }
    };

    class TrainableSpellsValue : public CalculatedValue<std::vector< TrainerSpell const*>>, public Qualified
    {
    public:
        TrainableSpellsValue(PlayerbotAI* ai, std::string name = "trainable spells", int checkInterval = 5) : CalculatedValue<std::vector<TrainerSpell const*>>(ai, name, checkInterval), Qualified(){}

        virtual std::vector<TrainerSpell const*> Calculate() override;

        virtual std::string Format() override;
    };

    class AvailableTrainersValue : public CalculatedValue<std::vector<int32>>, public Qualified
    {
    public:
        AvailableTrainersValue(PlayerbotAI* ai, std::string name = "available trainers", int checkInterval = 5) : CalculatedValue<std::vector<int32>>(ai, name, checkInterval), Qualified() {}

        virtual std::vector<int32> Calculate() override;
    };

    class TrainCostValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        TrainCostValue(PlayerbotAI* ai) : Uint32CalculatedValue(ai, "train cost", 60), Qualified() {}

        virtual uint32 Calculate() override;
    };

    // CLASS_QUEST_TRAINER_PLAN_20261121: green spells of this trainer type
    // whose listed cost is within moneyAfterReserves. cheapest is the
    // smallest of those costs, or 0 when the only affordable spell is free.
    void CountAffordableTrainerSpells(PlayerbotAI* ai, TrainerType type, uint32 moneyAfterReserves, uint32& affordableCount, uint32& cheapestCost);

    class NearbyClassTrainerValue : public BoolCalculatedValue
    {
    public:
        NearbyClassTrainerValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "nearby class trainer", 30) {}
        virtual bool Calculate() override;
    };
}


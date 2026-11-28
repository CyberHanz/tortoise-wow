#pragma once
#include "GenericActions.h"

namespace ai
{
    class EquipAction : public ChatCommandAction
    {
    public:
        EquipAction(PlayerbotAI* ai, std::string name = "equip") : ChatCommandAction(ai, name) {}
        virtual bool Execute(Event& event) override;
        void EquipItems(Player* requester, ItemIds ids);
        void EquipItemsToSlot(Player* requester, ItemIds ids, uint8 targetSlot);
        // GEAR_PROGRESS_W1_20261026 B2, generalized by GEAR_PIPELINE_W1_20261124:
        // confirm landing for every bot. restore suppresses the intermediate log
        // during a paired transition; targetSlot is the evaluated destination.
        static bool EquipItem(PlayerbotAI* ai, Player* requester, Item* item, bool silent = false, bool restore = false, uint8 targetSlot = NULL_SLOT);
        void EquipItemToSlot(Player* requester, Item* item, uint8 targetSlot);
        virtual bool isUsefulWhenStunned() override { return true; }

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "equip"; }
        virtual std::string GetHelpDescription()
        {
            return "This command makes the bot equip a specific item.\n"
                   "Usage: e [itemlink or itemname]\n"
                   "Example: e [Iron Sword] (equips the specified item if available)";
        }
        virtual std::vector<std::string> GetUsedActions() { return {}; }
        virtual std::vector<std::string> GetUsedValues() { return {}; }
#endif 

    private:
        void EquipItem(Player* requester, FindItemVisitor* visitor);
        void ListItems(Player* requester);
        static uint8 GetSmallestBagSlot(Player* bot);
    };

    class EquipUpgradesAction : public EquipAction
    {
    public:
        EquipUpgradesAction(PlayerbotAI* ai, std::string name = "equip upgrades") : EquipAction(ai, name) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "equip upgrades"; }
        virtual std::string GetHelpDescription()
        {
            return "This command makes the bot equip any available upgrades.\n"
                   "Usage: do equip upgrades\n"
                   "It automatically scans inventory for better gear and equips it.";
        }
        virtual std::vector<std::string> GetUsedActions() { return {}; }
        virtual std::vector<std::string> GetUsedValues() { return {}; }
#endif 
    };

    // FUTURE_GEAR_20261022: level-up packet. Clears cached item usage, then
    // the existing equip pass. A kept piece whose required level is now met
    // becomes EQUIP or BAD_EQUIP and is put on.
    class RefreshGearOnLevelAction : public EquipUpgradesAction
    {
    public:
        RefreshGearOnLevelAction(PlayerbotAI* ai) : EquipUpgradesAction(ai, "refresh gear on levelup") {}
        virtual bool Execute(Event& event) override;
    };
}

#pragma once
#include "playerbot/LootObjectStack.h"
#include "MovementActions.h"

namespace ai
{
    // LOOT_PENDING_LIFECYCLE_20261002: what one OpenLootAction::DoLoot() call did.
    enum class LootOpenResult : uint8
    {
        NotStarted,         // nothing sent or cast: keep "loot target" and the stack entry
        Drop,               // target can never be looted by this bot: remove it
        Pending,            // CMSG_LOOT sent or gather/chest cast started: wait for the loot response
        StartedNoResponse   // opening started on an object that sends no loot response: remove at start
    };

    class LootAction : public MovementAction
    {
    public:
        LootAction(PlayerbotAI* ai) : MovementAction(ai, "loot") {}
        virtual bool Execute(Event& event) override;
    };

    class OpenLootAction : public MovementAction
    {
    public:
        OpenLootAction(PlayerbotAI* ai) : MovementAction(ai, "open loot") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;

    private:
        LootOpenResult DoLoot(LootObject& lootObject, uint32& pendingSpellId);
        uint32 GetOpeningSpell(LootObject& lootObject);
        uint32 GetOpeningSpell(LootObject& lootObject, GameObject* go);
        bool CanOpenLock(LootObject& lootObject, const SpellEntry* pSpellInfo, GameObject* go);
        bool CanOpenLock(uint32 skillId, uint32 reqSkillValue);
    };

    class StoreLootAction : public Action
    {
    public:
        StoreLootAction(PlayerbotAI* ai) : Action(ai, "store loot") {}
        virtual bool Execute(Event& event) override;
        static bool IsLootAllowed(ItemQualifier& itemQualifier, PlayerbotAI *ai);

    private:
        bool StoreResponse(Event& event);
    };

    class ReleaseLootAction : public MovementAction
    {
    public:
        ReleaseLootAction(PlayerbotAI* ai) : MovementAction(ai, "release loot") {}
        virtual bool Execute(Event& event) override;
    };
}

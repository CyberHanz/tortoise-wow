#pragma once
#include "playerbot.h"
#include <map>

namespace ai
{
    class ItemQualifier;

    class LootObject
    {
    public:
        LootObject() : skillId(0), reqSkillValue(0), reqItem(0) {}
        LootObject(Player* bot, ObjectGuid guid);
        LootObject(const LootObject& other);

    public:
        bool IsEmpty() { return !guid; }
        bool IsLootPossible(Player* bot);
        void Refresh(Player* bot, ObjectGuid guid, bool debug = false);
        // Chest or goober the core already treats as a quest object and this
        // player may activate. No loot-template walk: the quest-object set and
        // ActivateToQuest are the existing checks.
        static bool IsQuestGatherTarget(Player* bot, GameObject* go);
        WorldObject* GetWorldObject(Player* bot);
        ObjectGuid guid;

        uint32 skillId;
        uint32 reqSkillValue;
        uint32 reqItem;
    };

    class LootTarget
    {
    public:
        LootTarget(ObjectGuid guid);
        LootTarget(LootTarget const& other);

    public:
        LootTarget& operator=(LootTarget const& other);
        bool operator< (const LootTarget& other) const;

    public:
        ObjectGuid guid;
        time_t asOfTime;
        // LOOT_PENDING_LIFECYCLE_20261002: open attempts made on this guid
        // while it has been in the stack. Lives and dies with the entry.
        uint8 attempts;
    };

    class LootTargetList : public std::set<LootTarget>
    {
    public:
        void shrink(time_t fromTime);
    };

    // LOOT_PENDING_LIFECYCLE_20261002
    // One "open loot" attempt the server answers asynchronously: CMSG_LOOT, or
    // a skinning/mining/herbalism/chest cast. The guid stays in the stack while
    // the attempt is pending; only a completed loot (StoreLootAction, which
    // calls Remove()) or an explicit drop takes it out.
    //
    // There is exactly one record, so at most one attempt is in flight: while
    // it is active the stack offers no loot at all and OpenLootAction starts
    // nothing new.
    struct PendingLoot
    {
        ObjectGuid guid;
        uint32 spellId = 0;        // 0 = CMSG_LOOT, otherwise the gather/open spell
        uint32 startMs = 0;        // WorldTimer::getMSTime() when the attempt started
        uint32 castEndMs = 0;      // when the cast was first seen finished (valid if castEnded)
        uint8 attempt = 0;         // which attempt on this guid this is (log only)
        bool castEnded = false;
        bool released = false;     // grace ran out without a loot response (logged once)
    };

    class LootObjectStack
    {
    public:
        LootObjectStack(Player* bot) : bot(bot) {}

    public:
        bool Add(ObjectGuid guid);
        void Remove(ObjectGuid guid);
        void Clear();
        bool CanLoot(float maxDistance);
        LootObject GetLoot(float maxDistance = 0);

    public:
        std::vector<LootObject> OrderByDistance(float maxDistance = 0);

    public:
        // LOOT_PENDING_LIFECYCLE_20261002
        // Start a pending attempt on guid. Only call while !IsPendingActive():
        // the single record is overwritten. Returns false when the guid's
        // stack entry has used up its attempts; the caller then drops it.
        //
        // The attempt counter sits on the stack entry, so it survives other
        // guids going pending in between. It does not survive the entry: after
        // Remove() or the 30 s expiry a re-added guid starts at zero again. A
        // guid that is not in the stack (direct "use" command) is not counted.
        bool SetPending(ObjectGuid guid, uint32 spellId);
        // True while the attempt is still running or inside the grace period
        // after it ended. OrderByDistance() returns nothing for that long.
        bool IsPendingActive();

        // Quest chests/goobers only (skillId stays SKILL_NONE). A guid that
        // could not be reached is refused by Add() until the exclusion ends.
        // Corpses and mining/herbalism nodes are never inserted here.
        bool IsQuestObjectExcluded(ObjectGuid guid);
        // One approach sample while the bot is still out of interact range.
        // Returns true when this sample excluded the guid and removed it.
        bool NoteQuestObjectApproach(ObjectGuid guid, float distance, bool inRange);

    private:
        bool IsCastingPendingSpell() const;

    private:
        struct QuestObjectApproach
        {
            time_t excludeUntil = 0;
            time_t started = 0;
            time_t windowStart = 0;
            float lastDistance = -1.f;
            uint8 failures = 0;
        };

        Player* bot;
        LootTargetList availableLoot;
        PendingLoot pending;
        std::map<ObjectGuid, QuestObjectApproach> questObjectApproaches;
    };

};

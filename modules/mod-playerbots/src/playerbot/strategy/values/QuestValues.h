#pragma once
#include "playerbot/strategy/Value.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/QuestItemChain.h" // QUEST_ITEM_CHAIN_M2_20261025
#include "playerbot/QuestLockKeyUse.h" // QUEST_LOCK_KEY_USE_20261107
#include "playerbot/QuestRitualSummon.h" // QUEST_RITUAL_SUMMON_20261121
#include "playerbot/QuestItemUse.h" // QUEST_ITEM_USE_20261122
#include <functional>
#include "playerbot/ClassQuestSpellChain.h" // CLASS_SPELL_GREY_PICKUP_20261121
#include "playerbot/QuestSourceItem.h" // QUEST_REQSOURCE_TRAVEL_FIX_20261107
#include "playerbot/QuestScriptItemSource.h" // QUEST_SCRIPT_ITEM_SOURCE_20261108

namespace ai
{          
    class GuidPosition;

    class QuestObjectMgr : ObjectMgr
    {
    public:
        QuestRelationsMap& GetCreatureQuestRelationsMap() { return m_CreatureQuestRelations; }
        QuestRelationsMap& GetCreatureQuestInvolvedRelationsMap() { return m_CreatureQuestInvolvedRelations; }
        QuestRelationsMap& GetGOQuestRelationsMap() { return m_GOQuestRelations; }
        QuestRelationsMap& GetGOQuestInvolvedRelationsMap() { return m_GOQuestInvolvedRelations; }
    };

    enum class QuestRewardOptionType : uint8
    {
        QUEST_REWARD_CONFIG_DRIVEN = 0x00,
        QUEST_REWARD_OPTION_AUTO = 0x01,
        QUEST_REWARD_OPTION_LIST = 0x02,
        QUEST_REWARD_OPTION_ASK = 0x03,
    };

    //EntryQuestRelationMap[entry][questId] = QuestRelationFlag
    typedef std::unordered_map<uint32, uint32> questRelationMap;
    typedef std::unordered_map<int32, questRelationMap> EntryQuestRelationMap;

    //questGuidpMap[questId][QuestRelationFlag][entry] = {GuidPosition}
    typedef std::unordered_map<int32, std::list<GuidPosition>> questEntryGuidps;
    typedef std::unordered_map<uint32, questEntryGuidps> questRelationGuidps;
    typedef std::unordered_map<uint32, questRelationGuidps> questGuidpMap;    

    //questGiverMap[questId] = {GuidPosition}
    typedef std::unordered_map<uint32, std::list<GuidPosition>> questGiverMap;
    
    
    //Returns the quest relation Flags for all entries and quests
    class EntryQuestRelationMapValue : public SingleCalculatedValue<EntryQuestRelationMap>
    {
    public:
        // TEMPLATE_RANGE_C1_20261025: fullTemplateRange = "entry quest relation full",
        // built from the drop/vendor lists that include templates above the legacy
        // RNDBOT range. The default (legacy) map is unchanged.
        EntryQuestRelationMapValue(PlayerbotAI* ai, bool fullTemplateRange = false)
            : SingleCalculatedValue(ai, fullTemplateRange ? "entry quest relation full" : "entry quest relation map"), fullTemplateRange(fullTemplateRange) {}

        virtual EntryQuestRelationMap Calculate() override;
    private:
        bool fullTemplateRange = false;
    };
        
    //Generic quest object finder
    class FindQuestObjectData
    {
    public:
        FindQuestObjectData() { GetObjectiveEntries(); }

        void GetObjectiveEntries();
        bool operator()(CreatureDataPair const& dataPair);
        bool operator()(GameObjectDataPair const& dataPair);
        questGuidpMap GetResult() const { return data; };
    private:
        std::unordered_map<int32, std::vector<std::pair<uint32, TravelDestinationPurpose>>> entryMap;
        std::unordered_map<uint32, std::vector<std::pair<uint32, TravelDestinationPurpose>>> itemMap;

        EntryQuestRelationMap relationMap;

        questGuidpMap data;
    };
   
    //All objects to start, do or finish a quest.
    class QuestGuidpMapValue : public SingleCalculatedValue<questGuidpMap>
    {
    public:
        QuestGuidpMapValue(PlayerbotAI* ai) : SingleCalculatedValue(ai, "quest guidp map") {}

        virtual questGuidpMap Calculate() override;
    };       
    
    //All questgivers and their quests that are useful for a specific level
    class QuestGiversValue : public SingleCalculatedValue<questGiverMap>, public Qualified
	{
	public:
        QuestGiversValue(PlayerbotAI* ai) : SingleCalculatedValue(ai, "quest givers"), Qualified() {}
        virtual questGiverMap Calculate() override;
    };
    
    //All questgivers that have a quest for the bot.
    class ActiveQuestGiversValue : public CalculatedValue<std::list<GuidPosition>>
    {
    public:
        ActiveQuestGiversValue(PlayerbotAI* ai) : CalculatedValue(ai, "active quest givers", 5) {}
        virtual std::list<GuidPosition> Calculate() override;
    };    
    
    //All quest takers that the bot has a quest for.
    class ActiveQuestTakersValue : public CalculatedValue<std::list<GuidPosition>>
    {
    public:
        ActiveQuestTakersValue(PlayerbotAI* ai) : CalculatedValue(ai, "active quest takers", 5) {}
        virtual std::list<GuidPosition> Calculate() override;
    };

    //All objectives that the bot still has to complete.
    class ActiveQuestObjectivesValue : public CalculatedValue<std::list<GuidPosition>>
    {
    public:
        ActiveQuestObjectivesValue(PlayerbotAI* ai) : CalculatedValue(ai, "active quest objectives", 5) {}
        virtual std::list<GuidPosition> Calculate() override;
    };

    //Check if a specific entry is a quest objective that the bot has to complete.
    class NeedForQuestValue : public BoolCalculatedValue, public Qualified
    {
    public:
        NeedForQuestValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "need for quest", 5), Qualified() {}
        virtual bool Calculate() override;
    };
    
    //Free quest log slots
    class FreeQuestLogSlotValue : public Uint8CalculatedValue
    {
    public:
        FreeQuestLogSlotValue(PlayerbotAI* ai) : Uint8CalculatedValue(ai, "free quest log slots", 2) {}
        virtual uint8 Calculate() override;
    };
    
    //Dialog status npc 
    class DialogStatusValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        DialogStatusValue(PlayerbotAI* ai, std::string name = "dialog status") : Uint32CalculatedValue(ai, name , 2), Qualified() {}
        static uint32 getDialogStatus(Player* bot, int32 questgiver, uint32 questId = 0);
        virtual uint32 Calculate() override  { return getDialogStatus(bot, stoi(getQualifier())); }
    };

    //Dialog status npc quest
    class DialogStatusQuestValue : public DialogStatusValue
    {
    public:
        DialogStatusQuestValue(PlayerbotAI* ai) : DialogStatusValue(ai, "dialog status quest") {}
        virtual uint32 Calculate() override { return getDialogStatus(bot, getMultiQualifierInt(getQualifier(), 0, " "), getMultiQualifierInt(getQualifier(), 1, " ")); }
    };

    //Can accept quest from npc
    class CanAcceptQuestValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanAcceptQuestValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can accept quest npc"), Qualified() {}
        virtual bool Calculate() override  { return AI_VALUE2(uint32, "dialog status", getQualifier()) == DIALOG_STATUS_AVAILABLE;};
    };

    // QUEST_SELECTION_FIX_20261018: can this bot take THIS quest from this
    // giver? Qualifier "<giver entry> <quest id>" (space separated, so it can
    // sit inside a comma separated "group or" list). The core decides
    // (Player::CanTakeQuest: status, race, class, level with MaxLevel 0 =
    // none, prerequisites, exclusive group, conditions), and the per-quest
    // dialog status separates available from low level (grey) quests, like
    // the per-NPC "can accept quest npc" / "... low level npc" did for the
    // whole NPC.
    class CanAcceptQuestIdValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanAcceptQuestIdValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can accept quest id", 2), Qualified() {}
        virtual bool Calculate() override;
    };

    class CanAcceptQuestLowLevelIdValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanAcceptQuestLowLevelIdValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can accept quest low level id", 2), Qualified() {}
        virtual bool Calculate() override;
    };

    //Can accept low level quest from npc
    class CanAcceptQuestLowLevelValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanAcceptQuestLowLevelValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can accept quest low level npc"), Qualified() {}

        virtual bool Calculate() override
        {
            uint32 dialogStatus = AI_VALUE2(uint32, "dialog status", getQualifier());
#ifndef MANGOSBOT_TWO
            return dialogStatus == DIALOG_STATUS_CHAT;
#else
            return dialogStatus == DIALOG_STATUS_LOW_LEVEL_AVAILABLE;
#endif   
        };
    };

    //Has good reward
    class NeedQuestRewardValue : public BoolCalculatedValue, public Qualified
    {
    public:
        NeedQuestRewardValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "need quest reward"), Qualified() {}
        virtual bool Calculate() override;
    };

    //Can hand in quest to npc
    class CanTurnInQuestValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanTurnInQuestValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can turn in quest npc"), Qualified() {}

        virtual bool Calculate() override
        {
            uint32 dialogStatus = AI_VALUE2(uint32, "dialog status", getQualifier());
#ifdef MANGOSBOT_ZERO  
            return dialogStatus == DIALOG_STATUS_REWARD2;
#else
            return dialogStatus == DIALOG_STATUS_REWARD2 || dialogStatus == DIALOG_STATUS_REWARD;
#endif  
        };
    };

    //Repeatable in quest to npc
    class CanRepeatQuestValue : public BoolCalculatedValue, public Qualified
    {
    public:
        CanRepeatQuestValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can repeat quest npc"), Qualified() {}

        virtual bool Calculate() override
        {
            return AI_VALUE2(uint32, "dialog status", getQualifier()) == DIALOG_STATUS_REWARD_REP;
        };
    };

    //Need objective
    class NeedQuestObjectiveValue : public BoolCalculatedValue, public Qualified
    {
    public:
        NeedQuestObjectiveValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "need quest objective"), Qualified() {}
        static bool CanGetItemSomewhere(const uint32 itemId, const uint32 reqCount, Player* bot);
        virtual bool Calculate() override;
    };

    //Can use item on
    class CanUseItemOn : public BoolCalculatedValue, public Qualified
    {
    public:
        CanUseItemOn(PlayerbotAI* ai) : BoolCalculatedValue(ai, "can use item on"), Qualified() {}
        virtual bool Calculate() override;
    };

    // quest reward
    class QuestRewardValue : public ManualSetValue<uint8>, public Qualified
    {
    public:
        QuestRewardValue(PlayerbotAI* ai) :
            ManualSetValue<uint8>(ai, static_cast<uint8>(QuestRewardOptionType::QUEST_REWARD_CONFIG_DRIVEN), "quest reward"),
            Qualified() {}
    };

    class HasNearbyQuestTakerValue : public BoolCalculatedValue
    {
    public:
        HasNearbyQuestTakerValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "has nearby quest taker", 30) {}

        virtual bool Calculate() override;
    };

    // CLASS_QUEST_TRAINER_PLAN_20261121: a class quest this bot can take from
    // a giver already in the RPG list, and one free log slot. No world scan.
    class NearbyClassQuestGiverValue : public BoolCalculatedValue
    {
    public:
        NearbyClassQuestGiverValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "nearby class quest giver", 30) {}
        virtual bool Calculate() override;
    };

    // True when this bot, not a party member, has a quest CanRewardQuest accepts.
    class HasQuestToTurnInValue : public BoolCalculatedValue
    {
    public:
        HasQuestToTurnInValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "has quest to turn in", 2) {}
        virtual bool Calculate() override;
    };

    // True when every quest-log slot is taken. Counts slots, not status-map rows.
    class QuestLogFullValue : public BoolCalculatedValue
    {
    public:
        QuestLogFullValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "quest log full", 2) {}
        virtual bool Calculate() override;
    };

    // Yards at which a carried quest item can be used on this entry.
    // 0 when no carried spell names it. Quest log only, no world scan.
    float QuestUseRange(Player* bot, int32 entry);

    // QUEST_ITEM_CHAIN_M2_20261025 (QuestItemChain.h): source item -> spell
    // (with RequiresSpellFocus) -> quest item, from item/spell/quest template
    // data. Built once on first use, read-only afterwards. nullptr = no chain.
    quest_item_chain::Link const* QuestItemChainFor(uint32 questId, uint8 objective);
    // Spell focus gameobject templates of one focus id (nullptr = none).
    std::vector<uint32> const* SpellFocusObjects(uint32 focusId);
    // Focus id of a spell focus gameobject template, 0 otherwise.
    uint32 SpellFocusOfObject(uint32 goEntry);
    // Organic TESTBOT: may this carried source item be used at this focus
    // gameobject now (an objective still needs the created item)? range = how
    // close to stand. No world scan: quest log and the chain map only.
    bool QuestChainItemUsableAt(Player* bot, uint32 itemId, uint32 goEntry, float* range = nullptr);

    // QUEST_LOCK_KEY_USE_20261107 (QuestLockKeyUse.h): objectives done by
    // casting a carried key item's use spell on a gameobject whose
    // LOCK_KEY_ITEM lock takes that item (ReqSpellCast + ReqCreatureOrGOId < 0).
    // Built once from quest/item/spell/gameobject/lock data. nullptr = none.
    quest_lock_key::Link const* QuestLockKeyFor(uint32 questId, uint8 objective);
    // Any bot: may this carried key item (0 = any linked item) be used
    // on this gameobject entry now (an open objective needs it)? range = spell
    // reach, keySpell = the item's use spell that opens the lock. Quest log and
    // the link map only, no world scan.
    bool QuestLockKeyUsableAt(Player* bot, uint32 itemId, uint32 goEntry, float* range = nullptr, uint32* keySpell = nullptr);
    // QUEST_GO_LOOT_CONFLICT_FIX_20261107: does an active, incomplete objective of this
    // bot still need a key item spell cast on this gameobject entry? Carried
    // item not required. Link map and quest log only, no world scan.
    bool QuestLockKeyObjectiveOpen(Player* bot, uint32 goEntry);

    // QUEST_RITUAL_SUMMON_20261121: focus gameobjects of one ritual objective
    // (the spell's script targets, or every template of that focus id when the
    // spell names none). nullptr = this objective does not summon that way.
    // Built once with the relation map. No world scan.
    std::vector<uint32> const* QuestRitualObjects(uint32 questId, uint8 objective);
    // Signed gameobject entries (negative) whose spawns must be measured
    // against the event summon point. Empty until the registry is built.
    std::vector<int32> const& QuestRitualCandidateEntries();
    // One already-loaded spawn of a candidate entry. Call Choose after the notes.
    void QuestRitualBeginResolve();
    void QuestRitualNoteSpawn(int32 signedEntry, uint32 mapId, float x, float y, float z);
    void QuestRitualChooseCircles();
    // False only when this quest uses the entry as a ritual circle and this
    // spawn is not the one closest to the event summon point.
    bool QuestRitualTravelPointAllowed(uint32 questId, int32 entry, uint32 mapId, float x, float y, float z);
    // Carried ritual item at this circle. checkPosition false = the entry is
    // the chosen circle (quest-log range). checkPosition true = this instance.
    // range is the self-cast distance inside the core focus search. No world scan.
    bool QuestRitualUsableAt(Player* bot, uint32 itemId, uint32 goEntry, uint32 mapId, float x, float y, float z, bool checkPosition, float* range = nullptr);

    // QUEST_ITEM_USE_20261122 (QuestItemUse.h): quest objectives whose carried
    // item's on-use spell names the objective (or, when the objective has no
    // spawn, another entry) in spell_script_target. Built once from quest /
    // item / spell data; ritual and lock-key objectives stay with their own
    // registries. No world scan.
    // Indirect targets of one objective (signed entries) for the relation map.
    std::vector<int32> const* QuestScriptUseTargets(uint32 questId, uint8 objective);
    // Startup, after the spawn map is loaded: an indirect target counts only
    // when the objective entry has no spawn and the target has one.
    void QuestScriptUseResolve(std::function<bool(int32)> const& hasSpawns);
    // True when (quest, entry) exists only because of an indirect link that
    // the resolve step did not keep: no travel destination for it.
    bool QuestScriptUseEntryInactive(uint32 questId, int32 entry);
    // Carried item (0 = any linked item) may be used at this signed entry now:
    // open objective, item in the bag, not cooling down. range = stand
    // distance, type = spell_script_target type of the matching row.
    bool QuestScriptUseUsableAt(Player* bot, uint32 itemId, int32 signedEntry, float* range = nullptr, uint8* type = nullptr);
    // Some usable link at this creature entry wants a corpse (type DEAD).
    bool QuestScriptUseWantsCorpse(Player* bot, int32 signedEntry);

    // Quest start items and script-use items the bot still needs: never sold,
    // destroyed or disenchanted (called from ItemUsageValue::IsQuestItemReserved).
    bool QuestUseItemReserved(Player* bot, uint32 itemId);
    // A takeable quest start item in the bags that is not cooling down.
    bool HasUsableQuestStartItem(Player* bot);

    // Failure memory per bot, (quest, objective, item). objective
    // quest_item_use::kStartObjective = a quest start item.
    bool QuestItemUseCoolingDown(Player* bot, uint32 questId, uint8 objective, uint32 itemId);
    quest_item_use::Outcome QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,
        bool castOk, char const* context);
    // QUEST_ITEM_CAST_STOP_20261122: classified attempt. Waiting reasons
    // (cooldown, moving, in_progress, not_ready, summon_alive) never strike;
    // unfinished casts strike once per quest_item_use::kInterruptsPerStrike.
    // cooldownSeconds = QuestItemCooldownSeconds(item). extra goes into the
    // diagnostics line (for example "spell_result=12").
    quest_item_use::Outcome QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,
        quest_item_use::UseReason reason, uint32 cooldownSeconds, char const* context, char const* extra = nullptr);
    // Reason for a failed UseItemInternal call (UseAction::LastItemUseOutcome).
    quest_item_use::UseReason QuestItemUseReasonFor(bool itemCooldown, int32 castResult);
    // Longest on-use cooldown of the item's spells in seconds (item_template
    // override, else the spell's own), 0 = none. Template data only.
    uint32 QuestItemCooldownSeconds(uint32 itemId);
    // The open kill objective of this quest slot when the trip's use point is
    // another target (a gameobject or another creature) and such a creature
    // is alive, not friendly and not tapped by others within range: the item
    // made it, killing it comes before another cast. nullptr otherwise.
    Unit* QuestItemUseKillFirst(Player* bot, uint32 questId, uint8 objective, int32 destEntry, float range);
    // QUEST_ITEM_KILL_HANDOFF_20261122: read live quest counters, not cached
    // destination availability. All calls run on the bot's owning map.
    bool QuestItemUseObjectiveOpen(Player* bot, uint32 questId, uint8 objective);
    bool QuestItemUseIsIndirect(uint32 questId, uint8 objective, uint32 itemId = 0);
    bool QuestItemUseKnownTarget(uint32 itemId, int32 entry);
    int32 ActiveQuestKillEntry(PlayerbotAI* ai);
    // A quest-item cast this bot started; MoveTo2 leaves it running.
    void QuestItemCastStarted(Player* bot, uint32 spellId);
    // The bot's current generic cast is such a quest-item cast (or any cast
    // from a quest item in the bags).
    bool QuestItemCastRunning(Player* bot);
    void QuestItemUseForget(Player* bot, uint32 questId, uint8 objective, uint32 itemId);
    // One "[QuestItemUse]" line in the bot diagnostics log.
    void QuestItemUseNote(Player* bot, char const* event, uint32 questId, uint8 objective, uint32 itemId, char const* detail);
    // Objective counter now (item count or creature/GO count), 0 if not in the log.
    uint32 QuestObjectiveHave(Player* bot, uint32 questId, uint8 objective);
    // A bot in a group that follows a bot leader (not the leader, not a real
    // player's bot). Same inputs as the travel deadlock leash.
    bool QuestItemUseGroupFollower(PlayerbotAI* ai);

    // QUESTITEM_TAKER_20261122 (QuestTakerWorkFocus.h, part A): quest takers
    // (creature quest enders) that a quest-class item's on-use spell names in
    // spell_script_target (type CREATURE or DEAD). Built once from item, spell,
    // relation and spawn data; read-only afterwards. No quest, item, spell or
    // creature id.
    struct TakerActivationLink
    {
        uint32 itemId = 0;
        uint32 spellId = 0;
        uint8 type = quest_item_use::kTargetCreature; // spell_script_target.type
        float range = 0.f;                            // stand distance for the cast
    };
    // Links whose script target is this creature entry (nullptr = none).
    std::vector<TakerActivationLink> const* QuestTakerActivationLinks(uint32 creatureEntry);
    // Every taker of the quest is a creature that only spawns dead and that a
    // DEAD link names (the item use is the only way to hand the quest in).
    bool QuestTakerActivationRequired(uint32 questId);
    // The bot carries an item of such a link for this quest's takers.
    bool QuestTakerActivationCarried(Player* bot, uint32 questId);

    // QUEST_REQSOURCE_TRAVEL_FIX_20261107 (QuestSourceItem.h): the ReqSourceId
    // item this objective needs (its use spell is the objective's ReqSpellCast),
    // 0 = none; count = ReqSourceCount. Quest and item templates only.
    uint32 QuestSourceItemFor(Quest const* quest, uint8 objective, uint32* count = nullptr);
    // The one per-bot rule on top of it (normal selection and focus quest path):
    // drop sources (per-bot list, legacy/full) of that item, except the
    // objective target, but only while the bag holds fewer than ReqSourceCount.
    // Empty when the objective has no such item or the bot has enough.
    std::vector<int32> QuestSourceDropEntries(Player* bot, Quest const* quest, uint8 objective);
    // True when entry is such a drop source and the bot no longer needs the
    // item (IsActive then drops the destination).
    bool QuestSourceDropSatisfied(Player* bot, Quest const* quest, uint8 objective, int32 entry);
    // LOOT_SOURCE_DIAG_20261108 (diagnostics only): the first incomplete quest
    // in the bot's log for which creature entry is a drop source of a ReqSource
    // item the bot still misses (QuestSourceDropEntries). False when none.
    bool QuestSourceDropFor(Player* bot, int32 entry, uint32* questId = nullptr, uint32* itemId = nullptr);
    // QUEST_SCRIPT_ITEM_SOURCE_20261108: the configured script item source of
    // this npc whose item the bot still needs for an open quest, or nullptr.
    quest_script_item::Source const* NeededScriptItemSource(Player* bot, uint32 npcEntry);
}

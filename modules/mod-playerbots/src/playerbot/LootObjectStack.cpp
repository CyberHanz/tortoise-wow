#include "LootObjectStack.h"
#include "playerbot.h"
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/QuestGatherDiag.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/SharedValueContext.h"
#include "playerbot/strategy/values/LootValues.h" // QUEST_LOOT_VISIBLE_20261024
#include "Timer.h" // LOOT_PENDING_LIFECYCLE_20261002: WorldTimer::getMSTime
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "playerbot/strategy/values/QuestValues.h" // QUEST_GO_LOOT_CONFLICT_FIX_20261107
#include "playerbot/LootSourceDiag.h" // LOOT_SOURCE_DIAG_20261108
#include "GoLootLockDiag.h"
#include "playerbot/RandomPlayerbotMgr.h" // LOOT_SOURCE_DIAG_20261108: rnd flag in the log line

#include <atomic>
#include <cstdio> // LOOT_SOURCE_DIAG_20261108: snprintf

using namespace ai;

namespace
{
    constexpr uint32 QUEST_GATHER_LOG_INTERVAL_MS = 60000;

    std::atomic<uint32> gQuestGatherChecked{ 0 };
    std::atomic<uint32> gQuestGatherActive{ 0 };
    std::atomic<uint32> gQuestGatherScanned{ 0 };
    std::atomic<uint32> gQuestGatherFound{ 0 };
    std::atomic<uint32> gQuestGatherAdded{ 0 };
    std::atomic<uint32> gQuestGatherCollected{ 0 };
    std::atomic<uint32> gQuestGatherMoveFailed{ 0 };
    std::atomic<uint32> gQuestGatherRejected[QuestGatherDiag::ReasonCount];
    std::atomic<uint32> gQuestGatherLastLogMs{ 0 };
}

// LOOT_SOURCE_DIAG_20261108: log-only lootdiagnostiek for corpses that drop a
// ReqSourceId item the bot still misses. Nothing here changes a return value,
// a loot list or a target. thread_local: a bot is updated on its map's
// thread, so no lock; a bot that changes thread at worst logs a line twice.
namespace
{
    thread_local ai::loot_source_diag::Throttle tLootSourceDiag;

    // Gate (cached per bot/corpse for GATE_TTL_MS) plus throttle. True when
    // this line may be written; fills the quest and item it is about.
    bool LootSourceDiagBegin(Player* bot, Creature* creature, ai::loot_source_diag::Stage stage, char const* result,
        uint32& questId, uint32& itemId)
    {
        using namespace ai::loot_source_diag;
        if (!bot || !creature)
            return false;

        uint32 const now = WorldTimer::getMSTime();
        Entry& entry = tLootSourceDiag.Get(Key(bot->GetGUIDLow(), creature->GetGUIDLow()), now);
        if (!Throttle::GateFresh(entry, now))
        {
            uint32 q = 0, i = 0;
            bool const source = ai::QuestSourceDropFor(bot, int32(creature->GetEntry()), &q, &i);
            Throttle::SetGate(entry, source, q, i, now);
        }
        if (!entry.source)
            return false;
        if (!Throttle::ShouldLog(entry, stage, OutcomeHash(result), now))
            return false;
        questId = entry.questId;
        itemId = entry.itemId;
        return true;
    }

    // Times the source item is in the corpse's loot: normal list and quest list.
    void LootSourceDiagCount(Creature* creature, uint32 itemId, uint32& inItems, uint32& inQuestItems)
    {
        inItems = inQuestItems = 0;
        if (!creature || !creature->m_loot)
            return;
        for (LootItem const& item : creature->m_loot->items)
            if (item.itemid == itemId)
                ++inItems;
        for (LootItem const& item : creature->m_loot->m_questItems)
            if (item.itemid == itemId)
                ++inQuestItems;
    }

    void LootSourceDiagWrite(Player* bot, Creature* creature, ai::loot_source_diag::Stage stage, char const* result,
        uint32 questId, uint32 itemId, char const* extra)
    {
        bool const lootable = creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE);
        bool const corpse = sServerFacade.GetDeathState(creature) == CORPSE;
        bool const tapped = creature->IsTappedBy(bot);
        int const canLoot = creature->m_loot ? (creature->m_loot->CanLoot(bot) ? 1 : 0) : -1;
        int const questLoot = creature->m_loot ? (LootAccess(creature->m_loot).HasQuestLootFor(bot) ? 1 : 0) : -1;
        uint32 inItems = 0, inQuestItems = 0;
        LootSourceDiagCount(creature, itemId, inItems, inQuestItems);

        Log::Instance().out(LOG_BOT_DIAG,
            "[LootSourceDiag] stage=%s result=%s bot=%s guid=%u rnd=%u quest=%u item=%u have=%u "
            "creature=%u corpse_guid=%u corpse=%u lootable=%u tapped=%u canloot=%d questloot=%d "
            "loot_items=%u loot_questitems=%u dist=%.1f dist2d=%.1f maxloot=%.1f moving=%u motion=%u %s",
            ai::loot_source_diag::StageName(stage), result, bot->GetName(), bot->GetGUIDLow(),
            uint32(sRandomPlayerbotMgr.IsRandomBot(bot)), questId, itemId, bot->GetItemCount(itemId, false),
            creature->GetEntry(), creature->GetGUIDLow(), uint32(corpse), uint32(lootable), uint32(tapped),
            canLoot, questLoot, inItems, inQuestItems,
            bot->GetDistance(creature), sServerFacade.GetDistance2d(bot, creature), bot->GetMaxLootDistance(creature),
            uint32(sServerFacade.isMoving(bot)), uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()),
            extra ? extra : "");
    }

    Creature* LootSourceDiagCreature(Player* bot, ObjectGuid const& guid)
    {
        if (!bot || !guid.IsCreature())
            return nullptr;
        PlayerbotAI* ai = GetBotAI(bot);
        return ai ? ai->GetCreature(guid) : nullptr;
    }

    void LootSourceDiagLog(Player* bot, ObjectGuid const& guid, ai::loot_source_diag::Stage stage, char const* result,
        char const* extra)
    {
        Creature* creature = LootSourceDiagCreature(bot, guid);
        uint32 questId = 0, itemId = 0;
        if (LootSourceDiagBegin(bot, creature, stage, result, questId, itemId))
            LootSourceDiagWrite(bot, creature, stage, result, questId, itemId, extra);
    }
}

void ai::loot_source_diag::LogRefresh(Player* bot, Creature* creature, char const* result)
{
    uint32 questId = 0, itemId = 0;
    if (LootSourceDiagBegin(bot, creature, StageRefresh, result, questId, itemId))
        LootSourceDiagWrite(bot, creature, StageRefresh, result, questId, itemId, nullptr);
}

void ai::loot_source_diag::LogAddLoot(Player* bot, ObjectGuid const& guid, char const* result)
{
    LootSourceDiagLog(bot, guid, StageAddLoot, result, nullptr);
}

void ai::loot_source_diag::LogSelect(Player* bot, ObjectGuid const& guid, char const* result)
{
    LootSourceDiagLog(bot, guid, StageSelect, result, nullptr);
}

void ai::loot_source_diag::LogOpen(Player* bot, ObjectGuid const& guid, char const* result)
{
    LootSourceDiagLog(bot, guid, StageOpen, result, nullptr);
}

void ai::loot_source_diag::LogResponse(Player* bot, ObjectGuid const& guid, char const* result, std::uint32_t gold,
    std::uint32_t items, int sourceSlot)
{
    char extra[96];
    snprintf(extra, sizeof(extra), "resp_gold=%u resp_items=%u source_slot=%d", gold, items, sourceSlot);
    LootSourceDiagLog(bot, guid, StageResponse, result, extra);
}

std::uint32_t ai::loot_source_diag::SourceItemOf(Player* bot, ObjectGuid const& guid)
{
    Creature* creature = LootSourceDiagCreature(bot, guid);
    if (!creature)
        return 0;
    uint32 const now = WorldTimer::getMSTime();
    Entry& entry = tLootSourceDiag.Get(Key(bot->GetGUIDLow(), creature->GetGUIDLow()), now);
    if (!Throttle::GateFresh(entry, now))
    {
        uint32 q = 0, i = 0;
        bool const source = ai::QuestSourceDropFor(bot, int32(creature->GetEntry()), &q, &i);
        Throttle::SetGate(entry, source, q, i, now);
    }
    return entry.source ? entry.itemId : 0;
}

void QuestGatherDiag::CountChecked()
{
    gQuestGatherChecked.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountActive()
{
    gQuestGatherActive.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountScanned()
{
    gQuestGatherScanned.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountFound()
{
    gQuestGatherFound.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountAdded()
{
    gQuestGatherAdded.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountReject(Reason reason)
{
    if (reason < ReasonCount)
        gQuestGatherRejected[reason].fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountMoveFailed()
{
    gQuestGatherMoveFailed.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::CountCollected()
{
    gQuestGatherCollected.fetch_add(1, std::memory_order_relaxed);
}

void QuestGatherDiag::Flush()
{
    uint32 const now = WorldTimer::getMSTime();
    uint32 seen = gQuestGatherLastLogMs.load(std::memory_order_relaxed);
    if (seen == 0)
    {
        uint32 zero = 0;
        gQuestGatherLastLogMs.compare_exchange_strong(zero, now, std::memory_order_relaxed);
        return;
    }

    if (WorldTimer::getMSTimeDiff(seen, now) < QUEST_GATHER_LOG_INTERVAL_MS)
        return;

    if (!gQuestGatherLastLogMs.compare_exchange_strong(seen, now, std::memory_order_relaxed))
        return;

    uint32 const checked = gQuestGatherChecked.exchange(0, std::memory_order_relaxed);
    uint32 const active = gQuestGatherActive.exchange(0, std::memory_order_relaxed);
    uint32 const scanned = gQuestGatherScanned.exchange(0, std::memory_order_relaxed);
    uint32 const found = gQuestGatherFound.exchange(0, std::memory_order_relaxed);
    uint32 const added = gQuestGatherAdded.exchange(0, std::memory_order_relaxed);
    uint32 const collected = gQuestGatherCollected.exchange(0, std::memory_order_relaxed);
    uint32 const moveFailed = gQuestGatherMoveFailed.exchange(0, std::memory_order_relaxed);

    uint32 rejected = 0;
    uint32 byReason[ReasonCount];
    for (uint8 i = 0; i < ReasonCount; ++i)
    {
        byReason[i] = gQuestGatherRejected[i].exchange(0, std::memory_order_relaxed);
        rejected += byReason[i];
    }

    // outString reaches the server log. outInfo only reaches stdout and the
    // nostalrius file, which is why a minute of real counts can look absent.
    sLog.outString("[QUEST GATHER] 60s checked=%u active=%u scanned=%u found=%u added=%u collected=%u moveFailed=%u reject=%u"
        " noObject=%u empty=%u impossible=%u height=%u range=%u hostile=%u bags=%u"
        " masterLoot=%u excluded=%u duplicate=%u cantUse=%u",
        checked, active, scanned, found, added, collected, moveFailed, rejected,
        byReason[NoObject],
        byReason[Empty],
        byReason[Impossible],
        byReason[Height],
        byReason[Range],
        byReason[Hostile],
        byReason[Bags],
        byReason[MasterLoot],
        byReason[Excluded],
        byReason[Duplicate],
        byReason[CantUse]);
}

#define MAX_LOOT_OBJECT_COUNT 10

// LOOT_PENDING_LIFECYCLE_20261002
namespace
{
    // Attempts on one stack entry before the stack gives up on it. Counted
    // per guid on the entry itself; a guid that is removed or expires and is
    // added again later gets a fresh count.
    constexpr uint8 LOOT_PENDING_MAX_ATTEMPTS = 3;

    // Added to AiPlayerbot.LootDelayDelay: how long after the cast ended (or
    // after CMSG_LOOT was sent) the guid stays hidden so SMSG_LOOT_RESPONSE /
    // StoreLootAction can land first.
    constexpr uint32 LOOT_PENDING_GRACE_MARGIN_MS = 500;

    // Upper bound for one attempt, whatever the spell slot says.
    constexpr uint32 LOOT_PENDING_HARD_CAP_MS = 20000;

    // LOOT_TIMEOUT_20261019: seconds a stack entry lives after its Add() (or
    // its last SetPending() re-insert) before OrderByDistance() expires it.
    // Was 30. Background bots get an AI step only every ~24 s (median), so a
    // multi-step loot (move, open, store) could not finish inside 30 s. An
    // unlooted normal corpse lasts Corpse.Decay.NORMAL = 300 s, and a corpse
    // that vanishes earlier is skipped by IsLootPossible() anyway.
    constexpr time_t LOOT_TARGET_TIMEOUT_SECONDS = 120;

    // Quest objects only. Three windows without closing 2 yards, or 24 s from
    // the first sample, then the guid is left out of Add() for a minute.
    // Corpses keep LOOT_TARGET_TIMEOUT_SECONDS.
    constexpr uint8 QUEST_OBJECT_MAX_FAILURES = 3;
    constexpr time_t QUEST_OBJECT_WINDOW_SECONDS = 8;
    constexpr time_t QUEST_OBJECT_HARD_CAP_SECONDS = 24;
    constexpr time_t QUEST_OBJECT_EXCLUDE_SECONDS = 60;
    constexpr float QUEST_OBJECT_MIN_PROGRESS = 2.f;
}

LootTarget::LootTarget(ObjectGuid guid) : guid(guid), asOfTime(time(0)), attempts(0)
{
}

LootTarget::LootTarget(LootTarget const& other)
{
    guid = other.guid;
    asOfTime = other.asOfTime;
    attempts = other.attempts;
}

LootTarget& LootTarget::operator=(LootTarget const& other)
{
    if((void*)this == (void*)&other)
        return *this;

    guid = other.guid;
    asOfTime = other.asOfTime;
    attempts = other.attempts;

    return *this;
}

bool LootTarget::operator< (const LootTarget& other) const
{
    return guid < other.guid;
}

void LootTargetList::shrink(time_t fromTime)
{
    for (std::set<LootTarget>::iterator i = begin(); i != end(); )
    {
        if (i->asOfTime <= fromTime)
            erase(i++);
		else
			++i;
    }
}

LootObject::LootObject(Player* bot, ObjectGuid guid)
	: guid(), skillId(SKILL_NONE), reqSkillValue(0), reqItem(0)
{
    Refresh(bot, guid);
}

void LootObject::Refresh(Player* bot, ObjectGuid guid, bool debug)
{
    skillId = SKILL_NONE;
    reqSkillValue = 0;
    reqItem = 0;
    this->guid = ObjectGuid();

    PlayerbotAI* ai = GetBotAI(bot);
    Creature* creature = ai->GetCreature(guid);
    if (creature && sServerFacade.GetDeathState(creature) == CORPSE)
    {
        if (creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE))
        {
            // The lootable flag is set group-wide on a tapped corpse, so it alone does not mean
            // this bot may loot it. Require tap rights, otherwise the bot walks to and kneels on
            // corpses whose loot belongs to someone else (e.g. the master's round-robin kill).
            if (creature->IsTappedBy(bot))
            {
                if (debug)
                    ai->TellDebug(ai->GetMaster(), "Creature flag lootable.", "debug loot");

                this->guid = guid;
            }
            else
            {
                if (debug)
                    ai->TellDebug(ai->GetMaster(), "Creature lootable but not tapped by bot.", "debug loot");
            }
        }

        // LOOT_SOURCE_DIAG_20261108: log only (no-op unless this corpse drops a
        // ReqSource item the bot still misses).
        loot_source_diag::LogRefresh(bot, creature,
            !this->guid.IsEmpty() ? "accepted" :
            creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE) ? "rejected_not_tapped" : "rejected_not_lootable");

        // Loot the normal loot first, skin afterwards. A corpse that is both
        // lootable and skinnable used to have skillId overwritten to SKINNING
        // below, so IsLootPossible rejected the whole corpse for "not enough
        // skill" and the bot never took the normal loot it was tapped for
        // (Prairie Wolf etc.). If we are tapped for normal loot, take it now
        // with skillId left at SKILL_NONE; the corpse keeps its SKINNABLE flag
        // and, once the loot is gone (LOOTABLE clears), a later Refresh falls
        // through to the skinning branch below - so a skinner loots, then skins.
        //
        // The corpse being flagged lootable at all -- for anyone, not just this
        // bot's own claim above -- must block skinning too. Before this, the
        // guard only tested this->guid (this bot's successful claim), so a bot
        // rejected above with IsTappedBy=false fell straight through to the
        // skinning check below with no ownership gate of its own, and could
        // start "skinning" a corpse whose normal loot still belonged to someone
        // else. Gate on the flag's live state instead: rightful looter first,
        // and skinning may only qualify once UNIT_DYNFLAG_LOOTABLE is actually
        // gone (taken by the rightful looter, or never set to begin with).
        if (!this->guid.IsEmpty() || creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE))
        {
            skillId = SKILL_NONE;
            return;
        }

        if (creature->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SKINNABLE))
        {
            skillId = creature->GetCreatureInfo()->GetRequiredLootSkill();
            uint32 targetLevel = creature->GetLevel();
            reqSkillValue = targetLevel < 10 ? 1 : targetLevel < 20 ? (targetLevel - 10) * 10 : targetLevel * 5;
            if (ai->HasSkill((SkillType)skillId) && bot->GetSkillValue(skillId) >= reqSkillValue)
            {
                if (debug)
                    ai->TellDebug(ai->GetMaster(), "Creature flag skinnable and has skill.", "debug loot");
                this->guid = guid;
            }

            if (debug)
                ai->TellDebug(ai->GetMaster(), "Creature flag skinnable not enough skill.", "debug loot");
            return;
        }

        if (debug)
            ai->TellDebug(ai->GetMaster(), "Creature without loot or skin flag.", "debug loot");

        return;
    }

    GameObject* go = ai->GetGameObject(guid);
    if (go && sServerFacade.isSpawned(go) && !go->IsInUse())
    {
        // QUEST_GO_LOOT_CONFLICT_FIX_20261107: an open objective needs the key item's
        // spell cast on this object (QuestLockKeyUse link: ReqSpellCast, item
        // spell opens the GO lock, LOCK_KEY_ITEM takes the item). A plain
        // loot/use of the object gives no credit for it, so it is no loot
        // object; the quest item use takes it. Other objects are unchanged.
        if (QuestLockKeyObjectiveOpen(bot, go->GetEntry()))
        {
            if (debug)
                ai->TellDebug(ai->GetMaster(), "Go needs a quest item spell, left to the quest item use.", "debug loot");
            return;
        }

        bool isQuestItemOnly = false;

#ifdef MANGOSBOT_TWO
        for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; i++)
        {
            int itemId = go->GetGOInfo()->questItems[i];

            if (ItemUsageValue::IsNeededForQuest(bot, itemId))
            {
                if (debug)
                    ai->TellDebug(ai->GetMaster(), "GO has item needed for quest.", "debug loot");
                this->guid = guid;
                return;
            }
            isQuestItemOnly |= itemId > 0;
        }
#else
        /*if (!guid.IsEmpty())
        {
            for (auto& entry : GAI_VALUE2(std::list<int32>, "item drop list", -1*uint(go->GetEntry())))
            {
                if (IsNeededForQuest(bot, entry))
                {
                    this->guid = guid;
                    return;
                }
                isQuestItemOnly |= entry > 0;
            }
        }*/
#endif

        if (isQuestItemOnly)
        {
            if (debug)
                ai->TellDebug(ai->GetMaster(), "Go has only quests items we don't need.", "debug loot");
            return;
        }

        uint32 goId = go->GetGOInfo()->id;
        std::set<uint32>& skipGoLootList = ai->GetAiObjectContext()->GetValue<std::set<uint32>&>("skip go loot list")->Get();
        if (skipGoLootList.find(goId) != skipGoLootList.end())
        {
            if (debug)
                ai->TellDebug(ai->GetMaster(), "Go in skip go loot list.", "debug loot");
            return;
        }

        uint32 lockId = go->GetGOInfo()->GetLockId();
        LockEntry const* lockInfo = sLockStore.LookupEntry(lockId);
        if (!lockInfo)
        {
            if (debug)
                ai->TellDebug(ai->GetMaster(), "Go has no lockid.", "debug loot");
        }
        else
        {
            for (int i = 0; i < 8; ++i)
            {
                switch (lockInfo->Type[i])
                {
                    case LOCK_KEY_ITEM:
                        if (lockInfo->Index[i] > 0)
                        {
                            if (debug)
                                ai->TellDebug(ai->GetMaster(), "Go has lock with key requirement.", "debug loot");
                            reqItem = lockInfo->Index[i];
                            this->guid = guid;
                        }
                        break;
                    case LOCK_KEY_SKILL:
                        if (goId == 13891 || goId == 19535) // Serpentbloom
                        {
                            if (debug)
                                ai->TellDebug(ai->GetMaster(), "Go is serpentbloom.", "debug loot");
                            this->guid = guid;
                        }
                        else if (SkillByLockType(LockType(lockInfo->Index[i])) > 0)
                        {
                            if (debug)
                                ai->TellDebug(ai->GetMaster(), "Go requires skill.", "debug loot");
                            skillId = SkillByLockType(LockType(lockInfo->Index[i]));
                            reqSkillValue = std::max((uint32)1, lockInfo->Skill[i]);
                            this->guid = guid;
                        }
                        break;
                    case LOCK_KEY_NONE:
                        if (debug)
                            ai->TellDebug(ai->GetMaster(), "Go has open lock.", "debug loot");
                        this->guid = guid;
                        break;
                }
            }
        }

        // A lockId of 0 has no Lock.dbc row, so the loop above never sets
        // guid. HasQuestForGO is the same objective check the core uses:
        // an incomplete quest, a negative gameobject id, and a counter that
        // is still short. A real lock still wins, including skill nodes.
        if (!this->guid && (IsQuestGatherTarget(bot, go) ||
            (!lockInfo && bot->HasQuestForGO(int32(go->GetEntry())))))
        {
            if (debug)
                ai->TellDebug(ai->GetMaster(), "Go is a quest object this bot can activate.", "debug loot");
            this->guid = guid;
        }
    }

    if (debug && guid && !this->guid)
        ai->TellDebug(ai->GetMaster(), "Go has bad lock.", "debug loot");
}

WorldObject* LootObject::GetWorldObject(Player* bot)
{
    Refresh(bot, guid);

    PlayerbotAI* ai = GetBotAI(bot);

    Creature *creature = ai->GetCreature(guid);
    if (creature && sServerFacade.GetDeathState(creature) == CORPSE)
        return creature;

    GameObject* go = ai->GetGameObject(guid);
    if (go && sServerFacade.isSpawned(go))
        return go;

    return NULL;
}

LootObject::LootObject(const LootObject& other)
{
    guid = other.guid;
    skillId = other.skillId;
    reqSkillValue = other.reqSkillValue;
    reqItem = other.reqItem;
}

bool LootObject::IsQuestGatherTarget(Player* bot, GameObject* go)
{
    if (!bot || !go || !go->GetGOInfo())
        return false;

    if (go->GetGoType() != GAMEOBJECT_TYPE_CHEST && go->GetGoType() != GAMEOBJECT_TYPE_GOOBER)
        return false;

    if (!sObjectMgr.IsGameObjectForQuests(go->GetEntry()))
        return false;

    // QUEST_GO_LOOT_CONFLICT_FIX_20261107: an object whose open objective needs
    // a key item spell is not gathered by a plain use (it gives no credit).
    // Covers the quest-object scan, LootAction's goober use and the approach
    // check; the quest item use finds the object itself.
    if (QuestLockKeyObjectiveOpen(bot, go->GetEntry()))
        return false;

    return go->ActivateToQuest(bot);
}

bool LootObject::IsLootPossible(Player* bot)
{
    if (IsEmpty() || !GetWorldObject(bot))
        return false;

    PlayerbotAI* ai = GetBotAI(bot);

    if (reqItem && !bot->HasItemCount(reqItem, 1))
        return false;

    if (guid.IsCreature())
    {
        Creature* creature = ai->GetCreature(guid);
        if (creature && sServerFacade.GetDeathState(creature) == CORPSE)
        {
            // QUEST_LOOT_VISIBLE_20261024: Loot::CanLoot checks gold and Loot::items only. A
            // corpse whose only drop is a quest item (most beasts in starting zones have no gold)
            // was never offered by OrderByDistance. The quest list is read only when CanLoot is
            // false, so corpses with gold or normal items cost nothing extra.
            if (creature->m_loot && skillId != SKILL_SKINNING)
                if (!creature->m_loot->CanLoot(bot) && !LootAccess(creature->m_loot).HasQuestLootFor(bot))
                {
                    return false;
                }
        }
    }

    AiObjectContext* context = ai->GetAiObjectContext();

    if (!AI_VALUE2_LAZY(bool, "should loot object", std::to_string(guid.GetRawValue())))
    {
        return false;
    }

    // Check if the game object has quest loot and bot has the quest for it
    if (guid.IsGameObject())
    {
        GameObject* go = ai->GetGameObject(guid);
        if (go)
        {
            // Ignore for mining nodes and herbs
            if (skillId != SKILL_MINING && skillId != SKILL_HERBALISM)
            {
                if (sObjectMgr.IsGameObjectForQuests(guid.GetEntry()))
                {
                    if (!go->ActivateToQuest(bot))
                    {
                        return false;
                    }
                }
            }
            
            // herb-like quest objects
            if (skillId == SKILL_HERBALISM && reqSkillValue == 1)
            {
                if (sObjectMgr.IsGameObjectForQuests(guid.GetEntry()))
                {
                    if (go->ActivateToQuest(bot))
                    {
                        bool hasQuestItems = false;
                        for (auto& entry : template_range::EntryLootItems(bot, -1*int(go->GetEntry()))) // TEMPLATE_RANGE_C1_20261025
                        {
                            if (ItemUsageValue::IsNeededForQuest(bot, entry))
                            {
                                hasQuestItems = true;
                            }
                        }
                        return hasQuestItems || go->GetLootState() != GO_READY;
                    }
                }
            }

            //Ignore objects that are currently in use.
            if (go->IsInUse() || go->GetGoState() == GO_STATE_ACTIVE)
                return false;
        }
    }

    if (skillId == SKILL_NONE)
        return true;

    if (skillId == SKILL_FISHING)
        return false;

    // DISABLE_PROFESSIONS_20261104: no mining, herbalism or skinning.
    if (disable_professions::IsGatheringSkill(skillId) && disable_professions::Active(ai))
        return false;

    if (!ai->HasSkill((SkillType)skillId))
        return false;

    if (!reqSkillValue)
        return true;

    uint32 skillValue = uint32(bot->GetSkillValue(skillId));
    if (reqSkillValue > skillValue)
        return false;

    if (skillId == SKILL_MINING && !bot->HasItemCount(2901, 1))
        return false;

    if (skillId == SKILL_SKINNING && !bot->HasItemCount(7005, 1))
        return false;

    return true;
}

bool LootObjectStack::IsQuestObjectExcluded(ObjectGuid guid)
{
    std::map<ObjectGuid, QuestObjectApproach>::iterator it = questObjectApproaches.find(guid);
    if (it == questObjectApproaches.end() || it->second.excludeUntil == 0)
        return false;

    if (time(0) >= it->second.excludeUntil)
    {
        questObjectApproaches.erase(it);
        return false;
    }

    return true;
}

bool LootObjectStack::NoteQuestObjectApproach(ObjectGuid guid, float distance, bool inRange)
{
    if (inRange)
    {
        std::map<ObjectGuid, QuestObjectApproach>::iterator it = questObjectApproaches.find(guid);
        if (it != questObjectApproaches.end() && it->second.excludeUntil == 0)
            questObjectApproaches.erase(it);
        return false;
    }

    time_t now = time(0);
    QuestObjectApproach& state = questObjectApproaches[guid];
    if (state.excludeUntil != 0)
        return false;

    if (state.started == 0)
    {
        state.started = now;
        state.windowStart = now;
        state.lastDistance = distance;
        return false;
    }

    bool failed = false;
    if (now - state.started >= QUEST_OBJECT_HARD_CAP_SECONDS)
        failed = true;
    else if (now - state.windowStart >= QUEST_OBJECT_WINDOW_SECONDS)
    {
        if (distance > state.lastDistance - QUEST_OBJECT_MIN_PROGRESS)
            failed = true;
        state.windowStart = now;
        state.lastDistance = distance;
    }

    if (!failed)
        return false;

    QuestGatherDiag::CountMoveFailed();

    if (state.failures < 255)
        ++state.failures;

    if (state.failures < QUEST_OBJECT_MAX_FAILURES && now - state.started < QUEST_OBJECT_HARD_CAP_SECONDS)
        return false;

    state.excludeUntil = now + QUEST_OBJECT_EXCLUDE_SECONDS;
    state.failures = 0;
    state.started = 0;
    state.windowStart = 0;
    state.lastDistance = -1.f;
    Remove(guid);
    sLog.outDebug("[BOT LOOT] %s: quest object guid=%lu unreachable, excluded for %llds",
        bot->GetName(), guid.GetRawValue(), (long long)QUEST_OBJECT_EXCLUDE_SECONDS);
    return true;
}

bool LootObjectStack::Add(ObjectGuid guid)
{
    if (IsQuestObjectExcluded(guid))
        return false;

    if (!availableLoot.insert(guid).second)
        return false;

    if (availableLoot.size() < MAX_LOOT_OBJECT_COUNT)
        return true;

    std::vector<LootObject> ordered = OrderByDistance();
    for (size_t i = MAX_LOOT_OBJECT_COUNT; i < ordered.size(); i++)
        Remove(ordered[i].guid);

    return true;
}

void LootObjectStack::Remove(ObjectGuid guid)
{
    LootTargetList::iterator i = availableLoot.find(guid);
    if (i != availableLoot.end())
        availableLoot.erase(i);

    // LOOT_PENDING_LIFECYCLE_20261002: every removal resolves the attempt.
    // StoreLootAction and the loot-error paths all end here.
    if (!pending.guid.IsEmpty() && pending.guid == guid)
    {
        // LOOT_PENDING_TRACE_RAVANNE_20261002
        if (bot->GetGUIDLow() == 970)
            sLog.outDetail("[LOOT PENDING TRACE] %s: RESOLVE guid=%lu spell=%u attempt=%u via=Remove",
                bot->GetName(), pending.guid.GetRawValue(), pending.spellId, uint32(pending.attempt));

        pending = PendingLoot();
    }

    // Drop an in-progress approach sample. An active exclusion stays so Add()
    // keeps refusing the guid until it expires.
    std::map<ObjectGuid, QuestObjectApproach>::iterator approach = questObjectApproaches.find(guid);
    if (approach != questObjectApproaches.end() && approach->second.excludeUntil == 0)
        questObjectApproaches.erase(approach);
}

void LootObjectStack::Clear()
{
    availableLoot.clear();
    pending = PendingLoot();
    questObjectApproaches.clear();
}

// LOOT_PENDING_LIFECYCLE_20261002
bool LootObjectStack::SetPending(ObjectGuid guid, uint32 spellId)
{
    if (guid.IsEmpty())
        return false;

    uint8 attempt = 1;

    LootTargetList::iterator i = availableLoot.find(guid);
    if (i != availableLoot.end())
    {
        if (i->attempts >= LOOT_PENDING_MAX_ATTEMPTS)
        {
            sLog.outDebug("[BOT LOOT] %s: pending guid=%lu spell=%u gave up after %u attempts",
                bot->GetName(), guid.GetRawValue(), spellId, uint32(i->attempts));
            return false;
        }

        attempt = uint8(i->attempts + 1);

        // Re-insert the entry: set elements are immutable, and the entry keeps
        // the timestamp of its first Add() and expires LOOT_TARGET_TIMEOUT_SECONDS
        // (LOOT_TIMEOUT_20261019, was 30 s) later. Carry the
        // counter over and give this attempt a full window, or a retry after a
        // failed cast finds the guid already gone.
        LootTarget refreshed(guid);
        refreshed.attempts = attempt;
        availableLoot.erase(i);
        availableLoot.insert(refreshed);
    }

    pending = PendingLoot();
    pending.guid = guid;
    pending.spellId = spellId;
    pending.startMs = WorldTimer::getMSTime();
    pending.attempt = attempt;

    sLog.outDebug("[BOT LOOT] %s: pending guid=%lu spell=%u attempt=%u",
        bot->GetName(), guid.GetRawValue(), spellId, uint32(attempt));

    // LOOT_PENDING_TRACE_RAVANNE_20261002
    if (bot->GetGUIDLow() == 970)
        sLog.outDetail("[LOOT PENDING TRACE] %s: START guid=%lu spell=%u attempt=%u",
            bot->GetName(), guid.GetRawValue(), spellId, uint32(attempt));

    return true;
}

bool LootObjectStack::IsCastingPendingSpell() const
{
    Spell* spell = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return spell && spell->m_spellInfo && spell->m_spellInfo->Id == pending.spellId &&
        spell->getState() != SPELL_STATE_FINISHED;
}

bool LootObjectStack::IsPendingActive()
{
    if (pending.guid.IsEmpty() || pending.released)
        return false;

    uint32 const now = WorldTimer::getMSTime();
    bool active = WorldTimer::getMSTimeDiff(pending.startMs, now) < LOOT_PENDING_HARD_CAP_MS;

    if (active)
    {
        if (!pending.castEnded)
        {
            if (pending.spellId && IsCastingPendingSpell())
                return true;

            // CMSG_LOOT is answered synchronously, so its grace runs from the
            // send. A cast's grace runs from the first time it is seen ended.
            pending.castEnded = true;
            pending.castEndMs = pending.spellId ? now : pending.startMs;
        }

        // Do not release the guid the moment the spell slot empties: a
        // successful cast has queued SMSG_LOOT_RESPONSE, and StoreLootAction
        // has to run (and Remove() the guid) before it may be picked again.
        active = WorldTimer::getMSTimeDiff(pending.castEndMs, now) <
            sPlayerbotAIConfig.lootDelay + LOOT_PENDING_GRACE_MARGIN_MS;
    }

    if (!active)
    {
        // No loot response inside the grace period: the cast failed or was
        // interrupted. The guid is still in the stack, with its attempt count
        // on the entry, and may be tried again.
        pending.released = true;
        GoLootLockDiag::Write("pending_expired", pending.guid, bot->GetObjectGuid(), bot->GetLootContextVersion(),
            "spell=%u attempt=%u current_go=%llu", pending.spellId, unsigned(pending.attempt),
            GoLootLockDiag::Guid(bot->GetLootGuid()));
        sLog.outDebug("[BOT LOOT] %s: pending guid=%lu spell=%u attempt=%u ended without loot response, retry allowed",
            bot->GetName(), pending.guid.GetRawValue(), pending.spellId, uint32(pending.attempt));

        // LOOT_PENDING_TRACE_RAVANNE_20261002
        if (bot->GetGUIDLow() == 970)
            sLog.outDetail("[LOOT PENDING TRACE] %s: RELEASE guid=%lu spell=%u attempt=%u reason=no_loot_response",
                bot->GetName(), pending.guid.GetRawValue(), pending.spellId, uint32(pending.attempt));
    }

    return active;
}

bool LootObjectStack::CanLoot(float maxDistance)
{
    std::vector<LootObject> ordered = OrderByDistance(maxDistance);
    // Availability must agree with LootAction's existing master-range gate.
    // Otherwise travel yields to corpses selection always refuses. Keep this
    // out of OrderByDistance: Add() also calls it before master revalidation.
    PlayerbotAI* ai = GetBotAI(bot);
    Player* master = ai->GetMaster();
    for (LootObject& candidate : ordered)
    {
        if (master && master != bot)
        {
            Creature* creature = ai->GetCreature(candidate.guid);
            if (creature && sServerFacade.GetDeathState(creature) == CORPSE &&
                sServerFacade.GetDistance2d(master, creature) >
                    sPlayerbotAIConfig.followDistance + bot->GetMaxLootDistance(creature))
                continue;
        }
        return true;
    }
    return false;
}

LootObject LootObjectStack::GetLoot(float maxDistance)
{
    std::vector<LootObject> ordered = OrderByDistance(maxDistance);
    return ordered.empty() ? LootObject() : *ordered.begin();
}

std::vector<LootObject> LootObjectStack::OrderByDistance(float maxDistance)
{
    size_t beforeShrink = availableLoot.size();
    availableLoot.shrink(time(0) - LOOT_TARGET_TIMEOUT_SECONDS); // LOOT_TIMEOUT_20261019
    if (availableLoot.size() < beforeShrink)
        sLog.outDebug("[BOT LOOT] %s: loot stack expired %zu corpse(s) (>%llds old, dropped before looting)",
            bot->GetName(), beforeShrink - availableLoot.size(), (long long)LOOT_TARGET_TIMEOUT_SECONDS);

    // LOOT_PENDING_LIFECYCLE_20261002: there is one pending record, so only one
    // loot/gather attempt may be in flight. While it is, offer nothing -- not
    // the pending guid and not any other -- so no second attempt can start and
    // overwrite the record before StoreLootAction has dealt with the first.
    // This covers LootAction::Execute, "has available loot" and the loot
    // triggers; entries stay in the stack and are offered again afterwards.
    if (IsPendingActive())
        return std::vector<LootObject>();

    std::map<float, LootObject> sortedMap;
    LootTargetList safeCopy(availableLoot);
    for (LootTargetList::iterator i = safeCopy.begin(); i != safeCopy.end(); i++)
    {
        ObjectGuid guid = i->guid;
        LootObject lootObject(bot, guid);
        if (!lootObject.IsLootPossible(bot))
            continue;

        float distance = bot->GetDistance(lootObject.GetWorldObject(bot));
        if (!maxDistance || distance <= maxDistance)
            sortedMap[distance] = lootObject;
    }

    std::vector<LootObject> result;
    for (std::map<float, LootObject>::iterator i = sortedMap.begin(); i != sortedMap.end(); i++)
        result.push_back(i->second);
    return result;
}


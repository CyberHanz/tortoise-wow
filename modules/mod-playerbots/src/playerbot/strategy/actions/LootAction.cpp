
#include "playerbot/playerbot.h"
#include "LootAction.h"
#include "GoLootLockDiag.h"

#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/LootStrategyValue.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/QuestGatherDiag.h"
#include "playerbot/strategy/values/SharedValueContext.h"
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "playerbot/LootSourceDiag.h" // LOOT_SOURCE_DIAG_20261108
#include <algorithm>
#include <cstdio> // LOOT_SOURCE_DIAG_20261108: snprintf


using namespace ai;

bool LootAction::Execute(Event& event)
{
    if (!AI_VALUE(bool, "has available loot"))
        return false;

    LootObject prevLoot = AI_VALUE(LootObject, "loot target");
    uint32 const previousLootVersion = bot->GetLootContextVersion();

    LootObject lootObject;
    Player* master = ai->GetMaster();
    std::vector<LootObject> candidates = AI_VALUE(LootObjectStack*, "available loot")->OrderByDistance(sPlayerbotAIConfig.lootDistance);
    for (LootObject& candidate : candidates)
    {
        if (master && master != bot)
        {
            Creature* c = ai->GetCreature(candidate.guid);
            if (c && sServerFacade.GetDeathState(c) == CORPSE)
            {
                float safeRange = sPlayerbotAIConfig.followDistance + bot->GetMaxLootDistance(c);
                if (sServerFacade.GetDistance2d(master, c) > safeRange)
                {
                    loot_source_diag::LogSelect(bot, candidate.guid, "skipped_master_range"); // LOOT_SOURCE_DIAG_20261108
                    continue;
                }
            }
        }
        lootObject = candidate;
        break;
    }

    if (lootObject.IsEmpty())
        return false;

    bool released = false;
    if (!prevLoot.IsEmpty() && prevLoot.guid != lootObject.guid &&
        bot->GetLootGuid() == prevLoot.guid && bot->GetLootContextVersion() == previousLootVersion &&
        !ai->IsRealPlayer())
    {
        bot->GetSession()->DoLootRelease(prevLoot.guid);
        released = true;
    }

    loot_source_diag::LogSelect(bot, lootObject.guid, "selected"); // LOOT_SOURCE_DIAG_20261108
    sLog.outDebug("[BOT LOOT] %s: select target=%lu (prev=%lu released=%d)",
        bot->GetName(), lootObject.guid.GetRawValue(), prevLoot.guid.GetRawValue(), released ? 1 : 0);

    context->GetValue<LootObject>("loot target")->Set(lootObject);
    return true;
}

enum ProfessionSpells
{
    ALCHEMY                      = 2259,
    BLACKSMITHING                = 2018,
    COOKING                      = 2550,
    ENCHANTING                   = 7411,
    ENGINEERING                  = 49383,
    FIRST_AID                    = 3273,
    FISHING                      = 7620,
    HERB_GATHERING               = 2366,
    INSCRIPTION                  = 45357,
    JEWELCRAFTING                = 25229,
    MINING                       = 2575,
    SKINNING                     = 8613,
    TAILORING                    = 3908
};

// Fix 1 (Hans, stuck-loot investigation, 2026-09-18): re-validate the queued
// "open loot" ActionBasket immediately before Execute() runs. Engine::queue is
// relevance-ranked and age-blind (Queue::Pop/Peek pick purely by max
// relevance; a basket only leaves the queue early via
// Queue::RemoveExpired()/sPlayerbotAIConfig.expireActionTime, ~5s by default),
// so a basket pushed while the bot was in range can still be popped and
// executed several seconds later after the bot has moved away or the loot
// target changed. "can loot" (CanLootValue::Calculate(), AvailableLootValue.h)
// freshly checks IsEmpty/GetWorldObject/IsLootPossible/distance<=INTERACTION_DISTANCE
// at the moment isUseful() is called (Engine::DoNextAction, right before
// ListenAndExecute), which is exactly the stale-distance case proven live
// (Trunoy stuck at entry=1618, exit=A, distance=24.10/24.40). This does not
// change DoLoot() or any of its diagnostics; it only skips Execute() when the
// action is no longer useful, so isUseful()==false simply means DoNextAction
// moves on (typically to "move to loot") instead of calling DoLoot() at all.
bool OpenLootAction::isUseful()
{
    return AI_VALUE(bool, "can loot");
}

// LOOT_PENDING_LIFECYCLE_20261002
// DoLoot() used to return true as soon as CMSG_LOOT was sent or a gather cast
// had *started*, and Execute() removed the guid on every true. A cast that
// failed or was interrupted afterwards (the orange-skill roll is only made at
// cast completion in this core) left nothing to retry. The guid now stays in
// "available loot" while the attempt is pending and is removed only by a
// completed loot (StoreLootAction) or an explicit drop.
bool OpenLootAction::Execute(Event& event)
{
    LootObjectStack* lootStack = AI_VALUE(LootObjectStack*, "available loot");

    // One attempt in flight at a time. The stack already offers nothing while
    // an attempt is pending, but "loot target" can also be set directly (the
    // "use" command on a chest). Do not send or cast anything until the
    // current attempt is resolved; the target is kept and tried afterwards.
    if (lootStack->IsPendingActive())
        return false;

    LootObject lootObject = AI_VALUE(LootObject, "loot target");
    uint32 pendingSpellId = 0;
    LootOpenResult result = DoLoot(lootObject, pendingSpellId);
    if (result == LootOpenResult::Pending || result == LootOpenResult::StartedNoResponse)
        GoLootLockDiag::Write("bot_open_started", lootObject.guid, bot->GetObjectGuid(), bot->GetLootContextVersion(),
            "spell=%u awaits_response=%u", pendingSpellId, unsigned(result == LootOpenResult::Pending));

    // LOOT_SOURCE_DIAG_20261108: log only (source corpses, throttled).
    loot_source_diag::LogOpen(bot, lootObject.guid,
        result == LootOpenResult::NotStarted ? "not_started" :
        result == LootOpenResult::Pending ? "pending_loot_sent" :
        result == LootOpenResult::Drop ? "drop" :
        result == LootOpenResult::StartedNoResponse ? "started_no_response" : "other");

    if (result == LootOpenResult::NotStarted)
        return false;

    // GO_DRY_VISIT_G1_20261024: a gameobject open / use was really started
    // (cast or loot request sent, goober used). Its credit can come a cast
    // later, so the travel WORK ending now is no dry visit. O(1); no-op
    // unless it is an organic bot's own quest gameobject work.
    if ((result == LootOpenResult::Pending || result == LootOpenResult::StartedNoResponse) && lootObject.guid.IsGameObject())
        if (TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target"))
            travelTarget->NoteQuestGoInteraction();

    if (result == LootOpenResult::Pending)
    {
        // Keep the guid in the stack; the stack offers no loot until the
        // attempt and its grace period are over. Clearing "loot target" stops
        // "can loot" / "open loot" from firing again meanwhile.
        if (lootStack->SetPending(lootObject.guid, pendingSpellId))
        {
            context->GetValue<LootObject>("loot target")->Set(LootObject());
            return true;
        }

        // Out of attempts: fall through and drop it.
    }

    // Drop, StartedNoResponse, or Pending that ran out of attempts.
    lootStack->Remove(lootObject.guid);
    context->GetValue<LootObject>("loot target")->Set(LootObject());
    return true;
}

LootOpenResult OpenLootAction::DoLoot(LootObject& lootObject, uint32& pendingSpellId)
{
    pendingSpellId = 0;

    if (lootObject.IsEmpty())
        return LootOpenResult::NotStarted;

    sLog.outDebug("[BOT LOOT] %s: DoLoot target=%lu", bot->GetName(), lootObject.guid.GetRawValue());

    Creature* creature = ai->GetCreature(lootObject.guid);
    // Gate the loot send on the SERVER's exact loot-range rule: a 3D distance check against
    // GetMaxLootDistance with no bounding-radius slack (Player::SendLoot, Player.cpp:9382 ->
    // Object _IsWithinDist with SizeFactor::None). The old gate only measured 2D distance and
    // ignored Z, so while the bot was being dragged along by follow/chase it fired CMSG_LOOT
    // from a few yards above/below a corpse it had not actually reached (2D=2y but 3D>5y),
    // and the server replied TOO_FAR. Returning false here keeps MoveToLoot approaching until
    // the bot is truly standing on the corpse, then it loots.
    if (creature && !creature->IsWithinDistInMap(bot, bot->GetMaxLootDistance(creature), true, SizeFactor::None))
    {
        return LootOpenResult::NotStarted;
    }

    // Re-confirm the creature is still a fresh, lootable corpse before sending CMSG_LOOT.
    // The cached UNIT_DYNFLAG_LOOTABLE can lag behind a corpse that has despawned or
    // respawned while the bot was busy chain-killing (corpses age up to 30s in the loot
    // stack). A stale entry makes the server reply with a loot error (DIDNT_KILL) and the
    // bot kneel/abort on a non-corpse. Same predicate LootObjectStack::Refresh uses.
    if (creature && sServerFacade.GetDeathState(creature) != CORPSE)
    {
        // No longer a corpse: this guid cannot be looted any more. Execute()
        // removes it from "available loot" and clears "loot target".
        return LootOpenResult::Drop;
    }

    // Send CMSG_LOOT whenever the corpse is still lootable, regardless of the
    // creature's SKINNABLE flag: UNIT_FLAG_SKINNABLE is set at JUST_DIED
    // (Creature.cpp), before any normal loot is taken, so a skinnable creature
    // with normal loot is LOOTABLE and SKINNABLE at the same time from the
    // moment it dies. LootObjectStack::Refresh() already treats LOOTABLE as
    // taking priority over SKINNABLE (skillId stays SKILL_NONE, "loot normal
    // loot first, skin afterwards" -- see its comment), so gating CMSG_LOOT on
    // "!SKINNABLE" here contradicted that and meant such a corpse's normal
    // loot could never actually be opened: LOOTABLE never cleared, so every
    // Refresh() kept reporting skillId=SKILL_NONE against the creature's real
    // skinning skill, an unwinnable stale-skill-classification loop.
    if (creature && creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE))
    {
        if (!lootObject.IsLootPossible(bot)) //Clear loot if bot can't loot it.
        {
            return LootOpenResult::Drop;
        }

        sLog.outDebug("[BOT LOOT] %s: loot ctx guid=%lu alive=%d tapped=%d dist2d=%.1f maxLoot=%.1f",
            bot->GetName(), lootObject.guid.GetRawValue(),
            creature->IsAlive() ? 1 : 0, creature->IsTappedBy(bot) ? 1 : 0,
            sServerFacade.GetDistance2d(bot, creature), bot->GetMaxLootDistance(creature));

        WorldPacket packet(CMSG_LOOT, 8);
        packet << lootObject.guid;
        bot->GetSession()->HandleLootOpcode(packet);
        SetDuration(sPlayerbotAIConfig.lootDelay);

        if (IsRealPlayer(bot))
        {
            WorldPacket data(SMSG_EMOTE, 4 + 8);
            data << uint32(EMOTE_ONESHOT_LOOT);
            data << bot->GetObjectGuid();
            bot->GetSession()->SendPacket(data);
        }

        // The answer (SMSG_LOOT_RESPONSE, loot or error) is handled by
        // StoreLootAction, which removes the guid. If none arrives, the
        // attempt is released after the grace period and may be retried.
        return LootOpenResult::Pending;
    }

    if (creature)
    {
        SkillType skill = (SkillType)creature->GetCreatureInfo()->GetRequiredLootSkill();
        sLog.outDebug("[BOT LOOT] %s: gather/skin path skill=%u reqValue=%u", bot->GetName(), skill, lootObject.reqSkillValue);

        // A LootObject may have been selected earlier as ordinary corpse loot
        // (skillId == SKILL_NONE). After that loot is consumed, the same corpse
        // can become a skinning target. Do not reinterpret the stale normal-loot
        // target here using the creature's current required loot skill: drop it
        // and let LootObjectStack::Refresh() qualify it again properly.
        if (uint32(lootObject.skillId) != uint32(skill))
        {
            // Dropping here would make OpenLootAction::Execute() remove this guid
            // from "available loot", and nothing would ever add it back -- the
            // corpse's skinning target would be lost for good. Clear only the stale
            // "loot target" cache ourselves and report NotStarted instead: Execute()
            // leaves "available loot" untouched, so the guid stays in the stack, and
            // the next LootObjectStack::OrderByDistance()/GetLoot() call builds a
            // fresh LootObject for it via Refresh(), which reclassifies it under the
            // creature's *current* required skill (skinning, once
            // UNIT_DYNFLAG_LOOTABLE is gone) instead of the stale one.
            RESET_AI_VALUE(LootObject, "loot target");
            return LootOpenResult::NotStarted;
        }

        // Defensive re-check: the bot may have lost an item/skill requirement
        // since this target was added to the loot stack.
        if (!lootObject.IsLootPossible(bot))
        {
            return LootOpenResult::Drop;
        }

        if (!CanOpenLock(skill, lootObject.reqSkillValue))
        {
            return LootOpenResult::NotStarted;
        }

        bool casted = false;
        uint32 gatherSpellId = SKINNING;
        switch (skill)
        {
        case SKILL_ENGINEERING:
            gatherSpellId = ENGINEERING;
            casted = ai->HasSkill(SKILL_ENGINEERING) ? ai->CastSpell(ENGINEERING, creature) : false;
            break;
        case SKILL_HERBALISM:
            gatherSpellId = 32605;
            casted = ai->HasSkill(SKILL_HERBALISM) ? ai->CastSpell(32605, creature) : false;
            break;
        case SKILL_MINING:
            gatherSpellId = 32606;
            casted = ai->HasSkill(SKILL_MINING) ? ai->CastSpell(32606, creature) : false;
            break;
        default:
        {
            bool hasSkinning = ai->HasSkill(SKILL_SKINNING);
            bool moving = sServerFacade.isMoving(bot);

            // Skinning cannot reliably start while the bot is still moving.
            // Stop first and keep the loot target; retry on the next AI tick.
            if (moving)
            {
                ai->StopMoving();
                casted = false;
            }
            else
            {
                casted = hasSkinning ? ai->CastSpell(SKINNING, creature) : false;
            }

            break;
        }
        }

        // The cast has only started. Whether it succeeds is decided when it
        // completes; success arrives as SMSG_LOOT_RESPONSE -> StoreLootAction.
        if (!casted)
            return LootOpenResult::NotStarted;

        pendingSpellId = gatherSpellId;
        return LootOpenResult::Pending;
    }

    GameObject* go = ai->GetGameObject(lootObject.guid);

    // Native GO interact range (3D AABB), not 2D INTERACTION_DISTANCE.
    // NotStarted keeps the loot target so move-to-loot can finish the approach.
    if (go && !go->IsAtInteractDistance(bot))
    {
        return LootOpenResult::NotStarted;
    }

    if (go && (go->IsInUse() || go->GetGoState() == GO_STATE_ACTIVE))
    {
        return LootOpenResult::NotStarted;
    }

    if (lootObject.skillId == SKILL_MINING)
    {
        bool hasMining = ai->HasSkill(SKILL_MINING);
        bool casted = hasMining ? ai->CastSpell(MINING, bot) : false;
        if (!casted)
            return LootOpenResult::NotStarted;

        pendingSpellId = MINING;
        return LootOpenResult::Pending;
    }

    if (lootObject.skillId == SKILL_HERBALISM)
    {
        // herb-like quest objects
        bool isForQuest = false;
        if (go && sObjectMgr.IsGameObjectForQuests(lootObject.guid.GetEntry()))
        {
            if (go->ActivateToQuest(bot))
            {
                std::list<uint32> lootItems = template_range::EntryLootItems(bot, -1*int32(go->GetEntry())); // TEMPLATE_RANGE_C1_20261025
                isForQuest = !lootItems.empty() || go->GetLootState() != GO_READY;
            }
        }

        if (!isForQuest)
        {
            bool hasHerbalism = ai->HasSkill(SKILL_HERBALISM);
            bool casted = hasHerbalism ? ai->CastSpell(HERB_GATHERING, bot) : false;
            if (!casted)
                return LootOpenResult::NotStarted;

            pendingSpellId = HERB_GATHERING;
            return LootOpenResult::Pending;
        }
    }

    // A quest goober grants its item or credit from GameObject::Use (the
    // goober spell), not from the opening-lock spell used for chests.
    // Skill nodes keep the herbalism/mining path above.
    if (go && go->GetGoType() == GAMEOBJECT_TYPE_GOOBER && lootObject.skillId == SKILL_NONE
        && LootObject::IsQuestGatherTarget(bot, go))
    {
        if (!go->PlayerCanUse(bot))
        {
            sLog.outDebug("[BOT LOOT] %s: quest goober %u PlayerCanUse=false, clearing", bot->GetName(), go->GetEntry());
            QuestGatherDiag::CountReject(QuestGatherDiag::CantUse);
            return LootOpenResult::Drop;
        }

        ai->StopMoving();
        TravelTarget* gatherTarget = AI_VALUE(TravelTarget*, "travel target");
        // Negative entry: this trip is a quest gameobject. Other trips do not scan.
        bool const watchGather = gatherTarget && gatherTarget->GetEntry() < 0;
        uint32 const gatherBefore = watchGather ? gatherTarget->QuestGatherProgress() : 0;
        WorldPacket data(CMSG_GAMEOBJ_USE);
        data << go->GetObjectGuid();
        bot->GetSession()->HandleGameObjectUseOpcode(data);
        if (watchGather && gatherTarget->QuestGatherProgress() > gatherBefore)
            gatherTarget->NoteQuestGatherLoot();

        // GameObject::Use casts goober.spellId from the object, not as the
        // player's current spell, and it never sends SMSG_LOOT_RESPONSE.
        // Pending would wait for that packet, release as "no response", and
        // retry the guid. The use is already finished: drop it like any other
        // open that has no loot window. lootDelay only keeps the bot from
        // walking off before a short cast on the object resolves.
        SetDuration(sPlayerbotAIConfig.lootDelay);
        QuestGatherDiag::CountCollected();
        return LootOpenResult::StartedNoResponse;
    }

    uint32 spellId = GetOpeningSpell(lootObject);
    if (!spellId)
    {
        sLog.outDebug("[BOT LOOT] %s: GO no opening spell, abort", bot->GetName());
        return LootOpenResult::NotStarted;
    }

    if (!lootObject.IsLootPossible(bot)) //Clear loot if bot can't loot it.
    {
        sLog.outDebug("[BOT LOOT] %s: GO IsLootPossible=false, clearing", bot->GetName());
        return LootOpenResult::Drop;
    }

    sLog.outDebug("[BOT LOOT] %s: GO opening with spell=%u guid=%lu", bot->GetName(), spellId, lootObject.guid.GetRawValue());

    //Keys need to use the key 
    if (spellId == sPlayerbotAIConfig.openGoSpell && go && lootObject.reqItem && bot->HasItemCount(lootObject.reqItem,1,false))
    {
        // Key use goes through the "use" action; kept on the old
        // remove-at-start behaviour.
        return ai->DoSpecificAction("use", Event("do loot", chat->formatQItem(lootObject.reqItem) + " " + chat->formatGameobject(go)))
            ? LootOpenResult::StartedNoResponse
            : LootOpenResult::NotStarted;
    }

    if (!ai->CastSpell(spellId, bot))
        return LootOpenResult::NotStarted;

    // Only chest-type objects (chests, veins, herbs) answer a successful open
    // with a loot window. Doors, buttons, goobers and the like send no loot
    // response, so there is nothing to wait for: remove them at start as before.
    if (go && go->GetGoType() == GAMEOBJECT_TYPE_CHEST)
    {
        pendingSpellId = spellId;
        return LootOpenResult::Pending;
    }

    return LootOpenResult::StartedNoResponse;
}

uint32 OpenLootAction::GetOpeningSpell(LootObject& lootObject)
{
    GameObject* go = ai->GetGameObject(lootObject.guid);
    if (go && sServerFacade.isSpawned(go))
        return GetOpeningSpell(lootObject, go);

    return 0;
}

uint32 OpenLootAction::GetOpeningSpell(LootObject& lootObject, GameObject* go)
{
    for (PlayerSpellMap::iterator itr = bot->GetSpellMap().begin(); itr != bot->GetSpellMap().end(); ++itr)
    {
        uint32 spellId = itr->first;

		if (itr->second.state == PLAYERSPELL_REMOVED || itr->second.disabled || IsPassiveSpell(spellId))
			continue;

		if (spellId == MINING || spellId == HERB_GATHERING)
			continue;

		const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
		if (!pSpellInfo)
			continue;

        if (CanOpenLock(lootObject, pSpellInfo, go))
            return spellId;
    }

    for (uint32 spellId = 0; spellId < sServerFacade.GetSpellInfoRows(); spellId++)
    {
        if (spellId == MINING || spellId == HERB_GATHERING)
            continue;

		const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
		if (!pSpellInfo)
            continue;

        if (CanOpenLock(lootObject, pSpellInfo, go))
            return spellId;
    }

    return sPlayerbotAIConfig.openGoSpell;
}

bool OpenLootAction::CanOpenLock(LootObject& lootObject, const SpellEntry* pSpellInfo, GameObject* go)
{
    for (int effIndex = 0; effIndex <= EFFECT_INDEX_2; effIndex++)
    {
        if (pSpellInfo->Effect[effIndex] != SPELL_EFFECT_OPEN_LOCK && pSpellInfo->Effect[effIndex] != SPELL_EFFECT_SKINNING)
            return false;

        uint32 lockId = go->GetGOInfo()->GetLockId();
        if (!lockId)
            return false;

        LockEntry const *lockInfo = sLockStore.LookupEntry(lockId);
        if (!lockInfo)
            return false;

        bool reqKey = false;                                    // some locks not have reqs

        for(int j = 0; j < 8; ++j)
        {
            switch(lockInfo->Type[j])
            {
            /*
            case LOCK_KEY_ITEM:
                return true;
            */
            case LOCK_KEY_SKILL:
                {
                    if(uint32(pSpellInfo->EffectMiscValue[effIndex]) != lockInfo->Index[j])
                        continue;

                    uint32 skillId = SkillByLockType(LockType(lockInfo->Index[j]));
                    if (skillId == SKILL_NONE)
                        return true;

                    if (CanOpenLock(skillId, lockInfo->Skill[j]))
                        return true;
                }
            }
        }
    }

    return false;
}

bool OpenLootAction::CanOpenLock(uint32 skillId, uint32 reqSkillValue)
{
    uint32 skillValue = bot->GetSkillValue(skillId);
    return skillValue >= reqSkillValue || !reqSkillValue;
}

bool StoreLootAction::Execute(Event& event)
{
    if (ai->IsRealPlayer())
        return false;

    auto const& packet = event.getPacket();
    if (!packet.ShouldFinishConsumableLoot())
        return StoreResponse(event);

    // The packet is a successful native response tagged before sending. Close
    // this context after processing, including failures that took no items.
    ObjectGuid const guid(packet.read<uint64>(0));
    uint32 const version = packet.GetLootContextVersion();
    bool const stored = StoreResponse(event);
    if (version && bot->IsInWorld() && bot->GetLootGuid() == guid && bot->GetLootContextVersion() == version)
    {
        GoLootLockDiag::Write("store_release_owner", guid, bot->GetObjectGuid(), version,
            "processed=%u", unsigned(stored));
        bot->GetSession()->DoLootRelease(guid);
    }
    return stored;
}

bool StoreLootAction::StoreResponse(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    WorldPacket p(event.getPacket()); // (8+1+4+1+1+4+4+4+4+4+1)
    ObjectGuid guid;
    uint8 loot_type;
    uint32 gold = 0;
    uint8 items = 0;

    p.rpos(0);
    p >> guid;      // 8 corpse guid
    p >> loot_type; // 1 loot type

    // BOT_LOOT_LIFECYCLE_FIX_20261115: the same GUID can be opened again while
    // an earlier response is still queued. Use the version stamped at send time.
    uint32 const version = p.GetLootContextVersion();
    bool const traceLoot = GoLootLockDiag::Matches(guid);
    auto traceStore = [&](char const* phase, char const* reason)
    {
        if (traceLoot && GoLootLockDiag::Reserve())
            GoLootLockDiag::Emit(phase, guid, bot->GetObjectGuid(), version,
                "reason=%s current_go=%llu current_version=%u in_world=%u", reason,
                GoLootLockDiag::Guid(bot->GetLootGuid()), bot->GetLootContextVersion(), unsigned(bot->IsInWorld()));
    };
    traceStore("store_begin", "response");
    if (!version || bot->GetLootContextVersion() != version)
    {
        traceStore("store_abort", "version_mismatch");
        return false;
    }

    auto isCurrentLoot = [&]()
    {
        return bot->IsInWorld() && bot->GetLootGuid() == guid && bot->GetLootContextVersion() == version;
    };

    if (p.size() > 10)
    {
        if (!isCurrentLoot())
        {
            traceStore("store_abort", "context_mismatch");
            return false;
        }
        p >> gold;      // 4 money on corpse
        p >> items;     // 1 number of items on corpse
    }
    else
    {
        traceStore("store_abort", "loot_error_response");
        // LOOT_SOURCE_DIAG_20261108: log only. Error code read from a copy.
        if (guid.IsCreature())
        {
            WorldPacket errorCopy(event.getPacket());
            uint8 errorCode = 0;
            if (errorCopy.size() >= 10)
            {
                errorCopy.rpos(9);
                errorCopy >> errorCode;
            }
            char errorText[32];
            snprintf(errorText, sizeof(errorText), "loot_error_%u", uint32(errorCode));
            loot_source_diag::LogResponse(bot, guid, errorText, 0, 0, -1);
        }

        // Not a loot response but a loot ERROR packet from Player::SendLootError:
        // [guid][uint8 loot_type=0][uint8 errorCode]. A real loot response (even an empty
        // one) always carries the gold + item-count block, so size <= 10 means the server
        // rejected the loot.

        // Drop the corpse so the bot stops retrying a loot the server won't grant.
        AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    sLog.outDebug("[BOT LOOT] %s: StoreLoot guid=%lu type=%u gold=%u items=%u",
        bot->GetName(), guid.GetRawValue(), loot_type, gold, items);

    // LOOT_SOURCE_DIAG_20261108: log only. Looks for the source item in a copy
    // of the response (same layout as the loop below); p is not touched.
    if (guid.IsCreature())
    {
        if (uint32 const sourceItem = loot_source_diag::SourceItemOf(bot, guid))
        {
            WorldPacket copy(event.getPacket());
            copy.rpos(p.rpos());
            int sourceSlot = -1;
            for (uint8 i = 0; i < items && copy.rpos() + 22 <= copy.size(); ++i)
            {
                uint8 slotIndex, slotType;
                uint32 itemId;
                copy >> slotIndex >> itemId;
                copy.read_skip<uint32>(); // count
                copy.read_skip<uint32>(); // display id
                copy.read_skip<uint32>(); // randomSuffix
                copy.read_skip<uint32>(); // randomPropertyId
                copy >> slotType;
                if (itemId == sourceItem && sourceSlot < 0)
                    sourceSlot = slotType;
            }
            loot_source_diag::LogResponse(bot, guid, sourceSlot >= 0 ? "response_with_source" : "response_without_source",
                gold, items, sourceSlot);
        }
    }

    Loot* loot = sLootMgr.GetLoot(bot, guid);

    if (!loot)
    {
        traceStore("store_abort", "no_loot_object");
        // Release the corpse so the bot stops the loot (kneel) animation instead of staying
        // crouched forever, and drop it from the loot stack so it isn't retried next tick.
        if (!p.ShouldFinishConsumableLoot() && isCurrentLoot())
            bot->GetSession()->DoLootRelease(guid);
        AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    if (!loot->GetLootingPlayers().count(bot->GetObjectGuid()))
    {
        traceStore("store_abort", "not_registered");
        return false;
    }

    uint32 itemsTaken = 0;
    // Only a quest-gameobject trip. The compare after the takes is what marks
    // a gather, so a failed store and ordinary loot do not wake travel.
    TravelTarget* gatherTarget = AI_VALUE(TravelTarget*, "travel target");
    bool const watchGather = gatherTarget && gatherTarget->GetEntry() < 0;
    uint32 const gatherBefore = watchGather ? gatherTarget->QuestGatherProgress() : 0;

    if (gold > 0)
    {
        WorldPacket packet(CMSG_LOOT_MONEY, 0);
        bot->GetSession()->HandleLootMoneyOpcode(packet);
    }

    for (uint8 i = 0; i < items; ++i)
    {
        if (!isCurrentLoot())
        {
            traceStore("store_abort", "context_changed_during_store");
            return false;
        }

        uint32 itemid;
        uint32 randomPropertyId;
        uint32 itemcount;
        uint8 lootslot_type;
        uint8 itemindex;
        bool grab = false;

        p >> itemindex;
        p >> itemid;
        p >> itemcount;
        p.read_skip<uint32>();  // display id
        p.read_skip<uint32>();  // randomSuffix
        p >> randomPropertyId;  // randomPropertyId
        p >> lootslot_type;     // 0 = can get, 1 = look only, 2 = master get

        ItemQualifier itemQualifier(itemid, ((int32)randomPropertyId));

		if (lootslot_type != LOOT_SLOT_NORMAL
#ifndef MANGOSBOT_ZERO
		        && lootslot_type != LOOT_SLOT_OWNER
#endif
            )
		{
			continue;
		}

        if (loot_type != LOOT_SKINNING && !IsLootAllowed(itemQualifier, ai))
        {
            continue;
        }

        if (AI_VALUE2(uint32, "stack space for item", itemid) < itemcount)
        {
            bool recoveredBagSpace = false;
            uint8 usedBagSpace = AI_VALUE(uint8, "bag space");

            auto canStoreIncoming = [&]() -> InventoryResult
            {
                ItemPosCountVec dest;
                return bot->CanStoreNewItem(
                    NULL_BAG, NULL_SLOT, dest, itemid, itemcount);
            };

            // "stack space for item" reports 0 for any item type a masterless
            // bot doesn't already carry once "bag space" > 80% -- that is the
            // deliberate anti-hoarding brake (StackSpaceForItem::Calculate(),
            // LootValues.cpp), not a real capacity limit, and it reports 0
            // even when real free slots remain. Only treat it that way when
            // the item itself has no real MaxCount cap (a MaxCount shortfall
            // is a genuine limit and must still block the item below).
            ItemPrototype const* protoForSpaceCheck = sItemStorage.LookupEntry<ItemPrototype>(itemid);
            bool isBagSpacePolicyOnly =
                protoForSpaceCheck &&
                protoForSpaceCheck->MaxCount == 0 &&
                !ai->HasActivePlayerMaster() &&
                usedBagSpace > 80 && usedBagSpace <= 99;

            if (isBagSpacePolicyOnly && canStoreIncoming() == EQUIP_ERR_OK)
            {
                // Real inventory has room; only the anti-hoarding policy said
                // no. Let the loot through so the corpse can actually empty --
                // "should sell"/"can sell" (MaintenanceValues.h) already vendor
                // this back off again once bag space is this high.
                recoveredBagSpace = true;
            }

            // Only destroy anything when the real inventory is completely full.
            // "stack space for item" also contains normal bot loot-policy limits,
            // and those must never cause inventory destruction.
            if (!recoveredBagSpace && usedBagSpace > 99)
            {
                InventoryResult storeResult = canStoreIncoming();

                // Only free inventory for an actual full-inventory failure.
                // Do not destroy anything for unique/max-count/other item errors.
                if (storeResult == EQUIP_ERR_INVENTORY_FULL)
                {
                    // Normally one freed slot is sufficient. Allow a few passes
                    // for unusually large incoming stacks, but destroy only one
                    // safe trash stack per pass.
                    for (uint8 pass = 0; pass < 3 && !recoveredBagSpace; ++pass)
                    {
                        Item* bestTrash = nullptr;
                        uint32 bestRank = 999;
                        uint64 bestValue = ~uint64(0);

                        auto considerTrash = [&](Item* candidate)
                        {
                            if (!candidate)
                                return;

                            ItemPrototype const* candidateProto = candidate->GetProto();
                            if (!candidateProto)
                                return;

                            // Explicit user/config keep override.
                            if (HAS_AI_VALUE2("force item usage", candidateProto->ItemId))
                                return;

                            // Never sacrifice green+ equipment/items.
                            if (candidateProto->Quality > ITEM_QUALITY_NORMAL)
                                return;

                            // The chosen future GUID stays, even when a cached usage value is stale.
                            if (ItemUsageValue::IsProtectedGear(bot, candidate) || ItemUsageValue::IsFutureGearKeeper(ai, candidate))
                                return;

                            // QUEST_ITEM_PROTECT_20261024: never sacrifice an item a quest in
                            // the log (INCOMPLETE or COMPLETE, not rewarded) still needs.
                            if (ItemUsageValue::IsQuestItemReserved(bot, candidateProto->ItemId))
                                return;

                            ItemUsage usage = AI_VALUE2_LAZY(
                                ItemUsage,
                                "item usage",
                                ItemQualifier(candidate).GetQualifier());

                            // A duplicate future piece may be dropped.
                            bool const futureExtra = usage == ItemUsage::ITEM_USAGE_FUTURE;

                            uint32 rank = 999;

                            // First choice: grey junk that the item-usage system
                            // considers useless/vendor material.
                            if (candidateProto->Quality == ITEM_QUALITY_POOR &&
                                (usage == ItemUsage::ITEM_USAGE_NONE ||
                                 usage == ItemUsage::ITEM_USAGE_VENDOR ||
                                 futureExtra))
                            {
                                rank = 0;
                            }
                            // Second choice: white items explicitly classified
                            // as vendor material. This excludes QUEST, KEEP,
                            // EQUIP, USE, SKILL, AH, DISENCHANT, etc.
                            else if (candidateProto->Quality <= ITEM_QUALITY_NORMAL &&
                                     (usage == ItemUsage::ITEM_USAGE_VENDOR || futureExtra))
                            {
                                rank = 1;
                            }
                            else
                            {
                                return;
                            }

                            uint64 value =
                                uint64(candidateProto->SellPrice) *
                                uint64(candidate->GetCount());

                            if (!bestTrash ||
                                rank < bestRank ||
                                (rank == bestRank && value < bestValue))
                            {
                                bestTrash = candidate;
                                bestRank = rank;
                                bestValue = value;
                            }
                        };

                        // Backpack.
                        for (int slot = INVENTORY_SLOT_ITEM_START;
                             slot < INVENTORY_SLOT_ITEM_END; ++slot)
                        {
                            considerTrash(
                                bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
                        }

                        // Equipped bags' contents.
                        for (int bagSlot = INVENTORY_SLOT_BAG_START;
                             bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
                        {
                            Bag* bag = (Bag*)bot->GetItemByPos(
                                INVENTORY_SLOT_BAG_0, bagSlot);

                            if (!bag)
                                continue;

                            for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                                considerTrash(bag->GetItemByPos(slot));
                        }

                        if (!bestTrash)
                            break;

                        uint8 trashBag = bestTrash->GetBagSlot();
                        uint8 trashSlot = bestTrash->GetSlot();

                        bot->DestroyItem(trashBag, trashSlot, true);
                        ItemUsageValue::InvalidateFutureGearCache(bot->GetGUIDLow());

                        recoveredBagSpace =
                            canStoreIncoming() == EQUIP_ERR_OK;
                    }
                }
                else if (storeResult == EQUIP_ERR_OK)
                {
                    // The cached "stack space for item" value was stale.
                    recoveredBagSpace = true;
                }
            }

            if (!recoveredBagSpace)
            {
                GoLootLockDiag::Write("store_skip", guid, bot->GetObjectGuid(), version,
                    "reason=inventory item=%u slot=%u", itemid, unsigned(itemindex));
                continue;
            }
        }

        ItemPrototype const *proto = sItemStorage.LookupEntry<ItemPrototype>(itemid);
        if (!proto)
        {
            continue;
        }

        // Resolve the wire loot slot exactly like the core's
        // HandleAutostoreLootItemOpcode(). Unlike GetLootItemInSlot(), this
        // understands per-player quest, FFA and conditional loot mappings.
        loot = sLootMgr.GetLoot(bot, guid);
        if (!isCurrentLoot() || !loot || !loot->GetLootingPlayers().count(bot->GetObjectGuid()))
        {
            traceStore("store_abort", "loot_changed_before_slot");
            return false;
        }

        QuestItem* qitem = nullptr;
        QuestItem* ffaitem = nullptr;
        QuestItem* conditem = nullptr;

        LootItem* lootItem = loot->LootItemInSlot(
            itemindex,
            bot->GetGUIDLow(),
            &qitem,
            &ffaitem,
            &conditem);

        if (!lootItem)
        {
            GoLootLockDiag::Write("store_skip", guid, bot->GetObjectGuid(), version,
                "reason=missing_slot item=%u slot=%u", itemid, unsigned(itemindex));
            continue;
        }

        // Mirror the core HandleAutostoreLootItemOpcode permission checks.
        // Quest items deliberately do NOT use is_blocked as a permission flag;
        // the core uses that field for other quest-loot bookkeeping.
        bool diagAllowedForPlayer =
            lootItem->AllowedForPlayer(bot, loot->GetLootTarget());

        bool noRight =
            !diagAllowedForPlayer ||
            (!qitem && lootItem->is_blocked);

        if (noRight)
        {
            GoLootLockDiag::Write("store_skip", guid, bot->GetObjectGuid(), version,
                "reason=permission item=%u slot=%u", itemid, unsigned(itemindex));
            continue;
        }

        Player* master = ai->GetMaster();
        if (sRandomPlayerbotMgr.IsRandomBot(bot) && master)
        {
            uint32 price = itemcount * ItemUsageValue::GetBotBuyPrice(proto, bot) + gold;
            if (price)
                sRandomPlayerbotMgr.AddTradeDiscount(bot, master, price);
        }

        WorldPacket packet(CMSG_AUTOSTORE_LOOT_ITEM, 1);
        packet << itemindex;
        bot->GetSession()->HandleAutostoreLootItemOpcode(packet);
        ++itemsTaken;
        sLog.outDebug("[BOT LOOT] %s: take item=%u x%u", bot->GetName(), itemid, itemcount);

        if (proto->Quality > ITEM_QUALITY_NORMAL && !urand(0, 50) && ai->HasStrategy("emote", BotState::BOT_STATE_NON_COMBAT)) ai->PlayEmote(TEXTEMOTE_CHEER);
        if (proto->Quality >= ITEM_QUALITY_RARE && !urand(0, 1) && ai->HasStrategy("emote", BotState::BOT_STATE_NON_COMBAT)) ai->PlayEmote(TEXTEMOTE_CHEER);

        if (requester && (ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT) || (requester->GetMapId() != bot->GetMapId() || WorldPosition(requester).sqDistance2d(bot) > (sPlayerbotAIConfig.sightDistance * sPlayerbotAIConfig.sightDistance))))
        {
            std::map<std::string, std::string> args;
            args["%item"] = chat->formatItem(itemQualifier);
            ai->TellPlayerNoFacing(requester, BOT_TEXT2("loot_command", args), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        }

        sPlayerbotAIConfig.logEvent(ai, "StoreLootAction", proto->Name1, std::to_string(proto->ItemId));

        BroadcastHelper::BroadcastLootingItem(ai, bot, proto, itemQualifier);
    }

    if (watchGather && gatherTarget->QuestGatherProgress() > gatherBefore)
        gatherTarget->NoteQuestGatherLoot();

    if (itemsTaken > 0 && guid.IsGameObject())
    {
        if (GameObject* go = ai->GetGameObject(guid))
        {
            if (go->GetGoType() == GAMEOBJECT_TYPE_CHEST && sObjectMgr.IsGameObjectForQuests(go->GetEntry()))
                QuestGatherDiag::CountCollected();
        }
    }

    if (!isCurrentLoot())
    {
        traceStore("store_abort", "context_changed_before_release");
        return false;
    }

    loot = sLootMgr.GetLoot(bot, guid);
    if (!loot || !loot->GetLootingPlayers().count(bot->GetObjectGuid()))
    {
        traceStore("store_abort", "registration_lost_before_release");
        return false;
    }

    AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
    RESET_AI_VALUE(LootObject, "loot target");
    RESET_AI_VALUE2(bool, "should loot object", std::to_string(guid.GetRawValue()));

    // release loot
    if (!p.ShouldFinishConsumableLoot())
    {
        if (isCurrentLoot())
        {
            traceStore("store_release", "processing_finished");
            bot->GetSession()->DoLootRelease(guid);
        }
        else
            traceStore("store_release_skipped", "context_changed");

        ai->AccelerateRespawn(guid);
    }

    GoLootLockDiag::Write("store_end", guid, bot->GetObjectGuid(), version,
        "slots=%u store_requests=%u", unsigned(items), itemsTaken);
    return true;
}

bool StoreLootAction::IsLootAllowed(ItemQualifier& itemQualifier, PlayerbotAI *ai)
{
    AiObjectContext *context = ai->GetAiObjectContext();

    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemQualifier.GetId());
    if (!proto)
        return false;

    // Without a real player in the group, loot everything so the corpse
    // can become fully looted and therefore skinnable.
    if (ai->GetRealPlayersInGroup().empty())
        return true;

    std::set<uint32>& lootItems = AI_VALUE(std::set<uint32>&, "always loot list");
    if (lootItems.find(itemQualifier.GetId()) != lootItems.end())
        return true;

    std::set<uint32>& skipItems = AI_VALUE(std::set<uint32>&, "skip loot list");
    if (skipItems.find(itemQualifier.GetId()) != skipItems.end())
        return false;

    uint32 max = proto->MaxCount;
    if (max > 0 && ai->GetBot()->HasItemCount(itemQualifier.GetId(), max, true))
        return false;

    if (proto->StartQuest)
    {
        if (sPlayerbotAIConfig.syncQuestWithPlayer)
            return false; //Quest is autocomplete for the bot so no item needed.
        else
            return true;
    }

    // ReqItemId and ReqSourceId, matched by item id. Needed so a chest the bot
    // opened is actually emptied. Name search is not used: "Trash" also matches
    // other items and left unlootedCount at 1.
    if (ai->GetBot()->HasQuestForItem(itemQualifier.GetId()))
    {
        Player* master = ai->GetMaster();
        if (master && sPlayerbotAIConfig.syncQuestWithPlayer && master->HasQuestForItem(itemQualifier.GetId()))
            return false; // Master still needs this quest item.

        return true;
    }

    //if (proto->Bonding == BIND_QUEST_ITEM ||  //Still testing if it works ok without these lines.
    //    proto->Bonding == BIND_QUEST_ITEM1 || //Eventually this has to be removed.
    //    proto->Class == ITEM_CLASS_QUEST)
    //{

    bool canLoot = LootStrategyValue::CanLoot(itemQualifier, ai);

    //if (canLoot && proto->Bonding == BIND_WHEN_PICKED_UP && ai->HasActivePlayerMaster())
    //    canLoot = sPlayerbotAIConfig.IsInRandomAccountList(sObjectMgr.GetPlayerAccountIdByGUID(ai->GetBot()->GetObjectGuid()));

    return canLoot;
}

bool ReleaseLootAction::Execute(Event& event)
{
    if (ai->IsRealPlayer())
        return false;

    ObjectGuid const guid = bot->GetLootGuid();
    if (guid)
    {
        uint32 const version = bot->GetLootContextVersion();
        auto const& targets = context->GetValue<std::list<ObjectGuid>>(
            guid.IsGameObject() ? "nearest game objects no los" : "nearest corpses")->Get();
        if (std::find(targets.begin(), targets.end(), guid) != targets.end() &&
            bot->GetLootGuid() == guid && bot->GetLootContextVersion() == version)
            bot->GetSession()->DoLootRelease(guid);
    }

    return true;
}

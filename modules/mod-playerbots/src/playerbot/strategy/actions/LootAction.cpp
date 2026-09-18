
#include "playerbot/playerbot.h"
#include "LootAction.h"

#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/LootStrategyValue.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/SharedValueContext.h"


using namespace ai;

bool LootAction::Execute(Event& event)
{
    if (!AI_VALUE(bool, "has available loot"))
        return false;

    LootObject prevLoot = AI_VALUE(LootObject, "loot target");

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
                    continue;
            }
        }
        lootObject = candidate;
        break;
    }

    if (lootObject.IsEmpty())
        return false;

    bool released = false;
    if (!prevLoot.IsEmpty() && prevLoot.guid != lootObject.guid)
    {
        WorldPacket packet(CMSG_LOOT_RELEASE, 8);
        packet << prevLoot.guid;
        bot->GetSession()->HandleLootReleaseOpcode(packet);
        released = true;
    }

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

bool OpenLootAction::Execute(Event& event)
{
    // TEMPORARY DIAGNOSTIC (eat/drink loot-response investigation, 2026-09-18):
    // log every actual invocation of this action, with the current internal
    // update delay and how long ago the bot last ate/drank, to check whether
    // eating/drinking is preventing OpenLootAction from running at all
    // (as opposed to running but not sending CMSG_LOOT). Read-only; no
    // behavior change.
    {
        time_t lastEatDrink = ai->GetLastEatOrDrinkTime();
        long secsSinceEatDrink = lastEatDrink ? (long)(time(nullptr) - lastEatDrink) : -1;
        sLog.outError("[BOT LOOT EXEC DIAG] %s: OpenLootAction::Execute begin aiInternalUpdateDelay=%u secsSinceLastEatOrDrink=%ld",
            bot->GetName(), ai->GetAIInternalUpdateDelay(), secsSinceEatDrink);
    }

    LootObject lootObject = AI_VALUE(LootObject, "loot target");
    bool result = DoLoot(lootObject);
    if (result)
    {
        AI_VALUE(LootObjectStack*, "available loot")->Remove(lootObject.guid);
        context->GetValue<LootObject>("loot target")->Set(LootObject());
    }
    return result;
}

bool OpenLootAction::DoLoot(LootObject& lootObject)
{
    if (lootObject.IsEmpty())
        return false;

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
        // TEMPORARY DIAGNOSTIC addition (unlooted-corpse investigation): dist3d
        // added alongside the pre-existing dist2d/maxLoot fields, same raw
        // (non-bounding-radius-adjusted) 3D distance the gate above actually
        // tests. Remove the dist3d field/argument once the live trace is
        // complete; the rest of this log line predates this investigation.
        sLog.outError("[BOT LOOT MOVE DIAG] %s: OpenLoot not in 3D loot range (dist2d=%.1f dist3d=%.1f maxLoot=%.1f) guid=%lu opened=0 cleared=0, keep approaching",
            bot->GetName(), sServerFacade.GetDistance2d(bot, creature), bot->GetDistance(creature, SizeFactor::None), bot->GetMaxLootDistance(creature), lootObject.guid.GetRawValue());
        return false;
    }

    // Re-confirm the creature is still a fresh, lootable corpse before sending CMSG_LOOT.
    // The cached UNIT_DYNFLAG_LOOTABLE can lag behind a corpse that has despawned or
    // respawned while the bot was busy chain-killing (corpses age up to 30s in the loot
    // stack). A stale entry makes the server reply with a loot error (DIDNT_KILL) and the
    // bot kneel/abort on a non-corpse. Same predicate LootObjectStack::Refresh uses.
    if (creature && sServerFacade.GetDeathState(creature) != CORPSE)
    {
        // TEMPORARY DIAGNOSTIC (unlooted-corpse investigation): this branch returns false
        // but still clears "loot target"/"available loot" itself -- the one false-return
        // exit that clears despite returning false.
        sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=not-fresh-corpse(deathstate=%d) opened=0 cleared=1",
            bot->GetName(), lootObject.guid.GetRawValue(), (int)sServerFacade.GetDeathState(creature));
        AI_VALUE(LootObjectStack*, "available loot")->Remove(lootObject.guid);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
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
            // TEMPORARY DIAGNOSTIC: returns true here with NO CMSG_LOOT ever sent --
            // OpenLootAction::Execute() will still remove this guid from "available loot"
            // and clear "loot target" because it only checks the true/false return value.
            sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=IsLootPossible-false(lootable,non-skinnable) opened=0 cleared=1(by caller, no CMSG_LOOT sent)",
                bot->GetName(), lootObject.guid.GetRawValue());
            return true;
        }

        sLog.outDebug("[BOT LOOT] %s: loot ctx guid=%lu alive=%d tapped=%d dist2d=%.1f maxLoot=%.1f",
            bot->GetName(), lootObject.guid.GetRawValue(),
            creature->IsAlive() ? 1 : 0, creature->IsTappedBy(bot) ? 1 : 0,
            sServerFacade.GetDistance2d(bot, creature), bot->GetMaxLootDistance(creature));

        // TEMPORARY DIAGNOSTIC: opened=1 here means CMSG_LOOT was actually sent, but
        // cleared=1 happens immediately in the caller (OpenLootAction::Execute) on this
        // return, BEFORE the server has replied with loot contents -- compare timing
        // against any later "StoreLoot REJECTED" line for the same guid.
        sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=sending-CMSG_LOOT opened=1 cleared=1(by caller, before server response) lootDelay=%u",
            bot->GetName(), lootObject.guid.GetRawValue(), sPlayerbotAIConfig.lootDelay);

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

        return true;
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
            sLog.outError(
                "[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu "
                "reason=stale-skill-classification lootSkill=%u creatureSkill=%u "
                "reqSkillValue=%u opened=0 cleared=1(loot target only, kept in available loot)",
                bot->GetName(),
                lootObject.guid.GetRawValue(),
                uint32(lootObject.skillId),
                uint32(skill),
                lootObject.reqSkillValue);
            // Returning true here would make OpenLootAction::Execute() remove this guid
            // from "available loot" (it removes on ANY true, no matter which branch),
            // and nothing would ever add it back -- the corpse's skinning target would
            // be lost for good. Clear only the stale "loot target" cache ourselves and
            // return false instead: Execute() leaves "available loot" untouched on
            // false, so the guid stays in the stack, and the next
            // LootObjectStack::OrderByDistance()/GetLoot() call builds a fresh
            // LootObject for it via Refresh(), which reclassifies it under the
            // creature's *current* required skill (skinning, once
            // UNIT_DYNFLAG_LOOTABLE is gone) instead of the stale one.
            RESET_AI_VALUE(LootObject, "loot target");
            return false;
        }

        // Defensive re-check: the bot may have lost an item/skill requirement
        // since this target was added to the loot stack.
        if (!lootObject.IsLootPossible(bot))
        {
            sLog.outError(
                "[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu "
                "reason=gather-target-no-longer-possible skill=%u reqSkillValue=%u "
                "opened=0 cleared=1(by caller)",
                bot->GetName(),
                lootObject.guid.GetRawValue(),
                uint32(skill),
                lootObject.reqSkillValue);
            return true;
        }

        if (!CanOpenLock(skill, lootObject.reqSkillValue))
        {
            sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=CanOpenLock-false skill=%u reqSkillValue=%u opened=0 cleared=0",
                bot->GetName(), lootObject.guid.GetRawValue(), skill, lootObject.reqSkillValue);
            return false;
        }

        // TEMPORARY DIAGNOSTIC: restructured only to capture the cast result for logging
        // before returning -- return value for every case is identical to before.
        bool casted = false;
        switch (skill)
        {
        case SKILL_ENGINEERING:
            casted = ai->HasSkill(SKILL_ENGINEERING) ? ai->CastSpell(ENGINEERING, creature) : false;
            break;
        case SKILL_HERBALISM:
            casted = ai->HasSkill(SKILL_HERBALISM) ? ai->CastSpell(32605, creature) : false;
            break;
        case SKILL_MINING:
            casted = ai->HasSkill(SKILL_MINING) ? ai->CastSpell(32606, creature) : false;
            break;
        default:
        {
            bool hasSkinning = ai->HasSkill(SKILL_SKINNING);
            uint32 skinValue = bot->GetSkillValue(SKILL_SKINNING);
            bool hasSpell8613 = bot->HasSpell(SKINNING);
            bool hasKnife = bot->HasItemCount(7005, 1);
            bool lootPossibleBefore = lootObject.IsLootPossible(bot);

            SpellCastResult checkResult = SPELL_CAST_OK;
            bool canCast = hasSkinning
                ? ai->CanCastSpell(
                    SKINNING, creature, 0, false, nullptr,
                    false, false, false, &checkResult)
                : false;

            bool moving = sServerFacade.isMoving(bot);
            bool stopped = bot->IsStopped();
            bool standing = bot->IsStandState();

            // Skinning cannot reliably start while the bot is still moving.
            // Stop first and keep the loot target; retry on the next AI tick.
            if (moving)
            {
                sLog.outError(
                    "[BOT SKIN STOP] %s: guid=%lu moving=1 -- stopping before skin cast, target retained",
                    bot->GetName(), lootObject.guid.GetRawValue());
                ai->StopMoving();
                casted = false;
            }
            else
            {
                casted = hasSkinning ? ai->CastSpell(SKINNING, creature) : false;
            }

            sLog.outError(
                "[BOT SKIN DIAG] %s: guid=%lu "
                "hasSkill=%d hasSpell8613=%d skillValue=%u reqSkill=%u "
                "knife=%d lootPossible=%d canCast=%d checkResult=%u "
                "moving=%d stopped=%d standing=%d dist2d=%.2f castResult=%d",
                bot->GetName(),
                lootObject.guid.GetRawValue(),
                hasSkinning ? 1 : 0,
                hasSpell8613 ? 1 : 0,
                skinValue,
                lootObject.reqSkillValue,
                hasKnife ? 1 : 0,
                lootPossibleBefore ? 1 : 0,
                canCast ? 1 : 0,
                (uint32)checkResult,
                moving ? 1 : 0,
                stopped ? 1 : 0,
                standing ? 1 : 0,
                sServerFacade.GetDistance2d(bot, creature),
                casted ? 1 : 0);

            break;
        }
        }

        // castResult=1 means DoLoot returns true here, which makes OpenLootAction::Execute()
        // immediately drop this guid from "available loot" and clear "loot target" on cast
        // *initiation*, not on the gather/skin actually completing.
        sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=skill-gather skill=%u castResult=%d opened=0 cleared=%d(by caller if castResult=1)",
            bot->GetName(), lootObject.guid.GetRawValue(), skill, casted ? 1 : 0, casted ? 1 : 0);
        return casted;
    }

    GameObject* go = ai->GetGameObject(lootObject.guid);
    // TEMPORARY DIAGNOSTIC (unlooted-corpse investigation): every branch above this point
    // that found a non-null Creature returns unconditionally, so reaching here means
    // ai->GetCreature(lootObject.guid) was null -- this proves/disproves whether the live
    // loot targets driving repeated "open loot" selections are actually GameObjects (or an
    // unresolvable guid), which is the one section of DoLoot with no diagnostics yet.
    sLog.outError("[BOT LOOT MOVE DIAG] %s: DoLoot guid=%lu reason=reached-GO-branch(creature=null) go=%d opened=0 cleared=0",
        bot->GetName(), lootObject.guid.GetRawValue(), go ? 1 : 0);

    // TEMPORARY DIAGNOSTIC (Hans, stuck-loot investigation, 2026-09-18): pin down
    // exactly which of the four false-return exits in this GO-branch is actually
    // hit live, now that go=1 is confirmed to mean a real, resolvable GameObject
    // (see the "reached-GO-branch" line above) rather than a vanished object.
    // Purely additive -- every branch below still returns exactly what it did
    // before; this only logs immediately before an existing false-return.
    auto logGoExit = [&](char exitCode, uint32 openingSpellId)
    {
        sLog.outError(
            "[BOT LOOT GO EXIT DIAG] %s: guid=%lu entry=%u exit=%c "
            "distance=%.2f isInUse=%d goState=%d isSpawned=%d skillId=%u openingSpellId=%u",
            bot->GetName(),
            lootObject.guid.GetRawValue(),
            lootObject.guid.GetEntry(),
            exitCode,
            go ? sServerFacade.GetDistance2d(bot, go) : -1.0f,
            go ? (go->IsInUse() ? 1 : 0) : -1,
            go ? (int)go->GetGoState() : -1,
            go ? (sServerFacade.isSpawned(go) ? 1 : 0) : -1,
            uint32(lootObject.skillId),
            openingSpellId);
    };

    if (go && sServerFacade.GetDistance2d(bot, go) > INTERACTION_DISTANCE)
    {
        logGoExit('A', 0);
        return false;
    }

    if (go && (go->IsInUse() || go->GetGoState() == GO_STATE_ACTIVE))
    {
        logGoExit('B', 0);
        return false;
    }

    if (lootObject.skillId == SKILL_MINING)
    {
        bool hasMining = ai->HasSkill(SKILL_MINING);
        bool casted = hasMining ? ai->CastSpell(MINING, bot) : false;
        if (!casted)
            logGoExit('C', 0);
        return casted;
    }

    if (lootObject.skillId == SKILL_HERBALISM)
    {
        // herb-like quest objects
        bool isForQuest = false;
        if (go && sObjectMgr.IsGameObjectForQuests(lootObject.guid.GetEntry()))
        {
            if (go->ActivateToQuest(bot))
            {
                std::list<uint32> lootItems = GAI_VALUE2(std::list<uint32>, "entry loot list", -1*int32(go->GetEntry()));
                isForQuest = !lootItems.empty() || go->GetLootState() != GO_READY;
            }
        }

        if (!isForQuest)
        {
            bool hasHerbalism = ai->HasSkill(SKILL_HERBALISM);
            bool casted = hasHerbalism ? ai->CastSpell(HERB_GATHERING, bot) : false;
            if (!casted)
                logGoExit('C', 0);
            return casted;
        }
    }

    uint32 spellId = GetOpeningSpell(lootObject);
    if (!spellId)
    {
        sLog.outDebug("[BOT LOOT] %s: GO no opening spell, abort", bot->GetName());
        logGoExit('D', spellId);
        return false;
    }

    if (!lootObject.IsLootPossible(bot)) //Clear loot if bot can't loot it.
    {
        sLog.outDebug("[BOT LOOT] %s: GO IsLootPossible=false, clearing", bot->GetName());
        return true;
    }

    sLog.outDebug("[BOT LOOT] %s: GO opening with spell=%u guid=%lu", bot->GetName(), spellId, lootObject.guid.GetRawValue());

    //Keys need to use the key 
    if (spellId == sPlayerbotAIConfig.openGoSpell && go && lootObject.reqItem && bot->HasItemCount(lootObject.reqItem,1,false))
    {
        return ai->DoSpecificAction("use", Event("do loot", chat->formatQItem(lootObject.reqItem) + " " + chat->formatGameobject(go)));
    }

    return ai->CastSpell(spellId, bot);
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
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    WorldPacket p(event.getPacket()); // (8+1+4+1+1+4+4+4+4+4+1)
    ObjectGuid guid;
    uint8 loot_type;
    uint32 gold = 0;
    uint8 items = 0;

    p.rpos(0);
    p >> guid;      // 8 corpse guid
    p >> loot_type; // 1 loot type

    if (p.size() > 10)
    {
        p >> gold;      // 4 money on corpse
        p >> items;     // 1 number of items on corpse
    }
    else
    {
        // Not a loot response but a loot ERROR packet from Player::SendLootError:
        // [guid][uint8 loot_type=0][uint8 errorCode]. A real loot response (even an empty
        // one) always carries the gold + item-count block, so size <= 10 means the server
        // rejected the loot. Decode the trailing error byte so the rejection isn't a mystery.
        uint8 lootError = 0;
        if (p.rpos() < p.size())
            p >> lootError;

        const char* errName =
            lootError == 0 ? "DIDNT_KILL/no-permission" :
            lootError == 4 ? "TOO_FAR" : "other";
        // TEMPORARY DIAGNOSTIC: if the CMSG_LOOT-send at DoLoot already logged
        // cleared=1(by caller), "loot target"/"available loot" for this guid were almost
        // certainly already cleared before this rejection arrived -- this line lets you
        // confirm the request/response race directly from timestamps.
        sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot REJECTED guid=%lu error=%u (%s) opened=0 cleared=1",
            bot->GetName(), guid.GetRawValue(), lootError, errName);

        // Drop the corpse so the bot stops retrying a loot the server won't grant.
        AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    sLog.outDebug("[BOT LOOT] %s: StoreLoot guid=%lu type=%u gold=%u items=%u",
        bot->GetName(), guid.GetRawValue(), loot_type, gold, items);

    bot->SetLootGuid(guid);

    Loot* loot = sLootMgr.GetLoot(bot);

    if (!loot)
    {
        sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu GetLoot returned null, releasing to avoid crouch loop opened=1 cleared=1",
            bot->GetName(), guid.GetRawValue());
        // Release the corpse so the bot stops the loot (kneel) animation instead of staying
        // crouched forever, and drop it from the loot stack so it isn't retried next tick.
        WorldPacket release(CMSG_LOOT_RELEASE, 8);
        release << guid;
        bot->GetSession()->HandleLootReleaseOpcode(release);
        AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    uint32 itemsTaken = 0;

    if (gold > 0)
    {
        WorldPacket packet(CMSG_LOOT_MONEY, 0);
        bot->GetSession()->HandleLootMoneyOpcode(packet);
    }

    for (uint8 i = 0; i < items; ++i)
    {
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
			sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu skip item=%u index=%u (loot slot_type=%u, not normal/owner)",
				bot->GetName(), guid.GetRawValue(), itemid, itemindex, lootslot_type);
			continue;
		}

        if (loot_type != LOOT_SKINNING && !IsLootAllowed(itemQualifier, ai))
        {
            sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu skip item=%u index=%u (IsLootAllowed=false)",
                bot->GetName(), guid.GetRawValue(), itemid, itemindex);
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

                            ItemUsage usage = AI_VALUE2_LAZY(
                                ItemUsage,
                                "item usage",
                                ItemQualifier(candidate).GetQualifier());

                            uint32 rank = 999;

                            // First choice: grey junk that the item-usage system
                            // considers useless/vendor material.
                            if (candidateProto->Quality == ITEM_QUALITY_POOR &&
                                (usage == ItemUsage::ITEM_USAGE_NONE ||
                                 usage == ItemUsage::ITEM_USAGE_VENDOR))
                            {
                                rank = 0;
                            }
                            // Second choice: white items explicitly classified
                            // as vendor material. This excludes QUEST, KEEP,
                            // EQUIP, USE, SKILL, AH, DISENCHANT, etc.
                            else if (candidateProto->Quality <= ITEM_QUALITY_NORMAL &&
                                     usage == ItemUsage::ITEM_USAGE_VENDOR)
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
                continue;
        }

        ItemPrototype const *proto = sItemStorage.LookupEntry<ItemPrototype>(itemid);
        if (!proto)
        {
            sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu skip item=%u index=%u (ItemPrototype lookup failed)",
                bot->GetName(), guid.GetRawValue(), itemid, itemindex);
            continue;
        }

        // Resolve the wire loot slot exactly like the core's
        // HandleAutostoreLootItemOpcode(). Unlike GetLootItemInSlot(), this
        // understands per-player quest, FFA and conditional loot mappings.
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
            uint32 botGuidLow = bot->GetGUIDLow();

            QuestItemMap const& questMap = loot->GetPlayerQuestItems();
            QuestItemMap const& ffaMap = loot->GetPlayerFFAItems();
            QuestItemMap const& condMap = loot->GetPlayerNonQuestNonFFAConditionalItems();

            size_t questSlots = 0;
            size_t ffaSlots = 0;
            size_t condSlots = 0;

            QuestItemMap::const_iterator qitr = questMap.find(botGuidLow);
            if (qitr != questMap.end() && qitr->second)
                questSlots = qitr->second->size();

            QuestItemMap::const_iterator fitr = ffaMap.find(botGuidLow);
            if (fitr != ffaMap.end() && fitr->second)
                ffaSlots = fitr->second->size();

            QuestItemMap::const_iterator citr = condMap.find(botGuidLow);
            if (citr != condMap.end() && citr->second)
                condSlots = citr->second->size();

            sLog.outError(
                "[BOT LOOT MAP DIAG] %s: guid=%lu item=%u index=%u botGuidLow=%u "
                "items.size=%zu questMap=%zu questSlots=%zu "
                "ffaMap=%zu ffaSlots=%zu condMap=%zu condSlots=%zu",
                bot->GetName(),
                guid.GetRawValue(),
                itemid,
                itemindex,
                botGuidLow,
                loot->items.size(),
                questMap.size(),
                questSlots,
                ffaMap.size(),
                ffaSlots,
                condMap.size(),
                condSlots);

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
            sLog.outError(
                "[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu skip item=%u index=%u "
                "(no right: blocked=%u is_looted=%d freeforall=%d "
                "AllowedForPlayer=%d qitem=%d ffaitem=%d conditem=%d)",
                bot->GetName(), guid.GetRawValue(), itemid, itemindex,
                lootItem->is_blocked ? 1 : 0,
                lootItem->is_looted ? 1 : 0,
                lootItem->freeforall ? 1 : 0,
                diagAllowedForPlayer ? 1 : 0,
                qitem ? 1 : 0,
                ffaitem ? 1 : 0,
                conditem ? 1 : 0);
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

    // TEMPORARY DIAGNOSTIC: items offered by the server but 0 taken -- everything got
    // skipped (see per-item skip reasons logged above), yet the corpse is still about to
    // be dropped from "available loot" below as if it were looted.
    if (items > 0 && itemsTaken == 0)
    {
        sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu items_offered=%u items_taken=0 (all skipped, see reasons above) cleared=1",
            bot->GetName(), guid.GetRawValue(), items);
    }

    AI_VALUE(LootObjectStack*, "available loot")->Remove(guid);
    RESET_AI_VALUE(LootObject, "loot target");
    RESET_AI_VALUE2(bool, "should loot object", std::to_string(guid.GetRawValue()));

    sLog.outError("[BOT LOOT MOVE DIAG] %s: StoreLoot guid=%lu items_taken=%u gold=%u opened=1 cleared=1, release sent",
        bot->GetName(), guid.GetRawValue(), itemsTaken, gold);

    // release loot
    WorldPacket packet(CMSG_LOOT_RELEASE, 8);
    packet << guid;
    bot->GetSession()->HandleLootReleaseOpcode(packet);

    ai->AccelerateRespawn(guid);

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

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 entry = ai->GetBot()->GetQuestSlotQuestId(slot);
        Quest const* quest = sObjectMgr.GetQuestTemplate(entry);
        if (!quest)
            continue;

        for (int i = 0; i < 4; i++)
        {
            if (quest->ReqItemId[i] == itemQualifier.GetId())
            {
                if (ai->GetMaster() && sPlayerbotAIConfig.syncQuestWithPlayer)
                    return false; //Quest is autocomplete for the bot so no item needed.

                if (AI_VALUE2(uint32, "item count", proto->Name1) >= quest->ReqItemCount[i])
                    return false;
            }
        }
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
    std::list<ObjectGuid> gos = context->GetValue<std::list<ObjectGuid> >("nearest game objects no los")->Get();
    for (std::list<ObjectGuid>::iterator i = gos.begin(); i != gos.end(); i++)
    {
        WorldPacket packet(CMSG_LOOT_RELEASE, 8);
        packet << *i;
        bot->GetSession()->HandleLootReleaseOpcode(packet);
    }

    std::list<ObjectGuid> corpses = context->GetValue<std::list<ObjectGuid> >("nearest corpses")->Get();
    for (std::list<ObjectGuid>::iterator i = corpses.begin(); i != corpses.end(); i++)
    {
        WorldPacket packet(CMSG_LOOT_RELEASE, 8);
        packet << *i;
        bot->GetSession()->HandleLootReleaseOpcode(packet);
    }

    return true;
}

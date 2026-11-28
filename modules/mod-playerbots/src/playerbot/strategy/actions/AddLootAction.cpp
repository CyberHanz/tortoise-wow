
#include "playerbot/playerbot.h"
#include "AddLootAction.h"

#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"

#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"

#include "playerbot/QuestGatherDiag.h"
#include "playerbot/strategy/actions/DestroyItemAction.h"
#include "playerbot/strategy/values/NearestGameObjects.h"
#include "playerbot/strategy/values/SharedValueContext.h"
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "playerbot/TravelMgr.h"
#include "playerbot/strategy/values/QuestValues.h" // QUEST_GO_LOOT_CONFLICT_FIX_20261107
#include "playerbot/LootSourceDiag.h" // LOOT_SOURCE_DIAG_20261108

using namespace ai;
using namespace MaNGOS;

using namespace ai;

bool AddLootAction::Execute(Event& event)
{
    ObjectGuid guid = event.getObject();
    if (!guid)
        return false;

    return AI_VALUE(LootObjectStack*, "available loot")->Add(guid);
}

bool AddAllLootAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    bool added = false;

    std::string text = event.getParam();

    if (!text.empty())
    {
        std::list<ObjectGuid> objects = ChatHelper::parseGameobjects(text);

        for (auto& guid : objects)
            added |= AddLoot(requester, guid);
    }
    else
    {
        std::list<ObjectGuid> gos = context->GetValue<std::list<ObjectGuid>>("nearest game objects no los")->Get();
        for (std::list<ObjectGuid>::iterator i = gos.begin(); i != gos.end(); i++)
            added |= AddLoot(requester, *i);

        std::list<ObjectGuid> corpses = context->GetValue<std::list<ObjectGuid>>("nearest corpses")->Get();
        for (std::list<ObjectGuid>::iterator i = corpses.begin(); i != corpses.end(); i++)
            added |= AddLoot(requester, *i);
    }

    return added;
}

bool AddLootAction::isUseful()
{
    return true;
}

bool AddAllLootAction::isUseful()
{
    return true;
}

// LOOT_SOURCE_DIAG_20261108: reject reason text for the loot diagnostics.
static char const* LootSourceDiagReason(QuestGatherDiag::Reason reason)
{
    switch (reason)
    {
        case QuestGatherDiag::NoObject:   return "rejected_no_object";
        case QuestGatherDiag::Empty:      return "rejected_empty";
        case QuestGatherDiag::Impossible: return "rejected_not_possible";
        case QuestGatherDiag::Height:     return "rejected_height";
        case QuestGatherDiag::Range:      return "rejected_range";
        case QuestGatherDiag::Hostile:    return "rejected_hostile";
        case QuestGatherDiag::Bags:       return "rejected_bags";
        case QuestGatherDiag::MasterLoot: return "rejected_master_loot";
        case QuestGatherDiag::Excluded:   return "rejected_excluded";
        case QuestGatherDiag::Duplicate:  return "rejected_duplicate";
        case QuestGatherDiag::CantUse:    return "rejected_cant_use";
        default:                          return "rejected_other";
    }
}

bool AddAllLootAction::AddLoot(Player* requester, ObjectGuid guid)
{
    // Null for ordinary loot. The quest action sets questGatherDiag, and each
    // reject below is then one relaxed atomic add.
    auto reject = [this, guid](QuestGatherDiag::Reason reason) -> bool
    {
        if (questGatherDiag)
            QuestGatherDiag::CountReject(reason);
        // LOOT_SOURCE_DIAG_20261108: log only (source corpses, throttled).
        loot_source_diag::LogAddLoot(bot, guid, LootSourceDiagReason(reason));
        return false;
    };

    LootObject loot(bot, guid);

    if (ai->HasStrategy("debug loot", BotState::BOT_STATE_NON_COMBAT))
        loot.Refresh(bot, guid, true);

    WorldObject* wo = loot.GetWorldObject(bot);

    if (!wo)
    {
        wo = ai->GetWorldObject(guid);

        if (!wo)
            ai->TellDebug(requester, "Trying to add loot from " + std::to_string(guid) + " but it doesn't exists.", "debug loot");
        else
            ai->TellDebug(requester, "for trying to add loot from " + ChatHelper::formatWorldobject(wo), "debug loot");

        sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (no lootable WorldObject: corpse not tapped/looted-by-bot or wrong type)",
            bot->GetName(), guid.GetRawValue());
        return reject(QuestGatherDiag::NoObject);
    }
    else
    {
        ai->TellDebug(requester, "Add loot from " + ChatHelper::formatWorldobject(wo), "debug loot");
    }

    if (loot.IsEmpty())
    {
        ai->TellDebug(requester, "Loot object is empty.", "debug loot");
        sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (loot object empty / not lootable-tapped)",
            bot->GetName(), guid.GetRawValue());
        return reject(QuestGatherDiag::Empty);
    }

    if (!loot.IsLootPossible(bot))
    {
        ai->TellDebug(requester, "Looting is not possible.", "debug loot");
        sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (IsLootPossible=false)",
            bot->GetName(), guid.GetRawValue());
        return reject(QuestGatherDiag::Impossible);
    }

    float lootDistanceToUse = sPlayerbotAIConfig.lootDistance;

    Group* group = bot->GetGroup();

    bool isInGroup = group ? true : false;
    bool isInDungeon = bot->GetMap()->IsDungeon();

    if (isInGroup)
    {
        //if is not master looter (and loot is set to MASTER_LOOT)
        //NOTE: They are !unable to loot quests items! too if so
        if (isInDungeon
            && group->GetLootMethod() == LootMethod::MASTER_LOOT
            && group->GetMasterLooterGuid()
            && group->GetMasterLooterGuid() != bot->GetObjectGuid())
        {
            ai->TellDebug(requester, "Not master looter.", "debug loot");
            sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (dungeon MASTER_LOOT, not master looter)",
                bot->GetName(), guid.GetRawValue());
            return reject(QuestGatherDiag::MasterLoot);
        }

        if (ai->IsGroupLeader())
        {
            lootDistanceToUse = sPlayerbotAIConfig.lootDistance;
        }
        else
        {
            if (ai->HasActivePlayerMaster())
            {
                lootDistanceToUse = sPlayerbotAIConfig.groupMemberLootDistanceWithActiveMaster;
            }
            else
            {
                lootDistanceToUse = sPlayerbotAIConfig.groupMemberLootDistance;
            }
        }
    }
    else
    {
        lootDistanceToUse = sPlayerbotAIConfig.lootDistance;
    }

    // Ordinary corpses stay on the interaction-height gate. A quest chest or
    // goober uses the same cap as the horizontal loot distance: INTERACTION_DISTANCE
    // rejected a node on a rise before the bot was close enough to walk up to it.
    // Followers keep their shorter group cap.
    float zLimit = INTERACTION_DISTANCE;
    if (guid.IsGameObject())
    {
        if (GameObject* questGo = ai->GetGameObject(guid))
            if (LootObject::IsQuestGatherTarget(bot, questGo))
                zLimit = lootDistanceToUse;
    }

    float zDiff = (float)fabs(wo->GetPositionZ() - bot->GetPositionZ());
    if (zDiff > zLimit)
    {
        ai->TellDebug(requester, "Object too high or low.", "debug loot");
        sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (z-diff %.1f > %.1f)",
            bot->GetName(), guid.GetRawValue(), zDiff, zLimit);
        return reject(QuestGatherDiag::Height);
    }

    float botDist = sServerFacade.GetDistance2d(bot, wo);
    float masterDist = sServerFacade.GetDistance2d(requester, wo);
    if (sServerFacade.IsDistanceGreaterThan(masterDist, lootDistanceToUse))
    {
        ai->TellDebug(requester, "Outside of loot range: " + std::to_string(lootDistanceToUse), "debug loot");
        sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (range: masterDist=%.1f > cap=%.1f; botDist=%.1f)",
            bot->GetName(), guid.GetRawValue(), masterDist, lootDistanceToUse, botDist);
        return reject(QuestGatherDiag::Range);
    }

    //check hostile units after distance checks, to avoid unnecessary calculations

    if (isInGroup && !ai->IsGroupLeader())
    {
        float MOB_AGGRO_DISTANCE = 30.0f;
        std::list<Unit*> hostiles = ai->GetAllHostileNPCNonPetUnitsAroundWO(wo, MOB_AGGRO_DISTANCE);

        if (hostiles.size() > 0)
        {
            std::ostringstream out;
            out << hostiles.front()->GetName() << " is blocking " << wo->GetName() << ", need to kill it or I will not loot";
            ai->TellError(requester, out.str());
            sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (hostile '%s' within %.0fy of corpse, count=%zu)",
                bot->GetName(), guid.GetRawValue(), hostiles.front()->GetName(), MOB_AGGRO_DISTANCE, hostiles.size());
            return reject(QuestGatherDiag::Hostile);
        }
    }

    uint8 usedBagSpacePercent = AI_VALUE(uint8, "bag space");

    if (usedBagSpacePercent > 99 && !ai->CanLootSomethingFromWO(wo))
    {
        if (ai->HasQuestItemsInWOLootList(wo))
        {
            if (usedBagSpacePercent > 99 && ai->DoSpecificAction("destroy all gray"))
            {
                usedBagSpacePercent = AI_VALUE(uint8, "bag space");
            }

            if (usedBagSpacePercent > 99 && ai->DoSpecificAction("smart destroy item"))
            {
                usedBagSpacePercent = AI_VALUE(uint8, "bag space");
            }

            if (usedBagSpacePercent > 99)
            {
                ai->TellPlayer(requester, "Can not loot quest item, my bags are full", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (bags full, quest item)", bot->GetName(), guid.GetRawValue());
                return reject(QuestGatherDiag::Bags);
            }

        }

        if (usedBagSpacePercent > 99)
        {
            ai->TellError(requester, "There is some loot but I do not have free bag space, so not looting");
            sLog.outDebug("[BOT LOOT] %s: AddLoot reject guid=%lu (bags full)", bot->GetName(), guid.GetRawValue());
            return reject(QuestGatherDiag::Bags);
        }
    }

    bool added = AI_VALUE(LootObjectStack*, "available loot")->Add(guid);
    loot_source_diag::LogAddLoot(bot, guid, added ? "added" : "rejected_duplicate"); // LOOT_SOURCE_DIAG_20261108
    sLog.outDebug("[BOT LOOT] %s: AddLoot queued guid=%lu (botDist=%.1f masterDist=%.1f cap=%.1f added=%d)",
        bot->GetName(), guid.GetRawValue(), botDist, masterDist, lootDistanceToUse, added ? 1 : 0);
    if (questGatherDiag)
    {
        if (added)
            QuestGatherDiag::CountAdded();
        else
            QuestGatherDiag::CountReject(QuestGatherDiag::Duplicate);
    }
    return added;
}

namespace
{
    // TEMPLATE_RANGE_C1_20261025: organic TESTBOTs include sources above the legacy range.
    bool ItemComesFromGameObject(Player* bot, uint32 itemId)
    {
        std::list<int32> drops = template_range::ItemDropSources(bot, itemId);
        for (int32 entry : drops)
            if (entry < 0)
                return true;

        // A quest item with no loot row is often granted by a goober spell.
        // Mob drops always have at least one positive entry, so they stay out.
        if (!drops.empty())
            return false;

        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
        return proto && proto->Class == ITEM_CLASS_QUEST;
    }
}

bool AddQuestObjectLootAction::HasPendingGatherObjective(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;

    for (auto const& entry : bot->getQuestStatusMap())
    {
        QuestStatusData const& status = entry.second;
        if (status.m_status != QUEST_STATUS_INCOMPLETE)
            continue;

        Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
        if (!quest || !quest->IsActive())
            continue;

        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
        {
            // QUEST_GO_LOOT_CONFLICT_FIX_20261107: a gameobject objective done by a
            // key item spell (QuestLockKeyUse link) is not a gather objective.
            // Without this the "nearby quest object" trigger and this scan ran
            // every tick for it at 5.8, above "use quest item" (5.2).
            if (quest->ReqCreatureOrGOId[objective] < 0 && !QuestLockKeyFor(entry.first, uint8(objective)))
            {
                uint32 req = quest->ReqCreatureOrGOCount[objective];
                if (req && status.m_creatureOrGOcount[objective] < req)
                    return true;
            }

            uint32 itemId = quest->ReqItemId[objective];
            uint32 reqItems = quest->ReqItemCount[objective];
            if (!itemId || !reqItems || status.m_itemcount[objective] >= reqItems)
                continue;

            if (ItemComesFromGameObject(bot, itemId))
                return true;
        }
    }

    return false;
}

bool AddQuestObjectLootAction::isUseful()
{
    if (bot->IsTaxiFlying() || bot->IsBeingTeleported())
        return false;

    bool traveling = false;
    if (TravelTarget* target = AI_VALUE(TravelTarget*, "travel target"))
        traveling = target->IsActive();

    if (!traveling && !sServerFacade.isMoving(bot))
        return false;

    return HasPendingGatherObjective(ai);
}

bool AddQuestObjectLootAction::Execute(Event& event)
{
    QuestGatherDiag::CountScanned();
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    // lootDistance, not sightDistance. One cell visit, and only while this
    // action wins a tick. "nearest game objects" stays the 75yd list used
    // elsewhere and is not refreshed here.
    std::list<GameObject*> objects;
    float const range = sPlayerbotAIConfig.lootDistance;
    AnyGameObjectInObjectRangeCheck check(bot, range);
    GameObjectListSearcher<AnyGameObjectInObjectRangeCheck> searcher(objects, check);
    Cell::VisitAllObjects((const WorldObject*)bot, searcher, range);

    bool added = false;
    for (GameObject* go : objects)
    {
        if (!go || !sServerFacade.isSpawned(go) || go->IsInUse())
            continue;

        if (!LootObject::IsQuestGatherTarget(bot, go))
            continue;

        QuestGatherDiag::CountFound();

        if (AI_VALUE(LootObjectStack*, "available loot")->IsQuestObjectExcluded(go->GetObjectGuid()))
        {
            QuestGatherDiag::CountReject(QuestGatherDiag::Excluded);
            continue;
        }

        questGatherDiag = true;
        added |= AddLoot(requester, go->GetObjectGuid());
        questGatherDiag = false;
    }

    return added;
}

bool AddGatheringLootAction::AddLoot(Player* requester, ObjectGuid guid)
{
    LootObject loot(bot, guid);

    WorldObject *wo = loot.GetWorldObject(bot);
    if (loot.IsEmpty() || !wo)
        return false;

    if (!sServerFacade.IsWithinLOSInMap(bot, wo))
        return false;

    if (loot.skillId == SKILL_NONE)
        return false;

    if (!loot.IsLootPossible(bot))
        return false;

    float gatheringDistanceToUse = sPlayerbotAIConfig.gatheringDistance;

    Group* group = bot->GetGroup();

    bool isInGroup = group ? true : false;
    bool isInDungeon = bot->GetMap()->IsDungeon();

    if (isInGroup && !ai->IsGroupLeader())
    {
        if (ai->HasActivePlayerMaster())
        {
            gatheringDistanceToUse = sPlayerbotAIConfig.groupMemberGatheringDistanceWithActiveMaster;
        }
        else
        {
            gatheringDistanceToUse = sPlayerbotAIConfig.groupMemberGatheringDistance;
        }
    }
    else if (ai->IsGroupLeader())
    {
        gatheringDistanceToUse = sPlayerbotAIConfig.gatheringDistance;
    }
    else
    {
        gatheringDistanceToUse = sPlayerbotAIConfig.gatheringDistance;
    }

    if (sServerFacade.IsDistanceGreaterThan(sServerFacade.GetDistance2d(requester, wo), gatheringDistanceToUse))
    {
        return false;
    }

    //check hostile units after distance checks, to avoid unnecessary calculations

    float MOB_AGGRO_DISTANCE = 30.0f;
    std::list<Unit*> hostiles = ai->GetAllHostileNPCNonPetUnitsAroundWO(wo, MOB_AGGRO_DISTANCE);
    std::list<Unit*> strongHostiles;
    for (auto hostile : hostiles)
    {
        if (!(bot->GetLevel() > hostile->GetLevel() + 7))
        {
            strongHostiles.push_back(hostile);
        }
    }

    if (isInGroup && !ai->IsGroupLeader())
    {
        if (hostiles.size() > 0)
        {
            std::ostringstream out;
            out << hostiles.front()->GetName() << " is blocking " << wo->GetName() << ", need to kill it or I will not gather";
            ai->TellError(requester, out.str());
            return false;
        }
    }
    else
    {
        if (strongHostiles.size() > 1)
        {
            std::ostringstream out;
            out << strongHostiles.front()->GetName() << " is blocking " << wo->GetName() << ", need to kill it or I will not gather";
            ai->TellError(requester, out.str());
            return false;
        }
    }

    uint8 usedBagSpacePercent = AI_VALUE(uint8, "bag space");

    if (usedBagSpacePercent > 99 && !ai->CanLootSomethingFromWO(wo))
    {
        if (ai->HasQuestItemsInWOLootList(wo))
        {
            if (usedBagSpacePercent > 99 && ai->DoSpecificAction("destroy all gray"))
            {
                usedBagSpacePercent = AI_VALUE(uint8, "bag space");
            }

            if (usedBagSpacePercent > 99 && ai->DoSpecificAction("smart destroy item"))
            {
                usedBagSpacePercent = AI_VALUE(uint8, "bag space");
            }

            if (usedBagSpacePercent > 99)
            {
                ai->TellPlayer(requester, "Can not loot quest item, my bags are full", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                return false;
            }

        }

        if (usedBagSpacePercent > 99)
        {
            ai->TellError(requester, "There is some loot but I do not have free bag space, so not looting");
            return false;
        }
    }

    return AddAllLootAction::AddLoot(requester, guid);
}

#include "playerbot/playerbot.h"
#include "TravelValues.h"
#include "playerbot/TravelWorkRecovery.h" // TRAVEL_WORK_RECOVERY_20261018
#include "QuestValues.h"
#include "SharedValueContext.h"
#include "BudgetValues.h"
#include "GuildValues.h"
#include "Guild/GuildMgr.h"
#include "VendorValues.h"
#include "ItemUsageValue.h"
#include "playerbot/TemplateRange.h" // TEMPLATE_RANGE_C1_20261025
#include <limits>
#include "playerbot/AmmoRestockPolicy.h"
#include "playerbot/OrganicQuestCycle.h" // QUEST_CITY_GATE_R7_20261024
#include "playerbot/PlayerbotAIConfig.h" // QUEST_CITY_GATE_R7_20261024
#include "playerbot/FacilityTravelLimit.h" // FACILITY_TRAVEL_LIMIT_20261030
#include "playerbot/ClassQuestTrainerPlan.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include "TrainerValues.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include "playerbot/ExplorationQuestTravel.h" // EXPLORATION_QUEST_TRAVEL_FIX_20261106

static_assert(ai::facility_travel::PurposeGenericRpg == (uint32)ai::TravelDestinationPurpose::GenericRpg &&
    ai::facility_travel::PurposeTrainer == (uint32)ai::TravelDestinationPurpose::Trainer &&
    ai::facility_travel::PurposeAH == (uint32)ai::TravelDestinationPurpose::AH &&
    ai::facility_travel::PurposeMail == (uint32)ai::TravelDestinationPurpose::Mail,
    "FacilityTravelLimit.h purpose bits out of date");
#include <algorithm>
#include <unordered_map>

using namespace ai;

static_assert(AmmoRestock::ItemClassWeapon == ITEM_CLASS_WEAPON &&
    AmmoRestock::ItemClassProjectile == ITEM_CLASS_PROJECTILE &&
    AmmoRestock::WeaponBow == ITEM_SUBCLASS_WEAPON_BOW &&
    AmmoRestock::WeaponGun == ITEM_SUBCLASS_WEAPON_GUN &&
    AmmoRestock::WeaponCrossbow == ITEM_SUBCLASS_WEAPON_CROSSBOW &&
    AmmoRestock::ProjectileArrow == ITEM_SUBCLASS_ARROW &&
    AmmoRestock::ProjectileBullet == ITEM_SUBCLASS_BULLET,
    "AmmoRestockPolicy item constants must match the core");

namespace
{
    // Every unlimited vendor offer of arrows or bullets, built once from the
    // shared vendor map (thread-safe static initialisation).
    const std::vector<AmmoRestock::Offer>& AmmoOffers()
    {
        static const std::vector<AmmoRestock::Offer> offers = []()
        {
            std::vector<AmmoRestock::Offer> result;
            VendorMap* vendorMap = GAI_VALUE(VendorMap*, "vendor map");
            if (!vendorMap)
                return result;

            for (auto const& [itemId, vendorEntry] : *vendorMap)
            {
                ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
                if (!proto || proto->Class != ITEM_CLASS_PROJECTILE)
                    continue;

                AmmoRestock::Offer offer;
                offer.itemId = itemId;
                offer.itemClass = proto->Class;
                offer.itemSubclass = proto->SubClass;
                offer.requiredLevel = proto->RequiredLevel;
                offer.stackPrice = proto->BuyPrice;
                offer.vendorEntry = vendorEntry;
                result.push_back(offer);
            }
            return result;
        }();
        return offers;
    }
}

std::vector<int32> ai::HunterAmmoVendorEntries(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot || bot->getClass() != CLASS_HUNTER)
        return {};

    // HUNTER_AMMO_FIX_C2_20261018 (level): no vendor is a possible travel
    // destination below level 5 (RpgTravelDestination::IsPossible), so the
    // search could only fail. See AmmoRestockPolicy.h.
    if (!AmmoRestock::MayTravelForAmmo(bot->GetLevel()))
        return {};

    // HUNTER_AMMO_FIX_C2_20261018 (back-off): ten minutes after a search that
    // found no usable vendor (set in ChooseTravelTargetAction::Execute).
    AiObjectContext* context = ai->GetAiObjectContext();
    int32 const searchFailedAt = AI_VALUE2(int32, "manual int", AmmoRestock::SearchFailedAtValue);
    if (AmmoRestock::SearchBackoffActive(searchFailedAt > 0 ? uint32(searchFailedAt) : 0u, uint32(time(nullptr))))
        return {};

    Item* ranged = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
    uint32 const ammoSubclass = ranged ?
        AmmoRestock::AmmoSubclassForWeapon(ranged->GetProto()->Class, ranged->GetProto()->SubClass) : 0;
    bool const itemCheat = ai->HasCheat(BotCheatMask::item);

    if (!AmmoRestock::NeedsRestock(true, itemCheat, ammoSubclass, 0))
        return {};

    uint32 count = 0;
    for (Item* item : ai->GetInventoryItems())
    {
        ItemPrototype const* proto = item ? item->GetProto() : nullptr;
        if (proto && proto->Class == ITEM_CLASS_PROJECTILE && proto->SubClass == ammoSubclass)
            count += item->GetCount();
    }

    if (!AmmoRestock::NeedsRestock(true, itemCheat, ammoSubclass, count))
        return {};

    uint32 const ammoMoney = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::ammo);
    uint32 const gearMoney = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::gear);

    // Only offers the existing buy path will actually take: the same item
    // usage and budget as VendorHasUsefulItemValue / BuyAction. AMMO uses the
    // ammo budget; a different ammunition than the equipped one is EQUIP and
    // uses the gear budget. Anything else is skipped, so the bot is never
    // sent to a vendor it would then leave without buying.
    std::unordered_map<uint32, bool> buyable;
    std::vector<AmmoRestock::Offer> offers;
    for (AmmoRestock::Offer const& offer : AmmoOffers())
    {
        if (!AmmoRestock::IsUsableAmmo(offer, ammoSubclass, bot->GetLevel()))
            continue;

        auto known = buyable.find(offer.itemId);
        if (known == buyable.end())
        {
            ItemUsage const usage = AI_VALUE2(ItemUsage, "item usage", offer.itemId);
            bool ok = false;
            if (usage == ItemUsage::ITEM_USAGE_AMMO)
                ok = offer.stackPrice <= ammoMoney;
            else if (usage == ItemUsage::ITEM_USAGE_EQUIP)
                ok = offer.stackPrice <= gearMoney;
            known = buyable.emplace(offer.itemId, ok).first;
        }

        if (known->second)
            offers.push_back(offer);
    }

    std::vector<int32_t> const vendors = AmmoRestock::SelectVendors(offers, ammoSubclass, bot->GetLevel(), std::max(ammoMoney, gearMoney));
    return std::vector<int32>(vendors.begin(), vendors.end());
}

EntryGuidps EntryGuidpsValue::Calculate()
{
    EntryGuidps guidps;

    for (auto& creatureDataPair : WorldPosition().getCreaturesNear())
    {
        AsyncGuidPosition aGuidP(creatureDataPair);
        if (aGuidP.isValid() && !aGuidP.IsEventUnspawned())
        {
            aGuidP.FetchArea();
            guidps[aGuidP.GetEntry()].push_back(aGuidP);
        }
    }

    for (auto& goDataPair : WorldPosition().getGameObjectsNear())
    {
        AsyncGuidPosition aGuidP(goDataPair);
        if (aGuidP.isValid() && !aGuidP.IsEventUnspawned())
        {
            aGuidP.FetchArea();
            guidps[-((int32)aGuidP.GetEntry())].push_back(aGuidP);
        }
    }

    // EXPLORATION_QUEST_TRAVEL_FIX_20261106: positions for areatrigger quest
    // objectives (same EntryForAreaTrigger keys as EntryQuestRelationMapValue).
    // EXPLORATION_QUEST_TRAVEL_FIX2_20261106: not HIGHGUID_GAMEOBJECT (that
    // made QuestGameObjectPointReady treat triggers as missing GOs). Synthetic
    // non-GO raw, unique per triggerId; coords unchanged for navigation.
    for (auto const& atPair : sObjectMgr.GetAreaTriggersMap())
    {
        uint32 const triggerId = atPair.first;
        if (!exploration_quest_travel::TriggerIdFitsEntry(triggerId))
            continue;
        if (!sObjectMgr.GetQuestForAreaTrigger(triggerId))
            continue;
        AreaTriggerEntry const& at = atPair.second;
        WorldPosition pos(at.mapid, at.x, at.y, at.z, 0.0f);
        AsyncGuidPosition aGuidP(GuidPosition(
            exploration_quest_travel::TravelGuidRawForAreaTrigger(triggerId), pos));
        aGuidP.FetchArea();
        guidps[exploration_quest_travel::EntryForAreaTrigger(triggerId)].push_back(aGuidP);
    }

    return guidps;
}

EntryTravelPurposeMap EntryTravelPurposeMapValue::Calculate()
{
    EntryQuestRelationMap relationMap = GAI_VALUE(EntryQuestRelationMap, "entry quest relation");
    EntryGuidps guidpMap = GAI_VALUE(EntryGuidps, "entry guidps");

    EntryTravelPurposeMap entryPurposeMap;

    std::vector<NPCFlags> allowedNpcFlags;

    allowedNpcFlags.push_back(UNIT_NPC_FLAG_INNKEEPER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_GOSSIP);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_QUESTGIVER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_FLIGHTMASTER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_BANKER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_AUCTIONEER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_STABLEMASTER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_PETITIONER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_TABARDDESIGNER);

    allowedNpcFlags.push_back(UNIT_NPC_FLAG_TRAINER);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_VENDOR);
    allowedNpcFlags.push_back(UNIT_NPC_FLAG_REPAIR);

    std::unordered_map<NPCFlags, TravelDestinationPurpose> npcPurposeMap =
    {
        { UNIT_NPC_FLAG_REPAIR, TravelDestinationPurpose::Repair },
        { UNIT_NPC_FLAG_VENDOR, TravelDestinationPurpose::Vendor },
        { UNIT_NPC_FLAG_TRAINER, TravelDestinationPurpose::Trainer },
        { UNIT_NPC_FLAG_AUCTIONEER, TravelDestinationPurpose::AH }
    };

    // TEMPLATE_RANGE_C1_20261025: the default map walks the legacy RNDBOT range
    // exactly as before (same ids, same order); the extension walks only the
    // existing templates at or above that threshold.
    std::vector<uint32> creatureEntries;
    if (!extension)
    {
        creatureEntries.reserve(sCreatureStorage.GetLegacyMaxEntry());
        for (uint32 entry = 0; entry < sCreatureStorage.GetLegacyMaxEntry(); ++entry)
            creatureEntries.push_back(entry);
    }
    else
        creatureEntries = template_range::ExtensionEntries(sCreatureStorage.GetEntries(), sCreatureStorage.GetLegacyMaxEntry());

    for (uint32 entry : creatureEntries)
    {
        CreatureInfo const* cInfo = sCreatureStorage.LookupEntry<CreatureInfo>(entry);

        if (!cInfo)
            continue;

        if (cInfo->ExtraFlags & CREATURE_EXTRA_FLAG_INVISIBLE)
            continue;

        DestinationPurose purpose = 0;

        if(relationMap.find(entry) != relationMap.end())
            for(auto& [questId, questFlag] : relationMap.at(entry))
                purpose |= questFlag;

        for (auto& flag : allowedNpcFlags)
        {
            if ((cInfo->NpcFlags & flag) != 0)
            {
                purpose |= (uint32)TravelDestinationPurpose::GenericRpg;
                break;
            }
        }

        for (auto& [flag, flagPurpose] : npcPurposeMap)
        {
            if ((cInfo->NpcFlags & flag) != 0)
            {
                purpose |= (uint32)flagPurpose;
            }
        }


        if (cInfo->MinLootGold > 0)
        {
            purpose |= (uint32)TravelDestinationPurpose::Grind;
        }
        else  //Added these specifically because dk start mobs drop no money but have sellable loot.
        {
            switch (entry)
            {
                case 28611: //Scarlet Captain           1
                case 28530: //Scarlet Commander         2
                case 28936: //Scarlet Commander         4
                case 29000: //Scarlet Commander Rodrick 4
                case 28529: //Scarlet Crusader          2
                case 28940: //Scarlet Crusader          4
                case 28609: //Scarlet Infantryman       1
                case 28610: //Scarlet Marksman          4
                case 28608: //Scarlet Medic             1
                case 28819: //Scarlet Miner             1
                case 28822: //Scarlet Miner             1
                case 28557: //Scarlet Peasant           1
                case 28594: //Scarlet Preacher          2
                case 28939: //Scarlet Preacher          4
                    purpose |= (uint32)TravelDestinationPurpose::Grind;
                    break;
            }
        }

        if (cInfo->Rank == CREATURE_ELITE_ELITE || cInfo->Rank == CREATURE_ELITE_RAREELITE || cInfo->Rank == CREATURE_ELITE_WORLDBOSS || cInfo->Rank == CREATURE_ELITE_RARE)
        {
            if (cInfo->Rank == 1)
            {
                if (guidpMap[entry].size() == 1)
                    purpose |= (uint32)TravelDestinationPurpose::Boss;
            }
            else
                purpose |= (uint32)TravelDestinationPurpose::Boss;
        }

        if (cInfo->SkinningLootId && cInfo->GetRequiredLootSkill() == SKILL_SKINNING)
        {
            purpose |= (uint32)TravelDestinationPurpose::GatherSkinning;
        }

        if (uint32 skillId = SkillIdToGatherEntry(entry))
        {
            if (skillId == SKILL_SKINNING)
                purpose |= (uint32)TravelDestinationPurpose::GatherSkinning;
            if (skillId == SKILL_MINING)
                purpose |= (uint32)TravelDestinationPurpose::GatherMining;
            if (skillId == SKILL_HERBALISM)
                purpose |= (uint32)TravelDestinationPurpose::GatherHerbalism;
        }

        if (purpose > 0)
            entryPurposeMap[entry] = purpose;
    }

    std::vector<uint32> goEntries;
    if (!extension)
    {
        goEntries.reserve(sGOStorage.GetLegacyMaxEntry());
        for (uint32 entry = 0; entry < sGOStorage.GetLegacyMaxEntry(); ++entry)
            goEntries.push_back(entry);
    }
    else
        goEntries = template_range::ExtensionEntries(sGOStorage.GetEntries(), sGOStorage.GetLegacyMaxEntry());

    for (uint32 entry : goEntries)
    {
        if (entry > uint32(std::numeric_limits<int32>::max()))
            continue;

        GameObjectInfo const* gInfo = sObjectMgr.GetGameObjectInfo(entry);

        if (!gInfo)
            continue;

        // Penqle's GameObjectInfo has no ExtraFlags (cmangos uses it for invisible
        // markers; the bot is checking a creature flag here — likely a bot-side
        // bug). Skip the invisibility check; harmless until a host hook lands.

        uint32 purpose = 0;

        DestinationEntry goEntry = entry * -1;

        if (relationMap.find(goEntry) != relationMap.end())
            for (auto& [questId, questFlag] : relationMap.at(goEntry))
                purpose |= questFlag;

        std::vector<GameobjectTypes> allowedGoTypes;

        allowedGoTypes.push_back(GAMEOBJECT_TYPE_MAILBOX);

        for (auto type : allowedGoTypes)
        {
            if (gInfo->type == type)
            {
                purpose |= (uint32)TravelDestinationPurpose::Mail;
                break;
            }
        }

        if (uint32 skillId = SkillIdToGatherEntry(goEntry))
        {
            if (skillId == SKILL_SKINNING)
                purpose |= (uint32)TravelDestinationPurpose::GatherSkinning;
            if (skillId == SKILL_MINING)
                purpose |= (uint32)TravelDestinationPurpose::GatherMining;
            if (skillId == SKILL_HERBALISM)
                purpose |= (uint32)TravelDestinationPurpose::GatherHerbalism;
        }

        if (purpose > 0)
            entryPurposeMap[goEntry] = purpose;
    }

    return entryPurposeMap;
}

uint32 EntryTravelPurposeMapValue::SkillIdToGatherEntry(int32 entry)
{
    if (entry > 0)
    {
        CreatureInfo const* cInfo = sCreatureStorage.LookupEntry<CreatureInfo>(entry);

        if (!cInfo->SkinningLootId)
            return 0;

        return cInfo->GetRequiredLootSkill();
    }
    else
    {
        GameObjectInfo const* gInfo = sObjectMgr.GetGameObjectInfo(entry * -1);

        if (uint32 lockId = gInfo->GetLockId())
        {
            LockEntry const* lockInfo = sLockStore.LookupEntry(lockId);
            if (lockInfo)
            {
                uint32 skillId = SKILL_NONE;

                for (int i = 0; i < 8; ++i)
                {
                    if (lockInfo->Type[i] != LOCK_KEY_SKILL)
                        continue;

                    if (SkillByLockType(LockType(lockInfo->Index[i])) == 0)
                        continue;

                    return SkillByLockType(LockType(lockInfo->Index[i]));
                }
            }
        }
    }

    return 0;
}

// REPAIR_CHECK_DIAG_20261030: logging only, no behaviour. In 15 hours of
// live logs (29/30 Oct) no TESTBOT repaired (0 RepairAllAction, 0 Repair
// trips) while deaths and spirit healers cost durability. Which gate stops
// it is not visible in any log, so an organic TESTBOT writes one
// bot_events.csv line with every value the repair path reads: every 10
// minutes while "should repair" is true, otherwise once per hour (so the
// durability spread and the fact that this check runs at all are visible).
// bot_events.csv is used because the LOG_BOT_DIAG file was not written in
// the current runs.
static void LogRepairCheck(PlayerbotAI* ai, Player* bot)
{
    if (!sPlayerbotAIConfig.repairCheckLog || !bot->GetSession())
        return;

    AiObjectContext* context = ai->GetAiObjectContext();
    uint32 const now = WorldTimer::getMSTime();
    uint32 const last = uint32(AI_VALUE2(int32, "manual int", "repair check ms"));
    uint32 const elapsed = last ? WorldTimer::getMSTimeDiff(last, now) : 0xFFFFFFFFu;
    if (elapsed < 10 * MINUTE * IN_MILLISECONDS)
        return;

    bool const shouldRepair = AI_VALUE(bool, "should repair");
    if (!shouldRepair && elapsed < HOUR * IN_MILLISECONDS)
        return;

    if (!sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
        return;

    SET_AI_VALUE2(int32, "manual int", "repair check ms", int32(now ? now : 1));

    std::ostringstream gates;
    gates << "dur=" << uint32(AI_VALUE(uint8, "durability"))
          << " low=" << uint32(AI_VALUE(uint8, "lowest durability"))
          << " inv=" << uint32(AI_VALUE(uint8, "durability inventory"))
          << " money=" << bot->GetMoney()
          << " mincost=" << AI_VALUE(uint32, "min repair cost")
          << " free=" << AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::repair);

    std::ostringstream result;
    result << "should=" << shouldRepair
           << " can=" << AI_VALUE(bool, "can repair")
           << " maint=" << AI_VALUE2(bool, "has strategy", "rpg maintenance")
           << " freestrat=" << AI_VALUE2(bool, "has strategy", "free")
           << " following=" << AI_VALUE(bool, "following party")
           << " groupor=" << AI_VALUE2(bool, "group or", "should repair,can repair,following party");

    sPlayerbotAIConfig.logEvent(ai, "RepairCheck", gates.str(), result.str());
}

bool NeedTravelPurposeValue::Calculate()
{
    TravelDestinationPurpose purpose = TravelDestinationPurpose(stoi(getQualifier()));

    const std::map<TravelDestinationPurpose, SkillType> gatheringSkills =
    { {TravelDestinationPurpose::GatherFishing, SKILL_FISHING}
        , {TravelDestinationPurpose::GatherSkinning, SKILL_SKINNING}
        , {TravelDestinationPurpose::GatherMining, SKILL_MINING}
        , {TravelDestinationPurpose::GatherHerbalism, SKILL_HERBALISM}
    };

    SkillType skill;

    switch (purpose)
    {
    case TravelDestinationPurpose::Repair:
        LogRepairCheck(ai, bot); // REPAIR_CHECK_DIAG_20261030 (logging only)
        if (AI_VALUE2(bool, "group or", "should repair,can repair,following party"))
            return true;
        if (AI_VALUE2(bool, "has strategy", "free") && AI_VALUE(bool, "should repair") && AI_VALUE(bool, "can repair"))
            return true;
        break;
    case TravelDestinationPurpose::Vendor:
        if (AI_VALUE2(bool, "group or", "should sell,can sell,following party"))
            return true;
        if (AI_VALUE2(bool, "has strategy", "free") && AI_VALUE(bool, "should sell") && AI_VALUE(bool, "can sell"))
            return true;
        break;
    case TravelDestinationPurpose::AH:
        if (AI_VALUE2(bool, "group or", "should ah sell,can ah sell,following party"))
            return true;
        if (AI_VALUE2(bool, "has strategy", "free") && AI_VALUE(bool, "should ah sell") && AI_VALUE(bool, "can ah sell"))
            return true;
        break;
    case TravelDestinationPurpose::GatherFishing:
        if (!AI_VALUE2(bool, "has strategy", "tfish"))
            return false;
    case TravelDestinationPurpose::GatherSkinning:
    case TravelDestinationPurpose::GatherMining:
    case TravelDestinationPurpose::GatherHerbalism:
        skill = gatheringSkills.at(purpose);
        if (bot->GetSkillValue(skill) < std::min(bot->GetSkillMax(skill), bot->GetSkillMaxForLevel(bot)))
        {
            return true;
        }

        return false;
    case TravelDestinationPurpose::Boss:
        return AI_VALUE(bool, "can fight boss");
    case TravelDestinationPurpose::Mail:
        return AI_VALUE(bool, "can get mail") && AI_VALUE(bool, "should get mail");
    case TravelDestinationPurpose::Explore:
        return ai->HasStrategy("explore", BotState::BOT_STATE_NON_COMBAT);    
    case TravelDestinationPurpose::GenericRpg:
    {
        uint32 rpgPhase = ai->GetFixedBotNumber(BotTypeNumber::RPG_PHASE_NUMBER, 60, 1);

        if (rpgPhase < 15) //Only last 45 minutes of the hour allow generic rpg.
            return false;

        return !AI_VALUE2(bool, "manual bool", "is travel refresh");
    }
    case TravelDestinationPurpose::Grind:
    {
        uint32 rpgPhase = ai->GetFixedBotNumber(BotTypeNumber::RPG_PHASE_NUMBER, 60, 1);

        if (rpgPhase > 45) //Only first 45 minutes of the hour allow generic grind.
            return false;

        return !AI_VALUE2(bool, "manual bool", "is travel refresh");
    }
    default:
        return false;
    }

    return false;
}

bool ShouldTravelNamedValue::Calculate()
{
    std::string name = getQualifier();

    WorldPosition botPos(bot);

    if (name == "city")
    {
        if (bot->GetLevel() <= 5)
            return false;

        if (!botPos.isOverworld())
            return false;

        uint32 rpgPhase = ai->GetFixedBotNumber(BotTypeNumber::RPG_PHASE_NUMBER, 60, 1);

        if (rpgPhase > 20) //Only first 20 minutes of the hour allow generic city pvp without reason.
            return false;

        if (AI_VALUE2(bool, "manual bool", "is travel refresh"))
            return false;

        // QUEST_CITY_GATE_R7_20261024 (OrganicQuestCycle.h): organic TESTBOT
        // without a real player master. Below the level nothing else is read;
        // the quest log (20 slots) only when no hand-in is waiting.
        if (!ai->HasRealPlayerMaster() && bot->GetSession() &&
            sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
        {
            uint32 const level = bot->GetLevel();
            bool const turnIn = level >= organic_quest::ORGANIC_CITY_MIN_LEVEL && AI_VALUE(bool, "has quest to turn in");
            bool openWork = false;
            if (level >= organic_quest::ORGANIC_CITY_MIN_LEVEL && !turnIn &&
                !AI_VALUE2(bool, "no active travel destinations", "quest"))
            {
                for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE && !openWork; ++slot)
                {
                    uint32 const questId = bot->GetQuestSlotQuestId(slot);
                    openWork = questId && bot->GetQuestStatus(questId) == QUEST_STATUS_INCOMPLETE;
                }
            }

            if (!organic_quest::AllowCityTrip(true, level, turnIn, openWork))
                return false;
        }

        return true;
    }
    else if (name == "pvp")
    {
        if (bot->GetLevel() <= 50)
            return false;

        int32 rpgStyle = AI_VALUE2(int32, "manual saved int", "rpg style override");

        if (rpgStyle < 0)
            rpgStyle = ai->GetFixedBotNumber(BotTypeNumber::RPG_STYLE_NUMBER, 100);

        if (rpgStyle > 10) //Only 10% of the bots like to go to world-pvp.
            return false;

        uint32 rpgPhase = ai->GetFixedBotNumber(BotTypeNumber::RPG_PHASE_NUMBER, 60, 1);

        if (rpgPhase > 15) //Only first 15 minutes of the hour allow world pvp.
            return false;

        if (!botPos.isOverworld())
            return false;

        return true;
    }
    else if (name == "guild meeting")
    {
        if (!bot->GetGuildId())
            return false;

        Guild* guild = sGuildMgr.GetGuildById(bot->GetGuildId());
        if (!guild)
            return false;

        std::string motd = guild->GetMOTD();
        if (motd.empty()) 
            return false;

        // Parse guild MOTD for the meeting time.
        // Meeting: <location> <start time> <end time>
        auto pos = motd.find("Meeting:");
        if (pos == std::string::npos)
            return false;

        std::string body = motd.substr(pos + 8);
        std::vector<std::string> tokens;
        { std::istringstream iss(body); std::string t; while (iss >> t) tokens.push_back(t); }
        if (tokens.size() < 3)
            return false;

        auto parseTime = [](const std::string& tok, int& h, int& m) -> bool {
            auto colon = tok.find(':');
            if (colon == std::string::npos) return false;
            h = std::stoi(tok.substr(0, colon));
            std::string rest = tok.substr(colon + 1);
            std::string digits, suffix;
            for (char c : rest) { if (std::isdigit(c)) digits += c; else suffix += (char)toupper(c); }
            m = std::stoi(digits);
            if (h < 0 || h > 23 || m < 0 || m > 59) return false;
            if (suffix == "PM" && h != 12) h += 12;
            if (suffix == "AM" && h == 12) h = 0;
            return true;
        };

        int sh, sm, eh, em;
        if (!parseTime(tokens[tokens.size() - 2], sh, sm)) return false;
        if (!parseTime(tokens[tokens.size() - 1], eh, em)) return false;

        time_t now = time(nullptr);
        tm local = *localtime(&now);
        tm startTm = local; startTm.tm_hour = sh; startTm.tm_min = sm; startTm.tm_sec = 0;
        tm endTm = local;   endTm.tm_hour = eh;   endTm.tm_min = em;   endTm.tm_sec = 0;
        time_t start = mktime(&startTm);
        time_t end = mktime(&endTm);
        if (end < start) end += 24 * 3600;

        return (now >= start - 30 * 60) && (now <= end);
    }
    else if (name == "guild order")
    {
        return AI_VALUE(bool, "has guild travel order");
    }
    else if (name == "reagent vendor")
    {
        return AI_VALUE(bool, "needs profession reagents");
    }
    else if (name == "ammo vendor")
    {
        return !HunterAmmoVendorEntries(ai).empty();
    }
    else if (name == "mount")
    {
        if (AI_VALUE(bool, "can buy mount"))
            return true;

        return false;
    }
    else if (name.find("trainer") == 0)
    {
        if (ai->HasRealPlayerMaster())
            return false;

        TrainerType trainerType = TRAINER_TYPE_CLASS;
        NeedMoneyFor budgetType = NeedMoneyFor::spells;

        if (name == "trainer mount")
        {
            trainerType = TRAINER_TYPE_MOUNTS;
            budgetType = NeedMoneyFor::mount; //Only train mounts when you can actually buy mount
        }
        if (name == "trainer trade")
        {
            trainerType = TRAINER_TYPE_TRADESKILLS;
            budgetType = NeedMoneyFor::skilltraining;
        }
        if (name == "trainer pet")
        {
            trainerType = TRAINER_TYPE_PETS;
            budgetType = NeedMoneyFor::anything;
        }

        // FACILITY_TRAVEL_LIMIT_20261030: "train cost" counts the spells of every
        // trainer in the world. When the last search (within
        // FacilityTravel.MaxDistance) found no trainer for them, a low organic
        // bot does not want this trip again before the back-off ends.
        if (sPlayerbotAIConfig.facilityTravel.enabled && bot->GetSession() &&
            facility_travel::LimitApplies(sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()),
                ai->HasActivePlayerMaster(), bot->GetLevel(), facility_travel::EffectiveConfig(bot->GetLevel(), sPlayerbotAIConfig.facilityTravel))) // TESTBOT_LEVELING_V1_20261031
        {
            int32 const failedAt = AI_VALUE2(int32, "manual int", facility_travel::BackoffValueName(name));
            if (facility_travel::BackoffActive(failedAt > 0 ? uint32(failedAt) : 0u, uint32(time(nullptr)), sPlayerbotAIConfig.facilityTravel))
                return false;
        }

        if (AI_VALUE2(uint32, "train cost", trainerType) == 0) //Has nothing to train
            return false;

        // CLASS_QUEST_TRAINER_PLAN_20261121: one rank the bot can pay for is
        // enough to visit a class trainer. Learn() still skips the ranks
        // that cost more than the money left for spells. Mount, trade and
        // pet trainers keep the full-budget check.
        if (trainerType == TRAINER_TYPE_CLASS)
        {
            uint32 const money = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::spells);
            uint32 affordable = 0;
            uint32 cheapest = 0;
            CountAffordableTrainerSpells(ai, trainerType, money, affordable, cheapest);
            return class_quest_trainer::CanAffordPartialTraining(money, cheapest, affordable);
        }

        if (!AI_VALUE2(bool, "has all money for", (uint32)budgetType))
            return false;

        return true;
    }

    return false;
}

bool TravelTargetActiveValue::Calculate() 
{
    return AI_VALUE(TravelTarget*, "travel target")->IsActive();
};

bool TravelTargetReadyValue::Calculate()
{
    return AI_VALUE(TravelTarget*, "leader travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_READY;
};

bool TravelTargetTravelingValue::Calculate()
{
    return AI_VALUE(TravelTarget*, "leader travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL;
};

bool TravelTargetTimedOutValue::Calculate()
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target)
        return false;

    TravelStatus const status = target->GetStatus();
    if (travel_work_recovery::IsExpiredTimedStatus(
        status == TravelStatus::TRAVEL_STATUS_WORK || status == TravelStatus::TRAVEL_STATUS_COOLDOWN,
        target->GetTimeLeft()))
        return true;

    // Inactive READY, or a READY/TRAVEL MoveTo will not finish. Other
    // statuses stay the two field reads above.
    return target->NeedsReadyRelease() || target->NeedsLeashedRelease();
}

bool TravelTargetWorkingValue::Calculate()
{
    return AI_VALUE(TravelTarget*, "leader travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK;
};

bool ClassTrainerTravelValue::Calculate()
{
    if (!sRandomPlayerbotMgr.IsFreeBot(bot) || ai->HasRealPlayerMaster())
        return false;

    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target || !target->IsClassTrainerTravel())
        return false;

    TravelStatus const status = target->GetStatus();
    // WORK stays included so follow does not pull the bot off the NPC
    // before TrainerAction buys the spells. The move action itself stops.
    return status == TravelStatus::TRAVEL_STATUS_TRAVEL
        || status == TravelStatus::TRAVEL_STATUS_READY
        || status == TravelStatus::TRAVEL_STATUS_WORK;
}

bool QuestStageActiveValue::Calculate()
{
    uint32 questId = getMultiQualifierInt(getQualifier(), 0, ",");
    TravelDestinationPurpose purpose = (TravelDestinationPurpose)getMultiQualifierInt(getQualifier(), 1, ",");

    uint32 objective = 0;

    switch (purpose)
    {
    case TravelDestinationPurpose::QuestGiver:
        if (bot->HasQuest(questId))
            return false;
        break;
    case TravelDestinationPurpose::QuestTaker:
        // CanCompleteQuest answers "could this quest still flip to complete", and
        // the core returns false the moment it has - "not allow re-complete quest".
        // Asking it here threw away exactly the quests that were ready to hand in,
        // leaving only the brief window where the objectives are met but the status
        // has not been updated yet. Bots that missed that window carried the quest
        // forever: ten characters followed from level 1 accumulated 25 completed
        // quests between them without a single QuestTravelToTaker event.
        if (bot->GetQuestRewardStatus(questId))
            return false;
        if (bot->GetQuestStatus(questId) != QUEST_STATUS_COMPLETE && !bot->CanCompleteQuest(questId))
            return false;
        break;
    case TravelDestinationPurpose::QuestObjective1:
        objective = 1;
        break;
    case TravelDestinationPurpose::QuestObjective2:
        objective = 2;
        break;
    case TravelDestinationPurpose::QuestObjective3:
        objective = 3;
        break;
    case TravelDestinationPurpose::QuestObjective4:
        objective = 4;
        break;
    }

    if (objective)
    {
        // NEED_QUEST_OBJECTIVE_SPLIT_20261106: QuestObjective1 stays active for
        // AT destinations while !m_explored even when concrete need is false.
        bool const needIndex = AI_VALUE2(bool, "need quest objective",
            "{" + std::to_string(questId) + "," + std::to_string(objective - 1) + "}");
        if (!needIndex)
        {
            if (purpose != TravelDestinationPurpose::QuestObjective1)
                return false;
            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
            auto const st = bot->getQuestStatusMap().find(questId);
            if (!quest || st == bot->getQuestStatusMap().end() ||
                !exploration_quest_travel::FetchQuestObjective1ForExplore(
                    exploration_quest_travel::NeedsExploreObjective(
                        quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
                        st->second.m_status == QUEST_STATUS_INCOMPLETE,
                        st->second.m_explored)))
                return false;
        }
    }

    return true;
}
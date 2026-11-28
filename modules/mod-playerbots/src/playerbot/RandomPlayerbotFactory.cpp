#include <set>
#include "Config/Config.h"

#include "playerbot/playerbot.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/PlayerbotFactory.h"
#include "AccountMgr.h"
#include "ObjectMgr.h"
#include "Database/DatabaseEnv.h"
#include "PlayerbotAI.h"
#include "Objects/Player.h"
#include "RandomPlayerbotFactory.h"
#include "SystemConfig.h"
#include "SocialMgr.h"
#include "Guild/GuildMgr.h"

#ifndef MANGOSBOT_ZERO
#ifdef CMANGOS
#include "Arena/ArenaTeam.h"
#endif
#ifdef MANGOS
#include "ArenaTeam.h"
#endif
#endif

#include <random>
#include <memory>
#include <sstream>
#include <unordered_map>

std::map<uint8, std::vector<uint8> > RandomPlayerbotFactory::availableRaces;

std::unordered_map<RandomPlayerbotFactory::NameRaceAndGender, std::vector<std::string>> RandomPlayerbotFactory::freeNames;
std::unordered_map<RandomPlayerbotFactory::NameRaceAndGender, std::vector<std::string>> RandomPlayerbotFactory::allNames;
std::mutex RandomPlayerbotFactory::nameMutex;
bool RandomPlayerbotFactory::namesInitialized = false;
std::unordered_set<std::string> RandomPlayerbotFactory::takenNameKeys;
std::set<uint8> RandomPlayerbotFactory::exhaustedNameTypes;
bool RandomPlayerbotFactory::testbotNamesReady = false;

RandomPlayerbotFactory::RandomPlayerbotFactory(uint32 accountId) : accountId(accountId)
{
    availableRaces[CLASS_WARRIOR].push_back(RACE_HUMAN);
    availableRaces[CLASS_WARRIOR].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_WARRIOR].push_back(RACE_GNOME);
    availableRaces[CLASS_WARRIOR].push_back(RACE_DWARF);
    availableRaces[CLASS_WARRIOR].push_back(RACE_ORC);
    availableRaces[CLASS_WARRIOR].push_back(RACE_UNDEAD);
    availableRaces[CLASS_WARRIOR].push_back(RACE_TAUREN);
    availableRaces[CLASS_WARRIOR].push_back(RACE_TROLL);
    availableRaces[CLASS_WARRIOR].push_back(RACE_GOBLIN);
    availableRaces[CLASS_WARRIOR].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_WARRIOR].push_back(RACE_DRAENEI);
#endif

    availableRaces[CLASS_PALADIN].push_back(RACE_HUMAN);
    availableRaces[CLASS_PALADIN].push_back(RACE_DWARF);
    availableRaces[CLASS_PALADIN].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_PALADIN].push_back(RACE_DRAENEI);
    availableRaces[CLASS_PALADIN].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_ROGUE].push_back(RACE_HUMAN);
    availableRaces[CLASS_ROGUE].push_back(RACE_DWARF);
    availableRaces[CLASS_ROGUE].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_ROGUE].push_back(RACE_GNOME);
    availableRaces[CLASS_ROGUE].push_back(RACE_ORC);
    availableRaces[CLASS_ROGUE].push_back(RACE_UNDEAD);
    availableRaces[CLASS_ROGUE].push_back(RACE_TROLL);
    availableRaces[CLASS_ROGUE].push_back(RACE_GOBLIN);
    availableRaces[CLASS_ROGUE].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_ROGUE].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_PRIEST].push_back(RACE_HUMAN);
    availableRaces[CLASS_PRIEST].push_back(RACE_DWARF);
    availableRaces[CLASS_PRIEST].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_PRIEST].push_back(RACE_TROLL);
    availableRaces[CLASS_PRIEST].push_back(RACE_UNDEAD);
    availableRaces[CLASS_PRIEST].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_PRIEST].push_back(RACE_DRAENEI);
    availableRaces[CLASS_PRIEST].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_MAGE].push_back(RACE_HUMAN);
    availableRaces[CLASS_MAGE].push_back(RACE_GNOME);
    availableRaces[CLASS_MAGE].push_back(RACE_UNDEAD);
    availableRaces[CLASS_MAGE].push_back(RACE_TROLL);
    availableRaces[CLASS_MAGE].push_back(RACE_GOBLIN);
    availableRaces[CLASS_MAGE].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_MAGE].push_back(RACE_DRAENEI);
    availableRaces[CLASS_MAGE].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_WARLOCK].push_back(RACE_HUMAN);
    availableRaces[CLASS_WARLOCK].push_back(RACE_GNOME);
    availableRaces[CLASS_WARLOCK].push_back(RACE_UNDEAD);
    availableRaces[CLASS_WARLOCK].push_back(RACE_ORC);
    availableRaces[CLASS_WARLOCK].push_back(RACE_GOBLIN);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_WARLOCK].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_SHAMAN].push_back(RACE_ORC);
    availableRaces[CLASS_SHAMAN].push_back(RACE_TAUREN);
    availableRaces[CLASS_SHAMAN].push_back(RACE_TROLL);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_SHAMAN].push_back(RACE_DRAENEI);
#endif

    // This server's playercreateinfo table already has a Human Hunter entry (custom, non-vanilla
    // combo) - the bot factory's allow-list just hadn't been updated to match.
    availableRaces[CLASS_HUNTER].push_back(RACE_HUMAN);
    availableRaces[CLASS_HUNTER].push_back(RACE_DWARF);
    availableRaces[CLASS_HUNTER].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_HUNTER].push_back(RACE_ORC);
    availableRaces[CLASS_HUNTER].push_back(RACE_TAUREN);
    availableRaces[CLASS_HUNTER].push_back(RACE_TROLL);
    availableRaces[CLASS_HUNTER].push_back(RACE_GOBLIN);
    availableRaces[CLASS_HUNTER].push_back(RACE_HIGH_ELF);
#ifndef MANGOSBOT_ZERO
    availableRaces[CLASS_HUNTER].push_back(RACE_DRAENEI);
    availableRaces[CLASS_HUNTER].push_back(RACE_BLOODELF);
#endif

    availableRaces[CLASS_DRUID].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_DRUID].push_back(RACE_TAUREN);

#ifdef MANGOSBOT_TWO
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_NIGHTELF);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_TAUREN);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_HUMAN);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_ORC);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_UNDEAD);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_TROLL);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_BLOODELF);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_DRAENEI);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_GNOME);
    availableRaces[CLASS_DEATH_KNIGHT].push_back(RACE_DWARF);
#endif
}

bool RandomPlayerbotFactory::isAvailableRace(uint8 cls, uint8 race)
{
#ifdef MANGOSBOT_TWO
    if (cls == 10)
#else
    if (cls == 10 || cls == 6)
#endif
        return false;

    return std::find(availableRaces[cls].begin(), availableRaces[cls].end(), race) != availableRaces[cls].end();
}

bool RandomPlayerbotFactory::isAvailableRole(uint8 cls, BotRoles role)
{
    if (role == BotRoles::BOT_ROLE_NONE)
        return true;

    switch (cls)
    {
        case CLASS_WARRIOR:
#ifdef MANGOSBOT_TWO
        case CLASS_DEATH_KNIGHT:
#endif
            return role == BotRoles::BOT_ROLE_TANK || role == BotRoles::BOT_ROLE_DPS;
        case CLASS_PALADIN:
        case CLASS_DRUID:
            return true;
        case CLASS_HUNTER:
        case CLASS_ROGUE:
        case CLASS_MAGE:
        case CLASS_WARLOCK:
            return role == BotRoles::BOT_ROLE_DPS;
        case CLASS_PRIEST:
        case CLASS_SHAMAN:
            return role == BotRoles::BOT_ROLE_HEALER || role == BotRoles::BOT_ROLE_DPS;
        default:
            return false;
    }
}

uint8 RandomPlayerbotFactory::GetRandomClass(uint8 useRace, BotRoles role)
{
    uint32 classProb[MAX_CLASSES] = { 0 };


    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        if (useRace && useRace != race)
            continue;

        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            if (!isAvailableRole(cls, role))
                continue;

            classProb[cls] += sPlayerbotAIConfig.classRaceProbability[cls][race];
        }
    }

    uint32 randomProb = urand(0, sPlayerbotAIConfig.classRaceProbabilityTotal);

    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        if (!isAvailableRole(cls, role))
            continue;

        if (classProb[cls] > 0 && randomProb < classProb[cls])
            return cls;

        randomProb -= classProb[cls];
    }

    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        if (!isAvailableRole(cls, role))
            continue;

        if (classProb[cls] > 0)
            return cls;
    }

    return 1;
}

bool RandomPlayerbotFactory::isRaceForTeam(uint8 race, Team team)
{
    if (team == Team::TEAM_BOTH_ALLOWED)
        return true;

    uint32 raceBit = 1 << (race - 1);

    if (team == Team::ALLIANCE && (raceBit & RACEMASK_ALLIANCE))
        return true;

    if (team == Team::HORDE && (raceBit & RACEMASK_HORDE))
        return true;

    return false;
}

uint8 RandomPlayerbotFactory::GetRandomRace(uint8 cls, Team team)
{
    uint32 totalClassProb = 0;
    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        if (!isRaceForTeam(race,team))
            continue;
        totalClassProb += sPlayerbotAIConfig.classRaceProbability[cls][race];
    }

    uint32 randomProb = urand(0, totalClassProb);

    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        if (!isRaceForTeam(race, team))
            continue;

        if (sPlayerbotAIConfig.classRaceProbability[cls][race] > 0 && randomProb < sPlayerbotAIConfig.classRaceProbability[cls][race])
            return race;

        randomProb -= sPlayerbotAIConfig.classRaceProbability[cls][race];
    }

    return availableRaces[cls].front();
}

// Player::SetHomebindToLocation only UPDATEs character_homebind. A character
// that is still being created has no row there yet, so the update changes
// nothing; at its first login Player::_LoadHomeBind finds no row and inserts
// the race's playercreateinfo bind instead. TESTBOT writes the row from the
// same playercreateinfo row Player::Create spawned it at, so the bind exists
// before the first login and always matches the start position.
static void PersistNewCharacterHomebind(Player* player, WorldLocation const& loc, uint32 areaId)
{
    CharacterDatabase.PExecute("REPLACE INTO character_homebind (guid,map,zone,position_x,position_y,position_z) VALUES ('%u', '%u', '%u', '%f', '%f', '%f')",
        player->GetGUIDLow(), loc.mapId, areaId, loc.x, loc.y, loc.z);
}

// Large Lovely Hand-Made Bag. 36 slots, the core container limit (MAX_BAG_SIZE).
// A normal container: arrows and bullets move into it, but it does not carry
// the quiver/ammo-pouch on-equip haste spell.
static uint32 const TESTBOT_BAG_ITEM_ID = 51258;

static bool TestbotBagPrototypeOk()
{
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(TESTBOT_BAG_ITEM_ID);
    return proto
        && proto->Class == ITEM_CLASS_CONTAINER
        && proto->SubClass == ITEM_SUBCLASS_CONTAINER
        && proto->InventoryType == INVTYPE_BAG
        && proto->ContainerSlots == 36
        && proto->RequiredLevel <= 1;
}

// CanStoreItem falls through into every bag once a single slot cannot hold the
// whole stack. Accept only a destination that is exactly the empty slot we chose
// and that is not the bag being emptied.
static bool MoveItemToExactSlot(Player* player, uint8 sourceBag, Item* item, uint8 destBag, uint8 destSlot)
{
    if (destBag == sourceBag || player->GetItemByPos(destBag, destSlot))
        return false;

    ItemPosCountVec dest;
    if (player->CanStoreItem(destBag, destSlot, dest, item, false) != EQUIP_ERR_OK)
        return false;
    if (dest.size() != 1)
        return false;

    uint8 const gotBag = uint8(dest[0].pos >> 8);
    uint8 const gotSlot = uint8(dest[0].pos & 0xFF);
    if (gotBag != destBag || gotSlot != destSlot)
        return false;

    uint8 const fromSlot = item->GetSlot();
    player->RemoveItem(sourceBag, fromSlot, true);
    if (player->StoreItem(dest, item, true))
        return true;

    ItemPosCountVec back;
    if (player->CanStoreItem(sourceBag, fromSlot, back, item, false) != EQUIP_ERR_OK
        || !player->StoreItem(back, item, true))
        sLog.outError("TESTBOT_BAG: %s failed to restore item %u into bag slot %u.",
            player->GetName(), item->GetEntry(), uint32(sourceBag));
    return false;
}

static bool MoveItemOutOfBag(Player* player, uint8 sourceBag, Item* item)
{
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (MoveItemToExactSlot(player, sourceBag, item, INVENTORY_SLOT_BAG_0, slot))
            return true;

    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        if (bag == sourceBag)
            continue;
        Item* holder = player->GetItemByPos(INVENTORY_SLOT_BAG_0, bag);
        if (!holder || holder->GetEntry() != TESTBOT_BAG_ITEM_ID || !holder->IsBag())
            continue;
        Bag* destBag = static_cast<Bag*>(holder);
        for (uint32 slot = 0; slot < destBag->GetBagSize(); ++slot)
            if (MoveItemToExactSlot(player, sourceBag, item, bag, uint8(slot)))
                return true;
    }
    return false;
}

static bool EmptyEquippedBag(Player* player, uint8 bagSlot)
{
    while (true)
    {
        Item* holder = player->GetItemByPos(INVENTORY_SLOT_BAG_0, bagSlot);
        if (!holder || !holder->IsBag())
            return false;

        Bag* bag = static_cast<Bag*>(holder);
        Item* next = nullptr;
        for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
        {
            next = bag->GetItemByPos(uint8(slot));
            if (next)
                break;
        }
        if (!next)
            return bag->IsEmpty();
        if (!MoveItemOutOfBag(player, bagSlot, next))
            return false;
    }
}

// Called only for a TESTBOT, after Player::Create has equipped the race/class
// starter items. Starter quivers and pouches sit in these same slots and may
// already hold the starter ammo. That ammo is moved out before the old bag is
// destroyed. Bag::~Bag deletes whatever is still in the bag, so DestroyItem
// runs only after IsEmpty() is true. A bag that cannot be emptied stays.
static void EquipTestbotStarterBags(Player* player)
{
    if (!TestbotBagPrototypeOk())
    {
        sLog.outError("TESTBOT_BAG: item %u is missing or is not a level-1 36-slot bag. %s keeps the starter bags.",
            TESTBOT_BAG_ITEM_ID, player->GetName());
        return;
    }

    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
    {
        if (player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            continue;

        uint16 dest = 0;
        if (player->CanEquipNewItem(NULL_SLOT, dest, TESTBOT_BAG_ITEM_ID, false) != EQUIP_ERR_OK
            || !player->EquipNewItem(dest, TESTBOT_BAG_ITEM_ID, true))
        {
            sLog.outError("TESTBOT_BAG: %s could not equip item %u into an empty bag slot.",
                player->GetName(), TESTBOT_BAG_ITEM_ID);
            return;
        }
    }

    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
    {
        Item* existing = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!existing || existing->GetEntry() == TESTBOT_BAG_ITEM_ID)
            continue;

        if (!existing->IsBag())
        {
            sLog.outError("TESTBOT_BAG: %s slot %u holds non-bag item %u. It was left in place.",
                player->GetName(), uint32(slot), existing->GetEntry());
            continue;
        }

        uint32 const oldEntry = existing->GetEntry();
        if (!EmptyEquippedBag(player, slot))
        {
            sLog.outError("TESTBOT_BAG: %s slot %u item %u could not be emptied. It was left in place.",
                player->GetName(), uint32(slot), oldEntry);
            continue;
        }

        existing = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!existing || !existing->IsBag() || !static_cast<Bag*>(existing)->IsEmpty())
        {
            sLog.outError("TESTBOT_BAG: %s slot %u was not empty after the move. Item %u was left in place.",
                player->GetName(), uint32(slot), oldEntry);
            continue;
        }

        player->DestroyItem(INVENTORY_SLOT_BAG_0, slot, true);
    }

    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
    {
        if (player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            continue;

        uint16 dest = 0;
        if (player->CanEquipNewItem(NULL_SLOT, dest, TESTBOT_BAG_ITEM_ID, false) != EQUIP_ERR_OK
            || !player->EquipNewItem(dest, TESTBOT_BAG_ITEM_ID, true))
        {
            sLog.outError("TESTBOT_BAG: %s could not equip item %u into bag slot %u.",
                player->GetName(), TESTBOT_BAG_ITEM_ID, uint32(slot));
            break;
        }
    }

    uint32 equipped = 0;
    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
    {
        Item* bag = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (bag && bag->GetEntry() == TESTBOT_BAG_ITEM_ID)
            ++equipped;
    }
    if (equipped != 4)
        sLog.outError("TESTBOT_BAG: %s has %u of 4 item %u bags.",
            player->GetName(), equipped, TESTBOT_BAG_ITEM_ID);
}

bool RandomPlayerbotFactory::CreateRandomBot(uint8 cls, uint8 inputRace, Player** createdOut)
{
    std::lock_guard<std::mutex> lock(nameMutex);
    EnsureNamesInitialized();

    if (createdOut)
        *createdOut = nullptr;

    sLog.outDebug( "Creating new random bot for class %d", cls);

    uint8 gender = urand(0, 1) ? GENDER_MALE : GENDER_FEMALE;

    uint8 race = inputRace == 0 ? GetRandomRace(cls) : inputRace;

    NameRaceAndGender raceAndGender = CombineRaceAndGender(gender, race);

    // TESTBOT: a permanently reserved name from ai_playerbot_names, never a
    // suffix name. Same race; the other gender only if this pool is empty.
    bool const reservedName = sPlayerbotAIConfig.population.ModeConfigured() &&
        sPlayerbotAIConfig.PopulationOfAccountId(accountId) == ai::BotPopulation::Testbot;

    std::string name;
    auto it = freeNames.find(raceAndGender);
    if (reservedName)
    {
        if (!ReserveTestbotNameLocked(raceAndGender, accountId, name))
        {
            uint8 const otherGender = gender == GENDER_MALE ? GENDER_FEMALE : GENDER_MALE;
            NameRaceAndGender const other = CombineRaceAndGender(otherGender, race);
            if (other == raceAndGender || !ReserveTestbotNameLocked(other, accountId, name))
                return false;
            gender = otherGender;
            raceAndGender = other;
        }
    }
    else if (it == freeNames.end() || it->second.empty())
    {
        // Try fallback: generate new name with suffix if all names exhausted
        // First try other gender
        std::string baseName = CreateRandomBotName(raceAndGender);
        if (baseName.empty())
            return false;
        name = baseName;
    }
    else
    {
        uint32 i = urand(0, it->second.size() - 1);
        name = it->second[i];
        swap(it->second[i], it->second.back());
        it->second.pop_back();
    }

    if (name.empty())
        return false;

    std::vector<uint8> skinColors, facialHairTypes;
    std::vector<std::pair<uint8,uint8>> faces, hairs;
    for (CharSectionsMap::const_iterator itr = sCharSectionMap.begin(); itr != sCharSectionMap.end(); ++itr)
    {
        CharSectionsEntry const* entry = itr->second;
        if (entry->Race != race || entry->Gender != gender)
            continue;

#ifndef MANGOSBOT_TWO
        switch (entry->BaseSection)
        {
        case SECTION_TYPE_SKIN:
            skinColors.push_back(entry->ColorIndex);
            break;
        case SECTION_TYPE_FACE:
            faces.push_back(std::pair<uint8,uint8>(entry->VariationIndex, entry->ColorIndex));
            break;
        case SECTION_TYPE_FACIAL_HAIR:
            facialHairTypes.push_back(entry->ColorIndex);
            break;
        case SECTION_TYPE_HAIR:
            hairs.push_back(std::pair<uint8,uint8>(entry->VariationIndex, entry->ColorIndex));
            break;
        }
#else
        switch (entry->BaseSection)
        {
        case SECTION_TYPE_SKIN:
            skinColors.push_back(entry->Color);
            break;
        case SECTION_TYPE_FACE:
            faces.push_back(std::pair<uint8, uint8>(entry->VariationIndex, entry->Color));
            break;
        case SECTION_TYPE_FACIAL_HAIR:
            facialHairTypes.push_back(entry->Color);
            break;
        case SECTION_TYPE_HAIR:
            hairs.push_back(std::pair<uint8, uint8>(entry->VariationIndex, entry->Color));
            break;
        }
#endif
    }

    if (skinColors.empty() || faces.empty() || hairs.empty())
    {
        sLog.outError("No CharSections appearance data for race %u gender %u — bot creation skipped.", race, gender);
        if (reservedName)
            SetTestbotNameState(name, accountId, 0, uint8(ai::NameReservationState::Abandoned));
        return false;
    }

    uint8 skinColor = skinColors[urand(0, skinColors.size() - 1)];
    std::pair<uint8,uint8> face = faces[urand(0, faces.size() - 1)];
    std::pair<uint8,uint8> hair = hairs[urand(0, hairs.size() - 1)];

	bool excludeCheck = (race == RACE_TAUREN) || (gender == GENDER_FEMALE && race != RACE_NIGHTELF && race != RACE_UNDEAD);
#ifndef MANGOSBOT_TWO
	uint8 facialHair = (excludeCheck || facialHairTypes.empty()) ? 0 : facialHairTypes[urand(0, facialHairTypes.size() - 1)];
#else
	uint8 facialHair = 0;
#endif
	//TODO vector crash on cmangos TWO when creating one of the first bot characters, need a fix

	// remote_ip MUST be "disconnected/bot" — see comment in PlayerbotMgr::HandlePlayerBotLoginCallback.
	// Empty string makes PlayerbotAI::IsRealPlayer() return TRUE, breaking HandleTeleportAck.
	WorldSession* session = new WorldSession(accountId, NULL, SEC_PLAYER,

#ifdef MANGOSBOT_TWO
        2, 0, LOCALE_enUS, "disconnected/bot", 0, 0, false);
#endif
#ifdef MANGOSBOT_ONE
		2, 0, LOCALE_enUS, "disconnected/bot", 0, 0, false);
#endif
#ifdef MANGOSBOT_ZERO
        0, LOCALE_enUS, "disconnected/bot", 0);
#endif

    session->SetNoAnticheat();

    Player* player = new Player(session);
    if (!player || !session)
    {
        sLog.outError("BOTS: Unable to create session or player for random acc %d - name: \"%s\"; race: %u; class: %u", accountId, name.c_str(), race, cls);
        if (reservedName)
            SetTestbotNameState(name, accountId, 0, uint8(ai::NameReservationState::Abandoned));
        return false;
    }
	if (!player->Create(sObjectMgr.GeneratePlayerLowGuid(), name, race, cls, gender,
	        face.second, // skinColor,
	        face.first,
	        hair.first,
	        hair.second, // hairColor,
	        facialHair, 0))
    {
        player->DeleteFromDB(player->GetObjectGuid(), accountId, true, true);
        delete session;
        delete player;
        sLog.outError("Unable to create random bot for account %d - name: \"%s\"; race: %u; class: %u",
                accountId, name.c_str(), race, cls);
        // The name stays reserved; it is never offered again.
        if (reservedName)
            SetTestbotNameState(name, accountId, 0, uint8(ai::NameReservationState::Abandoned));
        return false;
    }

    // TESTBOT only. RNDBOT creation keeps the starter bags from Player::Create.
    // Hunter quivers and ammo pouches are starter bags in these slots; their
    // ammo is moved before the quiver is replaced. The haste spell on the
    // quiver/pouch is not kept: item 51258 is a plain 36-slot bag.
    if (reservedName)
        EquipTestbotStarterBags(player);

    player->setCinematic(2);
    player->SetAtLoginFlag(AT_LOGIN_NONE);
    //player->SetSemaphoreTeleportFar(true); //Fake teleport to delay sql save
    //player->SaveToDB();
    //player->SetSemaphoreTeleportFar(false);

    // With DisableRandomLevels=1 nothing else in the automatic bot-population
    // path ever touches level (RandomPlayerbotMgr::ProcessBot/Randomize, which
    // would normally apply randombotStartingLevel, is itself gated off by that
    // same config flag) - so a brand new bot would otherwise stay at whatever
    // level core character creation gave it (1) forever. GiveLevel (not
    // SetLevel) so stats/HP/mana/talent points are set up correctly.
    if (sPlayerbotAIConfig.disableRandomLevels && sPlayerbotAIConfig.randombotStartingLevel > 1
        && !sPlayerbotAIConfig.population.OrganicApplies())
        player->GiveLevel(sPlayerbotAIConfig.randombotStartingLevel);

    sObjectAccessor.AddObject(player);

    if (reservedName)
    {
        // TESTBOT: start exactly where a real player of this race/class
        // starts. Player::Create has already placed the character at its
        // playercreateinfo row (Turtle data: High Elves in their own start
        // zone, Goblins in theirs), so nothing is relocated here. The bind is
        // written from that same row, so position and hearthstone agree for
        // every race. No per-race coordinates.
        if (PlayerInfo const* info = sObjectMgr.GetPlayerInfo(race, cls))
            PersistNewCharacterHomebind(player,
                WorldLocation(info->mapId, info->positionX, info->positionY, info->positionZ, info->orientation),
                info->areaId);
    }
    else
    {
        // Legacy/RNDBOT path, unchanged.
        if (race == RACE_GOBLIN)
        {
            player->SetLocationMapId(1);
            player->Relocate(-618.518f, -4251.67f, 38.718f, 0.0f);
            player->SetHomebindToLocation(WorldLocation(1, -618.518f, -4251.67f, 38.718f, 0.0f), 14);
            player->SaveToDB();
        }

        if (race == RACE_HIGH_ELF)
        {
            player->SetLocationMapId(0);
            player->Relocate(-8949.95f, -132.493f, 83.5312f, 0.0f);
            player->SetHomebindToLocation(WorldLocation(0, -8949.95f, -132.493f, 83.5312f, 0.0f), 12);
            player->SaveToDB();
        }
    }

    sLog.outDebug( "Random bot created for account %d - name: \"%s\"; race: %u; class: %u",
            accountId, name.c_str(), race, cls);

    if (createdOut)
        *createdOut = player;

    return true;
}

std::string RandomPlayerbotFactory::CreateRandomBotName(NameRaceAndGender raceAndGender)
{
    std::lock_guard<std::mutex> lock(nameMutex);
    EnsureNamesInitialized();

    auto it = freeNames.find(raceAndGender);
    if (it == freeNames.end() || it->second.empty())
    {
        sLog.outError("No more names left for random bots for race/gender %u", static_cast<uint8>(raceAndGender));
        return "";
    }

    // Get random index
    uint32 idx = urand(0, it->second.size() - 1);
    std::string name = it->second[idx];
    
    // Swap-remove for O(1)
    std::swap(it->second[idx], it->second.back());
    it->second.pop_back();

    return name;
}

inline std::string GetNamePostFix(int32 nr)
{
    std::string ret;

    std::string str("abcdefghijklmnopqrstuvwxyz");

    while (nr >= 0)
    {
        int32 let = nr % 26;
        ret = str[let] + ret;
        nr /= 26;
        nr--;
    }

    return ret;
}

void RandomPlayerbotFactory::EnsureNamesInitialized()
{
    if (namesInitialized)
        return;

    // A population mode uses the strict pool for every bot name, so a
    // manual or legacy creation can never take a reserved TESTBOT name.
    if (sPlayerbotAIConfig.population.ModeConfigured())
    {
        LoadTestbotNamesLocked();
        namesInitialized = true;
        return;
    }

    sLog.outString("Initializing random bot names...");

    auto result = CharacterDatabase.PQuery("SELECT n.gender, n.name, e.guid FROM ai_playerbot_names n LEFT OUTER JOIN characters e ON e.name = n.name");
    if (!result)
    {
        sLog.outError("No names found in ai_playerbot_names table");
        namesInitialized = true; // Avoid re-trying
        return;
    }

    std::unordered_map<std::string, bool> used;

    do
    {
        Field* fields = result->Fetch();
        NameRaceAndGender rg = static_cast<NameRaceAndGender>(fields[0].GetUInt8());
        std::string bname = fields[1].GetString();
        uint32 guidlo = fields[2].GetUInt32();
        if (!guidlo)
            freeNames[rg].push_back(bname);
        allNames[rg].push_back(bname);
        used[bname] = false;
    } while (result->NextRow());

    // Generate extra names for missing race/gender combos
    if (allNames.count(NameRaceAndGender::DwarfMale) == 0)
    {
        sLog.outError("The name database has not been updated. Run ai_playerbot_names.sql to update.");

        auto oldResult = CharacterDatabase.PQuery("SELECT e.name FROM characters e");
        if (oldResult)
        {
            do
            {
                Field* fields = oldResult->Fetch();
                std::string bname = fields[0].GetString();
                used[bname] = false;
            } while (oldResult->NextRow());
        }

        for (uint8 type = 2; type <= static_cast<uint8>(NameRaceAndGender::BloodelfFemale); ++type)
        {
            for (auto name : allNames[static_cast<NameRaceAndGender>(type % 2)])
            {
                name[0] -= 'A' - 'a';
                name = GetNamePostFix(type - 2) + name;
                name[0] += 'A' - 'a';
                allNames[static_cast<NameRaceAndGender>(type)].push_back(name);
                if (used.count(name) == 0)
                {
                    freeNames[static_cast<NameRaceAndGender>(type)].push_back(name);
                }
            }
        }
    }

    // Note: The fallback generation (suffixes) happens on-demand in CreateRandomBots()
    // For single bot creation, we'll generate on-demand here too if needed

    sLog.outString(">> Initialized names for %zu race/gender combinations", freeNames.size());

    namesInitialized = true;
}

namespace
{
typedef std::map<std::pair<uint8, uint8>, uint32> ClassRaceCounts;

// Weighted class/race deficit fill, moved out of CreateRandomBots without
// changing it so the TESTBOT population is filled with the same
// distribution and the same DEFICIT FILL log lines.
void ComputeClassRaceDeficits(uint32 const targetPool, ClassRaceCounts& currentCounts,
    uint32 const currentTotal, size_t const accountCount, ClassRaceCounts& deficitRemaining)
{
    ClassRaceCounts targetCounts;

    struct TargetRemainder
    {
        std::pair<uint8, uint8> key;
        uint64 remainder;
    };

    std::vector<TargetRemainder> remainders;
    uint64 totalWeight = 0;

    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        for (uint32 race = 1; race < MAX_RACES; ++race)
        {
            int32 weight =
                sPlayerbotAIConfig.classRaceProbability[cls][race];

            if (weight > 0)
                totalWeight += static_cast<uint32>(weight);
        }
    }

    if (!totalWeight)
    {
        sLog.outError(
            "DEFICIT FILL: class/race weight total is zero; "
            "no random bots will be created.");
    }
    else
    {
        uint32 assigned = 0;

        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            for (uint32 race = 1; race < MAX_RACES; ++race)
            {
                int32 weight =
                    sPlayerbotAIConfig.classRaceProbability[cls][race];

                if (weight <= 0)
                    continue;

                uint64 numerator =
                    static_cast<uint64>(targetPool) *
                    static_cast<uint32>(weight);

                uint32 base =
                    static_cast<uint32>(numerator / totalWeight);

                uint64 remainder =
                    numerator % totalWeight;

                std::pair<uint8, uint8> key(
                    static_cast<uint8>(cls),
                    static_cast<uint8>(race));

                targetCounts[key] = base;
                assigned += base;

                remainders.push_back({key, remainder});
            }
        }

        // Largest-remainder allocation so every target cell together
        // sums to exactly the available character capacity.
        std::sort(
            remainders.begin(),
            remainders.end(),
            [](TargetRemainder const& a,
               TargetRemainder const& b)
            {
                if (a.remainder != b.remainder)
                    return a.remainder > b.remainder;

                // Deterministic tie-break: race, then class.
                if (a.key.second != b.key.second)
                    return a.key.second < b.key.second;

                return a.key.first < b.key.first;
            });

        uint32 leftover =
            targetPool > assigned ?
            targetPool - assigned : 0;

        for (uint32 i = 0;
             i < leftover && i < remainders.size();
             ++i)
        {
            ++targetCounts[remainders[i].key];
        }

        uint32 deficitTotal = 0;
        uint32 excessTotal = 0;

        for (auto const& target : targetCounts)
        {
            uint32 current =
                currentCounts[target.first];

            if (current < target.second)
            {
                uint32 deficit =
                    target.second - current;

                deficitRemaining[target.first] = deficit;
                deficitTotal += deficit;
            }
        }

        for (auto const& current : currentCounts)
        {
            uint32 target =
                targetCounts[current.first];

            if (current.second > target)
                excessTotal += current.second - target;
        }

        uint32 freeSlots =
            targetPool > currentTotal ?
            targetPool - currentTotal : 0;

        sLog.outString(
            "DEFICIT FILL: accounts=%zu pool=%u current=%u "
            "free_slots=%u deficits=%u unavoidable_excess=%u "
            "weight_total=%llu",
            accountCount,
            targetPool,
            currentTotal,
            freeSlots,
            deficitTotal,
            excessTotal,
            static_cast<unsigned long long>(totalWeight));

        for (auto const& deficit : deficitRemaining)
        {
            uint32 cls = deficit.first.first;
            uint32 race = deficit.first.second;
            uint32 current =
                currentCounts[deficit.first];
            uint32 target =
                targetCounts[deficit.first];

            sLog.outString(
                "DEFICIT FILL NEED: class=%u race=%u "
                "current=%u target=%u create=%u",
                cls,
                race,
                current,
                target,
                deficit.second);
        }
    }
}

// Creates up to maxAllowed characters on one account from the deficit
// cells. Moved out of CreateRandomBots unchanged; `made` collects the new
// Player objects when the caller saves them itself (TESTBOT).
uint32 CreateFromDeficits(RandomPlayerbotFactory& factory, uint32 const maxAllowed,
    ClassRaceCounts& deficitRemaining, BarGoLink* bar, std::vector<Player*>* made)
{
    uint32 created = 0;

    while (!deficitRemaining.empty() &&
           created < maxAllowed)
    {
        std::vector<std::pair<uint8, uint8>> keys;
        keys.reserve(deficitRemaining.size());

        for (auto const& entry : deficitRemaining)
            keys.push_back(entry.first);

        std::random_device rnd;
        std::mt19937 rng(rnd());
        std::shuffle(keys.begin(), keys.end(), rng);

        bool madeProgress = false;

        for (auto const& key : keys)
        {
            if (created >= maxAllowed)
                break;

            if (deficitRemaining.find(key) ==
                deficitRemaining.end())
                continue;

            uint8 cls = key.first;
            uint8 race = key.second;

            Player* player = nullptr;
            if (factory.CreateRandomBot(cls, race, made ? &player : nullptr))
            {
                ++created;
                if (bar)
                    bar->step();
                madeProgress = true;
                if (made && player)
                    made->push_back(player);

                auto itr =
                    deficitRemaining.find(key);

                if (itr != deficitRemaining.end())
                {
                    if (--itr->second == 0)
                        deficitRemaining.erase(itr);
                }
            }
        }

        // Do not spin forever if every remaining combination fails.
        if (!madeProgress)
            break;
    }

    return created;
}
}

void RandomPlayerbotFactory::CreateRandomBots()
{
    const std::string accountPrefix = sPlayerbotAIConfig.BotCreateAccountPrefix();
    sPlayerbotAIConfig.LoadPopulationAccounts();
    EnsureNamesInitialized();
    LoadCharSectionsDbc(sWorld.GetDataPath());

    // check if scheduled for delete
    bool delAccs = false;
    bool delFriends = false;
    auto values = CharacterDatabase.Query(
        "select value from ai_playerbot_random_bots where event = 'bot_delete'");

    if (values)
    {
        delAccs = true;

        Field* fields = values->Fetch();
        uint32 deleteType = fields[0].GetUInt32();

        if (deleteType > 1)
            delFriends = true;

    }

    if (sPlayerbotAIConfig.PopulationIsolationEnabled() &&
        (sPlayerbotAIConfig.deleteRandomBotAccounts || delAccs))
    {
        sLog.outError("PLAYERBOT_POPULATION: refusing account and character deletion while population isolation is enabled. Nothing was deleted.");
    }
    else if (sPlayerbotAIConfig.deleteRandomBotAccounts || delAccs)
    {
        std::list<uint32> botAccounts;
        std::list<uint32> botFriends;

        uint32 maxAccountNum = 0;

        auto accountNrQr = LoginDatabase.PQuery("SELECT max(replace(lower(username), lower('%s'), '') + 1 - 1) maxAccountNr FROM account WHERE replace(lower(username), lower('%s'), '') != 0", accountPrefix.c_str(), accountPrefix.c_str());
        
        if (!accountNrQr)
        {
            sLog.outError("Failed to find last %s account nr.", accountPrefix.c_str());
        }
        else
        {
            Field* fields = accountNrQr->Fetch();
            uint32 accountNumber = sPlayerbotAIConfig.randomBotAccountCount + 1;
            maxAccountNum = fields[0].GetUInt32();
        }

        maxAccountNum = std::max(maxAccountNum, sPlayerbotAIConfig.randomBotAccountCount);

        for (uint32 accountNumber = 0; accountNumber < maxAccountNum; ++accountNumber)
        {
            std::ostringstream out; out << accountPrefix << accountNumber;
            std::string accountName = out.str();

            auto result = LoginDatabase.PQuery("SELECT id FROM account where username = '%s'", accountName.c_str());
            if (!result)
                continue;

            Field* fields = result->Fetch();
            uint32 accountId = fields[0].GetUInt32();

            botAccounts.push_back(accountId);
        }

        if (!delFriends)
            sLog.outString("Deleting random bot characters without friends/guild...");
        else
            sLog.outString("Deleting all random bot characters...");


        // load list of friends
        if (!delFriends)
        {
            auto result = CharacterDatabase.PQuery("SELECT friend FROM character_social WHERE flags='%u'", SOCIAL_FLAG_FRIEND);
            if (result)
            {
                do
                {
                    Field* fields = result->Fetch();
                    uint32 guidlo = fields[0].GetUInt32();
                    botFriends.push_back(guidlo);

                } while (result->NextRow());
            }
        }

        auto results = LoginDatabase.PQuery("SELECT id FROM account where username like '%s%%'", accountPrefix.c_str());
        if (results)
        {
            BarGoLink bar(results->GetRowCount());

            do
            {
                Field* fields = results->Fetch();
                uint32 accId = fields[0].GetUInt32();

                if (!delFriends)
                {
                    // existing characters list
                    auto result = CharacterDatabase.PQuery("SELECT guid FROM characters WHERE account='%u'", accId);
                    if (result)
                    {
                        do
                        {
                            Field* fields = result->Fetch();
                            uint32 guidlo = fields[0].GetUInt32();
                            ObjectGuid guid = ObjectGuid(HIGHGUID_PLAYER, guidlo);

                            // ProtectedBotGuids: never part of a bulk delete.
                            if (sPlayerbotAIConfig.IsProtectedBot(guidlo))
                            {
                                sLog.outString("Random bot delete: guid %u is in ProtectedBotGuids, kept", guidlo);
                                continue;
                            }

                            // if bot is someone's friend - don't delete it
                            if ((find(botFriends.begin(), botFriends.end(), guidlo) != botFriends.end()) && !delFriends)
                                continue;

                            // if bot is in someone's guild - don't delete it
                            uint32 guildId = Player::GetGuildIdFromDB(guid);
                            if (guildId && !delFriends)
                            {
                                Guild* guild = sGuildMgr.GetGuildById(guildId);
                                uint32 accountId = sObjectMgr.GetPlayerAccountIdByGUID(guild->GetLeaderGuid());

                                if (find(botAccounts.begin(), botAccounts.end(), accountId) == botAccounts.end())
                                    continue;
                            }

                            sRandomPlayerbotMgr.OnPlayerLoginError(guidlo);
                            Player::DeleteFromDB(guid, accId, false, true);       // no need to update realm characters
                            //dels.push_back(std::async([guid, accId] {Player::DeleteFromDB(guid, accId, false, true); }));

                        } while (result->NextRow());
                    }
                    bar.step();
                }
                else
                {
                    bar.step();

                    // ProtectedBotGuids: an account holding a protected
                    // character is kept. Its other characters are deleted
                    // one by one instead of dropping the whole account.
                    std::list<uint32> accountChars;
                    bool holdsProtected = false;
                    auto chars = CharacterDatabase.PQuery("SELECT guid FROM characters WHERE account='%u'", accId);
                    if (chars)
                    {
                        do
                        {
                            uint32 guidlo = chars->Fetch()[0].GetUInt32();
                            if (sPlayerbotAIConfig.IsProtectedBot(guidlo))
                                holdsProtected = true;
                            else
                                accountChars.push_back(guidlo);
                        } while (chars->NextRow());
                    }

                    if (!holdsProtected)
                    {
                        sAccountMgr.DeleteAccount(accId);
                    }
                    else
                    {
                        sLog.outString("Random bot delete: account %u holds a ProtectedBotGuids character, account kept", accId);
                        for (uint32 guidlo : accountChars)
                        {
                            sRandomPlayerbotMgr.OnPlayerLoginError(guidlo);
                            Player::DeleteFromDB(ObjectGuid(HIGHGUID_PLAYER, guidlo), accId, false, true);
                        }
                    }
                }

            } while (results->NextRow());
        }

        CharacterDatabase.Execute("DELETE FROM ai_playerbot_random_bots WHERE bot NOT IN (SELECT guid FROM characters)");
        sLog.outString("Random bot characters deleted");
    }

    //Delete temporary bots.

    auto temporarybots = CharacterDatabase.Query("SELECT characters.guid, characters.account FROM ai_playerbot_random_bots JOIN characters ON (characters.guid = ai_playerbot_random_bots.bot AND characters.name = ai_playerbot_random_bots.data) WHERE ai_playerbot_random_bots.event = 'temporary'");

    if (temporarybots)
    {
        sLog.outString("Deleting temporary bots");

        do
        {
            Field* fields = temporarybots->Fetch();
            uint32 guid = fields[0].GetUInt32();
            uint32 accountId = fields[1].GetUInt32();

            // ProtectedBotGuids: never deleted, even if flagged temporary.
            if (sPlayerbotAIConfig.IsProtectedBot(guid))
            {
                sLog.outString("Temporary bot delete: guid %u is in ProtectedBotGuids, kept", guid);
                continue;
            }

            // During isolation a temporary marker may only delete a character
            // already classified on the create prefix. Unknown accounts,
            // including every preserved RNDBOT account, fail closed.
            if (sPlayerbotAIConfig.PopulationIsolationEnabled() &&
                !sPlayerbotAIConfig.IsCreateBotAccount(accountId))
                continue;

            CharacterDatabase.PExecute("DELETE FROM ai_playerbot_random_bots WHERE bot = %d", guid);
            Player::DeleteFromDB(ObjectGuid(HIGHGUID_PLAYER, guid), accountId, true, true);

            if (sAccountMgr.GetCharactersCount(accountId) == 0)
            {
                sAccountMgr.DeleteAccount(accountId);
            }
        } while (temporarybots->NextRow());
    }

    if (sPlayerbotAIConfig.PopulationIsolationEnabled())
    {
        // Rows for a deleted create-prefix character are already removed in
        // the loop above. This blanket delete would also drop temporary
        // registrations of preserved characters that were kept.
        sLog.outDetail("PLAYERBOT_POPULATION: kept temporary registrations outside the create prefix.");
    }
    else
        CharacterDatabase.PExecute("DELETE FROM ai_playerbot_random_bots WHERE ai_playerbot_random_bots.event = 'temporary'");

    //Loop over randombot accounts that have no characters and delete them as well, to clean up after temporary bots.
    if (sPlayerbotAIConfig.PopulationIsolationEnabled() ||
        sPlayerbotAIConfig.population.IsPreservedPrefix(accountPrefix))
    {
        sLog.outDetail("PLAYERBOT_POPULATION: skipped empty-account cleanup for prefix '%s'.",
            accountPrefix.c_str());
    }
    else
    {
        auto temporaryAccounts = LoginDatabase.PQuery("SELECT id FROM account WHERE username like '%s%%' and id >= %u", accountPrefix.c_str(), sPlayerbotAIConfig.randomBotAccountCount);

        if (temporaryAccounts)
        {
            sLog.outString("Deleting temporary empty bot accounts");
            do
            {
                Field* fields = temporaryAccounts->Fetch();
                uint32 accountId = fields[0].GetUInt32();
                sAccountMgr.GetCharactersCount(accountId);

                if (sAccountMgr.GetCharactersCount(accountId) == 0)
                {
                    sAccountMgr.DeleteAccount(accountId);
                }
            } while (temporaryAccounts->NextRow());
        }
    }

    if (!sPlayerbotAIConfig.randomBotAutoCreate)
    {
        for (uint32 accountNumber = 0; accountNumber < sPlayerbotAIConfig.randomBotAccountCount; ++accountNumber)
        {
            std::ostringstream out; out << accountPrefix << accountNumber;
            std::string accountName = out.str();

            auto results = LoginDatabase.PQuery("SELECT id FROM account where username = '%s'", accountName.c_str());
            if (!results)
                continue;

            Field* fields = results->Fetch();
            uint32 accountId = fields[0].GetUInt32();

            // Isolation: only a login prefix joins the random pool. In the
            // legacy pool every account here is a login account.
            if (sPlayerbotAIConfig.population.MayAddAccountToPool(accountName))
                sPlayerbotAIConfig.AddRandomBotAccount(accountId);
            sPlayerbotAIConfig.NoteBotAccount(accountId, accountName);
        }

        LogPopulationCharacters("startup");
        return;
    }

    int totalAccCount = sPlayerbotAIConfig.randomBotAccountCount;
    sLog.outString("Creating random bot accounts...");

    std::vector<std::future<void>> account_creations;
    // A target in the tens of thousands can require thousands of bot accounts.
    // Launching one std::async thread per missing account exhausts Windows thread
    // resources and makes a valid population change look like a hung server.
    // Keep a small bounded creation window; this affects startup provisioning
    // only and leaves all bot gameplay/AI scheduling unchanged.
    constexpr size_t maxConcurrentAccountCreations = 8;

    BarGoLink bar(totalAccCount);
    for (uint32 accountNumber = 0; accountNumber < sPlayerbotAIConfig.randomBotAccountCount; ++accountNumber)
    {
        std::ostringstream out; out << accountPrefix << accountNumber;
        std::string accountName = out.str();
        auto results = LoginDatabase.PQuery("SELECT id FROM account where username = '%s'", accountName.c_str());
        if (results)
        {
            continue;
        }

        std::string password = "";
        if (sPlayerbotAIConfig.randomBotRandomPassword)
        {
            for (int i = 0; i < 10; i++)
            {
                password += (char)urand('!', 'z');
            }
        }
        else
            password = accountName;

#ifndef MANGOSBOT_ZERO
        uint8 max_expansion = MAX_EXPANSION;
        account_creations.push_back(std::async([accountName, password, max_expansion] {sAccountMgr.CreateAccount(accountName, password, max_expansion); }));
#else
        account_creations.push_back(std::async([accountName, password] {sAccountMgr.CreateAccount(accountName, password); }));
#endif

        if (account_creations.size() >= maxConcurrentAccountCreations)
        {
            for (auto& creation : account_creations)
                creation.get();
            account_creations.clear();
        }

        sLog.outDebug("Account %s created for random bots", accountName.c_str());
        bar.step();
    }

    BarGoLink bar3(account_creations.size());
    for (uint32 i = 0; i < account_creations.size(); i++)
    {
        bar3.step();
        account_creations[i].get();
    }
    account_creations.clear();

    // AiPlayerbot.PopulationMode: the TESTBOT population has its own capped,
    // resumable creation with reserved names. The legacy name reload and
    // suffix generation below never run for it.
    if (sPlayerbotAIConfig.population.ModeConfigured())
    {
        CreateTestbotCharacters(accountPrefix);
        LogPopulationCharacters("startup");
        return;
    }

    //LoginDatabase.PExecute("UPDATE account SET expansion = '%u' where username like '%s%%'", 2, accountPrefix.c_str());

    int totalRandomBotChars = 0;
    uint32 totalCharCount = sPlayerbotAIConfig.randomBotAccountCount
#ifdef MANGOSBOT_TWO
        * 10;
#else
        * 9;
#endif

    sLog.outString("Using shared freeNames from cache...");

    std::unordered_map<std::string, bool> used;
    for (auto& kv : freeNames)
        for (auto& name : kv.second)
            used[name] = false;

    auto result = CharacterDatabase.PQuery("SELECT n.gender, n.name, e.guid FROM ai_playerbot_names n LEFT OUTER JOIN characters e ON e.name = n.name");
    if (!result)
    {
        sLog.outError("No more names left for random bots");
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        NameRaceAndGender raceAndGender = static_cast<NameRaceAndGender>(fields[0].GetUInt8());
        std::string bname = fields[1].GetString();
        uint32 guidlo = fields[2].GetUInt32();
        if (!guidlo)
            freeNames[raceAndGender].push_back(bname);
        allNames[raceAndGender].push_back(bname);
        used[bname] = false;
    } while (result->NextRow());

    // Fallback: Generate extra names if needed based on character count
    auto countResult = CharacterDatabase.Query("SELECT COUNT(guid) FROM characters");
    if (countResult)
        totalCharCount = countResult->Fetch()[0].GetUInt32();

    for (uint8 raceAndGenderIndex = 0; raceAndGenderIndex <= static_cast<uint8>(NameRaceAndGender::BloodelfFemale); ++raceAndGenderIndex)
    {
        const auto raceAndGender = static_cast<NameRaceAndGender>(raceAndGenderIndex);

        if (totalCharCount / 2 < freeNames[raceAndGender].size())
            continue;

        int32 postItt = 0;
        std::vector<std::string> newNames;
        uint32 namesNeeded = totalCharCount / 2 - freeNames[raceAndGender].size();

        while (namesNeeded)
        {
            std::string post = GetNamePostFix(postItt);
            for (auto name : allNames[raceAndGender])
            {
                if (name.size() + post.size() > 12)
                    continue;
                std::string newName = name + post;
                if (used.find(newName) != used.end())
                    continue;
                used[newName] = false;
                newNames.push_back(newName);
                namesNeeded--;
                if (!namesNeeded)
                    break;
            }
            postItt++;
        }

        freeNames[raceAndGender].insert(freeNames[raceAndGender].end(), newNames.begin(), newNames.end());
    }

    sLog.outString(">> Updated names for %zu race/gender combinations.", freeNames.size());

    sLog.outString("Creating random bot characters...");
    uint32 botsCreated = 0;
    BarGoLink bar1(totalCharCount);


    // Shallow copy of the fixed config so we can modify it
    std::map<std::pair<uint8, uint8>, uint32> remaining = sPlayerbotAIConfig.fixedClassRaceCounts;

    // In normal probability mode, do NOT generate a new random sample on top
    // of an already existing pool. Calculate the weighted target for the
    // complete configured account capacity, subtract the characters that
    // already exist, and create only positive class/race deficits.
    std::map<std::pair<uint8, uint8>, uint32> deficitRemaining;

    if (!sPlayerbotAIConfig.useFixedClassRaceCounts)
    {
#ifdef MANGOSBOT_TWO
        uint32 const charsPerAccount = 10;
#else
        uint32 const charsPerAccount = 9;
#endif

        std::vector<uint32> configuredAccountIds;
        std::set<uint32> configuredAccountIdSet;

        for (uint32 accountNumber = 0;
             accountNumber < sPlayerbotAIConfig.randomBotAccountCount;
             ++accountNumber)
        {
            std::ostringstream accountName;
            accountName << accountPrefix
                        << accountNumber;

            auto result = LoginDatabase.PQuery(
                "SELECT id FROM account where username = '%s'",
                accountName.str().c_str());

            if (!result)
                continue;

            uint32 accountId = result->Fetch()[0].GetUInt32();

            configuredAccountIds.push_back(accountId);
            configuredAccountIdSet.insert(accountId);
        }

        uint32 const targetPool =
            static_cast<uint32>(configuredAccountIds.size()) *
            charsPerAccount;

        std::map<std::pair<uint8, uint8>, uint32> currentCounts;

        uint32 currentTotal = 0;

        auto chars = CharacterDatabase.Query(
            "SELECT account, race, class FROM characters");

        if (chars)
        {
            do
            {
                Field* fields = chars->Fetch();

                uint32 accountId = fields[0].GetUInt32();

                if (configuredAccountIdSet.find(accountId) ==
                    configuredAccountIdSet.end())
                    continue;

                uint8 race = fields[1].GetUInt8();
                uint8 cls  = fields[2].GetUInt8();

                ++currentCounts[{cls, race}];
                ++currentTotal;
            }
            while (chars->NextRow());
        }

        ComputeClassRaceDeficits(targetPool, currentCounts, currentTotal,
            configuredAccountIds.size(), deficitRemaining);
    }

    for (uint32 accountNumber = 0; accountNumber < sPlayerbotAIConfig.randomBotAccountCount; ++accountNumber)
    {
        std::ostringstream out; out << accountPrefix << accountNumber;
        std::string accountName = out.str();

        auto results = LoginDatabase.PQuery("SELECT id FROM account where username = '%s'", accountName.c_str());
        if (!results)
            continue;

        Field* fields = results->Fetch();
        uint32 accountId = fields[0].GetUInt32();

        if (sPlayerbotAIConfig.population.MayAddAccountToPool(accountName))
            sPlayerbotAIConfig.AddRandomBotAccount(accountId);
        sPlayerbotAIConfig.NoteBotAccount(accountId, accountName);

        int count = sAccountMgr.GetCharactersCount(accountId);
#ifdef MANGOSBOT_TWO
        if (count >= 10)
#else
        if (count >= 9)
#endif
        {
            totalRandomBotChars += count;
            continue;
        }

	RandomPlayerbotFactory factory(accountId);
	if (sPlayerbotAIConfig.useFixedClassRaceCounts)
	{
#ifdef MANGOSBOT_TWO
	    uint32 maxAllowed = 10 - count;
#else
	    uint32 maxAllowed = 9 - count;
#endif
	    uint32 created = 0;

	    while (!remaining.empty() && created < maxAllowed)
	    {
	        std::vector<std::pair<uint8, uint8>> shuffledKeys;
	        for (const auto& entry : remaining)
	            shuffledKeys.push_back(entry.first);

	        // Shuffle the keys of the map
	        std::random_device rnd;
		std::mt19937 rng(rnd()); // Mersenne Twister RNG
		std::shuffle(shuffledKeys.begin(), shuffledKeys.end(), rng);

	        for (const auto& key : shuffledKeys)
	        {
	            if (created >= maxAllowed)
	                break;

	            uint8 cls = key.first;
	            uint8 race = key.second;

	            if (!((1 << (cls - 1)) & CLASSMASK_ALL_PLAYABLE))
	                continue;

#ifdef MANGOSBOT_TWO
	            if (cls == 10)
	                continue;
#else
	            if (cls == 10 || cls == 6)
	                continue;
#endif

	            if (factory.CreateRandomBot(cls, race))
	            {
	                created++;
	                botsCreated++;
	                bar1.step();
	                if (--remaining[key] == 0)
	                    remaining.erase(key);
	            }
	        }
	    }
	}
        else
        {
#ifdef MANGOSBOT_TWO
            uint32 maxAllowed = 10 - count;
#else
            uint32 maxAllowed = 9 - count;
#endif

            // Fill only cells which are still below their full-pool target.
            // Explicit race is important: never fall back to the old
            // CreateRandomBot(cls) race-randomising path here.
            botsCreated += CreateFromDeficits(factory, maxAllowed, deficitRemaining, &bar1, nullptr);
        }

        totalRandomBotChars += sAccountMgr.GetCharactersCount(accountId);
    }
    if (!sPlayerbotAIConfig.useFixedClassRaceCounts &&
        !deficitRemaining.empty())
    {
        uint32 unmatched = 0;

        for (auto const& entry : deficitRemaining)
            unmatched += entry.second;

        sLog.outString(
            "DEFICIT FILL: %u weighted target slot(s) remain unmatched "
            "after using the available account capacity. This is expected "
            "when retained characters already occupy over-target cells.",
            unmatched);
    }

    if (sPlayerbotAIConfig.useFixedClassRaceCounts && !remaining.empty())
    {
	sLog.outError("Unable to create all requested fixed class/race bots due to account character limits.");
	sLog.outError("The following class/race combination(s) were left uncreated:");

	uint32 totalCount = 0;
	for(const auto& entry : remaining)
	{
	    uint8 cls = entry.first.first;
	    uint8 race = entry.first.second;
	    uint32 count = entry.second;
	    totalCount += count;

	    sLog.outError(" - Class %u, Race %u: %u bots remaining", cls, race, count);
	}
#ifdef MANGOSBOT_TWO
	uint32 missingAccounts = (totalCount + 9) / 10;
#else
        uint32 missingAccounts = (totalCount + 8) / 9;
#endif
	sLog.outError("You need at least %u additional account(s) to fill the remaining fixed class/race combinations.", missingAccounts);
    }


    if (!botsCreated)
    {
	    sLog.outString("No new random bots needed. Accounts: %zu, bots: %d.", sPlayerbotAIConfig.randomBotAccounts.size(), totalRandomBotChars);

        return;
    }

    std::vector<Player*> players;

    for (auto pl : sObjectAccessor.GetPlayers())
        players.push_back(pl.second);

    SaveAndReleaseCreatedBots(players);
    sLog.outString("%zu random bot accounts with %d characters available", sPlayerbotAIConfig.randomBotAccounts.size(), totalRandomBotChars);
}

void RandomPlayerbotFactory::SaveAndReleaseCreatedBots(std::vector<Player*> const& players)
{
    std::vector<std::future<void>> bot_creations;
    // Character saves have their own futures: account get() has already
    // consumed those states. Bound startup saves just like account creation,
    // and join each batch before any player/session can be destroyed below.
    constexpr size_t maxConcurrentBotSaves = 8;

    BarGoLink bar2(players.size());
    for (Player* player : players)
    {
        bot_creations.push_back(std::async([player] {player->SaveToDB(); }));
        if (bot_creations.size() >= maxConcurrentBotSaves)
        {
            for (auto& creation : bot_creations)
            {
                creation.get();
                bar2.step();
            }
            bot_creations.clear();
        }
    }

    for (auto& creation : bot_creations)
    {
        creation.get();
        bar2.step();
    }
    bot_creations.clear();

    for (auto player : players)
    {
        // Freshly-created bots bypass HandleCharCreateOpcode, so they were never added to the
        // player cache (m_playerCacheData). Without this, GetPlayerAccountIdByGUID returns 0 for
        // every bot created this run and AddPlayerBot fails with "no account for guid". Populate the
        // cache while the session is still attached (UpdatePlayerCache reads GetSession()).
        sObjectMgr.UpdatePlayerCache(player);

        WorldSession* session = player->GetSession();
        session->LogoutPlayer();
        sObjectAccessor.RemoveObject(player);
        delete player;
        delete session;
    }
}


namespace
{
char const* const TestbotNameTable = "ai_playerbot_testbot_names";

#ifdef MANGOSBOT_TWO
uint32 const TestbotCharsPerAccount = 10;
#else
uint32 const TestbotCharsPerAccount = 9;
#endif
}

void RandomPlayerbotFactory::LoadTestbotNamesLocked()
{
    freeNames.clear();
    allNames.clear();
    takenNameKeys.clear();
    exhaustedNameTypes.clear();

    std::unique_ptr<QueryResult> table(CharacterDatabase.PQuery(
        "SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '%s'",
        TestbotNameTable));
    testbotNamesReady = table != nullptr;
    if (!testbotNamesReady)
        sLog.outError("TESTBOT_NAME: table %s is missing. Apply sql/characters/20261017_ai_playerbot_testbot_names.sql. No TESTBOT character will be created.",
            TestbotNameTable);

    // Every existing character name is excluded: RNDBOT, TESTBOT, players,
    // Ravanne and Malurith alike. Case-insensitive.
    uint32 characterNames = 0, reservedNames = 0;
    {
        std::unique_ptr<QueryResult> result(CharacterDatabase.Query("SELECT name FROM characters"));
        if (result)
        {
            do
            {
                takenNameKeys.insert(BotPopulationPolicy::NameKey(result->Fetch()[0].GetCppString()));
                ++characterNames;
            } while (result->NextRow());
        }
    }

    // TESTBOT_NAME_REUSE_FIX_20261105: Reserved and Created names stay
    // excluded. An Abandoned name is offered again; if a character still
    // uses it, the characters list above already excludes it.
    if (testbotNamesReady)
    {
        std::unique_ptr<QueryResult> result(CharacterDatabase.PQuery("SELECT name, state FROM %s", TestbotNameTable));
        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                if (static_cast<ai::NameReservationState>(fields[1].GetUInt8()) == ai::NameReservationState::Abandoned)
                    continue;
                takenNameKeys.insert(BotPopulationPolicy::NameKey(fields[0].GetCppString()));
                ++reservedNames;
            } while (result->NextRow());
        }
    }

    uint32 total = 0, excluded = 0, duplicates = 0, freeCount = 0;
    std::unordered_set<std::string> seen;
    std::unique_ptr<QueryResult> result(CharacterDatabase.Query("SELECT gender, name FROM ai_playerbot_names"));
    if (!result)
    {
        sLog.outError("TESTBOT_NAME: no names found in ai_playerbot_names. No TESTBOT character will be created.");
        testbotNamesReady = false;
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        NameRaceAndGender rg = static_cast<NameRaceAndGender>(fields[0].GetUInt8());
        std::string const bname = fields[1].GetCppString();
        ++total;
        if (bname.empty())
            continue;

        std::string const key = BotPopulationPolicy::NameKey(bname);
        if (!seen.insert(key).second)
        {
            ++duplicates;
            continue;
        }

        allNames[rg].push_back(bname);
        if (takenNameKeys.count(key))
        {
            ++excluded;
            continue;
        }

        freeNames[rg].push_back(bname);
        ++freeCount;
    } while (result->NextRow());

    sLog.outString("TESTBOT_NAME pool names=%u free=%u excluded=%u duplicates=%u character_names=%u reserved_names=%u categories=%zu suffixes=0",
        total, freeCount, excluded, duplicates, characterNames, reservedNames, freeNames.size());
}

bool RandomPlayerbotFactory::ReserveTestbotNameLocked(NameRaceAndGender raceAndGender, uint32 accountId, std::string& name)
{
    if (!testbotNamesReady)
        return false;

    auto it = freeNames.find(raceAndGender);
    while (it != freeNames.end() && !it->second.empty())
    {
        uint32 const idx = urand(0, it->second.size() - 1);
        std::string const candidate = it->second[idx];
        std::swap(it->second[idx], it->second.back());
        it->second.pop_back();

        // Taken from here on, whatever happens below. Never offered twice.
        if (!takenNameKeys.insert(BotPopulationPolicy::NameKey(candidate)).second)
            continue;

        std::string escaped = candidate;
        CharacterDatabase.escape_string(escaped);

        // A player may have taken the name since the pool was loaded. The
        // database collation decides, so accents and case are covered too.
        std::unique_ptr<QueryResult> exists(CharacterDatabase.PQuery(
            "SELECT 1 FROM characters WHERE name = '%s' LIMIT 1", escaped.c_str()));
        if (exists)
            continue;

        // TESTBOT_NAME_REUSE_FIX_20261105: an Abandoned row is taken over
        // (primary key on name); a Reserved/Created row is left untouched.
        // state is assigned last so the IF()s still see the old state.
        if (!CharacterDatabase.DirectPExecute(
                "INSERT INTO %s (name, name_type, account, guid, state, reserved_at, updated_at) "
                "VALUES ('%s', %u, %u, 0, %u, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()) "
                "ON DUPLICATE KEY UPDATE "
                "name_type = IF(state = %u, VALUES(name_type), name_type), "
                "account = IF(state = %u, VALUES(account), account), "
                "guid = IF(state = %u, VALUES(guid), guid), "
                "reserved_at = IF(state = %u, VALUES(reserved_at), reserved_at), "
                "updated_at = IF(state = %u, VALUES(updated_at), updated_at), "
                "state = IF(state = %u, VALUES(state), state)",
                TestbotNameTable, escaped.c_str(), uint32(raceAndGender), accountId,
                uint32(ai::NameReservationState::Reserved),
                uint32(ai::NameReservationState::Abandoned), uint32(ai::NameReservationState::Abandoned),
                uint32(ai::NameReservationState::Abandoned), uint32(ai::NameReservationState::Abandoned),
                uint32(ai::NameReservationState::Abandoned), uint32(ai::NameReservationState::Abandoned)))
        {
            sLog.outError("TESTBOT_NAME: could not reserve '%s'; it is skipped and not offered again.", candidate.c_str());
            continue;
        }

        // TESTBOT_NAME_REUSE_FIX_20261105: only use the name if the row is now
        // this account's reservation (a non-Abandoned row was not taken over).
        std::unique_ptr<QueryResult> mine(CharacterDatabase.PQuery(
            "SELECT 1 FROM %s WHERE name = '%s' AND state = %u AND account = %u AND guid = 0 LIMIT 1",
            TestbotNameTable, escaped.c_str(), uint32(ai::NameReservationState::Reserved), accountId));
        if (!mine)
            continue;

        name = candidate;
        return true;
    }

    if (exhaustedNameTypes.insert(uint8(raceAndGender)).second)
        sLog.outError("TESTBOT_NAME: no free name left for race/gender %u. No suffix names are generated.",
            uint32(raceAndGender));
    return false;
}

void RandomPlayerbotFactory::SetTestbotNameState(std::string const& name, uint32 accountId, uint32 guid, uint8 state)
{
    if (name.empty() || !testbotNamesReady)
        return;

    std::string escaped = name;
    CharacterDatabase.escape_string(escaped);
    if (!CharacterDatabase.DirectPExecute(
            "UPDATE %s SET account = %u, guid = %u, state = %u, updated_at = UNIX_TIMESTAMP() WHERE name = '%s'",
            TestbotNameTable, accountId, guid, uint32(state), escaped.c_str()))
        sLog.outError("TESTBOT_NAME: could not set '%s' to state %u. The next start reconciles it.", name.c_str(), uint32(state));
}

bool RandomPlayerbotFactory::AbandonTestbotName(std::string const& name, uint32 accountId, uint32 guid)
{
    if (name.empty())
        return false;

    std::lock_guard<std::mutex> lock(nameMutex);
    if (!testbotNamesReady)
    {
        std::unique_ptr<QueryResult> table(CharacterDatabase.PQuery(
            "SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '%s'",
            TestbotNameTable));
        testbotNamesReady = table != nullptr;
    }
    if (!testbotNamesReady)
        return false;

    std::string escaped = name;
    CharacterDatabase.escape_string(escaped);
    // The row stays forever. An existing reservation keeps its name_type.
    if (!CharacterDatabase.DirectPExecute(
            "INSERT INTO %s (name, name_type, account, guid, state, reserved_at, updated_at) "
            "VALUES ('%s', 255, %u, %u, %u, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()) "
            "ON DUPLICATE KEY UPDATE account = VALUES(account), guid = VALUES(guid), "
            "state = VALUES(state), updated_at = UNIX_TIMESTAMP()",
            TestbotNameTable, escaped.c_str(), accountId, guid,
            uint32(ai::NameReservationState::Abandoned)))
    {
        sLog.outError("TESTBOT_NAME: could not abandon '%s'. The character is left in place.", name.c_str());
        return false;
    }

    std::string const key = BotPopulationPolicy::NameKey(name);
    takenNameKeys.insert(key);
    for (auto& bucket : freeNames)
    {
        std::vector<std::string>& names = bucket.second;
        for (auto it = names.begin(); it != names.end();)
        {
            if (BotPopulationPolicy::NameKey(*it) == key)
                it = names.erase(it);
            else
                ++it;
        }
    }
    return true;
}

void RandomPlayerbotFactory::ReconcileTestbotNamesLocked()
{
    if (!testbotNamesReady)
        return;

    struct CharacterRow { uint32 guid; uint32 account; std::string name; };
    std::unordered_map<std::string, CharacterRow> characters;
    {
        std::unique_ptr<QueryResult> result(CharacterDatabase.Query("SELECT guid, account, name FROM characters"));
        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                CharacterRow row{ fields[0].GetUInt32(), fields[1].GetUInt32(), fields[2].GetCppString() };
                characters[BotPopulationPolicy::NameKey(row.name)] = row;
            } while (result->NextRow());
        }
    }

    struct ReservationRow { std::string name; uint8 state; uint32 guid; };
    std::unordered_map<std::string, ReservationRow> reservations;
    {
        std::unique_ptr<QueryResult> result(CharacterDatabase.PQuery("SELECT name, state, guid FROM %s", TestbotNameTable));
        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                ReservationRow row{ fields[0].GetCppString(), fields[1].GetUInt8(), fields[2].GetUInt32() };
                reservations[BotPopulationPolicy::NameKey(row.name)] = row;
            } while (result->NextRow());
        }
    }

    // 1. Characters already on TESTBOT accounts (an earlier test run) get a
    //    row, so their names are reserved too. Nothing about them changes.
    uint32 backfilled = 0;
    std::string values;
    uint32 batched = 0;
    auto flush = [&]()
    {
        if (!batched)
            return;
        CharacterDatabase.DirectPExecute(
            "INSERT IGNORE INTO %s (name, name_type, account, guid, state, reserved_at, updated_at) VALUES %s",
            TestbotNameTable, values.c_str());
        values.clear();
        batched = 0;
    };
    for (auto const& entry : characters)
    {
        CharacterRow const& row = entry.second;
        if (reservations.count(entry.first) ||
            sPlayerbotAIConfig.PopulationOfAccountId(row.account) != ai::BotPopulation::Testbot)
            continue;

        std::string escaped = row.name;
        CharacterDatabase.escape_string(escaped);
        std::ostringstream out;
        out << (batched ? "," : "") << "('" << escaped << "',255," << row.account << "," << row.guid << ","
            << uint32(ai::NameReservationState::Created) << ",UNIX_TIMESTAMP(),UNIX_TIMESTAMP())";
        values += out.str();
        ++batched;
        ++backfilled;
        if (batched >= 500)
            flush();
    }
    flush();

    // 2. Rows left by an interrupted run: confirmed if the character exists,
    //    otherwise abandoned. A name never goes back to the pool.
    uint32 confirmed = 0, abandoned = 0;
    for (auto const& entry : reservations)
    {
        ReservationRow const& row = entry.second;
        auto const stored = static_cast<ai::NameReservationState>(row.state);
        if (stored == ai::NameReservationState::Abandoned)
            continue;

        auto const character = characters.find(entry.first);
        bool const exists = character != characters.end();
        auto const state = BotPopulationPolicy::ReconcileReservation(stored, exists);
        uint32 const guid = exists ? character->second.guid : row.guid;
        if (state == stored && guid == row.guid)
            continue;

        SetTestbotNameState(row.name, exists ? character->second.account : 0, guid, uint8(state));
        if (state == ai::NameReservationState::Created)
            ++confirmed;
        else
            ++abandoned;
    }

    sLog.outString("TESTBOT_NAME reconcile reservations=%zu backfilled=%u confirmed=%u abandoned=%u",
        reservations.size(), backfilled, confirmed, abandoned);
}

void RandomPlayerbotFactory::CreateTestbotCharacters(std::string const& accountPrefix)
{
    BotPopulationPolicy const& population = sPlayerbotAIConfig.population;
    if (!population.MayCreateTestbots())
    {
        sLog.outString("PLAYERBOT_TESTBOT_FACTORY mode=%s creates no characters.",
            BotPopulationPolicy::ModeName(population.mode));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(nameMutex);
        EnsureNamesInitialized();
        if (!testbotNamesReady)
        {
            sLog.outError("PLAYERBOT_TESTBOT_FACTORY stopped: the name reservation table is not available.");
            return;
        }
        ReconcileTestbotNamesLocked();
    }

    // Every TESTBOT character counts, on any TESTBOT account, so a restart
    // or a lower limit never creates past TestbotCharacterCount.
    ClassRaceCounts currentCounts;
    uint32 existing = 0;
    {
        std::unique_ptr<QueryResult> chars(CharacterDatabase.Query("SELECT account, race, class FROM characters"));
        if (chars)
        {
            do
            {
                Field* fields = chars->Fetch();
                if (sPlayerbotAIConfig.PopulationOfAccountId(fields[0].GetUInt32()) != ai::BotPopulation::Testbot)
                    continue;
                ++currentCounts[{ fields[2].GetUInt8(), fields[1].GetUInt8() }];
                ++existing;
            } while (chars->NextRow());
        }
    }

    uint32 const budget = population.TestbotCreateBudget(existing);
    sLog.outString("PLAYERBOT_TESTBOT_FACTORY start existing=%u limit=%u batch=%u budget=%u accounts=%u prefix=%s",
        existing, population.testbotCharacterLimit, population.testbotCreateBatch, budget,
        sPlayerbotAIConfig.randomBotAccountCount, accountPrefix.c_str());
    if (existing > population.testbotCharacterLimit)
        sLog.outError("PLAYERBOT_TESTBOT_FACTORY: %u TESTBOT characters exist, above TestbotCharacterCount=%u. Nothing is deleted.",
            existing, population.testbotCharacterLimit);
    if (sPlayerbotAIConfig.useFixedClassRaceCounts)
        sLog.outError("PLAYERBOT_TESTBOT_FACTORY: UseFixedClassRaceCounts is ignored for TESTBOT; the weighted class/race distribution is used.");
    if (!budget)
        return;

    ClassRaceCounts deficitRemaining;
    ComputeClassRaceDeficits(population.testbotCharacterLimit, currentCounts, existing,
        sPlayerbotAIConfig.randomBotAccountCount, deficitRemaining);

    uint32 created = 0, accountsFilled = 0, nextProgress = 100;
    BarGoLink bar(budget);
    for (uint32 accountNumber = 0;
         accountNumber < sPlayerbotAIConfig.randomBotAccountCount && created < budget && !deficitRemaining.empty();
         ++accountNumber)
    {
        std::ostringstream out; out << accountPrefix << accountNumber;
        std::string const accountName = out.str();

        std::unique_ptr<QueryResult> results(LoginDatabase.PQuery("SELECT id FROM account where username = '%s'", accountName.c_str()));
        if (!results)
            continue;

        uint32 const accountId = results->Fetch()[0].GetUInt32();
        if (population.MayAddAccountToPool(accountName))
            sPlayerbotAIConfig.AddRandomBotAccount(accountId);
        sPlayerbotAIConfig.NoteBotAccount(accountId, accountName);

        uint32 const count = sAccountMgr.GetCharactersCount(accountId);
        if (count >= TestbotCharsPerAccount)
            continue;

        uint32 const maxAllowed = std::min(TestbotCharsPerAccount - count, budget - created);
        RandomPlayerbotFactory factory(accountId);
        std::vector<Player*> made;
        CreateFromDeficits(factory, maxAllowed, deficitRemaining, &bar, &made);
        if (made.empty())
            continue;

        // One account at a time: its characters are saved before the next
        // account starts. An interruption loses at most this batch; the
        // next start reconciles the names and fills the account again.
        std::vector<std::pair<std::string, uint32>> names;
        for (Player* player : made)
            names.emplace_back(player->GetName(), player->GetGUIDLow());
        SaveAndReleaseCreatedBots(made);
        {
            std::lock_guard<std::mutex> lock(nameMutex);
            for (auto const& entry : names)
                SetTestbotNameState(entry.first, accountId, entry.second, uint8(ai::NameReservationState::Created));
        }

        created += uint32(made.size());
        ++accountsFilled;
        sLog.outDetail("PLAYERBOT_TESTBOT_FACTORY account=%s created=%zu", accountName.c_str(), made.size());
        if (created >= nextProgress || created >= budget)
        {
            sLog.outString("PLAYERBOT_TESTBOT_FACTORY progress created=%u budget=%u total=%u limit=%u last_account=%s",
                created, budget, existing + created, population.testbotCharacterLimit, accountName.c_str());
            nextProgress = (created / 100 + 1) * 100;
        }
    }

    sLog.outString("PLAYERBOT_TESTBOT_FACTORY done created=%u accounts_filled=%u total=%u limit=%u",
        created, accountsFilled, existing + created, population.testbotCharacterLimit);
    if (created < budget)
        sLog.outError("PLAYERBOT_TESTBOT_FACTORY: %u of %u planned characters were not created (accounts full, class/race cells met or names exhausted).",
            budget - created, budget);
}

void RandomPlayerbotFactory::LogPopulationCharacters(char const* phase)
{
    BotPopulationPolicy const& population = sPlayerbotAIConfig.population;
    if (!population.ModeConfigured())
        return;

    uint32 rndbotAccounts = 0, rndbotChars = 0, testbotAccounts = 0, testbotChars = 0, testbotLevel1 = 0, testbotMaxLevel = 0;
    std::unique_ptr<QueryResult> result(CharacterDatabase.Query(
        "SELECT account, COUNT(*), SUM(CASE WHEN level = 1 THEN 1 ELSE 0 END), MAX(level) FROM characters GROUP BY account"));
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 const chars = fields[1].GetUInt32();
            switch (sPlayerbotAIConfig.PopulationOfAccountId(fields[0].GetUInt32()))
            {
                case ai::BotPopulation::Rndbot:
                    ++rndbotAccounts;
                    rndbotChars += chars;
                    break;
                case ai::BotPopulation::Testbot:
                    ++testbotAccounts;
                    testbotChars += chars;
                    testbotLevel1 += fields[2].GetUInt32();
                    testbotMaxLevel = std::max(testbotMaxLevel, fields[3].GetUInt32());
                    break;
                default:
                    break;
            }
        } while (result->NextRow());
    }

    sLog.outString("PLAYERBOT_POPULATION_CHARACTERS phase=%s mode=%s rndbot_accounts=%u rndbot_characters=%u testbot_accounts=%u testbot_characters=%u testbot_level1=%u testbot_max_level=%u testbot_limit=%u",
        phase, BotPopulationPolicy::ModeName(population.mode), rndbotAccounts, rndbotChars,
        testbotAccounts, testbotChars, testbotLevel1, testbotMaxLevel, population.testbotCharacterLimit);

    // ProtectedBotGuids (Ravanne 970, Malurith 2190 on this server): show
    // that they exist and where they live. Nothing here changes them.
    for (uint32 guid : sPlayerbotAIConfig.protectedBotGuids)
    {
        std::unique_ptr<QueryResult> row(CharacterDatabase.PQuery(
            "SELECT name, account, level FROM characters WHERE guid = %u", guid));
        if (!row)
        {
            sLog.outError("PLAYERBOT_POPULATION_PROTECTED guid=%u missing", guid);
            continue;
        }
        Field* fields = row->Fetch();
        ai::BotPopulation const owner = sPlayerbotAIConfig.PopulationOfAccountId(fields[1].GetUInt32());
        sLog.outString("PLAYERBOT_POPULATION_PROTECTED guid=%u name=%s account=%u population=%s level=%u pinned=%u",
            guid, fields[0].GetCppString().c_str(), fields[1].GetUInt32(),
            BotPopulationPolicy::PopulationName(owner), fields[2].GetUInt32(),
            population.IsPinnedGuid(guid) ? 1u : 0u);
    }
}

void RandomPlayerbotFactory::CreateRandomGuilds()
{
    std::vector<uint32> randomBots;
    std::map<uint32, std::vector<uint32>> charAccGuids;

    auto charAccounts = CharacterDatabase.PQuery(
        "select `account`, `guid` from `characters`");

    if (charAccounts)
    {
        do
        {
            Field* fields = charAccounts->Fetch();
            uint32 accId = fields[0].GetUInt32();
            uint32 guid = fields[1].GetUInt32();
            charAccGuids[accId].push_back(guid);
        } while (charAccounts->NextRow());
    }

    if (charAccGuids.empty())
        return;

    for (auto charAcc : sPlayerbotAIConfig.randomBotAccounts)
    {
        if (!charAccGuids[charAcc].empty())
            for (auto charGuid : charAccGuids[charAcc])
                randomBots.push_back(charGuid);
    }

    if (randomBots.empty())
        return;

    if (sPlayerbotAIConfig.deleteRandomBotGuilds && !sRandomPlayerbotMgr.guildsDeleted)
    {
        sLog.outString("Deleting random bot guilds...");
        uint32 counter = 0;
        for (std::vector<uint32>::iterator i = randomBots.begin(); i != randomBots.end(); ++i)
        {
            ObjectGuid leader(HIGHGUID_PLAYER, *i);
            Guild* guild = sGuildMgr.GetGuildByLeader(leader);
            if (guild)
            {
                guild->Disband();
                counter++;
            }
        }
        sLog.outString("%d Random bot guilds deleted", counter);

        sRandomPlayerbotMgr.guildsDeleted = true;
    }

    if (!sPlayerbotAIConfig.randomBotGuildCount)
        return;

    uint32 guildNumber = 0;
    std::vector<ObjectGuid> availableLeaders;
    for (std::vector<uint32>::iterator i = randomBots.begin(); i != randomBots.end(); ++i)
    {
        ObjectGuid leader(HIGHGUID_PLAYER, *i);
        Guild* guild = sGuildMgr.GetGuildByLeader(leader);
        if (guild)
        {
            if (find(sPlayerbotAIConfig.randomBotGuilds.begin(), sPlayerbotAIConfig.randomBotGuilds.end(), guild->GetId()) == sPlayerbotAIConfig.randomBotGuilds.end())
            {
                ++guildNumber;
                sPlayerbotAIConfig.randomBotGuilds.push_back(guild->GetId());
            }
        }
        else
        {
            Player* player = sObjectMgr.GetPlayer(leader);
            if (player && !player->GetGuildId() && player->GetLevel() >= 10)
                availableLeaders.push_back(leader);
        }
    }

    if (availableLeaders.empty())
    {
        sLog.outError("No leaders for random guilds available");
        return;
    }

    uint32 attempts = 0;
    uint32 maxNewGuilds = sPlayerbotAIConfig.randomBotGuildCount - sPlayerbotAIConfig.randomBotGuilds.size();
    bool newGuilds = false;
    for (; guildNumber < maxNewGuilds; ++guildNumber)
    {
        attempts++;
        if (attempts > std::min(uint32(5), sPlayerbotAIConfig.randomBotGuildCount))
            break;
        if (sPlayerbotAIConfig.randomBotGuilds.size() >= sPlayerbotAIConfig.randomBotGuildCount)
            break;

        std::string guildName = CreateRandomGuildName();
        if (guildName.empty())
            continue;

        int index = urand(0, availableLeaders.size() - 1);
        ObjectGuid leader = availableLeaders[index];
        Player* player = sObjectMgr.GetPlayer(leader);
        if (!player || player->GetGuildId())
            continue;

        Guild* guild = new Guild();
        if (!guild->Create(player, guildName))
        {
            sLog.outError("Error creating random guild %s", guildName.c_str());
			continue;
        }

        sGuildMgr.AddGuild(guild);

        // create random emblem
        uint32 st, cl, br, bc, bg;
        bg = urand(0, 51);
        bc = urand(0, 17);
        cl = urand(0, 17);
        br = urand(0, 7);
        st = urand(0, 180);
        guild->SetEmblem(st, cl, br, bc, bg);
        guild->SetGINFO(std::to_string(urand(10, 30)));

        sPlayerbotAIConfig.randomBotGuilds.push_back(guild->GetId());
        sLog.outBasic("Random Guild <%s>, GM: %s", guildName.c_str(), player->GetName());
        newGuilds = true;
    }

    if (newGuilds)
        sLog.outString("Total Random Guilds: %d", (uint32)sPlayerbotAIConfig.randomBotGuilds.size());
}

std::string RandomPlayerbotFactory::CreateRandomGuildName()
{
    auto result = CharacterDatabase.Query("SELECT MAX(name_id) FROM ai_playerbot_guild_names");
    if (!result)
    {
        sLog.outError("No more names left for random guilds");
        return "";
    }

    Field *fields = result->Fetch();
    uint32 maxId = fields[0].GetUInt32();

    uint32 id = urand(0, maxId);
    result = CharacterDatabase.PQuery("SELECT n.name FROM ai_playerbot_guild_names n "
            "LEFT OUTER JOIN guild e ON e.name = n.name "
            "WHERE e.guildid IS NULL AND n.name_id >= '%u' LIMIT 1", id);
    if (!result)
    {
        sLog.outError("No more names left for random guilds");
        return "";
    }

    fields = result->Fetch();
    std::string gname = fields[0].GetString();
    return gname;
}

#ifndef MANGOSBOT_ZERO
void RandomPlayerbotFactory::CreateRandomArenaTeams()
{
    std::vector<uint32> randomBots;

    auto results = CharacterDatabase.PQuery(
        "select `bot` from ai_playerbot_random_bots where event = 'add'");

    if (results)
    {
        do
        {
            Field* fields = results->Fetch();
            uint32 bot = fields[0].GetUInt32();
            randomBots.push_back(bot);
        } while (results->NextRow());
    }

    if (sPlayerbotAIConfig.deleteRandomBotArenaTeams && !sRandomPlayerbotMgr.arenaTeamsDeleted)
    {
        sLog.outString("Deleting random bot arena teams...");
        for (std::vector<uint32>::iterator i = randomBots.begin(); i != randomBots.end(); ++i)
        {
            ObjectGuid captain(HIGHGUID_PLAYER, *i);
            ArenaTeam* arenateam = sObjectMgr.GetArenaTeamByCaptain(captain);
            if (arenateam)
                //sObjectMgr.RemoveArenaTeam(arenateam->GetId());
                arenateam->Disband(NULL);
        }
        sLog.outString("Random bot arena teams deleted");

        sRandomPlayerbotMgr.arenaTeamsDeleted = true;
    }

    uint32 arenaTeamNumber = 0;
    std::map<uint32, uint32> teamsNumber;
    std::map<uint32, uint32> maxTeamsNumber;
    maxTeamsNumber[ARENA_TYPE_2v2] = (uint32)(sPlayerbotAIConfig.randomBotArenaTeamCount * 0.4f);
    maxTeamsNumber[ARENA_TYPE_3v3] = (uint32)(sPlayerbotAIConfig.randomBotArenaTeamCount * 0.3f);
    maxTeamsNumber[ARENA_TYPE_5v5] = (uint32)(sPlayerbotAIConfig.randomBotArenaTeamCount * 0.3f);
    std::vector<ObjectGuid> availableCaptains;
    for (std::vector<uint32>::iterator i = randomBots.begin(); i != randomBots.end(); ++i)
    {
        ObjectGuid captain(HIGHGUID_PLAYER, *i);
        ArenaTeam* arenateam = sObjectMgr.GetArenaTeamByCaptain(captain);
        if (arenateam)
        {
            teamsNumber[arenateam->GetType()]++;
            sPlayerbotAIConfig.randomBotArenaTeams.push_back(arenateam->GetId());
        }

        Player* player = sObjectMgr.GetPlayer(captain);
        if (player)
        {
            if (player->GetLevel() < DEFAULT_MAX_LEVEL)
                continue;

            uint8 slot = ArenaTeam::GetSlotByType(ArenaType(ARENA_TYPE_2v2));
            if (player->GetArenaTeamId(slot))
                continue;

            slot = ArenaTeam::GetSlotByType(ArenaType(ARENA_TYPE_3v3));
            if (player->GetArenaTeamId(slot))
                continue;

            slot = ArenaTeam::GetSlotByType(ArenaType(ARENA_TYPE_5v5));
            if (player->GetArenaTeamId(slot))
                continue;

            availableCaptains.push_back(captain);
        }
    }

    uint32 attempts = 0;
    for (; arenaTeamNumber < sPlayerbotAIConfig.randomBotArenaTeamCount; ++arenaTeamNumber)
    {
        if (attempts > sPlayerbotAIConfig.randomBotArenaTeamCount)
            break;

        ArenaType randomType = ARENA_TYPE_2v2;
        switch (urand(0, 2))
        {
        case 0:
            randomType = ARENA_TYPE_2v2;
            break;
        case 1:
            randomType = ARENA_TYPE_3v3;
            break;
        case 2:
            randomType = ARENA_TYPE_5v5;
            break;
        }

        std::string arenaTeamName = CreateRandomArenaTeamName();
        if (arenaTeamName.empty())
            continue;

        if (availableCaptains.empty())
        {
            sLog.outError("No captains for random arena teams available");
            continue;
        }

        int index = urand(0, availableCaptains.size() - 1);
        ObjectGuid captain = availableCaptains[index];
        Player* player = sObjectMgr.GetPlayer(captain);
        if (!player)
        {
            sLog.outError("Cannot find player for captain %d", player->GetGUIDLow());
            continue;
        }

        if (player->GetLevel() < DEFAULT_MAX_LEVEL)
        {
            sLog.outError("Bot %d must be level %d to create an arena team", player->GetGUIDLow(), DEFAULT_MAX_LEVEL);
            continue;
        }

        auto results = CharacterDatabase.PQuery("SELECT `type` FROM ai_playerbot_arena_team_names WHERE name = '%s'", arenaTeamName.c_str());
        if (!results)
        {
            sLog.outError("No valid types for arena teams");
            return;
        }

        Field *fields = results->Fetch();
        uint8 slot = fields[0].GetUInt32();

        std::string arenaTypeName;
        ArenaType type = ARENA_TYPE_2v2;
        switch (slot)
        {
        case 2:
            type = ARENA_TYPE_2v2;
            arenaTypeName = "2v2";
            break;
        case 3:
            type = ARENA_TYPE_3v3;
            arenaTypeName = "3v3";
            break;
        case 5:
            type = ARENA_TYPE_5v5;
            arenaTypeName = "5v5";
            break;
        }

        attempts++;

        if (type != randomType)
            continue;

        if (teamsNumber[type] >= maxTeamsNumber[type])
            continue;

        if (player->GetArenaTeamId(ArenaTeam::GetSlotByType(type)))
            continue;

        ArenaTeam* arenateam = new ArenaTeam();
        if (!arenateam->Create(player->GetObjectGuid(), type, arenaTeamName))
        {
            sLog.outError("Error creating arena team %s", arenaTeamName.c_str());
            continue;
        }
        arenateam->SetCaptain(player->GetObjectGuid());
        sLog.outBasic("Bot #%d %s:%d <%s>: captain of random Arena %s team - %s", player->GetGUIDLow(), player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName(), arenaTypeName.c_str(), arenateam->GetName().c_str());
        // set random emblem
        uint32 backgroundColor = urand(0xFF000000, 0xFFFFFFFF), emblemStyle = urand(0, 101), emblemColor = urand(0xFF000000, 0xFFFFFFFF), borderStyle = urand(0, 5), borderColor = urand(0xFF000000, 0xFFFFFFFF);
        arenateam->SetEmblem(backgroundColor, emblemStyle, emblemColor, borderStyle, borderColor);
        // set random kills (wip)
        //arenateam->SetStats(STAT_TYPE_GAMES_WEEK, urand(0, 30));
        //arenateam->SetStats(STAT_TYPE_WINS_WEEK, urand(0, arenateam->GetStats().games_week));
        //arenateam->SetStats(STAT_TYPE_GAMES_SEASON, urand(arenateam->GetStats().games_week, arenateam->GetStats().games_week * 5));
        //arenateam->SetStats(STAT_TYPE_WINS_SEASON, urand(arenateam->GetStats().wins_week, arenateam->GetStats().games_season));
        sObjectMgr.AddArenaTeam(arenateam);
        sPlayerbotAIConfig.randomBotArenaTeams.push_back(arenateam->GetId());

        for (uint32 i = 0; i < 10; i++)
        {
            if (arenateam->GetMembersSize() >= type)
                break;

            int index = urand(0, availableCaptains.size() - 1);
            ObjectGuid possibleMember = availableCaptains[index];
            if (possibleMember == captain)
                continue;

            Player* member = sObjectMgr.GetPlayer(possibleMember);
            if (!member)
                continue;
            if (member->GetArenaTeamId(arenateam->GetSlot()))
                continue;
            if (member->GetTeam() != player->GetTeam())
                continue;

            arenateam->AddMember(member->GetObjectGuid());
            sLog.outBasic("Bot #%d %s:%d <%s>: added to random Arena %s team - %s", member->GetGUIDLow(), member->GetTeam() == ALLIANCE ? "A" : "H", member->GetLevel(), member->GetName(), arenaTypeName.c_str(), arenateam->GetName().c_str());

            /*if (player->GetArenaTeamIdFromDB(possibleMember, type))
                continue;*/

        }

        if (arenateam->GetMembersSize() < type)
        {
            sLog.outBasic("Random Arena team %s %s: failed to get enough members, deleting...", arenaTypeName.c_str(), arenateam->GetName().c_str());
            arenateam->Disband(nullptr);
            return;
        }

        // set random rating
        arenateam->SetRatingForAll(urand(1500, 2700));
        arenateam->SaveToDB();

        sLog.outBasic("Random Arena team %s %s: created", arenaTypeName.c_str(), arenateam->GetName().c_str());
    }

    sLog.outString("%d random bot arena teams available", arenaTeamNumber);
}

std::string RandomPlayerbotFactory::CreateRandomArenaTeamName()
{
    auto result = CharacterDatabase.Query("SELECT MAX(name_id) FROM ai_playerbot_arena_team_names");
    if (!result)
    {
        sLog.outError("No more names left for random arena teams");
        return "";
    }

    Field *fields = result->Fetch();
    uint32 maxId = fields[0].GetUInt32();

    uint32 id = urand(0, maxId);
    result = CharacterDatabase.PQuery("SELECT n.name FROM ai_playerbot_arena_team_names n "
        "LEFT OUTER JOIN arena_team e ON e.name = n.name "
        "WHERE e.arenateamid IS NULL AND n.name_id >= '%u' LIMIT 1", id);
    if (!result)
    {
        sLog.outError("No more names left for random arena teams");
        return "";
    }

    fields = result->Fetch();
    std::string aname = fields[0].GetString();
    return aname;
}
#endif


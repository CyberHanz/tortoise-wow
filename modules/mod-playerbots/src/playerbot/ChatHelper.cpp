
#include "playerbot/playerbot.h"
#include "ChatHelper.h"
#include "playerbot/AiFactory.h"
#include "strategy/values/ItemUsageValue.h"
#include "playerbot/RandomItemMgr.h" // sRandomItemMgr.ItemStatWeight() -- see QueryItemUpgradeForRealPlayer() below.
#include <numeric>
#include <iomanip>
#include <regex>
#include <cctype>
#include <algorithm>
#include <boost/algorithm/string.hpp>

using namespace ai;

std::map<std::string, uint32> ChatHelper::consumableSubClasses;
std::map<std::string, uint32> ChatHelper::tradeSubClasses;
std::map<std::string, uint32> ChatHelper::itemQualities;
std::map<std::string, uint32> ChatHelper::projectileSubClasses;
std::map<std::string, std::pair<uint32, uint32>> ChatHelper::itemClasses;
std::map<std::string, uint32> ChatHelper::slots;
std::map<std::string, uint32> ChatHelper::skills;
std::map<std::string, ChatMsg> ChatHelper::chats;
std::map<uint8, std::string> ChatHelper::classes;
std::map<uint8, std::string> ChatHelper::races;
std::map<uint8, std::map<uint8, std::string> > ChatHelper::specs;
std::unordered_map<std::string, std::vector<uint32>> ChatHelper::spellIds;

template<class T>
static bool substrContainsInMap(const std::string& searchTerm, const std::map<std::string, T>& searchIn)
{
    for (typename std::map<std::string, T>::const_iterator i = searchIn.begin(); i != searchIn.end(); ++i)
    {
        std::string term = i->first;
        if (term.size() > 1 && searchTerm.find(term) != std::string::npos)
            return true;
    }

    return false;
}

ChatHelper::ChatHelper(PlayerbotAI* ai) : PlayerbotAIAware(ai)
{
    itemQualities["poor"] = ITEM_QUALITY_POOR;
    itemQualities["gray"] = ITEM_QUALITY_POOR;
    itemQualities["normal"] = ITEM_QUALITY_NORMAL;
    itemQualities["white"] = ITEM_QUALITY_NORMAL;
    itemQualities["uncommon"] = ITEM_QUALITY_UNCOMMON;
    itemQualities["green"] = ITEM_QUALITY_UNCOMMON;
    itemQualities["rare"] = ITEM_QUALITY_RARE;
    itemQualities["blue"] = ITEM_QUALITY_RARE;
    itemQualities["epic"] = ITEM_QUALITY_EPIC;
    itemQualities["violet"] = ITEM_QUALITY_EPIC;
    itemQualities["legendary"] = ITEM_QUALITY_LEGENDARY;
    itemQualities["yellow"] = ITEM_QUALITY_LEGENDARY;

    consumableSubClasses["potion"] = ITEM_SUBCLASS_POTION;
    consumableSubClasses["elixir"] = ITEM_SUBCLASS_ELIXIR;
    consumableSubClasses["flask"] = ITEM_SUBCLASS_FLASK;
    consumableSubClasses["scroll"] = ITEM_SUBCLASS_SCROLL;
    consumableSubClasses["food"] = ITEM_SUBCLASS_FOOD;
    consumableSubClasses["bandage"] = ITEM_SUBCLASS_BANDAGE;
    consumableSubClasses["enchant"] = ITEM_SUBCLASS_CONSUMABLE_OTHER;

    projectileSubClasses["arrows"] = ITEM_SUBCLASS_ARROW;
    projectileSubClasses["bullets"] = ITEM_SUBCLASS_BULLET;

    //tradeSubClasses["cloth"] = ITEM_SUBCLASS_CLOTH;
    //tradeSubClasses["leather"] = ITEM_SUBCLASS_LEATHER;
    //tradeSubClasses["metal"] = ITEM_SUBCLASS_METAL_STONE;
    //tradeSubClasses["stone"] = ITEM_SUBCLASS_METAL_STONE;
    //tradeSubClasses["ore"] = ITEM_SUBCLASS_METAL_STONE;
    //tradeSubClasses["meat"] = ITEM_SUBCLASS_MEAT;
    //tradeSubClasses["herb"] = ITEM_SUBCLASS_HERB;
    //tradeSubClasses["elemental"] = ITEM_SUBCLASS_ELEMENTAL;
    //tradeSubClasses["disenchants"] = ITEM_SUBCLASS_ENCHANTING;
    //tradeSubClasses["enchanting"] = ITEM_SUBCLASS_ENCHANTING;
    //tradeSubClasses["gems"] = ITEM_SUBCLASS_JEWELCRAFTING;
    //tradeSubClasses["jewels"] = ITEM_SUBCLASS_JEWELCRAFTING;
    //tradeSubClasses["jewelcrafting"] = ITEM_SUBCLASS_JEWELCRAFTING;

    itemClasses["1h axe"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_AXE };
    itemClasses["2h axe"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_AXE2 };
    itemClasses["bow"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_BOW };
    itemClasses["gun"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_GUN };
    itemClasses["1h mace"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_MACE };
    itemClasses["2h mace"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_MACE2 };
    itemClasses["polearm"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_POLEARM };
    itemClasses["1h sword"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_SWORD };
    itemClasses["2h sword"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_SWORD2 };
    itemClasses["staff"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_STAFF };
    itemClasses["first"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_FIST };
    itemClasses["dagger"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_DAGGER };
    itemClasses["thrown"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_THROWN };
    itemClasses["crossbow"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_CROSSBOW };
    itemClasses["wand"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_WAND };
    itemClasses["fishing pole"] = { ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_FISHING_POLE };

    itemClasses["bag"] = { ITEM_CLASS_CONTAINER, ITEM_SUBCLASS_CONTAINER };

    itemClasses["cloth"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_CLOTH };
    itemClasses["leather"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_LEATHER };
    itemClasses["mail"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_MAIL };
    itemClasses["plate"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_PLATE };
    itemClasses["shield"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_SHIELD };
    itemClasses["libram"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_LIBRAM };
    itemClasses["idol"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_IDOL };
    itemClasses["totem"] = { ITEM_CLASS_ARMOR, ITEM_SUBCLASS_ARMOR_TOTEM };

    slots["head"] = EQUIPMENT_SLOT_HEAD;
    slots["neck"] = EQUIPMENT_SLOT_NECK;
    slots["shoulder"] = EQUIPMENT_SLOT_SHOULDERS;
    slots["shirt"] = EQUIPMENT_SLOT_BODY;
    slots["chest"] = EQUIPMENT_SLOT_CHEST;
    slots["waist"] = EQUIPMENT_SLOT_WAIST;
    slots["legs"] = EQUIPMENT_SLOT_LEGS;
    slots["feet"] = EQUIPMENT_SLOT_FEET;
    slots["wrist"] = EQUIPMENT_SLOT_WRISTS;
    slots["hands"] = EQUIPMENT_SLOT_HANDS;
    slots["finger 1"] = EQUIPMENT_SLOT_FINGER1;
    slots["finger 2"] = EQUIPMENT_SLOT_FINGER2;
    slots["trinket 1"] = EQUIPMENT_SLOT_TRINKET1;
    slots["trinket 2"] = EQUIPMENT_SLOT_TRINKET2;
    slots["back"] = EQUIPMENT_SLOT_BACK;
    slots["main hand"] = EQUIPMENT_SLOT_MAINHAND;
    slots["off hand"] = EQUIPMENT_SLOT_OFFHAND;
    slots["ranged"] = EQUIPMENT_SLOT_RANGED;
    slots["tabard"] = EQUIPMENT_SLOT_TABARD;

    skills["first aid"] = SKILL_FIRST_AID;
    skills["fishing"] = SKILL_FISHING;
    skills["cooking"] = SKILL_COOKING;
    skills["alchemy"] = SKILL_ALCHEMY;
    skills["enchanting"] = SKILL_ENCHANTING;
    skills["engineering"] = SKILL_ENGINEERING;
    skills["leatherworking"] = SKILL_LEATHERWORKING;
    skills["blacksmithing"] = SKILL_BLACKSMITHING;
    skills["tailoring"] = SKILL_TAILORING;
    skills["herbalism"] = SKILL_HERBALISM;
    skills["mining"] = SKILL_MINING;
    skills["skinning"] = SKILL_SKINNING;

    chats["party"] = CHAT_MSG_PARTY;
    chats["p"] = CHAT_MSG_PARTY;
    chats["guild"] = CHAT_MSG_GUILD;
    chats["g"] = CHAT_MSG_GUILD;
    chats["raid"] = CHAT_MSG_RAID;
    chats["r"] = CHAT_MSG_RAID;
    chats["whisper"] = CHAT_MSG_WHISPER;
    chats["w"] = CHAT_MSG_WHISPER;

    classes[CLASS_DRUID] = "druid";
    specs[CLASS_DRUID][0] = "balance";
    specs[CLASS_DRUID][1] = "feral combat";
    specs[CLASS_DRUID][2] = "restoration";

    classes[CLASS_HUNTER] = "hunter";
    specs[CLASS_HUNTER][0] = "beast mastery";
    specs[CLASS_HUNTER][1] = "marksmanship";
    specs[CLASS_HUNTER][2] = "survival";

    classes[CLASS_MAGE] = "mage";
    specs[CLASS_MAGE][0] = "arcane";
    specs[CLASS_MAGE][1] = "fire";
    specs[CLASS_MAGE][2] = "frost";

    classes[CLASS_PALADIN] = "paladin";
    specs[CLASS_PALADIN][0] = "holy";
    specs[CLASS_PALADIN][1] = "protection";
    specs[CLASS_PALADIN][2] = "retribution";

    classes[CLASS_PRIEST] = "priest";
    specs[CLASS_PRIEST][0] = "discipline";
    specs[CLASS_PRIEST][1] = "holy";
    specs[CLASS_PRIEST][2] = "shadow";

    classes[CLASS_ROGUE] = "rogue";
    specs[CLASS_ROGUE][0] = "assasination";
    specs[CLASS_ROGUE][1] = "combat";
    specs[CLASS_ROGUE][2] = "subtlety";

    classes[CLASS_SHAMAN] = "shaman";
    specs[CLASS_SHAMAN][0] = "elemental";
    specs[CLASS_SHAMAN][1] = "enhancement";
    specs[CLASS_SHAMAN][2] = "restoration";

    classes[CLASS_WARLOCK] = "warlock";
    specs[CLASS_WARLOCK][0] = "affliction";
    specs[CLASS_WARLOCK][1] = "demonology";
    specs[CLASS_WARLOCK][2] = "destruction";

    classes[CLASS_WARRIOR] = "warrior";
    specs[CLASS_WARRIOR][0] = "arms";
    specs[CLASS_WARRIOR][1] = "fury";
    specs[CLASS_WARRIOR][2] = "protection";

#ifdef MANGOSBOT_TWO
    classes[CLASS_DEATH_KNIGHT] = "dk";
    specs[CLASS_DEATH_KNIGHT][0] = "blood";
    specs[CLASS_DEATH_KNIGHT][1] = "frost";
    specs[CLASS_DEATH_KNIGHT][2] = "unholy";
#endif

    races[RACE_DWARF] = "Dwarf";
    races[RACE_GNOME] = "Gnome";
    races[RACE_HUMAN] = "Human";
    races[RACE_NIGHTELF] = "Night Elf";
    races[RACE_ORC] = "Orc";
    races[RACE_TAUREN] = "Tauren";
    races[RACE_TROLL] = "Troll";
    races[RACE_UNDEAD] = "Undead";
    races[RACE_GOBLIN] = "Goblin";
    races[RACE_HIGH_ELF] = "High Elf";
#ifndef MANGOSBOT_ZERO
    races[RACE_BLOODELF] = "Blood Elf";
    races[RACE_DRAENEI] = "Draenei";
#endif
}

std::string ChatHelper::formatMoney(uint32 copper)
{
    std::ostringstream out;
	if (!copper)
	{
		out << "0";
		return out.str();
	}

    uint32 gold = uint32(copper / 10000);
    copper -= (gold * 10000);
    uint32 silver = uint32(copper / 100);
    copper -= (silver * 100);

    bool space = false;
    if (gold > 0)
    {
        out << gold <<  "g";
        space = true;
    }

    if (silver > 0 && gold < 50)
    {
        if (space) out << " ";
        out << silver <<  "s";
        space = true;
    }

	if (copper > 0 && gold < 10)
	{
        if (space) out << " ";
		out << copper <<  "c";
	}

    return out.str();
}

uint32 ChatHelper::parseMoney(const std::string& text)
{
    // if user specified money in ##g##s##c format
    std::string acum = "";
    uint32 copper = 0;
    for (uint8 i = 0; i < text.length(); i++)
    {
        if (text[i] == 'g')
        {
            copper += (atol(acum.c_str()) * 100 * 100);
            acum = "";
        }
        else if (text[i] == 'c')
        {
            copper += atol(acum.c_str());
            acum = "";
        }
        else if (text[i] == 's')
        {
            copper += (atol(acum.c_str()) * 100);
            acum = "";
        }
        else if (text[i] == ' ')
            break;
        else if (text[i] >= 48 && text[i] <= 57)
            acum += text[i];
        else
        {
            copper = 0;
            break;
        }
    }
    return copper;
}

std::set<uint32> ChatHelper::ExtractAllQuestIds(const std::string& text)
{
    std::set<uint32> ids;

    static const std::regex rgx("Hquest:[0-9]+");
    auto begin = std::sregex_iterator(text.begin(), text.end(), rgx);
    auto end = std::sregex_iterator();
    for (std::sregex_iterator i = begin; i != end; ++i)
    {
        std::smatch match = *i;
        ids.insert(std::stoi(match.str().erase(0, 7)));
    }

    return ids;
}

std::set<uint32> ChatHelper::ExtractAllItemIds(const std::string& text)
{
    std::set<uint32> ids;

    static const std::regex rgx("Hitem:[0-9]+");
    auto begin = std::sregex_iterator(text.begin(), text.end(), rgx);
    auto end = std::sregex_iterator();
    for (std::sregex_iterator i = begin; i != end; ++i)
    {
        std::smatch match = *i;
        ids.insert(std::stoi(match.str().erase(0, 6)));
    }

    return ids;
}

std::set<uint32> ChatHelper::ExtractAllSkillIds(const std::string& text)
{
    std::set<uint32> ids;

    static const std::regex rgx("Hskill:[0-9]+");
    auto begin = std::sregex_iterator(text.begin(), text.end(), rgx);
    auto end = std::sregex_iterator();
    for (std::sregex_iterator i = begin; i != end; ++i)
    {
        std::smatch match = *i;
        ids.insert(std::stoi(match.str().erase(0, 7)));
    }

    return ids;
}

std::set<uint32> ChatHelper::ExtractAllFactionIds(const std::string& text)
{
    std::set<uint32> ids;

    static const std::regex rgx("Hfaction:[0-9]+");
    auto begin = std::sregex_iterator(text.begin(), text.end(), rgx);
    auto end = std::sregex_iterator();
    for (std::sregex_iterator i = begin; i != end; ++i)
    {
        std::smatch match = *i;
        ids.insert(std::stoi(match.str().erase(0, 9)));
    }

    return ids;
}

ItemIds ChatHelper::parseItems(const std::string& text, bool validate)
{
    std::vector<uint32> itemIDsUnordered = parseItemsUnordered(text, validate);
    return ItemIds(itemIDsUnordered.begin(), itemIDsUnordered.end());
}

std::vector<uint32> ChatHelper::parseItemsUnordered(const std::string& text, bool validate)
{
    std::string textCpy = text;

    // Remove gameobject links
    if (textCpy.find("Hfound:") != -1)
    {
        std::vector<std::string> goLinks = findSubstringsBetween(textCpy, "|c", "|r", true);
        for (const std::string& goLink : goLinks)
        {
            std::vector<std::string> goIDs = findSubstringsBetween(goLink, "Hfound:", ":");
            if (!goIDs.empty())
            {
                replaceSubstring(textCpy, goLink, "");
            }
        }
    }

    // Replace all item links with item ids
    if (textCpy.find("Hitem:") != -1)
    {
        std::vector<std::string> itemLinks = findSubstringsBetween(textCpy, "|c", "|r", true);
        for (const std::string& itemLink : itemLinks)
        {
            std::vector<std::string> itemIDs = findSubstringsBetween(itemLink, "Hitem:", ":");
            if (!itemIDs.empty())
            {
                std::ostringstream itemIDWithSpaces;
                itemIDWithSpaces << " " << itemIDs[0] << " ";
                replaceSubstring(textCpy, itemLink, itemIDWithSpaces.str());
            }
        }
    }

    std::vector<uint32> itemIds;
    for (const std::string& itemStr : splitString(textCpy, " "))
    {
        if (itemStr.empty())
        {
            continue;
        }

        if (isNumeric(itemStr))
        {
            const uint32 itemID = std::stoi(itemStr);
            if (!validate || sObjectMgr.GetItemPrototype(itemID) != nullptr)
            {
                itemIds.push_back(std::stoi(itemStr));
            }
        }
    }

    return itemIds;
}

std::set<std::string> ChatHelper::parseItemQualifiers(const std::string& text)
{
    std::set<std::string> qualifiers;

    uint8 pos = 0;
    while (true)
    {
        int i = text.find("Hitem:", pos);
        if (i == -1)
            break;
        pos = i + 6;
        int endPos = text.find('|', pos);
        if (endPos == -1)
            break;

        std::string qualifierString = text.substr(pos, endPos - pos);

        qualifiers.insert(qualifierString);
    }

    return qualifiers;
}

namespace
{
    // Ticket 4a: keeps numeric fields compact -- an exact integer prints as
    // an integer, anything else prints with one decimal. Used only for the
    // float fields on ItemPrototype (Damage/weapon speed) below.
    std::string FormatCompactNumber(float value)
    {
        std::ostringstream out;
        if (value == static_cast<int64>(value))
            out << static_cast<int64>(value);
        else
            out << std::fixed << std::setprecision(1) << value;
        return out.str();
    }
}

// Ticket 4a: chat itemlink grounding -- see the declaration in ChatHelper.h
// for the full contract. Reuses parseItemQualifiers() above to find every
// link, ItemQualifier to parse each one, and ItemQualifier::GetProto() to
// resolve it against the in-memory item template cache (no DB query). Name
// resolution mirrors formatItem() below exactly (localized name override,
// then the random-property suffix) -- just emitted as plain text instead of
// a chat-link, since this goes into the LLM prompt, not to chat. An item id
// that no longer resolves (removed/unknown) is skipped rather than
// reported with guessed data.
namespace
{
    // Human-readable WoW names for the chat-context item block
    // (BuildItemContextBlock() below). Deliberately local to this file and
    // scoped only to what that block needs -- not a general-purpose
    // class/subclass/slot/stat registry (ChatHelper::itemClasses/slots above
    // already serve a different, name->id parsing direction for /wtb-style
    // filters and don't cover every subclass this block can emit). Falls
    // back to the raw numeric value for anything unmapped so a field is
    // never silently dropped, only ever shown as a number instead of a name.
    std::string GetItemClassContextName(uint32 itemClass, uint32 itemSubClass)
    {
        switch (itemClass)
        {
        case ITEM_CLASS_CONSUMABLE:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_POTION: return "Potion";
            case ITEM_SUBCLASS_ELIXIR: return "Elixir";
            case ITEM_SUBCLASS_FLASK: return "Flask";
            case ITEM_SUBCLASS_SCROLL: return "Scroll";
            case ITEM_SUBCLASS_FOOD: return "Food & Drink";
            case ITEM_SUBCLASS_ITEM_ENHANCEMENT: return "Item Enhancement";
            case ITEM_SUBCLASS_BANDAGE: return "Bandage";
            default: return "Consumable";
            }
        case ITEM_CLASS_CONTAINER:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_SOUL_CONTAINER: return "Soul Bag";
            case ITEM_SUBCLASS_HERB_CONTAINER: return "Herb Bag";
            case ITEM_SUBCLASS_ENCHANTING_CONTAINER: return "Enchanting Bag";
            case ITEM_SUBCLASS_ENGINEERING_CONTAINER: return "Engineering Bag";
            case ITEM_SUBCLASS_GEM_CONTAINER: return "Gem Bag";
            case ITEM_SUBCLASS_MINING_CONTAINER: return "Mining Bag";
            case ITEM_SUBCLASS_LEATHERWORKING_CONTAINER: return "Leatherworking Bag";
            default: return "Bag";
            }
        case ITEM_CLASS_WEAPON:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_WEAPON_AXE: return "One-Handed Axe";
            case ITEM_SUBCLASS_WEAPON_AXE2: return "Two-Handed Axe";
            case ITEM_SUBCLASS_WEAPON_BOW: return "Bow";
            case ITEM_SUBCLASS_WEAPON_GUN: return "Gun";
            case ITEM_SUBCLASS_WEAPON_MACE: return "One-Handed Mace";
            case ITEM_SUBCLASS_WEAPON_MACE2: return "Two-Handed Mace";
            case ITEM_SUBCLASS_WEAPON_POLEARM: return "Polearm";
            case ITEM_SUBCLASS_WEAPON_SWORD: return "One-Handed Sword";
            case ITEM_SUBCLASS_WEAPON_SWORD2: return "Two-Handed Sword";
            case ITEM_SUBCLASS_WEAPON_STAFF: return "Staff";
            case ITEM_SUBCLASS_WEAPON_FIST: return "Fist Weapon";
            case ITEM_SUBCLASS_WEAPON_DAGGER: return "Dagger";
            case ITEM_SUBCLASS_WEAPON_THROWN: return "Thrown Weapon";
            case ITEM_SUBCLASS_WEAPON_SPEAR: return "Spear";
            case ITEM_SUBCLASS_WEAPON_CROSSBOW: return "Crossbow";
            case ITEM_SUBCLASS_WEAPON_WAND: return "Wand";
            case ITEM_SUBCLASS_WEAPON_FISHING_POLE: return "Fishing Pole";
            default: return "Weapon";
            }
        case ITEM_CLASS_GEM: return "Gem";
        case ITEM_CLASS_ARMOR:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_ARMOR_CLOTH: return "Cloth Armor";
            case ITEM_SUBCLASS_ARMOR_LEATHER: return "Leather Armor";
            case ITEM_SUBCLASS_ARMOR_MAIL: return "Mail Armor";
            case ITEM_SUBCLASS_ARMOR_PLATE: return "Plate Armor";
            case ITEM_SUBCLASS_ARMOR_BUCKLER: return "Buckler";
            case ITEM_SUBCLASS_ARMOR_SHIELD: return "Shield";
            case ITEM_SUBCLASS_ARMOR_LIBRAM: return "Libram";
            case ITEM_SUBCLASS_ARMOR_IDOL: return "Idol";
            case ITEM_SUBCLASS_ARMOR_TOTEM: return "Totem";
            default: return "Armor";
            }
        case ITEM_CLASS_REAGENT: return "Reagent";
        case ITEM_CLASS_PROJECTILE:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_ARROW: return "Arrow";
            case ITEM_SUBCLASS_BULLET: return "Bullet";
            default: return "Projectile";
            }
        case ITEM_CLASS_TRADE_GOODS:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_PARTS: return "Parts";
            case ITEM_SUBCLASS_EXPLOSIVES: return "Explosives";
            case ITEM_SUBCLASS_DEVICES: return "Devices";
            case ITEM_SUBCLASS_CLOTH: return "Cloth";
            case ITEM_SUBCLASS_LEATHER: return "Leather";
            case ITEM_SUBCLASS_METAL_STONE: return "Metal & Stone";
            case ITEM_SUBCLASS_MEAT: return "Meat";
            case ITEM_SUBCLASS_HERB: return "Herb";
            case ITEM_SUBCLASS_ELEMENTAL: return "Elemental";
            case ITEM_SUBCLASS_ENCHANTING: return "Enchanting";
            default: return "Trade Goods";
            }
        case ITEM_CLASS_RECIPE:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_LEATHERWORKING_PATTERN: return "Leatherworking Pattern";
            case ITEM_SUBCLASS_TAILORING_PATTERN: return "Tailoring Pattern";
            case ITEM_SUBCLASS_ENGINEERING_SCHEMATIC: return "Engineering Schematic";
            case ITEM_SUBCLASS_BLACKSMITHING: return "Blacksmithing Plan";
            case ITEM_SUBCLASS_COOKING_RECIPE: return "Recipe";
            case ITEM_SUBCLASS_ALCHEMY_RECIPE: return "Alchemy Recipe";
            case ITEM_SUBCLASS_FIRST_AID_MANUAL: return "First Aid Manual";
            case ITEM_SUBCLASS_ENCHANTING_FORMULA: return "Enchanting Formula";
            case ITEM_SUBCLASS_FISHING_MANUAL: return "Fishing Manual";
            case ITEM_SUBCLASS_JEWELCRAFT_PLANS: return "Jewelcrafting Design";
            default: return "Recipe";
            }
        case ITEM_CLASS_MONEY: return "Money";
        case ITEM_CLASS_QUIVER:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_AMMO_POUCH: return "Ammo Pouch";
            default: return "Quiver";
            }
        case ITEM_CLASS_QUEST: return "Quest Item";
        case ITEM_CLASS_KEY:
            switch (itemSubClass)
            {
            case ITEM_SUBCLASS_LOCKPICK: return "Lockpick";
            default: return "Key";
            }
        case ITEM_CLASS_PERMANENT: return "Permanent";
        case ITEM_CLASS_JUNK: return "Junk";
        default:
            // Unknown class entirely -- fall back to the raw pair rather
            // than guessing a name.
            return "class " + std::to_string(itemClass) + "/" + std::to_string(itemSubClass);
        }
    }

    std::string GetInventoryTypeContextName(uint32 invType)
    {
        switch (invType)
        {
        case INVTYPE_NON_EQUIP: return "Not equippable";
        case INVTYPE_HEAD: return "Head";
        case INVTYPE_NECK: return "Neck";
        case INVTYPE_SHOULDERS: return "Shoulder";
        case INVTYPE_BODY: return "Shirt";
        case INVTYPE_CHEST: return "Chest";
        case INVTYPE_WAIST: return "Waist";
        case INVTYPE_LEGS: return "Legs";
        case INVTYPE_FEET: return "Feet";
        case INVTYPE_WRISTS: return "Wrist";
        case INVTYPE_HANDS: return "Hands";
        case INVTYPE_FINGER: return "Finger";
        case INVTYPE_TRINKET: return "Trinket";
        case INVTYPE_WEAPON: return "One-Hand";
        case INVTYPE_SHIELD: return "Off Hand (Shield)";
        case INVTYPE_RANGED: return "Ranged";
        case INVTYPE_CLOAK: return "Back";
        case INVTYPE_2HWEAPON: return "Two-Hand";
        case INVTYPE_BAG: return "Bag";
        case INVTYPE_TABARD: return "Tabard";
        case INVTYPE_ROBE: return "Chest";
        case INVTYPE_WEAPONMAINHAND: return "Main Hand";
        case INVTYPE_WEAPONOFFHAND: return "Off Hand";
        case INVTYPE_HOLDABLE: return "Held In Off-hand";
        case INVTYPE_AMMO: return "Ammo";
        case INVTYPE_THROWN: return "Thrown";
        case INVTYPE_RANGEDRIGHT: return "Ranged";
        case INVTYPE_QUIVER: return "Quiver";
        case INVTYPE_RELIC: return "Relic";
        default: return "invType " + std::to_string(invType);
        }
    }

    std::string GetItemStatContextName(uint32 statType)
    {
        switch (statType)
        {
        case ITEM_MOD_MANA: return "Mana";
        case ITEM_MOD_HEALTH: return "Health";
        case ITEM_MOD_AGILITY: return "Agility";
        case ITEM_MOD_STRENGTH: return "Strength";
        case ITEM_MOD_INTELLECT: return "Intellect";
        case ITEM_MOD_SPIRIT: return "Spirit";
        case ITEM_MOD_STAMINA: return "Stamina";
        default: return "stat " + std::to_string(statType);
        }
    }

    // Human-readable reason for an equip check that did not come back
    // EQUIP_ERR_OK, for the specific, common proficiency/eligibility codes
    // (see Item.h's InventoryResult) -- returns "" for anything else rather
    // than guess a reason that isn't really a proficiency/eligibility
    // mismatch (e.g. a full inventory).
    std::string GetEquipCheckReasonContextName(InventoryResult result)
    {
        switch (result)
        {
        case EQUIP_ERR_NO_REQUIRED_PROFICIENCY: return "lacks the required armor/weapon proficiency";
        case EQUIP_ERR_YOU_CAN_NEVER_USE_THAT_ITEM:
        case EQUIP_ERR_YOU_CAN_NEVER_USE_THAT_ITEM2: return "this class can never use this item";
        case EQUIP_ERR_CANT_EQUIP_LEVEL_I: return "character level too low";
        case EQUIP_ERR_CANT_EQUIP_SKILL: return "lacks the required skill";
        case EQUIP_ERR_CANT_EQUIP_RANK: return "lacks the required rank";
        case EQUIP_ERR_CANT_EQUIP_REPUTATION: return "lacks the required reputation";
        default: return "";
        }
    }

    // Gear-understanding (2026-09-18): plain display name for a real,
    // currently-equipped Item*, kept as its own small helper rather than
    // reusing/touching the candidate-item name block in
    // BuildItemContextBlock() below -- same locale-override lookup plus
    // random-property suffix, just driven off an Item* (GetItemRandomPropertyId())
    // instead of an ItemQualifier.
    std::string GetItemDisplayName(Item* item, int loc_idx)
    {
        ItemPrototype const* proto = item->GetProto();
        std::string name = proto->Name1;
        if (loc_idx >= 0)
        {
            std::string tname;
            sObjectMgr.GetItemLocaleStrings(proto->ItemId, loc_idx, &tname);
            if (!tname.empty())
                name = tname;
        }

        int32 randomPropertyId = item->GetItemRandomPropertyId();
        if (randomPropertyId)
        {
            ItemRandomPropertiesEntry const* item_rand = sItemRandomPropertiesStore.LookupEntry(abs(randomPropertyId));
            if (item_rand)
            {
                int suffixLocIdx = loc_idx >= 0 ? loc_idx : 0;
                std::string suffix = item_rand->nameSuffix[suffixLocIdx];
                if (!suffix.empty())
                    name += " " + suffix;
            }
        }

        return name;
    }

    // Equipped-item clickability (2026-09-20): BuildItemContextBlock()
    // already resolves the current slot item via CurrentItemInSlot() and
    // writes its display name as currentEquipped=. LinkifyItemMentions()
    // can only wrap that name when a real qualifier is in the caller's
    // linkable set. Construct the qualifier from the live Item* (item id,
    // enchant, random property) -- never from the display name -- and store
    // GetLinkQualifier(), the same format parseItemQualifiers() /
    // LinkifyItemMentions() already use (linkQualifier=true). Weapon,
    // armor, ring, and trinket all go through this same CurrentItemInSlot()
    // result; empty/unresolvable items are skipped, not guessed.
    void AddEquippedItemToLinkableQualifiers(std::set<std::string>* outLinkableQualifiers, Item* item)
    {
        if (!outLinkableQualifiers || !item)
            return;

        ItemPrototype const* proto = item->GetProto();
        if (!proto || !proto->ItemId)
            return;

        ItemQualifier qualifier(item);
        if (!qualifier.GetId() || !qualifier.GetProto())
            return;

        outLinkableQualifiers->insert(qualifier.GetLinkQualifier());
    }
}

// Speaker/player-grounding, step 1 -- see the declaration in ChatHelper.h
// for the full contract. Reuses isNameMentioned()'s own case-insensitive,
// word-boundary-safe match unmodified (the same helper
// needsCurrentLocationContext()/GetLocationPhraseProfiles() already reuse
// for their own phrase checks below) rather than duplicating that logic
// here.
bool ChatHelper::MessageRefersToSpeaker(const std::string& message)
{
    // 2026-09-19 widened (Hans's live-test feedback, single-subject gear-
    // chat fix): "mijn character" ("my character") is just as clear a
    // self-reference as "mij" ("voor mijn character" = "for my
    // character") -- still a fixed, deterministic phrase match, not a
    // stem/prefix match on "mijn" in general, which stays out of scope on
    // purpose: "mijn zwaard" ("my sword") is a possessive about an
    // unrelated object, not a self-reference to the SPEAKER's own
    // character.
    return isNameMentioned(message, "mij") || isNameMentioned(message, "mijn character");
}

// Speaker/player-grounding, step 1b -- see the declaration in ChatHelper.h
// for the full contract. Mirror-image of MessageRefersToSpeaker() above:
// matches the literal Dutch second-person pronoun "jou"/"jij" ("you"),
// i.e. an explicit reference to the bot itself, not just the bot being
// addressed by its own name.
bool ChatHelper::MessageRefersToBot(const std::string& message)
{
    return isNameMentioned(message, "jou") || isNameMentioned(message, "jij");
}

// Item follow-up cache topic-switch fix -- see the declaration in
// ChatHelper.h for the full contract. Deliberately a narrow deny-list of
// known no-topic filler lines, matched the exact same way as every other
// fixed-phrase chat signal in this file, rather than any attempt at
// positively recognising "a clear gear reference" in general.
bool ChatHelper::IsGenericNoTopicFollowUp(const std::string& message)
{
    return isNameMentioned(message, "en nu") || isNameMentioned(message, "hallo") || isNameMentioned(message, "iemand hier") || isNameMentioned(message, "hoe gaat het nu");
}

namespace
{
    // Speaker/player-grounding, step 2 (2026-09-19 addition, Hans's
    // "onderzoek de kleinste veilige manier" ask): a real player has no
    // PlayerbotAI, so ItemUsageValue::QueryItemUsageForEquip() (the bot's own
    // equip-decision evaluator) is unreachable for them -- see the guard in
    // BuildItemContextBlock() below. Rather than report "upgrade=unknown"
    // (which an LLM tends to paper over with general WoW knowledge instead of
    // admitting it doesn't know) this gives an authoritative verdict computed
    // from the same class/spec stat-weighting PlayerBots itself uses for gear
    // scoring -- RandomItemMgr::ItemStatWeight() -- but WITHOUT going through
    // any PlayerbotAI-owned API:
    //   - ItemStatWeight(Player*, ItemQualifier&) / (Player*, Item*) use only
    //     player->getClass() and RandomItemMgr::GetPlayerSpecId(player).
    //   - GetPlayerSpecId() -> GetPlayerSpecName() -> AiFactory::
    //     GetPlayerSpecTab()/GetPlayerSpecTabs() read only player->GetLevel(),
    //     player->getClassMask(), and the player's own actually-learned
    //     sTalentStore/sTalentTabStore ranks.
    // Every one of those is a plain core Player API (confirmed by direct
    // inspection of RandomItemMgr.cpp/AiFactory.cpp) -- so this
    // authoritatively reflects a REAL human player's own actual class and
    // talent allocation, never a guess and never a bot inventory-management
    // preference.
    //
    // Deliberately narrower than PlayerBots' own full equip decision tree
    // (ItemUsageValue::QueryItemUsageForEquip()): it skips quiver/tabard/
    // container handling, MustEquipForQuest, and force-item-usage
    // special-casing, since those are bot inventory-management PREFERENCES,
    // not authoritative class/spec facts a real player's question is asking
    // about. `currentItem` is null-safe -- an empty slot compares as "any
    // positive weight is an upgrade" rather than a 0-vs-0 draw.
    struct ItemUpgradeVerdict
    {
        bool isUpgrade;
        std::string reason;
    };

    ItemUpgradeVerdict QueryItemUpgradeForRealPlayer(ItemQualifier& qualifier, Item* currentItem, Player* player)
    {
        uint32 candidateWeight = sRandomItemMgr.ItemStatWeight(player, qualifier);
        uint32 currentWeight = currentItem ? sRandomItemMgr.ItemStatWeight(player, currentItem) : 0;

        if (candidateWeight > currentWeight)
            return { true, "scores higher than your currently equipped item for your class/spec" };

        if (!currentItem)
            return { false, "contributes no useful stats for your class/spec" };

        return { false, "does not score higher than your currently equipped item for your class/spec" };
    }
}

std::string ChatHelper::BuildItemContextBlock(const std::string& message, Player* bot)
{
    // Item follow-up cache, step 2 -- see the declaration in ChatHelper.h
    // for the full contract. Thin wrapper only; all real work now lives in
    // the qualifier-based overload below.
    return BuildItemContextBlock(parseItemQualifiers(message), bot);
}

std::string ChatHelper::BuildItemContextBlock(std::set<std::string> const& qualifierStrings, Player* bot, std::set<std::string>* outResolvedQualifiers, std::set<std::string>* outLinkableQualifiers)
{
    if (qualifierStrings.empty())
        return "";

    const size_t maxItems = 5; // keep the block small -- see the comment on the declaration.
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();

    std::ostringstream out;
    out << "<item data>\n";
    size_t resolvedCount = 0;

    for (const std::string& qualifierString : qualifierStrings)
    {
        if (resolvedCount >= maxItems)
            break;

        ItemQualifier qualifier(qualifierString);
        ItemPrototype const* proto = qualifier.GetProto();
        if (!proto)
            continue; // unknown/removed item id -- nothing authoritative to report, skip rather than guess.

        ++resolvedCount;
        if (outResolvedQualifiers)
            outResolvedQualifiers->insert(qualifierString);
        if (outLinkableQualifiers)
            outLinkableQualifiers->insert(qualifierString);

        std::string name = proto->Name1;
        if (loc_idx >= 0)
        {
            std::string tname;
            sObjectMgr.GetItemLocaleStrings(qualifier.GetId(), loc_idx, &tname);
            if (!tname.empty())
                name = tname;
        }
        if (qualifier.GetRandomPropertyId())
        {
            ItemRandomPropertiesEntry const* item_rand = sItemRandomPropertiesStore.LookupEntry(abs(qualifier.GetRandomPropertyId()));
            if (item_rand)
            {
                int suffixLocIdx = loc_idx >= 0 ? loc_idx : 0;
                std::string suffix = item_rand->nameSuffix[suffixLocIdx];
                if (!suffix.empty())
                    name += " " + suffix;
            }
        }

        out << "- entry=" << proto->ItemId << " name=\"" << name << "\""
            << " quality=" << proto->Quality
            << " ilvl=" << proto->ItemLevel
            << " type=\"" << GetItemClassContextName(proto->Class, proto->SubClass) << "\""
            << " slot=\"" << GetInventoryTypeContextName(proto->InventoryType) << "\"";

        // Bot-specific, authoritative equip eligibility (2026-09-10) -- same
        // equip checks ItemUsageValue::QueryItemUsageForEquip() itself uses
        // for an item not currently in the bot's own bags
        // (Player::CanUseItem() then, if that passes,
        // RandomPlayerbotMgr::CanEquipUnseenItem()): class/race/level
        // restrictions and armor/weapon proficiency all flow through these,
        // so e.g. a Warlock + Leather item correctly comes back canEquip=no
        // here. Only emitted for genuinely equippable slot types -- a
        // non-equippable item (consumable, quest item, etc.) gets no
        // canEquip field at all, same "don't invent a field" rule as the
        // rest of this block. `reason` is included only when the equip
        // check reports one of the specific, known proficiency/eligibility
        // codes (see GetEquipCheckReasonContextName()) -- omitted rather
        // than guessed otherwise.
        if (bot && proto->InventoryType != INVTYPE_NON_EQUIP)
        {
            InventoryResult equipResult = bot->CanUseItem(proto);
            if (equipResult == EQUIP_ERR_OK)
            {
                uint16 dest;
                equipResult = RandomPlayerbotMgr::CanEquipUnseenItem(bot, NULL_SLOT, dest, proto->ItemId);
            }

            if (equipResult == EQUIP_ERR_OK)
            {
                out << " canEquip=yes";

                // Gear-understanding, smallest next step (2026-09-18):
                // resolve this item's own equip slot and fetch whatever the
                // bot currently has there via the existing
                // ItemUsageValue::CurrentItemInSlot() helper (same
                // RandomPlayerbotMgr::CanEquipUnseenItem() slot resolution as
                // the canEquip check just above), then ask
                // ItemUsageValue::QueryItemUsageForEquip() -- the exact
                // comparison PlayerBots itself uses to decide whether to
                // equip something -- for the upgrade verdict. No new
                // stat-weight/comparison logic is introduced here.
                Item* currentItem = ItemUsageValue::CurrentItemInSlot(proto, bot);
                if (currentItem)
                {
                    out << " currentEquipped=\"" << GetItemDisplayName(currentItem, loc_idx) << "\"";
                    AddEquippedItemToLinkableQualifiers(outLinkableQualifiers, currentItem);
                }
                else
                    out << " currentEquipped=empty";

                // Speaker/player-grounding safety guard (2026-09-19
                // addition): QueryItemUsageForEquip() unconditionally
                // dereferences GetBotAI(bot) internally with no null check
                // of its own -- fine for the bot's own character (always
                // has a PlayerbotAI), but `bot` here can now also be the
                // real speaker's own Player* (see MessageRefersToSpeaker()
                // in ChatHelper.h/PlayerbotChatAI.cpp's call site), which
                // has none. Calling it unguarded for a real player would
                // crash the server, not just report a wrong verdict -- so
                // the upgrade verdict is only ever computed when a
                // PlayerbotAI actually exists, and reported as
                // "upgrade=unknown" (never guessed) otherwise, same "don't
                // invent a field" rule the rest of this block already
                // follows for a field with no authoritative answer.
                if (GetBotAI(bot))
                {
                    switch (ItemUsageValue::QueryItemUsageForEquip(qualifier, bot))
                    {
                    case ItemUsage::ITEM_USAGE_EQUIP:
                        out << " upgrade=yes reason=\"favored by PlayerBots' own equip stat/quality comparison\"";
                        break;
                    case ItemUsage::ITEM_USAGE_BROKEN_EQUIP:
                        out << " upgrade=yes reason=\"replaces a broken equipped item\"";
                        break;
                    case ItemUsage::ITEM_USAGE_BAD_EQUIP:
                        out << " upgrade=yes reason=\"only fills an empty or unsuitable slot, not a stat upgrade\"";
                        break;
                    default:
                        out << " upgrade=no";
                        if (currentItem)
                            out << " reason=\"not favored over the currently equipped item\"";
                        break;
                    }
                }
                else
                {
                    // Speaker/player-grounding, step 3: a real player has no
                    // PlayerbotAI, so QueryItemUsageForEquip() above is
                    // unreachable here -- QueryItemUpgradeForRealPlayer()
                    // (see its own comment above) gives an authoritative,
                    // class/spec-stat-weight-based verdict instead of
                    // reporting "unknown" or falling back to general WoW
                    // knowledge.
                    ItemUpgradeVerdict verdict = QueryItemUpgradeForRealPlayer(qualifier, currentItem, bot);
                    out << (verdict.isUpgrade ? " upgrade=yes" : " upgrade=no") << " reason=\"" << verdict.reason << "\"";
                }
            }
            else
            {
                out << " canEquip=no";
                std::string equipReason = GetEquipCheckReasonContextName(equipResult);
                if (!equipReason.empty())
                    out << " reason=\"" << equipReason << "\"";
                out << " upgrade=unknown";
            }
        }

        if (proto->Armor)
            out << " armor=" << proto->Armor;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
        {
            if (proto->Damage[i].DamageMin || proto->Damage[i].DamageMax)
            {
                out << " dmg=" << FormatCompactNumber(proto->Damage[i].DamageMin) << "-" << FormatCompactNumber(proto->Damage[i].DamageMax);
                break; // Ticket 4a keeps this compact -- primary damage roll only.
            }
        }

        if (proto->Delay)
            out << " speed=" << FormatCompactNumber(proto->Delay / 1000.0f) << "s";

        std::string statsStr;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            if (proto->ItemStat[i].ItemStatValue)
            {
                if (!statsStr.empty())
                    statsStr += ",";
                statsStr += GetItemStatContextName(proto->ItemStat[i].ItemStatType) + ":" + std::to_string(proto->ItemStat[i].ItemStatValue);
            }
        }
        if (!statsStr.empty())
            out << " stats=[" << statsStr << "]";

        std::string spellsStr;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            if (proto->Spells[i].SpellId)
            {
                if (!spellsStr.empty())
                    spellsStr += ",";
                spellsStr += std::to_string(proto->Spells[i].SpellId);
            }
        }
        if (!spellsStr.empty())
            out << " spells=[" << spellsStr << "]";

        out << "\n";
    }

    if (!resolvedCount)
        return ""; // every link failed to resolve -- nothing authoritative to add.

    out << "</item data>";
    return out.str();
}

// Ticket 4a debug fix -- see the declaration in ChatHelper.h for the full
// contract. Resolves each qualifier the exact same way BuildItemContextBlock()
// does above (locale name override, then random-property suffix), then does
// a case-insensitive, alphanumeric-boundary-aware scan for that name in
// `line` (same boundary rule as isNameMentioned() above, kept local here
// since this one also needs the match position to replace, not just detect
// it) and swaps every plain-text occurrence for formatItem()'s real link.
// count=1/total=0 in the formatItem() call below reproduces exactly
// "|c<color>|Hitem:<qualifier>|h[<name>]|h|r" with no "xN"/"(N)" suffix.
// A name already wrapped as |h[Name]|h is skipped (never double-wrap); a
// line that already contains some other itemlink is still scanned so a
// later plain-text equipped-item name on the same line can be linkified.
std::string ChatHelper::LinkifyItemMentions(const std::string& line, const std::set<std::string>& qualifierStrings)
{
    if (qualifierStrings.empty())
        return line;

    auto isBoundaryChar = [](unsigned char c) { return std::isalnum(c) == 0; };

    std::string result = line;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();

    for (const std::string& qualifierString : qualifierStrings)
    {
        ItemQualifier qualifier(qualifierString);
        ItemPrototype const* proto = qualifier.GetProto();
        if (!proto)
            continue; // unknown/removed item -- nothing to link.

        std::string name = proto->Name1;
        if (loc_idx >= 0)
        {
            std::string tname;
            sObjectMgr.GetItemLocaleStrings(qualifier.GetId(), loc_idx, &tname);
            if (!tname.empty())
                name = tname;
        }
        if (qualifier.GetRandomPropertyId())
        {
            ItemRandomPropertiesEntry const* item_rand = sItemRandomPropertiesStore.LookupEntry(abs(qualifier.GetRandomPropertyId()));
            if (item_rand)
            {
                int suffixLocIdx = loc_idx >= 0 ? loc_idx : 0;
                std::string suffix = item_rand->nameSuffix[suffixLocIdx];
                if (!suffix.empty())
                    name += " " + suffix;
            }
        }

        if (name.empty() || result.size() < name.size())
            continue;

        std::string link = formatItem(qualifier, 1, 0);

        size_t pos = 0;
        while (pos + name.size() <= result.size())
        {
            bool match = true;
            for (size_t i = 0; i < name.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(result[pos + i])) != std::tolower(static_cast<unsigned char>(name[i])))
                {
                    match = false;
                    break;
                }
            }

            if (match)
            {
                bool leftOk = (pos == 0) || isBoundaryChar(result[pos - 1]);
                size_t afterPos = pos + name.size();
                bool rightOk = (afterPos == result.size()) || isBoundaryChar(result[afterPos]);

                if (leftOk && rightOk)
                {
                    // Already wrapped as |h[Name]|h -- the player's original
                    // itemlink, or a qualifier we already replaced on this
                    // line. Skip rather than double-wrap, but keep scanning
                    // so a later plain-text name on the same line can still
                    // be linkified.
                    if (pos >= 3 && result.compare(pos - 3, 3, "|h[") == 0)
                    {
                        pos += name.size();
                        continue;
                    }
                    result.replace(pos, name.size(), link);
                    pos += link.size(); // skip past the inserted link -- its own "[name]" text must not be re-matched.
                    continue;
                }
            }

            ++pos;
        }
    }

    return result;
}

std::string ChatHelper::formatQuest(Quest const* quest)
{
    std::ostringstream out;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
    std::string title = quest->GetTitle();
    sObjectMgr.GetQuestLocaleStrings(quest->GetQuestId(), loc_idx, &title);
    out << "|cFFFFFF00|Hquest:" << quest->GetQuestId() << ':' << quest->GetQuestLevel() << "|h[" << title << "]|h|r";
    return out.str();
}

// Quest-link clickability -- see the declaration in ChatHelper.h for the
// full contract. Same scan-and-replace shape as LinkifyItemMentions()
// above: resolve each authoritative ID to its real title (locale override
// applied the same way formatQuest() does), then do a case-insensitive,
// alphanumeric-boundary-aware find-and-replace of that title in `line`
// for formatQuest()'s real link. Only IDs the caller already knows for
// certain (never a title guessed back out of the reply text) are ever
// linked; an ID that fails to resolve is simply skipped, leaving that
// mention as plain text.
std::string ChatHelper::LinkifyQuestMentions(const std::string& line, const std::set<uint32>& questIds)
{
    if (questIds.empty() || line.find("|Hquest:") != std::string::npos)
        return line; // nothing to link, or the reply already contains a real quest link -- never double-wrap.

    auto isBoundaryChar = [](unsigned char c) { return std::isalnum(c) == 0; };

    std::string result = line;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();

    for (uint32 questId : questIds)
    {
        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest)
            continue; // unknown/removed quest id -- nothing to link.

        std::string title = quest->GetTitle();
        sObjectMgr.GetQuestLocaleStrings(questId, loc_idx, &title);

        if (title.empty() || result.size() < title.size())
            continue;

        std::string link = formatQuest(quest);

        size_t pos = 0;
        while (pos + title.size() <= result.size())
        {
            bool match = true;
            for (size_t i = 0; i < title.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(result[pos + i])) != std::tolower(static_cast<unsigned char>(title[i])))
                {
                    match = false;
                    break;
                }
            }

            if (match)
            {
                bool leftOk = (pos == 0) || isBoundaryChar(result[pos - 1]);
                size_t afterPos = pos + title.size();
                bool rightOk = (afterPos == result.size()) || isBoundaryChar(result[afterPos]);

                if (leftOk && rightOk)
                {
                    result.replace(pos, title.size(), link);
                    pos += link.size(); // skip past the inserted link -- its own "[title]" text must not be re-matched.
                    continue;
                }
            }

            ++pos;
        }
    }

    return result;
}

std::string ChatHelper::formatGameobject(const GameObject* go)
{
    std::ostringstream out;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
    std::string name = go->GetGOInfo()->name;
    if (loc_idx >= 0)
    {
        GameObjectLocale const* gl = sObjectMgr.GetGameObjectLocale(go->GetEntry());
        if (gl)
        {
            if ((int32)gl->Name.size() > loc_idx && !gl->Name[loc_idx].empty())
                name = gl->Name[loc_idx];
        }
    }
    out << "|cFFFFFF00|Hfound:" << go->GetObjectGuid().GetRawValue() << ":" << go->GetEntry() << ":" <<  "|h[" << name << "]|h|r";
    return out.str();
}

std::string ChatHelper::formatWorldobject(const WorldObject* wo)
{
    std::ostringstream out;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
    std::string name = (wo->IsGameObject() ? ((GameObject*)wo)->GetGOInfo()->name : wo->GetName());
    if (name.empty()) name = "unknown:" + std::to_string(wo->GetEntry());
    if (loc_idx >= 0 && wo->IsGameObject())
    {
        GameObjectLocale const* gl = sObjectMgr.GetGameObjectLocale(wo->GetEntry());
        if (gl)
        {
            if ((int32)gl->Name.size() > loc_idx && !gl->Name[loc_idx].empty())
                name = gl->Name[loc_idx];
        }
    }
    out << "|cFFFFFF00|Hfound:" << wo->GetObjectGuid().GetRawValue() << ":" << wo->GetEntry() << ":" << "|h[" << name << "]|h|r";
    return out.str();
}

std::string ChatHelper::formatWorldEntry(int32 entry)
{
    CreatureInfo const* cInfo = NULL;
    GameObjectInfo const* gInfo = NULL;

    if (entry > 0)
        cInfo = sObjectMgr.GetCreatureTemplate(entry);
    else
        gInfo = sObjectMgr.GetGameObjectInfo(entry * -1);

    std::ostringstream out;
    out << "|cFFFFFF00|Hentry:" << abs(entry) << ":" << "|h[";

    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
    std::string name;
    if (entry < 0 && gInfo)
        name = gInfo->name;
    else if (entry > 0 && cInfo)
        name = cInfo->name;
    
    if(name.empty())
        name = "unknown:" + std::to_string(entry);

    if (loc_idx >= 0 && entry < 0)
    {
        GameObjectLocale const* gl = sObjectMgr.GetGameObjectLocale(entry);
        if (gl)
        {
            if ((int32)gl->Name.size() > loc_idx && !gl->Name[loc_idx].empty())
                name = gl->Name[loc_idx];
        }
    }
    if (loc_idx >= 0 && entry > 0)
    {
        char const* tname = "";
        sObjectMgr.GetCreatureLocaleStrings(entry, loc_idx, &tname);
        if (*tname)
        {
            name = *tname;
        }
    }
    
    out << name;
    
    out << "]|h|r";
    return out.str();
}

std::string ChatHelper::formatSpell(SpellEntry const *sInfo)
{
    std::ostringstream out;
    out << "|cffffffff|Hspell:" << sInfo->Id << "|h[" << sInfo->SpellName[LOCALE_enUS] << "]|h|r";
    return out.str();
}

std::string ChatHelper::formatItem(ItemQualifier& itemQualifier, int count, int total)
{
    char color[32];
    ItemPrototype const* proto = itemQualifier.GetProto();
    sprintf(color, "%x", ItemQualityColors[proto->Quality]);

    std::ostringstream out;
    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
    std::string name = proto->Name1;
    if (loc_idx >= 0)
    {
        std::string tname;
        sObjectMgr.GetItemLocaleStrings(itemQualifier.GetId(), loc_idx, &tname);
        if (!tname.empty())
            name = tname;
    }

    if (itemQualifier.GetRandomPropertyId())
    {
        ItemRandomPropertiesEntry const* item_rand = sItemRandomPropertiesStore.LookupEntry(abs(itemQualifier.GetRandomPropertyId()));

        if (item_rand)
        {
            if (loc_idx < 0)
                loc_idx = 0;
            std::string suffix = item_rand->nameSuffix[loc_idx];
            name += " " + suffix;
        }
    }

    out << "|c" << color << "|Hitem:" << itemQualifier.GetLinkQualifier() << "|h[" << name
        << "]|h|r";

    if (count > 1)
        out << "x" << count;

    if (total > 0)
        out << " (" << total << ")";

    return out.str();
}

std::string ChatHelper::formatItem(ItemPrototype const* proto, int count, int total)
{
    ItemQualifier ItemQualifier(proto->ItemId);
    return formatItem(ItemQualifier, count, total);
}

std::string ChatHelper::formatItem(Item* item, int count, int total)
{
    ItemQualifier itemQualifier(item);
    return formatItem(itemQualifier, count, total);
}

std::string ChatHelper::formatQItem(uint32 itemId)
{
    char color[32];
    sprintf(color, "%x", ItemQualityColors[0]);

    std::ostringstream out;
    out << "|c" << color << "|Hitem:" << itemId
        << ":0:0:0:0:0:0:0" << "|h[item"
        << "]|h|r";

    return out.str();
}

std::string ChatHelper::formatSlot(uint8 slotId)
{
    for (auto& [name, id] : slots)
        if (id == slotId)
            return name;

    return "unknown";
}

std::string ChatHelper::formatSkill(uint32 skillId, Player* player)
{
    std::string name = "unknown skill";

    SkillLineEntry const* skillInfo = sSkillLineStore.LookupEntry(skillId);
    if (skillInfo)
    {
        int loc_idx = sPlayerbotTextMgr.GetLocalePriority();

        if (loc_idx == -1)
            loc_idx = 0;
        name = skillInfo->name[loc_idx];
    }
    std::ostringstream out;
    out << "|cffffffff|Hskill:" << skillId
        << "|h[" << name << "]|h|r";

    if (player && player->HasSkill(skillId))
    {
        uint32 curValue = player->GetSkillValuePure(skillId);
        uint32 maxValue = player->GetSkillMaxPure(skillId);
        uint32 permValue = player->GetSkillBonusPermanent(skillId);
        uint32 tempValue = player->GetSkillBonusTemporary(skillId);

        out << " (";

        out << curValue << "/" << maxValue;

        if (permValue)
            out << " +perm " << permValue;

        if (tempValue)
            out << " +temp " << permValue;

        out << ")";
    }

    return out.str();
}

std::string ChatHelper::formatReaction(ReputationRank rank, Player* player)
{
    uint32 ReputationRankStrIndex[MAX_REPUTATION_RANK];
    ReputationRankStrIndex[REP_HATED] = LANG_REP_HATED;
    ReputationRankStrIndex[REP_HOSTILE] = LANG_REP_HOSTILE;
    ReputationRankStrIndex[REP_UNFRIENDLY] = LANG_REP_UNFRIENDLY;
    ReputationRankStrIndex[REP_NEUTRAL] = LANG_REP_NEUTRAL;
    ReputationRankStrIndex[REP_FRIENDLY] = LANG_REP_FRIENDLY;
    ReputationRankStrIndex[REP_HONORED] = LANG_REP_HONORED;
    ReputationRankStrIndex[REP_REVERED] = LANG_REP_REVERED;
    ReputationRankStrIndex[REP_EXALTED] = LANG_REP_EXALTED;

    int loc_idx = sPlayerbotTextMgr.GetLocalePriority();

    std::string rankName = sObjectMgr.GetMangosString(ReputationRankStrIndex[rank], loc_idx);

    std::ostringstream out;

    switch (rank)
    {
    case REP_HATED:
        out << "|cff8b0000";
        break;
    case REP_HOSTILE:
        out << "|cffff0000";
        break;
    case REP_NEUTRAL:
    case REP_UNFRIENDLY:
        out << "|cffffff00";
        break;
    case REP_FRIENDLY:
    case REP_HONORED:
    case REP_REVERED:
    case REP_EXALTED:
        out << "|cff00ff00";
        break;
    }

    out << rankName << "|r";

    return out.str();
}

std::string ChatHelper::formatFaction(uint32 factionId, Player* player)
{
    std::string name = "unknown faction";

#ifndef MANGOSBOT_ONE
    const FactionEntry* factionEntry = sFactionStore.LookupEntry(factionId);
#else
    const FactionEntry* factionEntry = sFactionStore.LookupEntry<FactionEntry>(factionId);
#endif

    if (factionEntry)
    {
        int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
        if (loc_idx == -1)
            loc_idx = 0;
        name = factionEntry->name[loc_idx];
    }
    std::ostringstream out;
    out << "|cffffffff|Hfaction:" << factionId
        << "|h[" << name << "]|h|r";

    if (player)
    {
        FactionState const* repState = player->GetReputationMgr().GetState(factionEntry);

        if (repState && repState->Flags & FACTION_FLAG_VISIBLE)
        {                        
            ReputationRank rank = player->GetReputationMgr().GetRank(factionEntry);
            out << " " << formatReaction(rank, player) << " (" << player->GetReputationMgr().GetReputation(factionEntry) << ")";

            if (repState->Flags & FACTION_FLAG_AT_WAR)
                out << " at war";
        }
    }

    return out.str();
}

ChatMsg ChatHelper::parseChat(const std::string& text)
{
    if (chats.find(text) != chats.end())
        return chats[text];

    return CHAT_MSG_SYSTEM;
}

std::string ChatHelper::formatChat(ChatMsg chat)
{
    switch (chat)
    {
    case CHAT_MSG_GUILD:
        return "guild";
    case CHAT_MSG_PARTY:
        return "party";
    case CHAT_MSG_WHISPER:
        return "whisper";
    case CHAT_MSG_RAID:
        return "raid";
    default:
        return "unknown";
    }

    return "unknown";
}


uint32 ChatHelper::parseSpell(std::string& text)
{
    PlayerbotChatHandler handler(ai->GetBot());
    return handler.extractSpellId(text);
}

std::list<ObjectGuid> ChatHelper::parseGameobjects(const std::string& text)
{
    std::list<ObjectGuid> gos;
    //    Link format
    //    |cFFFFFF00|Hfound:" << guid << ':'  << entry << ':'  <<  "|h[" << gInfo->name << "]|h|r";
    //    |cFFFFFF00|Hfound:9582:1731|h[Copper Vein]|h|r

    uint8 pos = 0;
    while (true)
    {
        // extract GO guid
        int i = text.find("Hfound:", pos);     // base H = 11
        if (i == -1)     // break if error
            break;

        pos = i + 7;     //start of window in text 11 + 7 = 18
        int endPos = text.find(':', pos);     // end of window in text 22
        if (endPos == -1)     //break if error
            break;
        std::istringstream stream(text.substr(pos, endPos - pos));
        uint64 guid; stream >> guid;

        // extract GO entry
        pos = endPos + 1;
        endPos = text.find(':', pos);     // end of window in text
        if (endPos == -1)     //break if error
            break;

        std::string entryC = text.substr(pos, endPos - pos);     // get std::string within window i.e entry
        uint32 entry = std::atol(entryC.c_str());     // convert ascii to float

        ObjectGuid lootCurrent = ObjectGuid(guid);

        if (guid)
            gos.push_back(lootCurrent);
    }

    return gos;
}

std::list<int32> ChatHelper::parseWorldEntries(const std::string& text)
{
    std::list<int32> entries;
    //    Link format
    //    |cFFFFFF00|Hentry:" << entry << ':'  <<  "|h[" << gInfo->name << "]|h|r";
    //    |cFFFFFF00|Hfound:9582:1731|h[Copper Vein]|h|r

    uint8 pos = 0;
    while (true)
    {
        // extract GO guid
        int i = text.find("Hentry:", pos);     // base H = 11
        if (i == -1)     // break if error
            break;

        pos = i + 7;     //start of window in text 11 + 7 = 18
        int endPos = text.find(':', pos);     // end of window in text 22
        if (endPos == -1)     //break if error
            break;
        std::string entryC = text.substr(pos, endPos - pos);     // get std::string within window i.e entry        
        uint32 entry = std::atol(entryC.c_str());     // convert ascii to float

        if (entry)
            entries.push_back(entry);
    }

    return entries;
}

std::string ChatHelper::formatQuestObjective(const std::string& name, int available, int required)
{
    std::ostringstream out;
    out << "|cFFFFFFFF" << name << (available >= required ? "|c0000FF00: " : "|c00FF0000: ")
        << available << "/" << required << "|r";

    return out.str();
}

std::string ChatHelper::formatValue(const std::string& type, const std::string& topicCode, const std::string& topicName, const std::string& color)
{
    std::ostringstream out;
    out << "|c"<< color << "|Hvalue:" << type << ":" << topicCode << "|h[" << topicName << "]|h|r";
    return out.str();
}

std::string ChatHelper::parseValue(const std::string& type, const std::string& text) {
    std::string retString;

    std::string pattern = "Hvalue:" + type + ":";

    int pos = text.find(pattern, 0);
    if (pos == -1)
        return retString;

    pos += pattern.size();

    int endPos = text.find('|', pos);
    if (endPos == -1)
        return retString;

    retString = text.substr(pos, endPos - pos);
    return retString;
}

uint32 ChatHelper::parseItemQuality(const std::string& text)
{
    if (itemQualities.find(text) == itemQualities.end())
        return MAX_ITEM_QUALITY;

    return itemQualities[text];
}

bool ChatHelper::parseItemClass(const std::string& text, uint32* itemClass, uint32* itemSubClass)
{
    if (text == "questitem")
    {
        *itemClass = ITEM_CLASS_QUEST;
        *itemSubClass = ITEM_SUBCLASS_QUEST;
        return true;
    }

    if (consumableSubClasses.find(text) != consumableSubClasses.end())
    {
        *itemClass = ITEM_CLASS_CONSUMABLE;
        *itemSubClass = consumableSubClasses[text];
        return true;
    }

    if (tradeSubClasses.find(text) != tradeSubClasses.end())
    {
        *itemClass = ITEM_CLASS_TRADE_GOODS;
        *itemSubClass = tradeSubClasses[text];
        return true;
    }

    if (projectileSubClasses.find(text) != projectileSubClasses.end())
    {
        *itemClass = ITEM_CLASS_PROJECTILE;
        *itemSubClass = projectileSubClasses[text];
        return true;
    }

    if (itemClasses.find(text) != itemClasses.end())
    {
        *itemClass = itemClasses[text].first;
        *itemSubClass = itemClasses[text].second;
        return true;
    }

    return false;
}

uint32 ChatHelper::parseSlot(const std::string& text)
{
    if (slots.find(text) != slots.end())
        return slots[text];

    return EQUIPMENT_SLOT_END;
}

bool ChatHelper::parseable(const std::string& text)
{
    return text.find("|H") != std::string::npos ||
        text.find("[h:") != std::string::npos ||
            text == "questitem" ||
            text == "ammo" ||
            substrContainsInMap<uint32>(text, consumableSubClasses) ||
            substrContainsInMap<uint32>(text, tradeSubClasses) ||
            substrContainsInMap<uint32>(text, itemQualities) ||
            (substrContainsInMap<uint32>(text, slots) && text.find("rtsc ") == std::string::npos) ||
            (substrContainsInMap<ChatMsg>(text, chats) && text.find(" on party") == std::string::npos) ||
            substrContainsInMap<uint32>(text, skills) ||
            parseMoney(text) > 0;
}

        ;
;


BotRoles ChatHelper::parseRole(const std::string& text)
{
    if (boost::iequals(text, "healer"))
        return BotRoles::BOT_ROLE_HEALER;
    else if (boost::iequals(text, "tank"))
        return BotRoles::BOT_ROLE_TANK;
    else if (boost::iequals(text, "dps"))
        return BotRoles::BOT_ROLE_DPS;

    return BotRoles::BOT_ROLE_NONE;
}

std::string ChatHelper::formatRole(BotRoles role)
{
    if (role == BotRoles::BOT_ROLE_HEALER)
        return "healer";
    else if (role == BotRoles::BOT_ROLE_TANK)
        return "tank";
    else if (role == BotRoles::BOT_ROLE_DPS)
        return "dps";

    return "none";
}

std::string ChatHelper::specName(const Player* player)
{
    return specs[player->getClass()][AiFactory::GetPlayerSpecTab(player)];
}

std::string ChatHelper::formatClass(const Player* player, int spec)
{
    uint8 cls = player->getClass();

    std::ostringstream out;
    out << specs[cls][spec] << " (";

    std::map<uint32, int32> tabs = AiFactory::GetPlayerSpecTabs(player);
    int c0 = (int)tabs[0];
    int c1 = (int)tabs[1];
    int c2 = (int)tabs[2];

    out << (c0 ? "|h|cff00ff00" : "") << c0 << "|h|cffffffff/";
    out << (c1 ? "|h|cff00ff00" : "") << c1 << "|h|cffffffff/";
    out << (c2 ? "|h|cff00ff00" : "") << c2 << "|h|cffffffff";

    out << ")|r " << classes[cls];
    return out.str();
}

uint32 ChatHelper::parseGender(const std::string& text)
{
    if (boost::iequals(text, "male"))
        return GENDER_MALE;
    else if (boost::iequals(text, "female"))
        return GENDER_FEMALE;
    else if (Qualified::isValidNumberString(text))
    {
        uint8 gender = static_cast<uint32>(stoi(text));
        if (gender == GENDER_MALE || gender == GENDER_FEMALE)
            return gender;
    }

    return GENDER_NONE;
}

std::string ChatHelper::formatGender(uint8 gender)
{
    if (gender == GENDER_MALE)
        return "male";
    if (gender == GENDER_FEMALE)
        return "female";

    return "none";
}

Team ChatHelper::parseTeam(const std::string& text)
{
    if (boost::iequals(text, "alliance"))
        return ALLIANCE;
    else if (boost::iequals(text, "horde"))
        return HORDE;
    else if (Qualified::isValidNumberString(text))
    {
        uint8 team = static_cast<uint32>(stoi(text));
        if (team == ALLIANCE || team == HORDE)
            return (Team)team;
    }

    return TEAM_BOTH_ALLOWED;
}

std::string ChatHelper::formatTeam(Team team)
{
    if (team == ALLIANCE)
        return "Alliance";
    if (team == HORDE)
        return "Horde";

    return "none";
}

uint32 ChatHelper::parseClass(const std::string& text)
{
    for (auto& [classId, className] : classes)
        if (boost::iequals(className, text))
            return classId;

    if (Qualified::isValidNumberString(text))
    {
        uint32 id = static_cast<uint32>(stoi(text));
        if (classes.count(id))
            return id;
    }

    return 0;
}

std::string ChatHelper::formatClass(uint8 cls)
{
    return classes[cls];
}

uint32 ChatHelper::parseRace(const std::string& text)
{
    for (auto& [raceId, raceName] : races)
        if (boost::iequals(raceName, text))
            return raceId;

    if (Qualified::isValidNumberString(text))
    {
        uint32 id = static_cast<uint32>(stoi(text));
        if (races.count(id))
            return id;
    }

    return 0;
}

std::string ChatHelper::formatRace(uint8 race)
{
    return races[race];
}

std::string ChatHelper::formatLifeState(Unit* unit)
{
    if (!unit)
        return "unknown"; // missing state must never be reported as an authoritative "alive"

    switch (unit->GetDeathState())
    {
        case JUST_DIED:
        case CORPSE:
        case CORPSE_FALLING:
            return "dead";
        case DEAD:
            return "ghost";
        case ALIVE:
        case JUST_ALIVED:
            return "alive";
        default:
            return "unknown"; // unhandled/future DeathState value -- never guess "alive"
    }
}

std::string ChatHelper::formatFactionName(uint32 factionId)
{
    std::string name = "unknown faction";

#ifndef MANGOSBOT_ONE
    const FactionEntry* factionEntry = sFactionStore.LookupEntry(factionId);
#else
    const FactionEntry* factionEntry = sFactionStore.LookupEntry<FactionEntry>(factionId);
#endif

    if (factionEntry)
    {
        int loc_idx = sPlayerbotTextMgr.GetLocalePriority();
        if (loc_idx == -1)
            loc_idx = 0;
        name = factionEntry->name[loc_idx];
    }

    return name;
}

bool ChatHelper::isNameMentioned(const std::string& message, const std::string& name)
{
    if (name.empty() || message.size() < name.size())
        return false;

    auto isBoundaryChar = [](unsigned char c) { return std::isalnum(c) == 0; };

    for (size_t pos = 0; pos + name.size() <= message.size(); ++pos)
    {
        bool match = true;
        for (size_t i = 0; i < name.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(message[pos + i])) != std::tolower(static_cast<unsigned char>(name[i])))
            {
                match = false;
                break;
            }
        }

        if (!match)
            continue;

        bool leftOk = (pos == 0) || isBoundaryChar(message[pos - 1]);
        size_t afterPos = pos + name.size();
        bool rightOk = (afterPos == message.size()) || isBoundaryChar(message[afterPos]);

        if (leftOk && rightOk)
            return true;
    }

    return false;
}

namespace
{
    // One phrase profile per supported language. The detection algorithm below never
    // looks at language directly -- it only ever iterates this table. Adding German,
    // French, etc. later means adding one more entry here; needsCurrentLocationContext()
    // itself does not change.
    struct LocationPhraseProfile
    {
        std::vector<std::string> nonDisclosure;   // Tier 1: overrides everything to false.
        std::vector<std::string> currentSpatial;  // Tier 2: current position/travel only.
    };

    const std::vector<LocationPhraseProfile>& GetLocationPhraseProfiles()
    {
        static const std::vector<LocationPhraseProfile> profiles = {
            // English
            {
                {
                    "don't say where you are", "don't tell me where you are",
                    "do not tell me where you are", "do not mention your location",
                    "don't reveal your location", "do not reveal your location"
                },
                {
                    // "are you still in" removed -- false-triggers on "are you still in
                    // the guild?" / "are you still in combat?" etc. Safer to miss a real
                    // location question than inject location into unrelated chat; a
                    // place-aware second-stage matcher can recover this case later.
                    "where are you", "are you near me", "can you see me",
                    "how far are you", "have you arrived",
                    "are you on your way to", "are you coming here now",
                    "where are you heading now", "where are you heading right now"
                }
            },
            // Dutch
            {
                {
                    "zeg niet waar je bent", "zeg niet waar je nu bent",
                    "je mag niet zeggen waar je bent", "je mag niet zeggen waar je nu bent",
                    "noem je locatie niet", "ik wil niet weten waar je bent",
                    "ik wil niet weten waar je nu bent"
                },
                {
                    // "ben je nog in" / "ben je al in" removed -- false-trigger on
                    // "ben je nog in de guild?" / "ben je nog in leven?" / "ben je al in
                    // de party?" etc. Same reasoning as "are you still in" above; a
                    // place-aware second-stage matcher can recover this case later.
                    "waar ben je", "waar sta je", "waar bevind je je",
                    "sta je bij", "sta je in de buurt", "kun je mij zien",
                    "kan je mij zien", "hoe ver ben je", "ben je al aangekomen",
                    "kom je nu naar", "ga je nu naar", "ben je onderweg naar",
                    "waar ben je onderweg naartoe"
                }
            }
            // Add further languages here as new entries only.
        };
        return profiles;
    }
}

bool ChatHelper::needsCurrentLocationContext(const std::string& message)
{
    for (const auto& profile : GetLocationPhraseProfiles())
        for (const std::string& phrase : profile.nonDisclosure)
            if (isNameMentioned(message, phrase))
                return false;

    for (const auto& profile : GetLocationPhraseProfiles())
        for (const std::string& phrase : profile.currentSpatial)
            if (isNameMentioned(message, phrase))
                return true;

    return false;
}

namespace
{
    // Ticket 3a: one profile per supported language, same shape/reasoning as
    // GetLocationPhraseProfiles() above. This is a COARSE retrieval gate for
    // the <persistent memory> prompt block, not a personal-info classifier
    // and not per-fact relevance/ranking -- see needsPersistentMemoryContext()
    // below and Ticket 3b (planned follow-up: unrelated questions that still
    // pass this gate, per-fact relevance, repetition/recently-used penalty).
    // smalltalkOverride is Tier 0 (checked first, overrides to false -- e.g.
    // "hoe gaat het?" / "how are you?" are grammatically questions but must
    // NOT trigger persistent-memory retrieval). questionWords is Tier 1
    // (positive trigger, only reached if Tier 0 did not already exclude the
    // message). Adding a language later means adding one more entry here.
    struct MemoryGatePhraseProfile
    {
        std::vector<std::string> smalltalkOverride;
        std::vector<std::string> questionWords;
    };

    const std::vector<MemoryGatePhraseProfile>& GetMemoryGatePhraseProfiles()
    {
        static const std::vector<MemoryGatePhraseProfile> profiles = {
            // Dutch
            {
                { "hoe gaat het", "hoe is het", "alles goed" },
                { "wat", "wie", "wanneer", "waar", "waarom", "hoe" }
            },
            // English
            {
                { "how are you", "how's it going", "what's up", "how you doing" },
                { "what", "who", "when", "where", "why", "how" }
            }
            // Add further languages here as new entries only.
        };
        return profiles;
    }
}

// Ticket 3a coarse retrieval gate (see the comment on GetMemoryGatePhraseProfiles()
// above and on the declaration in ChatHelper.h): decides only WHETHER the
// <persistent memory> block may be injected this turn, never WHICH facts or
// WHOM about -- that is still entirely Ticket 2's ResolveMemorySubject() and
// SayAction.cpp's existing GetActiveForSubject() call. Deliberately coarse:
// known false positives (an unrelated question, e.g. "weet je hoeveel eieren
// ik nu heb?", still passes) and false negatives (a genuine request typed
// without "?" and without a recognised question word) are accepted for this
// round -- see Ticket 3b for per-fact relevance/ranking and repetition
// penalties, which is the intended way to narrow these further later.
bool ChatHelper::needsPersistentMemoryContext(const std::string& message)
{
    // Tier 0: smalltalk/status-question override -- checked first, across
    // every profile, before any positive trigger below. "hoe gaat het?" /
    // "how are you?" contain both "?" and a question word ("hoe"/"how"), so
    // without this tier they would incorrectly pass Tier 1.
    for (const auto& profile : GetMemoryGatePhraseProfiles())
        for (const std::string& phrase : profile.smalltalkOverride)
            if (isNameMentioned(message, phrase))
                return false;

    // Tier 1a: "?" anywhere is a language-independent signal on its own --
    // NL and EN both use it, so this alone already covers most genuine
    // questions in either language without needing a matched question word.
    if (message.find('?') != std::string::npos)
        return true;

    // Tier 1b: fallback for a genuine question typed without "?" -- a
    // boundary-safe question word from either language's profile.
    for (const auto& profile : GetMemoryGatePhraseProfiles())
        for (const std::string& word : profile.questionWords)
            if (isNameMentioned(message, word))
                return true;

    return false;
}

namespace
{
    // Ticket 3b1: Phase-1 BOOTSTRAP concept set -- deliberately NOT declared
    // in ChatHelper.h and NOT a ChatHelper member: nothing outside this
    // translation unit may depend on this enum, or even on the fact that
    // matching is enum-based at all (see ChatHelper::FilterRelevantMemories()
    // in ChatHelper.h for the one thing callers are meant to see instead).
    // COLOR / CITY_PLACE / FRIENDSHIP only, covering what the live memory
    // data actually uses today. Explicitly NOT the final architecture for
    // memory relevance, and NOT meant to be grown one hardcoded value at a
    // time into dozens of future categories (favorite food, dislikes, family
    // members, hobbies, profession, ...) -- see the longer comment on
    // FilterRelevantMemories() below and on its declaration in ChatHelper.h
    // for the intended future direction (semantic/structured memory) that is
    // expected to replace this matching without any caller needing to
    // change.
    enum class MemoryConcept
    {
        COLOR,
        CITY_PLACE,
        FRIENDSHIP
    };

    // Ticket 3b1: one profile per known CONCEPT (not per language -- a
    // concept's phrase list simply mixes NL and EN concept-carrier words,
    // since GetMemoryConcepts() below never needs to know which language
    // matched, only which concept). Deliberately a small, fixed Phase-1 set
    // covering only what the live memory data actually uses today; add a
    // new concept here later the same way a new language is added to the
    // other phrase-profile tables -- the matching function itself never
    // needs to change. Deliberately CONCEPT-CARRIER words ("kleur"/"color")
    // rather than VALUE words ("rood"/"red") to avoid unrelated false
    // positives (a value word could appear in all kinds of unrelated
    // sentences; a concept-carrier word reliably signals the topic).
    struct MemoryConceptProfile
    {
        MemoryConcept conceptId;
        std::vector<std::string> phrases;
    };

    const std::vector<MemoryConceptProfile>& GetMemoryConceptProfiles()
    {
        static const std::vector<MemoryConceptProfile> profiles = {
            {
                MemoryConcept::COLOR,
                { "kleur", "favoriete kleur", "color", "colour", "favorite color", "favourite colour" }
            },
            {
                MemoryConcept::CITY_PLACE,
                { "stad", "plek", "favoriete stad", "favoriete plek",
                  "city", "place", "favorite city", "favourite city", "favorite place", "favourite place" }
            },
            {
                MemoryConcept::FRIENDSHIP,
                { "vriend", "vriendin", "beste vriend", "beste vriendin", "friend", "best friend" }
            }
            // Add further concepts here as new entries only -- but see the
            // caution above and on FilterRelevantMemories(): this bootstrap
            // set is not meant to grow into a large hardcoded list. A real
            // fix for the general "any topic, any phrasing" problem is
            // future/separate scope (semantic/structured memory).
        };
        return profiles;
    }

    // Ticket 3b1: maps `text` (either the current question, or one stored
    // fact's factOriginal) onto the small, fixed concept set above. Called
    // independently for the question and for each candidate fact inside
    // ChatHelper::FilterRelevantMemories() below, which intersects the two
    // resulting sets. This function never compares question text against
    // fact text directly, which is what keeps NL<->EN cross-language
    // retrieval working: "mijn favoriete kleur is rood" and "what is
    // Naomanda's favorite color?" both map onto {COLOR} independently, via
    // their own language's concept-carrier word, without any shared
    // vocabulary between the two strings. An empty result means `text`
    // matched none of the known concepts -- treated as "no recognised
    // concept", never as "match everything". File-local on purpose (not a
    // ChatHelper method) -- see FilterRelevantMemories() for why this stays
    // hidden from callers.
    std::set<MemoryConcept> GetMemoryConcepts(const std::string& text)
    {
        std::set<MemoryConcept> concepts;
        for (const auto& profile : GetMemoryConceptProfiles())
            for (const std::string& phrase : profile.phrases)
            {
                if (ChatHelper::isNameMentioned(text, phrase))
                {
                    concepts.insert(profile.conceptId);
                    break; // this concept already matched -- no need to check its remaining phrases
                }
            }
        return concepts;
    }
}

// Ticket 3b1: the single relevance entry point declared in ChatHelper.h --
// see that declaration for the full contract (result meaning, bootstrap-vs-
// final scope, where a future semantic representation plugs in later). This
// is the ONLY piece of Ticket 3b1 exposed outside this translation unit:
// SayAction.cpp calls this and only this -- MemoryConcept, GetMemoryConcepts()
// and GetMemoryConceptProfiles() above are private implementation detail
// that no caller may depend on.
ChatHelper::MemoryRelevanceResult ChatHelper::FilterRelevantMemories(const std::string& message,
    const std::vector<PlayerbotMemoryEntry>& allMemories, std::vector<PlayerbotMemoryEntry>& outRelevant)
{
    outRelevant.clear();

    std::set<MemoryConcept> questionConcepts = GetMemoryConcepts(message);
    if (questionConcepts.empty())
        return MemoryRelevanceResult::NO_KNOWN_CONCEPT;

    for (auto const& mem : allMemories)
    {
        std::set<MemoryConcept> factConcepts = GetMemoryConcepts(mem.factOriginal);

        bool relevant = false;
        for (MemoryConcept concept : factConcepts)
        {
            if (questionConcepts.count(concept))
            {
                relevant = true;
                break;
            }
        }

        if (relevant)
            outRelevant.push_back(mem);
    }

    return outRelevant.empty() ? MemoryRelevanceResult::KNOWN_CONCEPT_NO_FACTS : MemoryRelevanceResult::FACTS_FOUND;
}

namespace
{
    // One profile per supported language. Phrases are checked longest-first
    // within a profile so "onthoud dat"/"remember that" strip the connector
    // word along with the verb, while the bare "onthoud"/"remember" still
    // catches phrasing without "dat"/"that". Only the imperative verb form is
    // listed -- no conjugations/synonyms ("ik onthoud", "onthouden",
    // "remembers") on purpose, per the conservative-detection requirement:
    // a false negative (Phase 1 misses a genuine request) is acceptable, a
    // false positive (Phase 1 stores an ordinary sentence) is not.
    struct MemoryPhraseProfile
    {
        std::string language;
        std::vector<std::string> rememberPhrases;
        std::vector<std::string> forgetPhrases;
    };

    const std::vector<MemoryPhraseProfile>& GetMemoryPhraseProfiles()
    {
        static const std::vector<MemoryPhraseProfile> profiles = {
            // English
            {
                "en",
                { "remember that", "remember" },
                { "forget that", "forget" }
            },
            // Dutch
            {
                "nl",
                { "onthoud dat", "onthou dat", "onthoud", "onthou" },
                { "vergeet dat", "vergeet" }
            }
        };
        return profiles;
    }

    // True if `text[pos]` is not a letter/digit, or `pos == text.size()` --
    // i.e. the character right after a matched phrase is a real word
    // boundary, not the start of a longer word ("remembers" must not match
    // "remember"). Mirrors the boundary check ChatHelper::isNameMentioned
    // already applies, kept local here since this scan is prefix-anchored
    // rather than substring-anywhere.
    bool IsBoundaryAt(const std::string& text, size_t pos)
    {
        if (pos >= text.size())
            return true;
        return std::isalnum(static_cast<unsigned char>(text[pos])) == 0;
    }
}

ChatHelper::MemoryTriggerResult ChatHelper::detectMemoryTrigger(const std::string& message)
{
    MemoryTriggerResult result;

    std::string working = message;
    boost::trim(working);
    if (working.empty())
        return result;

    // Strip a single optional leading vocative address ("Ravanne, " /
    // "Ravanne: ") so a bot-name prefix doesn't prevent the trigger phrase
    // from being recognised at the front of the message. The captured word
    // itself is kept in `strippedVocative` and handed back to the caller as
    // MemoryTriggerResult::addressedName -- callers (HandleMemoryCommand())
    // compare THIS, and only this, against their own bot's name to decide
    // who a broadcast-channel command is addressed to. This function itself
    // deliberately does not know or care which bot is asking; it only
    // records what was typed. Only a single alphabetic word is stripped, and
    // only if it is short, to avoid eating into an actual sentence that
    // happens to start with a comma-separated clause.
    std::string strippedVocative;
    size_t commaPos = working.find_first_of(",:");
    if (commaPos != std::string::npos && commaPos > 0 && commaPos <= 24)
    {
        std::string lead = working.substr(0, commaPos);
        bool leadIsWord = std::all_of(lead.begin(), lead.end(), [](unsigned char c) { return std::isalpha(c) != 0 || c == '\''; });
        if (leadIsWord)
        {
            strippedVocative = lead;
            working = working.substr(commaPos + 1);
            boost::trim(working);
        }
    }

    if (working.empty())
        return result;

    for (const auto& profile : GetMemoryPhraseProfiles())
    {
        for (const std::string& phrase : profile.rememberPhrases)
        {
            if (boost::algorithm::istarts_with(working, phrase) && IsBoundaryAt(working, phrase.size()))
            {
                result.action = MemoryTriggerAction::REMEMBER;
                result.language = profile.language;
                result.addressedName = strippedVocative;
                result.factText = working.substr(phrase.size());
                boost::trim(result.factText);
                return result;
            }
        }

        for (const std::string& phrase : profile.forgetPhrases)
        {
            if (boost::algorithm::istarts_with(working, phrase) && IsBoundaryAt(working, phrase.size()))
            {
                result.action = MemoryTriggerAction::FORGET;
                result.language = profile.language;
                result.addressedName = strippedVocative;
                result.factText = working.substr(phrase.size());
                boost::trim(result.factText);
                return result;
            }
        }
    }

    return result;
}

uint32 ChatHelper::parseSkillName(const std::string& text)
{
    if (skills.find(text) != skills.end())
        return skills[text];

    return SKILL_NONE;
}

std::string ChatHelper::getSkillName(uint32 skill)
{
    for (std::map<std::string, uint32>::iterator i = skills.begin(); i != skills.end(); ++i)
    {
        if (i->second == skill)
            return i->first;
    }

    return "";
}

std::string ChatHelper::formatAngle(float angle)
{
    std::vector<std::string> headings = { "north", "north west", "west", "south west", "south", "south east", "east", "north east" };

    float headingAngle = angle / M_PI_F * 180;

    if (headingAngle < 0)
        headingAngle += 360;

    return headings[int32(round(headingAngle / 45)) % 8];
}

std::string ChatHelper::formatWorldPosition(const WorldPosition& pos, const WorldPosition refPos)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(2);
    if (!refPos || refPos.getMapId() != pos.getMapId())
    {
        out << pos.getX() << "," << pos.getY() << "," << pos.getZ();

        if (pos.getMap(pos.getFirstInstanceId()))
            out << " in " << pos.getMap(pos.getFirstInstanceId())->GetMapName();
        else
            out << " map:" << pos.getMapId();
    }
    else
    {
        float distance = refPos.distance(pos);
        float angle = refPos.getAngleTo(pos);

        out << distance << "y to the " << formatAngle(angle);
    }

    return out.str();
}


std::string ChatHelper::formatGuidPosition(const GuidPosition& guidP, const GuidPosition& ref)
{
    std::ostringstream out;
    if (guidP.GetWorldObject(guidP.getFirstInstanceId()))
        out << formatWorldobject(guidP.GetWorldObject(guidP.getFirstInstanceId()));
    else if (guidP.GetCreatureTemplate())
        out << formatWorldEntry(guidP.GetEntry());
    else if (guidP.GetGameObjectInfo())
        out << formatWorldEntry(guidP.GetEntry()*-1);
    else
        out << "|cFFFFFF00|Hfound:" << guidP.GetRawValue() << ":" << guidP.GetEntry() << ":" << "|h[unkown " << guidP.GetTypeName() << " " << guidP.GetRawValue() << "]|h|r";

    out.seekp(-5, out.cur);

    if (WorldPosition(guidP))
        out << " " << formatWorldPosition(guidP, ref);

    if(ref && ref.IsPlayer() && (guidP.IsCreature() || guidP.IsPlayer()))
        out << " " << formatReaction(guidP.GetReactionTo(ref, ref.getFirstInstanceId()));

    out << "]|h|r";

    return out.str();
}

std::string ChatHelper::formatBoolean(bool flag)
{
    return flag ? "|cff00ff00ON|r" : "|cffffff00OFF|r";
}

void ChatHelper::eraseAllSubStr(std::string& mainStr, const std::string& toErase)
{
    size_t pos = std::string::npos;
    // Search for the substring in std::string in a loop untill nothing is found
    while ((pos = mainStr.find(toErase)) != std::string::npos)
    {
        // If found then erase it from std::string
        mainStr.erase(pos, toErase.length());
    }
}

inline std::string toInitCap(const std::string& str) {
    std::string result = str;
    bool isFirstChar = true;
    for (char& c : result) {
        if (isFirstChar && std::isalpha(c)) {
            c = std::toupper(c);
            isFirstChar = false;
        }
        else if (std::isspace(c)) {
            isFirstChar = true;
        }
        else {
            c = std::tolower(c);
        }
    }
    return result;
}

void ChatHelper::PopulateSpellNameList()
{
    spellIds.clear();
    for (uint32 i = 0; i < GetSpellStore()->GetMaxEntry(); ++i)
    {
        SpellEntry const* tempSpell = GetSpellStore()->LookupEntry<SpellEntry>(i);

        if (!tempSpell)
            continue;

        std::string lowerSpellName = tempSpell->SpellName[0];
        strToLower(lowerSpellName);

        spellIds[tempSpell->SpellName[0]].push_back(tempSpell->Id);
        spellIds[lowerSpellName].push_back(tempSpell->Id);
    }
}

std::vector<uint32> ChatHelper::SpellIds(const std::string& name)
{
    auto spells = spellIds.find(name);

    if (spells == spellIds.end())
        return {};

    return spells->second;
}

// AI_VALUE_COST2_20261107: see ChatHelper.h.
std::vector<uint32> const* ChatHelper::SpellIdsPtr(const std::string& name)
{
    auto const spells = spellIds.find(name);
    return spells == spellIds.end() ? nullptr : &spells->second;
}

std::vector<std::string> ChatHelper::splitString(const std::string& text, const std::string& delimiter)
{
    std::vector<std::string> tokens;

    if (text.empty())
    {
        return tokens;
    }

    if (delimiter.empty()) 
    {
        tokens.push_back(text);
        return tokens;
    }

    std::size_t pos = 0;
    std::size_t found;

    while ((found = text.find(delimiter, pos)) != std::string::npos)
    {
        tokens.push_back(text.substr(pos, found - pos));
        pos = found + delimiter.length();
    }

    tokens.push_back(text.substr(pos)); // Last token

    return tokens;
}

std::vector<std::string> ChatHelper::findSubstringsBetween(const std::string& input, const std::string& start, const std::string& end, bool includeDelimiters)
{
    std::vector<std::string> substrings;
    size_t startPos = 0;
    size_t endPos;

    while ((startPos = input.find(start, startPos)) != std::string::npos) 
    {
        startPos += start.length();
        endPos = input.find(end, startPos);
        if (endPos == std::string::npos) 
        {
            break;
        }

        if (includeDelimiters) 
        {
            substrings.push_back(input.substr(startPos - start.length(), (endPos - (startPos - start.length())) + end.length()));
        }
        else 
        {
            substrings.push_back(input.substr(startPos, endPos - startPos));
        }

        startPos = endPos + end.length();
    }

    return substrings;
}

void ChatHelper::replaceSubstring(std::string& str, const std::string& oldStr, const std::string& newStr)
{
    size_t pos = str.find(oldStr);
    while (pos != std::string::npos) 
    {
        str.replace(pos, oldStr.length(), newStr);
        pos = str.find(oldStr, pos + newStr.length());
    }
}

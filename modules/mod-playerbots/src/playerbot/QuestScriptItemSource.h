#pragma once

// QUEST_SCRIPT_ITEM_SOURCE_20261108
//
// 1. Item sources that only exist in a C++ npc script: the npc adds a gossip
//    option while a quest is open and the script hands the item out with
//    Player::AddItem (no loot, vendor or quest row). The link npc -> item is
//    data (AiPlayerbot.QuestScriptItemSources, "npc:item[:option],..."), the
//    code has no quest, npc or item ids. The quest relation map adds such an
//    npc as a destination of every item objective that needs the item, like a
//    vendor; the rpg gossip trigger/action then talk to it even without a
//    database gossip menu and pick the configured option (or the only one).
//    Other script-only gossip npcs stay out, and a source npc never gets a
//    random pick.
// 2. A quest pick-up is skipped while an item objective has no proven source:
//    no quest objective travel destination (loot, gameobject, vendor, quest
//    item chain, script source), the item is not the quest's own source item
//    and the bot does not already carry the count. Crafting is no source
//    (professions are off). Quests already in the log are never touched.
//
// Value-only: standalone tests in tests/QuestScriptItemSourceTest.cpp.

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace ai::quest_script_item
{
    struct Source
    {
        std::uint32_t npcEntry = 0;
        std::uint32_t itemId = 0;
        int option = -1;   // gossip menu index (0-based); -1 = only when the menu has one item
    };

    // "npc:item[:option]" entries separated by ',' or ';' (spaces ignored).
    // Malformed entries (missing or zero ids, bad option) are skipped.
    inline std::vector<Source> Parse(std::string const& text)
    {
        std::vector<Source> out;
        std::string token;
        auto flush = [&]()
        {
            std::string clean;
            for (char c : token)
                if (c != ' ' && c != '\t')
                    clean += c;
            token.clear();
            if (clean.empty())
                return;

            std::vector<std::string> parts;
            std::string part;
            for (char c : clean)
            {
                if (c == ':')
                {
                    parts.push_back(part);
                    part.clear();
                }
                else
                    part += c;
            }
            parts.push_back(part);
            if (parts.size() < 2 || parts.size() > 3)
                return;

            auto number = [](std::string const& s, long& value) -> bool
            {
                if (s.empty() || s.size() > 9)
                    return false;
                for (char c : s)
                    if (c < '0' || c > '9')
                        return false;
                value = std::strtol(s.c_str(), nullptr, 10);
                return true;
            };

            long npc = 0, item = 0, option = -1;
            if (!number(parts[0], npc) || !number(parts[1], item) || npc <= 0 || item <= 0)
                return;
            if (parts.size() == 3 && !number(parts[2], option))
                return;

            Source source;
            source.npcEntry = std::uint32_t(npc);
            source.itemId = std::uint32_t(item);
            source.option = int(option);
            out.push_back(source);
        };

        for (char c : text)
        {
            if (c == ',' || c == ';')
                flush();
            else
                token += c;
        }
        flush();
        return out;
    }

    // The gossip option a bot may pick at a source npc, or -1 for none. A
    // configured index must exist; without one only a single-item menu is
    // picked. Never random.
    inline int OptionToSelect(int configured, std::uint32_t menuItemCount)
    {
        if (configured >= 0)
            return std::uint32_t(configured) < menuItemCount ? configured : -1;
        return menuItemCount == 1 ? 0 : -1;
    }

    // Gossip with an npc without a database gossip menu: only for a source
    // npc whose item the bot still needs for an open quest.
    inline bool ScriptGossipAllowed(bool dbMenuHasItems, bool isSource, bool itemNeeded)
    {
        return dbMenuHasItems || (isSource && itemNeeded);
    }

    // An item objective is workable when the bot already has the count, the
    // quest hands the item out itself, or a travel destination exists.
    inline bool ObjectiveHasSource(std::uint32_t reqCount, std::uint32_t carried, bool isQuestSourceItem, bool hasDestination)
    {
        if (!reqCount)
            return true;
        return carried >= reqCount || isQuestSourceItem || hasDestination;
    }
}

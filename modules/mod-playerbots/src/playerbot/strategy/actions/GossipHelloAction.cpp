
#include "playerbot/playerbot.h"
#include "GossipHelloAction.h"

#include "playerbot/ServerFacade.h"
#include "AI/ScriptDevAI/ScriptDevAIMgr.h"
#include "playerbot/strategy/values/QuestValues.h" // QUEST_SCRIPT_ITEM_SOURCE_20261108


using namespace ai;

bool GossipHelloAction::Execute(Event& event)
{
	ObjectGuid guid;

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
	WorldPacket &p = event.getPacket();
	if (p.empty())
	{
		if (requester)
			guid = requester->GetSelectionGuid();
	}
	else
	{
		p.rpos(0);
		p >> guid;
	}

	if (!guid)
		return false;

	Creature *pCreature = bot->GetNPCIfCanInteractWith(guid, UNIT_NPC_FLAG_NONE);
	if (!pCreature)
	{
		DEBUG_LOG("[PlayerbotMgr]: HandleMasterIncomingPacket - Received  CMSG_GOSSIP_HELLO %s not found or you can't interact with him.", guid.GetString().c_str());
		return false;
	}

	// QUEST_SCRIPT_ITEM_SOURCE_20261108: without a database gossip menu only a
	// configured script item source whose item the bot needs (QuestScriptItemSource.h).
	GossipMenuItemsMapBounds pMenuItemBounds = sObjectMgr.GetGossipMenuItemsMapBounds(pCreature->GetCreatureInfo()->GossipMenuId);
	bool const dbMenu = pMenuItemBounds.first != pMenuItemBounds.second;
	quest_script_item::Source const* scriptSource = NeededScriptItemSource(bot, pCreature->GetEntry());
	if (!quest_script_item::ScriptGossipAllowed(dbMenu, sPlayerbotAIConfig.QuestScriptItemSourceFor(pCreature->GetEntry()) != nullptr, scriptSource != nullptr))
		return false;

    std::string text = event.getParam();
	int menuToSelect = -1;
    if (event.getSource().find("rpg action") == 0)
    {
        Creature* pCreature = bot->GetNPCIfCanInteractWith(guid, UNIT_NPC_FLAG_NONE);

        if (pCreature)
        {
            if (!sScriptDevAIMgr.OnGossipHello(bot, pCreature))
            {
                bot->PrepareGossipMenu(pCreature, pCreature->GetDefaultGossipMenuId());
            }
        }

        // QUEST_SCRIPT_ITEM_SOURCE_20261108: at a script item source the
        // configured (or only) option, never a random one; none -> nothing.
        if (scriptSource)
        {
            if (!bot->GetPlayerMenu())
                return false;
            int const option = quest_script_item::OptionToSelect(scriptSource->option, bot->GetPlayerMenu()->GetGossipMenu().MenuItemCount());
            if (option < 0)
                return false;
            ProcessGossip(requester, guid, option, false);
        }
        else
            ProcessGossip(requester, guid, -1);
    }
	else if (text.empty())
	{
        WorldPacket p1;
        p1 << guid;
        bot->GetSession()->HandleGossipHelloOpcode(p1);
        sServerFacade.SetFacingTo(bot, pCreature);

        std::ostringstream out; out << "--- " << pCreature->GetName() << " ---";
        ai->TellPlayerNoFacing(requester, out.str());

        TellGossipMenus(requester);
	}
	else if (!bot->GetPlayerMenu())
	{
	    ai->TellPlayerNoFacing(requester, "I need to talk first");
	    return false;
	}
	else
	{
	    menuToSelect = atoi(text.c_str());
	    if (menuToSelect > 0) menuToSelect--;
        ProcessGossip(requester, guid, menuToSelect);
	}

	bot->TalkedToCreature(pCreature->GetEntry(), pCreature->GetObjectGuid());
	return true;
}

void GossipHelloAction::TellGossipText(Player* requester, uint32 textId)
{
    if (!textId)
        return;

    GossipText const* text = sObjectMgr.GetGossipText(textId);
    if (text)
    {
        for (int i = 0; i < MAX_GOSSIP_TEXT_OPTIONS; i++)
        {
            std::string text0 = text->Options[i].Text_0;
            if (!text0.empty()) ai->TellPlayerNoFacing(requester, text0);
            std::string text1 = text->Options[i].Text_1;
            if (!text1.empty()) ai->TellPlayerNoFacing(requester, text1);
        }
    }
}

void GossipHelloAction::TellGossipMenus(Player* requester)
{
    if (!bot->GetPlayerMenu())
        return;

     GossipMenu& menu = bot->GetPlayerMenu()->GetGossipMenu();

     if (requester)
     {
         Creature* pCreature = bot->GetNPCIfCanInteractWith(requester->GetSelectionGuid(), UNIT_NPC_FLAG_NONE);

         if (pCreature)
         {
             uint32 textId = bot->GetGossipTextId(menu.GetMenuId(), pCreature);
             TellGossipText(requester, textId);
         }
     }

    for (unsigned int i = 0; i < menu.MenuItemCount(); i++)
    {
        GossipMenuItem const& item = menu.GetItem(i);
        std::ostringstream out; out << "[" << (i+1) << "] " << item.m_gMessage;
        ai->TellPlayerNoFacing(requester, out.str());
    }
}

bool GossipHelloAction::ProcessGossip(Player* requester, ObjectGuid creatureGuid, int menuToSelect, bool feedback)
{
    GossipMenu& menu = bot->GetPlayerMenu()->GetGossipMenu();

    bool noFeedback = (menuToSelect == -1) || !feedback; // QUEST_SCRIPT_ITEM_SOURCE_20261108: silent scripted pick

    int actualMenuToSelect = menuToSelect;

    if (actualMenuToSelect == -1)
    {
        actualMenuToSelect = urand(0, menu.MenuItemCount() - 1);
    }

    if (actualMenuToSelect >= 0 && (unsigned int)actualMenuToSelect >= menu.MenuItemCount())
    {
        ai->TellError(requester, "Unknown gossip option");
        return false;
    }
    GossipMenuItem const& item = menu.GetItem(actualMenuToSelect);
    WorldPacket p;
    std::string code;
    p << creatureGuid;
#ifdef MANGOSBOT_ZERO
    p << actualMenuToSelect;
#else
    p << menu.GetMenuId() << actualMenuToSelect;
#endif
    p << code;
    bot->GetSession()->HandleGossipSelectOptionOpcode(p);

    if(!noFeedback)
        TellGossipMenus(requester);
    return true;
}

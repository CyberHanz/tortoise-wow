#pragma once

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "ChooseRpgTargetAction.h"
#include "UseItemAction.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include "SayAction.h"
#include "PlayerbotChatAI.h"

namespace ai
{
    // TURNIN_RELIABLE_N1_20261025 (TurnInReliable.h): organic TESTBOT without a
    // real player master. Call only after a cheap name/roll check.
    bool IsOrganicRpgBot(PlayerbotAI* ai);

    // QUEST_TURNIN_PRIO_20261027 (TurnInReliable.h): the rpg target is the
    // own active quest giver/taker trip target (TRAVEL or WORK). Call only for
    // an organic bot (IsOrganicRpgBot). questStepValid: the hand-in (taker
    // trip) or an accept (giver trip) is possible at that npc now.
    bool OrganicOwnQuestRpgTarget(PlayerbotAI* ai, bool& questStepValid);

    // FOLLOWER_TURNIN_V4_20261029 (FollowerTurnIn.h): organic TESTBOT follower
    // (in a group, not the leader, no real player master).
    bool FollowerTurnInApplies(PlayerbotAI* ai);
    // A quest taker this follower can hand a quest in to now, within range of
    // the follower, leader near. Call only when FollowerTurnInApplies.
    bool FollowerTurnInTargetValid(PlayerbotAI* ai, GuidPosition target);
    // FollowerTurnInApplies, keep counter not exhausted, target valid.
    bool FollowerTurnInActiveTarget(PlayerbotAI* ai, GuidPosition target);
    // The nearest valid taker among "possible rpg targets" when a direct pick
    // is allowed now (applies, keep counter, pick cooldown); empty otherwise.
    GuidPosition FollowerTurnInPick(PlayerbotAI* ai);
    // Stamps the pick cooldown after a direct pick.
    void FollowerTurnInNotePick(PlayerbotAI* ai);

    class RpgHelper : public AiObject
    {
    public:
        RpgHelper(PlayerbotAI* ai) : AiObject(ai) {}

        void BeforeExecute();
        // QUEST_TURNIN_DIAG_20261027: the rpg sub action this helper belongs to.
        void SetOwner(Action* action) { owner = action; }
        void AfterExecute(bool doDelay = true,  bool waitForGroup = false, std::string nextAction = "rpg");
        // RPG_REPEAT_GUARD_20261122: AfterExecute for idle actions (stay, work,
        // emote): ends the visit after RpgMaxIdleTime seconds of idling.
        void AfterIdleExecute();
        void OnCancel() { resetFacing(guidP()); if (bot->GetTradeData()) bot->TradeCancel(true); };

        virtual GuidPosition guidP() { return AI_VALUE(GuidPosition, "rpg target"); }
        virtual ObjectGuid guid() { return (ObjectGuid)guidP(); }        
        virtual bool InRange() { return AI_VALUE2(float, "distance", "rpg target") <= INTERACTION_DISTANCE * 1.5; }
        void setDelay(bool waitForGroup);
        // QUEST_RPG_FOCUS_R6_20261024: shorter pause after a quest accept/hand-in (organic solo bot).
        void setQuestDelay();
        // TURNIN_RELIABLE_N1_20261025: a quest can be handed in at the rpg target now.
        bool HasValidTurnIn();
        // TURNIN_RELIABLE_N1_20261025: failed hand-ins in a row ("manual int" "turnin keep").
        int32 TurnInFailures();
    private:
        // QUEST_TURNIN_DIAG_20261027: one line per bot per minute when an
        // organic bot runs an rpg sub action at its own quest giver/taker.
        void QuestTurnInDiag();
        Action* owner = nullptr;
        void setFacingTo(GuidPosition guidPosition);
        void setFacing(GuidPosition guidPosition);
        void resetFacing(GuidPosition guidPosition);
    };

    class RpgEnabled
    {
    public:
        RpgEnabled(PlayerbotAI* ai) { rpg = std::make_unique<RpgHelper>(ai); }
    protected:
        std::unique_ptr<RpgHelper> rpg;
    };

    // FACILITY_VISIT_20261030 (FacilityVisit.h): a facility action ("trainer",
    // "ah", "mail", "sell", "buy", "repair") run at the npc of the bot's own
    // facility WORK is counted for the FacilityVisit line. Nothing else.
    void NoteFacilityRpgAction(PlayerbotAI* ai, std::string const& actionName, bool success);

    class RpgSubAction : public Action, public RpgEnabled
    {
    public:
        RpgSubAction(PlayerbotAI* ai, std::string name = "rpg sub") : Action(ai, name), RpgEnabled(ai) { rpg->SetOwner(this); } // QUEST_TURNIN_DIAG_20261027

        //Long range is possible?
        virtual bool isPossible() override { return rpg->guidP() && rpg->guidP().GetWorldObject(bot->GetInstanceId());}
        //Short range can we do the action now?
        virtual bool isUseful() override { return rpg->InRange(); }

        virtual bool Execute(Event& event) override { rpg->BeforeExecute();  bool doAction = ai->DoSpecificAction(ActionName(), ActionEvent(event), true); NoteFacilityRpgAction(ai, ActionName(), doAction); rpg->AfterExecute(doAction, true); DoDelay(); return doAction; }

        virtual std::string GetRpgActionName() const { return "generic rpg action"; };
    protected:
        void DoDelay(){ SetDuration(ai->GetAIInternalUpdateDelay()); }
        virtual std::string ActionName() { return "none"; }
        virtual Event ActionEvent(Event event) { return event; }
    };        

    class RpgStayAction : public RpgSubAction
    {
    public:
        RpgStayAction(PlayerbotAI* ai, std::string name = "rpg stay") : RpgSubAction(ai, name) {}

        //virtual bool isUseful() override { return rpg->InRange() && !ai->HasRealPlayerMaster(); }

        virtual std::string GetRpgActionName() const override { return "idling near"; };

        virtual bool Execute(Event& event) override { rpg->BeforeExecute(); if (bot->GetPlayerMenu()) bot->GetPlayerMenu()->CloseGossip(); rpg->AfterIdleExecute(); DoDelay(); return true; };
    };   

    class RpgWorkAction : public RpgSubAction
    {
    public:
        RpgWorkAction(PlayerbotAI* ai, std::string name = "rpg work") : RpgSubAction(ai, name ) {}

        //virtual bool isUseful() override { return rpg->InRange() && !ai->HasRealPlayerMaster(); }

        virtual std::string GetRpgActionName() const override { return "working next to"; };

        virtual bool Execute(Event& event) override { rpg->BeforeExecute(); bot->HandleEmoteCommand(EMOTE_STATE_USESTANDING); rpg->AfterIdleExecute(); DoDelay(); return true; };
    };

    class RpgEmoteAction : public RpgSubAction
    {
    public:
        RpgEmoteAction(PlayerbotAI* ai, std::string name = "rpg emote") : RpgSubAction(ai, name) {}

       virtual std::string GetRpgActionName() const override { return "chatting with"; };

        //virtual bool isUseful() override { return rpg->InRange() && !ai->HasRealPlayerMaster(); }

        virtual bool Execute(Event& event) override;
    };

    class RpgCancelAction : public RpgSubAction
    {
    public:
        RpgCancelAction(PlayerbotAI* ai, std::string name = "rpg cancel") : RpgSubAction(ai, name) {}

        virtual bool isUseful() override {return rpg->InRange();}

        virtual std::string GetRpgActionName() const override { return "leaving"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgTaxiAction : public RpgSubAction
    {
    public:
        RpgTaxiAction(PlayerbotAI* ai, std::string name = "rpg taxi") : RpgSubAction(ai, name) {}

        // Ambient bots do not need a group in order to use a flight master.
        // The group-only gate let solo bots select and walk to the service but
        // made the actual taxi action impossible, leaving them parked there.
        virtual bool isUseful() override { return rpg->InRange() && !ai->HasRealPlayerMaster(); }

        virtual std::string GetRpgActionName() const override { return "grabbing a taxi from"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgDiscoverAction : public RpgTaxiAction
    {
    public:
        RpgDiscoverAction(PlayerbotAI* ai, std::string name = "rpg discover") : RpgTaxiAction(ai,name) {}

        virtual bool isUseful() override { return rpg->InRange(); }

        virtual std::string GetRpgActionName() const override { return "discovering taxi paths from"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgStartQuestAction : public RpgSubAction
    {
    public:
        RpgStartQuestAction(PlayerbotAI* ai, std::string name = "rpg start quest") : RpgSubAction(ai, name) {}
        // QUEST_RPG_FOCUS_R6_20261024: setQuestDelay after AfterExecute (also used by RpgEndQuestAction).
        virtual bool Execute(Event& event) override { rpg->BeforeExecute();  bool doAction = ai->DoSpecificAction(ActionName(), ActionEvent(event), true); rpg->AfterExecute(doAction, true, ""); if (doAction) rpg->setQuestDelay(); DoDelay(); OnQuestAction(doAction); return doAction; }

        virtual std::string GetRpgActionName() const override { return "starting a quest at"; };
    protected:
        // TURNIN_RELIABLE_N1_20261025: called once after the quest action (no-op here).
        virtual void OnQuestAction(bool /*done*/) {}
    private:
        virtual std::string ActionName() override { return "accept all quests"; }
        virtual Event ActionEvent(Event event) override {WorldPacket p(CMSG_QUESTGIVER_ACCEPT_QUEST); p << rpg->guid(); p.rpos(0);  return  Event("rpg action", p); }
    };

    class RpgEndQuestAction : public RpgStartQuestAction
    {
    public:
        RpgEndQuestAction(PlayerbotAI* ai, std::string name = "rpg end quest") : RpgStartQuestAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "handing in a quest at"; };
    protected:
        // TURNIN_RELIABLE_N1_20261025: the organic keep counter (reset on a
        // hand-in, +1 on a failed one). Others: nothing.
        virtual void OnQuestAction(bool done) override;
        // QUEST_TURNIN_EXEC_DIAG_20261027: executed / rewarded-in-memory line.
        void LogEndQuestExec(bool done, int32 keepBefore, int32 keepAfter);
    private:
        virtual std::string ActionName() override { return "talk to quest giver"; }
        virtual Event ActionEvent(Event event) override { WorldPacket p(CMSG_QUESTGIVER_COMPLETE_QUEST); p << rpg->guid(); p.rpos(0);  return  Event("rpg action", p); }
    };

    class RpgBuyAction : public RpgSubAction
    {
    public:
        RpgBuyAction(PlayerbotAI* ai, std::string name = "rpg buy") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "buying items from"; };
    private:
        virtual std::string ActionName() override { return "buy"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", "vendor"); }
    };
   
    class RpgSellAction : public RpgSubAction
    {
    public:
        RpgSellAction(PlayerbotAI* ai, std::string name = "rpg sell") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "selling items to"; };
    private:
        virtual std::string ActionName() override { return "sell"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", "vendor"); }
    };

    class RpgAHSellAction : public RpgSubAction
    {
    public:
        RpgAHSellAction(PlayerbotAI* ai, std::string name = "rpg ah sell") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "posting items on ah at"; };
    private:
        virtual std::string ActionName() override { return "ah"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", "vendor"); }
    };

    class RpgAHBuyAction : public RpgSubAction
    {
    public:
        RpgAHBuyAction(PlayerbotAI* ai, std::string name = "rpg ah buy") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "bidding on items on ah at"; };
    private:
        virtual std::string ActionName() override { return "ah bid"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", "vendor"); }
    };

    class RpgGetMailAction : public RpgSubAction
    {
    public:
        RpgGetMailAction(PlayerbotAI* ai, std::string name = "rpg get mail") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "getting mail from"; };
    private:
        virtual std::string ActionName() override { return "mail"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", "take"); }
       
        virtual bool Execute(Event& event) override { bool doAction = RpgSubAction::Execute(event); if (doAction) ai->DoSpecificAction("equip upgrades", event, true); return doAction; }
    };

    class RpgRepairAction : public RpgSubAction
    {
    public:
        RpgRepairAction(PlayerbotAI* ai, std::string name = "rpg repair") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "repairing at"; };
    private:
        virtual std::string ActionName() override { return "repair"; }
    };

    class RpgTrainAction : public RpgSubAction
    {
    public:
        RpgTrainAction(PlayerbotAI* ai, std::string name = "rpg train") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "training a new skill at"; };
    private:
        virtual std::string ActionName() override { return "trainer"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action",rpg->guidP()); }
    };

    class RpgHealAction : public RpgSubAction
    {
    public:
        RpgHealAction(PlayerbotAI* ai, std::string name = "rpg heal") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "healing"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgHomeBindAction : public RpgSubAction
    {
    public:
        RpgHomeBindAction(PlayerbotAI* ai, std::string name = "rpg home bind") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "making this inn my home at"; };
    private:
        virtual std::string ActionName() override { return "home"; }
    };

    class RpgQueueBgAction : public RpgSubAction
    {
    public:
        RpgQueueBgAction(PlayerbotAI* ai, std::string name = "rpg queue bg") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "queing for a battleground at"; };
    private:
        virtual std::string ActionName() override { SET_AI_VALUE(uint32, "bg type", (uint32)AI_VALUE(BattleGroundTypeId, "rpg bg type")); return "free bg join"; }
    };

    class RpgBuyPetitionAction : public RpgSubAction
    {
    public:
        RpgBuyPetitionAction(PlayerbotAI* ai, std::string name = "rpg buy petition") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "buying a guild pettition from"; };
    private:
        virtual std::string ActionName() override { return "buy petition"; }
    };

    class RpgUseAction : public RpgSubAction
    {
    public:
        RpgUseAction(PlayerbotAI* ai, std::string name = "rpg use") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "using"; };

        virtual bool Execute(Event& event) override {
            rpg->BeforeExecute();
            bool doAction = ai->DoSpecificAction(ActionName(), ActionEvent(event), true);
            rpg->AfterExecute(true);
            DoDelay();
            return doAction;
        }

    private:
        virtual bool isUseful() override;

        virtual std::string ActionName() override { if (rpg->guidP().IsGameObject() && rpg->guidP().GetGameObject(bot->GetInstanceId())->GetGoType() == GAMEOBJECT_TYPE_CHEST) return "add all loot";  return "use"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", chat->formatWorldobject(rpg->guidP().GetWorldObject(bot->GetInstanceId()))); }
    };

    class RpgAIChatAction : public RpgSubAction
    {
    public:
        RpgAIChatAction(PlayerbotAI* ai, std::string name = "rpg ai chat") : RpgSubAction(ai, name) {}

        void ManualChat(GuidPosition target, const std::string& line);

        virtual std::string GetRpgActionName() const override { return "ai talking with"; };
    private:
        virtual bool isUseful() override;

        bool SpeakLine();
        bool WaitForLines();
        bool RequestNewLines();
        virtual bool Execute(Event& event) override;

        std::queue<delayedPacket> packets;
        futurePackets futPackets;
    };

    class RpgSpellAction : public RpgSubAction
    {
    public:
        RpgSpellAction(PlayerbotAI* ai, std::string name = "rpg spell") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "casting a spell on"; };
    private:
        virtual bool isUseful() override { return true; }
        virtual std::string ActionName() override { return "cast random spell"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", chat->formatWorldobject(rpg->guidP().GetWorldObject(bot->GetInstanceId()))); }
    };

    class RpgCraftAction : public RpgSubAction
    {
    public:
        RpgCraftAction(PlayerbotAI* ai, std::string name = "rpg craft") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return rpg->guidP().IsGameObject() ? "crafting an item at" : "crafting an item near"; };
    private:
        virtual std::string ActionName() override { return "craft random item"; }
        virtual Event ActionEvent(Event event) override { return Event("rpg action", chat->formatWorldobject(rpg->guidP().GetWorldObject(bot->GetInstanceId()))); }
    };

    class RpgTradeUsefulAction : public RpgSubAction
    {
    public:
        RpgTradeUsefulAction(PlayerbotAI* ai, std::string name = "rpg trade useful") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "trading an item to"; };

        bool IsTradingItem(uint32 entry);

        virtual bool Execute(Event& event) override;
    };

    class RpgEnchantAction : public RpgTradeUsefulAction
    {
    public:
        RpgEnchantAction(PlayerbotAI* ai, std::string name = "rpg enchant") : RpgTradeUsefulAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "enchanting an item for"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgDuelAction : public RpgSubAction
    {
    public:
        RpgDuelAction(PlayerbotAI* ai, std::string name = "rpg duel") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "starting a duel with"; };

        virtual bool isUseful() override;
        virtual bool Execute(Event& event) override;
    };

    class RpgItemAction : public UseAction, public RpgEnabled
    {
    public:
        RpgItemAction(PlayerbotAI* ai, std::string name = "rpg item") : UseAction(ai, name), RpgEnabled(ai) {}

        virtual std::string GetRpgActionName() const { return "using an item on"; };

        //Long range is possible?
        virtual bool isPossible() override { return rpg->guidP() && rpg->guidP().GetWorldObject(bot->GetInstanceId()); }
        //Short range can we do the action now?
        virtual bool isUseful() override { return !urand(0,3) || rpg->InRange(); }

        virtual bool Execute(Event& event) override;
    };

    class RpgSpellClickAction : public RpgSubAction
    {
    public:
        RpgSpellClickAction(PlayerbotAI* ai, std::string name = "rpg spell click") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "spellclicking"; };

        virtual bool Execute(Event& event) override;
    };

    class RpgGossipTalkAction : public RpgSubAction
    {
    public:
        RpgGossipTalkAction(PlayerbotAI* ai, std::string name = "rpg gossip talk") : RpgSubAction(ai, name) {}

        virtual std::string GetRpgActionName() const override { return "gossiping with"; };
    private:
        virtual std::string ActionName() override { return "gossip hello"; }
        virtual Event ActionEvent(Event event) override { WorldPacket p(CMSG_GOSSIP_SELECT_OPTION); p << rpg->guid(); p.rpos(0); return Event("rpg action", p); }
    };
}

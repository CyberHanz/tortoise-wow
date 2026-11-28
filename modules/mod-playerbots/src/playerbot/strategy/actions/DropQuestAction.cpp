
#include "playerbot/playerbot.h"
#include "DropQuestAction.h"
#include "playerbot/CleanQuestProgress.h" // CLEANQUEST_PROGRESS_M4_20261025
#include "playerbot/TravelMgr.h" // ORGANIC_DIAG_M6_20261025
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
#include <algorithm>
#include <cstdio>

using namespace ai;

bool DropQuestAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string link = event.getParam();
    if (!GetMaster())
        return false;

    PlayerbotChatHandler handler(GetMaster());
    uint32 entry = handler.extractQuestId(link);
    bool dropped = false;

    // remove all quest entries for 'entry' from quest log
    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 logQuest = bot->GetQuestSlotQuestId(slot);
        Quest const* quest = sObjectMgr.GetQuestTemplate(logQuest);
        if (!quest)
            continue;

        if (logQuest == entry || link.find(quest->GetTitle()) != std::string::npos || link == "all")
        {
            bot->SetQuestSlot(slot, 0);

            // we ignore unequippable quest items in this case, its' still be equipped
            bot->TakeQuestSourceItem(logQuest, false);
            entry = logQuest;

            bot->SetQuestStatus(entry, QUEST_STATUS_NONE);
            bot->getQuestStatusMap()[entry].m_rewarded = false;

            dropped = true;

            if (link != "all")
                break;
        }
    }

    if(dropped)
        ai->TellPlayer(requester, BOT_TEXT("quest_remove"));

    return dropped;
}

bool CleanQuestLogAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string link = event.getParam();
    if (ai->HasActivePlayerMaster())
        return false;

    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): an organic TESTBOT
    // drops grey incomplete quests below GreyQuestKeepPermille progress, also
    // with a free log. Kept: complete (turn-in), failed (the pass below),
    // class quests and grey quests with enough progress.
    // V1b: a grey COMPLETE quest whose takers are all farther than
    // GreyQuestTravelMaxDistance (no turn-in trip any more) is dropped once
    // the log has GreyCompleteDropFreeSlots free slots or fewer, so it cannot
    // block new pick-ups for good. A near taker keeps it (cheap hand-in).
    if (sPlayerbotAIConfig.testbotLeveling.greySkip && testbot_leveling::AppliesTo(ai))
    {
        // GROUP_OBJECTIVE_PROGRESS_20261121: quest of the group's objective trip.
        uint32 activeTripQuest = 0;
        if (TravelTarget* const followed = AI_VALUE(TravelTarget*, "leader travel target"))
            if (followed->GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL || followed->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
                if (auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(followed->GetDestination()))
                    activeTripQuest = objective->GetQuestId();
        uint32 freeSlots = 0;
        for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
            if (!bot->GetQuestSlotQuestId(slot))
                ++freeSlots;
        for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 const questId = bot->GetQuestSlotQuestId(slot);
            if (!questId)
                continue;
            Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
            if (!quest)
                continue;
            QuestStatus const status = bot->GetQuestStatus(questId);
            uint32 permille = 0;
            bool const grey = testbot_leveling::IsGreyQuestFor(bot, quest);
            bool const complete = status == QUEST_STATUS_COMPLETE;
            bool const classQuest = quest->GetRequiredClasses() != 0;
            if (grey && status == QUEST_STATUS_INCOMPLETE)
                HasRealProgress(bot, quest, &permille);
            bool const dropIncomplete = testbot_leveling::DropGreyQuest(true, sPlayerbotAIConfig.testbotLeveling, grey, complete,
                status == QUEST_STATUS_FAILED || status != QUEST_STATUS_INCOMPLETE, classQuest, permille);
            bool const dropComplete = !dropIncomplete && grey && complete && !classQuest &&
                testbot_leveling::DropGreyCompleteQuest(true, sPlayerbotAIConfig.testbotLeveling, grey, complete, classQuest,
                    freeSlots, testbot_leveling::GreyTakerNear(bot, questId));
            if (!dropIncomplete && !dropComplete)
                continue;
            if (group_objective_progress::KeepGreyQuestOfGroupTrip(bot->GetGroup() != nullptr, questId, activeTripQuest))
                continue;
            testbot_leveling::Log(ai, testbot_leveling::LogKind::GreyQuestDrop, quest->GetTitle(),
                "quest=" + std::to_string(questId) + ";qlvl=" + std::to_string(bot->GetQuestLevelForPlayer(quest)) +
                ";lvl=" + std::to_string(bot->GetLevel()) + ";permille=" + std::to_string(permille) +
                (dropComplete ? ";complete=1;taker=far;free=" + std::to_string(freeSlots) : std::string(";complete=0")), true);
            ++freeSlots;
            ai->DropQuest(questId);
            ai->TellPlayer(requester, BOT_TEXT("quest_remove") + " " + chat->formatQuest(quest), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        }
    }

    uint8 totalQuests = 0;

    DropQuestType(requester, totalQuests); //Count the total quests
     
    if (MAX_QUEST_LOG_SIZE - totalQuests > 6)
    {
        DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE, true, true); //Drop failed quests
        return true;
    }

    if (AI_VALUE(bool, "can fight equal")) //Only drop gray quests when able to fight proper lvl quests.
    {
        DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 6); //Drop gray/red quests.
        DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 6, false, true); //Drop gray/red quests with progress.
        DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 6, false, true, true); //Drop gray/red completed quests.
    }

    if (MAX_QUEST_LOG_SIZE - totalQuests > 4)
        return true;

    DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 4, true); //Drop quests without progress.

    if (MAX_QUEST_LOG_SIZE - totalQuests > 2)
        return true;

    DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 2, true, true); //Drop quests with progress.

    if (MAX_QUEST_LOG_SIZE - totalQuests > 0)
        return true;

    DropQuestType(requester, totalQuests, MAX_QUEST_LOG_SIZE - 1, true, true, true); //Drop completed quests.

    if (MAX_QUEST_LOG_SIZE - totalQuests > 0)
        return true;

    return false;
}

void CleanQuestLogAction::DropQuestType(Player* requester, uint8 &numQuest, uint8 wantNum, bool isGreen, bool hasProgress, bool isComplete)
{
    std::vector<uint8> slots;

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        slots.push_back(slot);

    // CLEANQUEST_PROGRESS_M4_20261025: organic TESTBOTs keep real progress
    // (collected items, kills, carried source items) unless the log is full;
    // then a progress pass drops the least advanced quest first and stops at
    // one free slot. Other bots: unchanged.
    bool const organic = bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    bool const logFull = numQuest >= MAX_QUEST_LOG_SIZE;
    if (organic && wantNum < 100 && hasProgress)
        wantNum = uint8(clean_quest_progress::ProgressPassTarget(true, wantNum, MAX_QUEST_LOG_SIZE));

    if (wantNum < 100)
    {
        std::shuffle(slots.begin(), slots.end(), *GetRandomGenerator());

        if (organic && hasProgress)
        {
            uint32 permille[MAX_QUEST_LOG_SIZE] = { 0 };
            for (uint8 slot : slots)
                if (Quest const* q = sObjectMgr.GetQuestTemplate(bot->GetQuestSlotQuestId(slot)))
                    HasRealProgress(bot, q, &permille[slot]);
            std::stable_sort(slots.begin(), slots.end(), [&permille](uint8 a, uint8 b) { return permille[a] < permille[b]; });
        }
    }

    for (uint8 slot : slots)
    {
        uint32 questId = bot->GetQuestSlotQuestId(slot);

        if (!questId)
            continue;

        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest)
            continue;

        if (bot->GetQuestStatus(questId) != QUEST_STATUS_FAILED)
        {
            if (quest->GetRequiredClasses()) //Do not drop class specific quests
                continue;

            if (wantNum == 100)
                numQuest++;

            int32 lowLevelDiff = sWorld.getConfig(CONFIG_INT32_QUEST_LOW_LEVEL_HIDE_DIFF);
            if (lowLevelDiff < 0 || bot->GetLevel() <= bot->GetQuestLevelForPlayer(quest) + uint32(lowLevelDiff)) //Quest is not gray
            {
                if (bot->GetLevel() + 5 > bot->GetQuestLevelForPlayer(quest)) //Quest is not red
                    if (!isGreen)
                        continue;
            }
            else //Quest is gray
            {
                if (isGreen)
                    continue;
            }

            // CLEANQUEST_PROGRESS_M4_20261025: organic bots judge progress by counts only.
            bool const progress = organic ? HasRealProgress(bot, quest) : HasProgress(bot, quest);

            if (progress && !hasProgress && bot->GetQuestStatus(questId) != QUEST_STATUS_FAILED)
                continue;

            if (bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE)
                continue;

            if (numQuest <= wantNum)
                continue;

            if (!clean_quest_progress::MayDrop(organic, progress, logFull, hasProgress))
                continue;
        }

        // ORGANIC_DIAG_M6_20261025: reason for every CleanQuestLog drop.
        if (TravelMgr::OrganicDiagEnabled(bot))
        {
            uint32 permille = 0;
            bool const real = HasRealProgress(bot, quest, &permille);
            char detail[200];
            snprintf(detail, sizeof(detail), "clean quest log drop quest=%u status=%u pass=%s%s want=%u log=%u real_progress=%u permille=%u",
                questId, uint32(bot->GetQuestStatus(questId)), isGreen ? "green" : "gray/red", hasProgress ? "+progress" : "",
                uint32(wantNum), uint32(numQuest), real ? 1u : 0u, permille);
            TravelMgr::LogOrganicDiag(bot, organic_diag::Kind::Drop, questId, detail);
        }

        //Drop quest.
        GetBotAI(bot)->DropQuest(questId);

        numQuest--;

        ai->TellPlayer(requester, BOT_TEXT("quest_remove") + " " + chat->formatQuest(quest), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
}

bool CleanQuestLogAction::HasProgress(Player* bot, Quest const* quest)
{
    uint32 questId = quest->GetQuestId();

    if (bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE)
        return true;

    QuestStatusData questStatus = bot->getQuestStatusMap()[questId];

    for (int i = 0; i < QUEST_OBJECTIVES_COUNT; i++)
    {
        if (!quest->ObjectiveText[i].empty())
            return true;

        if (quest->ReqItemId[i])
        {
            int required = quest->ReqItemCount[i];
            int available = questStatus.m_itemcount[i];
            if (available > 0 && required > 0)
                return true;
        }

        if (quest->ReqCreatureOrGOId[i])
        {
            int required = quest->ReqCreatureOrGOCount[i];
            int available = questStatus.m_creatureOrGOcount[i];

            if (available > 0 && required > 0)
                return true;
        }
    }

    return false;
}

// CLEANQUEST_PROGRESS_M4_20261025
bool CleanQuestLogAction::HasRealProgress(Player* bot, Quest const* quest, uint32* permille)
{
    if (!bot || !quest)
        return false;

    clean_quest_progress::Counts counts;
    auto const it = bot->getQuestStatusMap().find(quest->GetQuestId());
    for (int i = 0; i < QUEST_OBJECTIVES_COUNT && i < clean_quest_progress::kObjectives; ++i)
    {
        if (quest->ReqItemId[i])
        {
            counts.itemNeed[i] = quest->ReqItemCount[i];
            counts.itemHave[i] = it != bot->getQuestStatusMap().end() ? it->second.m_itemcount[i] : 0;
        }
        if (quest->ReqCreatureOrGOId[i])
        {
            counts.killNeed[i] = quest->ReqCreatureOrGOCount[i];
            counts.killHave[i] = it != bot->getQuestStatusMap().end() ? it->second.m_creatureOrGOcount[i] : 0;
        }
    }
    for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
        if (quest->ReqSourceId[i])
            counts.sourceHave += bot->GetItemCount(quest->ReqSourceId[i], false);

    if (permille)
        *permille = clean_quest_progress::ProgressPermille(counts);
    return clean_quest_progress::HasRealProgress(counts);
}
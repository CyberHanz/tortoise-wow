#pragma once

// TEMP QUEST_PROBE_20261023. Logging only. Counts failed attempts for four
// quests on TESTBOTs and writes one summary a minute. No per-tick lines.
// Removal: delete this file and every quest_probe::Note call.

#include "Log.h"
#include "QuestDef.h"
#include "playerbot/PlayerbotAIConfig.h"

#include <atomic>
#include <cstdint>
#include <ctime>

class Player;

namespace quest_probe
{
    inline bool Watched(uint32 questId)
    {
        return questId == 5441 || questId == 60050 || questId == 80120 || questId == 3364;
    }

    enum Reason : uint8
    {
        TargetLeft = 0,
        MoveStop,
        GoDown,
        GoTimeout,
        ItemFail,
        ItemAttempt,
        ItemSuccess,
        TurnInFail,
        TimerFail,
        Credit,
        Remembered,
        Resumed,
        RecoveryBlocked,
        ReasonCount
    };

    inline char const* ReasonName(Reason reason)
    {
        switch (reason)
        {
        case TargetLeft: return "target_left";
        case MoveStop: return "move_stop";
        case GoDown: return "go_down";
        case GoTimeout: return "go_timeout";
        case ItemFail: return "item_fail";
        case ItemAttempt: return "item_attempt";
        case ItemSuccess: return "item_success";
        case TurnInFail: return "turn_in_fail";
        case TimerFail: return "timer_fail";
        case Credit: return "credit";
        case Remembered: return "remembered";
        case Resumed: return "resumed";
        case RecoveryBlocked: return "recovery_blocked";
        default: return "other";
        }
    }

    inline int Index(uint32 questId)
    {
        switch (questId)
        {
        case 5441: return 0;
        case 60050: return 1;
        case 80120: return 2;
        case 3364: return 3;
        default: return -1;
        }
    }

    struct Sample
    {
        std::atomic<uint32> guid{ 0 };
        std::atomic<uint32> dist{ 0 };
        std::atomic<int32> entry{ 0 };
        std::atomic<uint32> have{ 0 };
        std::atomic<uint32> need{ 0 };
        std::atomic<uint32> slot{ 0 };
        std::atomic<uint32> bank{ 0 };
        std::atomic<uint32> status{ 0 };
        std::atomic<char const*> action{ "" };
    };

    inline std::atomic<uint32> counts[4][ReasonCount];
    inline Sample lastSample[4][ReasonCount];
    inline std::atomic<uint32> lastFlush{ 0 };

    inline void Flush()
    {
        uint32 const now = uint32(time(nullptr));
        uint32 prev = lastFlush.load(std::memory_order_relaxed);
        if (prev == 0)
        {
            lastFlush.compare_exchange_strong(prev, now, std::memory_order_relaxed);
            return;
        }
        if (now - prev < 60)
            return;
        if (!lastFlush.compare_exchange_strong(prev, now, std::memory_order_relaxed))
            return;

        static uint32 const questIds[4] = { 5441, 60050, 80120, 3364 };
        for (int quest = 0; quest < 4; ++quest)
        {
            for (uint8 reason = 0; reason < ReasonCount; ++reason)
            {
                uint32 const n = counts[quest][reason].exchange(0, std::memory_order_relaxed);
                if (!n)
                    continue;
                Sample& sample = lastSample[quest][reason];
                Log::Instance().out(LOG_BOT_DIAG,
                    "[QuestProbe] quest=%u reason=%s n=%u lastGuid=%u dist=%u entry=%d have=%u need=%u slot=%u bank=%u status=%u action=%s",
                    questIds[quest], ReasonName(Reason(reason)), n,
                    sample.guid.load(std::memory_order_relaxed),
                    sample.dist.load(std::memory_order_relaxed),
                    sample.entry.load(std::memory_order_relaxed),
                    sample.have.load(std::memory_order_relaxed),
                    sample.need.load(std::memory_order_relaxed),
                    sample.slot.load(std::memory_order_relaxed),
                    sample.bank.load(std::memory_order_relaxed),
                    sample.status.load(std::memory_order_relaxed),
                    sample.action.load(std::memory_order_relaxed));
            }
        }
    }

    // One event. Quest id is rejected before the TESTBOT lookup.
    inline void Note(Player* bot, uint32 questId, Reason reason, float yards, int32 entry,
        char const* action, uint32 have = 0, uint32 need = 0, uint32 slot = 0,
        uint32 bank = 0, uint32 status = 0)
    {
        int const index = Index(questId);
        if (index < 0 || !bot || reason >= ReasonCount)
            return;
        // Public cache of the TESTBOT account population. The wave-member
        // lookup is private and limited to the world thread.
        WorldSession* session = bot->GetSession();
        if (!session || sPlayerbotAIConfig.PopulationOfAccountId(session->GetAccountId()) != ai::BotPopulation::Testbot)
            return;

        counts[index][reason].fetch_add(1, std::memory_order_relaxed);
        Sample& sample = lastSample[index][reason];
        sample.guid.store(bot->GetGUIDLow(), std::memory_order_relaxed);
        sample.dist.store(yards > 0.f ? uint32(yards) : 0, std::memory_order_relaxed);
        sample.entry.store(entry, std::memory_order_relaxed);
        sample.have.store(have, std::memory_order_relaxed);
        sample.need.store(need, std::memory_order_relaxed);
        sample.slot.store(slot, std::memory_order_relaxed);
        sample.bank.store(bank, std::memory_order_relaxed);
        sample.status.store(status, std::memory_order_relaxed);
        sample.action.store(action ? action : "", std::memory_order_relaxed);
        Flush();
    }

    // Same checks as Player::CanRewardQuest(Quest const*, bool), in that order.
    // Reads only. Does not call CanRewardQuest and does not send a packet.
    inline void NoteRewardRefuse(Player* bot, Quest const* quest)
    {
        if (!bot || !quest || !Watched(quest->GetQuestId()))
            return;

        QuestStatus const status = bot->GetQuestStatus(quest->GetQuestId());
        char const* why = "unknown";
        uint32 itemId = 0;
        uint32 need = 0;
        uint32 bag = 0;
        uint32 bank = 0;
        uint32 slot = 0;

        bool matched = false;
        if (!bot->SatisfyQuestChallenges(quest, false))
        {
            why = "challenge";
            matched = true;
        }
        else if (quest->IsAutoComplete())
        {
            if (!bot->CanTakeQuest(quest, false, true))
            {
                why = "autocomplete";
                matched = true;
            }
        }
        else if (status != QUEST_STATUS_COMPLETE)
        {
            why = "not_complete";
            matched = true;
        }
        else if (bot->GetQuestRewardStatus(quest->GetQuestId()))
        {
            why = "rewarded";
            matched = true;
        }
        else if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_DELIVER))
        {
            QuestStatusData const* data = bot->GetQuestStatusData(quest->GetQuestId());
            for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
            {
                if (!quest->ReqItemCount[i])
                    continue;
                itemId = quest->ReqItemId[i];
                need = quest->ReqItemCount[i];
                bag = bot->GetItemCount(itemId, false);
                uint32 const all = bot->GetItemCount(itemId, true);
                bank = all > bag ? all - bag : 0;
                slot = data ? data->m_itemcount[i] : 0;
                if (bag < need)
                {
                    why = "deliver_bag";
                    matched = true;
                    break;
                }
            }
        }

        if (!matched && quest->GetRewOrReqMoney() < 0 && bot->GetMoney() < uint32(-quest->GetRewOrReqMoney()))
            why = "money";

        Note(bot, quest->GetQuestId(), TurnInFail, -1.f, int32(itemId), why, bag, need, slot, bank, uint32(status));
    }
}

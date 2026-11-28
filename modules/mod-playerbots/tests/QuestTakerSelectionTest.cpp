#include "playerbot/QuestTakerSelection.h"

#include <cstdint>
#include <iostream>
#include <utility>
#include <map>
#include <string>
#include <vector>

// Standalone selection test. It calls the same functions as
// QuestRelationTravelDestination::IsActive and RequestQuestTravelTargetAction.
// Quest rows are the inputs those functions already receive:
//   rewarded     = questStatus.m_rewarded
//   canReward    = Player::CanRewardQuest
//   rewardedForTraveler = Player::GetQuestRewardStatus for the traveling bot
// Quests 35 and 37 are non-repeatable in quest_template (SpecialFlags 0), so
// GetQuestRewardStatus follows m_rewarded.

namespace
{
    struct QuestRow
    {
        uint32_t id;
        bool rewarded;
        bool canReward;
    };

    struct BotQuests
    {
        const char* name;
        std::vector<QuestRow> rows;
    };

    struct Point
    {
        uint32_t questId;
        int distance;
        bool groupCanTurnIn;
    };

    int g_failed = 0;

    void Expect(bool condition, const std::string& name)
    {
        std::cout << (condition ? "PASS " : "FAIL ") << name << std::endl;
        if (!condition)
            ++g_failed;
    }

    bool TravelerRewarded(const std::map<uint32_t, bool>& status, uint32_t questId)
    {
        auto it = status.find(questId);
        return it != status.end() && it->second;
    }

    std::vector<uint32_t> FetchTakers(const std::vector<BotQuests>& members, const std::map<uint32_t, bool>& travelerStatus)
    {
        std::vector<uint32_t> takers;
        for (const BotQuests& member : members)
        {
            for (const QuestRow& row : member.rows)
            {
                bool memberCanReward = !row.rewarded && row.canReward;
                if (ai::ClassifyMemberQuestFetch(row.rewarded, memberCanReward, TravelerRewarded(travelerStatus, row.id))
                    == ai::MemberQuestFetchResult::Taker)
                    takers.push_back(row.id);
            }
        }
        return takers;
    }

    bool Contains(const std::vector<uint32_t>& ids, uint32_t questId)
    {
        for (uint32_t id : ids)
            if (id == questId)
                return true;
        return false;
    }

    // SetBestTarget keeps the nearest point that the fetch offered as a taker
    // and that IsActive accepts. IsActive is TravelerMaySelectQuestTaker and
    // then the existing group turn-in check.
    uint32_t SelectNearest(const std::vector<uint32_t>& takers, std::vector<Point> points, const std::map<uint32_t, bool>& travelerStatus)
    {
        for (size_t i = 0; i < points.size(); ++i)
        {
            for (size_t j = i + 1; j < points.size(); ++j)
                if (points[j].distance < points[i].distance)
                    std::swap(points[i], points[j]);
        }

        for (const Point& point : points)
        {
            if (!Contains(takers, point.questId))
                continue;
            if (!ai::TravelerMaySelectQuestTaker(TravelerRewarded(travelerStatus, point.questId)))
                continue;
            if (!point.groupCanTurnIn)
                continue;
            return point.questId;
        }
        return 0;
    }

    uint32_t SelectCopied(std::vector<Point> points, const std::map<uint32_t, bool>& travelerStatus)
    {
        for (size_t i = 0; i < points.size(); ++i)
        {
            for (size_t j = i + 1; j < points.size(); ++j)
                if (points[j].distance < points[i].distance)
                    std::swap(points[i], points[j]);
        }

        for (const Point& point : points)
        {
            if (!ai::TravelerMaySelectQuestTaker(TravelerRewarded(travelerStatus, point.questId)))
                continue;
            if (!point.groupCanTurnIn)
                continue;
            return point.questId;
        }
        return 0;
    }
}

int main()
{
    const BotQuests ravanne = {"Ravanne", {{35, true, false}, {37, false, true}}};
    const BotQuests malurith = {"Malurith", {{35, false, true}}};
    const std::vector<Point> points = {{35, 100, true}, {37, 278, true}};

    const std::map<uint32_t, bool> ravanneRewarded = {{35, true}, {37, false}};
    const std::vector<uint32_t> ravanneTakers = FetchTakers({ravanne, malurith}, ravanneRewarded);
    Expect(!Contains(ravanneTakers, 35), "Ravanne fetch excludes rewarded quest 35");
    Expect(Contains(ravanneTakers, 37), "Ravanne fetch keeps open quest 37");
    Expect(!ai::TravelerMaySelectQuestTaker(true), "Ravanne IsActive rejects quest 35");
    Expect(ai::TravelerMaySelectQuestTaker(false), "Ravanne IsActive still allows quest 37");
    Expect(SelectNearest(ravanneTakers, points, ravanneRewarded) == 37,
        "Ravanne selects quest 37 when quest 35 is closer");

    const std::map<uint32_t, bool> malurithRewarded = {{35, false}, {37, false}};
    const std::vector<uint32_t> malurithTakers = FetchTakers({malurith, ravanne}, malurithRewarded);
    Expect(Contains(malurithTakers, 35), "Malurith fetch keeps quest 35");
    Expect(ai::TravelerMaySelectQuestTaker(false), "Malurith IsActive allows quest 35");
    Expect(SelectNearest(malurithTakers, points, malurithRewarded) == 35,
        "Malurith selects nearer quest 35");

    const BotQuests sharedRavanne = {"Ravanne", {{35, false, true}}};
    const BotQuests sharedMalurith = {"Malurith", {{35, false, true}}};
    const std::map<uint32_t, bool> neitherRewarded = {{35, false}};
    const std::vector<uint32_t> sharedTakers = FetchTakers({sharedRavanne, sharedMalurith}, neitherRewarded);
    Expect(Contains(sharedTakers, 35), "Shared unrewarded quest 35 stays in the group fetch");
    Expect(SelectNearest(sharedTakers, {{35, 100, true}}, neitherRewarded) == 35,
        "Group still travels to a quest neither bot has rewarded");

    const BotQuests incomplete = {"Ravanne", {{35, false, false}}};
    Expect(ai::ClassifyMemberQuestFetch(false, false, false) == ai::MemberQuestFetchResult::Objectives,
        "Unrewarded incomplete quest stays on the objective path");
    Expect(Contains(FetchTakers({incomplete, malurith}, neitherRewarded), 35),
        "Ravanne still fetches a partner turn-in she has not rewarded");

    Expect(SelectCopied(points, ravanneRewarded) == 37,
        "Copied group target skips rewarded quest 35 and keeps quest 37");
    Expect(SelectCopied({{35, 100, true}}, ravanneRewarded) == 0,
        "Copied quest 35 alone is not a target for Ravanne");
    Expect(SelectCopied({{35, 100, true}}, malurithRewarded) == 35,
        "Copied quest 35 remains a target for Malurith");

    Expect(ai::ClassifyMemberQuestFetch(true, false, false) == ai::MemberQuestFetchResult::Skip,
        "Rewarded row is skipped before CanRewardQuest");
    Expect(ai::ClassifyMemberQuestFetch(false, true, false) == ai::MemberQuestFetchResult::Taker,
        "Repeatable or unrewarded completable quest is still a taker");

    if (g_failed)
    {
        std::cout << g_failed << " failed" << std::endl;
        return 1;
    }

    std::cout << "all passed" << std::endl;
    return 0;
}

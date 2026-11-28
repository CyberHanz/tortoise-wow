#pragma once

#include <string>

namespace ai
{
    // Ordinary quest travel stays below gather (6.50) and unconditional mail
    // (6.60). Handing in a quest this bot can reward is a separate request.
    // A full quest log, meaning free quest log slots == 0, sits above
    // money-mail (6.79) and below repair (6.93). Focus travel (6.84) is
    // unchanged and stays above both turn-in requests.
    inline constexpr float QUEST_TRAVEL_RELEVANCE = 6.36f;
    inline constexpr float QUEST_TAKER_RELEVANCE = 6.66f;
    inline constexpr float QUEST_TAKER_FULL_LOG_RELEVANCE = 6.82f;

    inline float QuestTravelRelevance(bool selfCanReward, bool questLogFull)
    {
        if (!selfCanReward)
            return QUEST_TRAVEL_RELEVANCE;

        if (questLogFull)
            return QUEST_TAKER_FULL_LOG_RELEVANCE;

        return QUEST_TAKER_RELEVANCE;
    }

    // The two turn-in triggers put this value name in the event source.
    // "has strategy::rpg quest" and "should get money" do not.
    inline bool QuestTravelSourceIsOwnTurnIn(const std::string& source)
    {
        return source.find("has quest to turn in") != std::string::npos;
    }

    enum class QuestTravelFetchKind
    {
        Taker,
        Objective,
        Giver
    };

    // Raised turn-in searches this bot's own rewardable quests only, and
    // only the QuestTaker destination of each.
    inline bool IncludeInOwnTurnInSearch(bool ownQuest, bool travelerCanReward, QuestTravelFetchKind kind)
    {
        return ownQuest && travelerCanReward && kind == QuestTravelFetchKind::Taker;
    }

    // Objectives, quest givers, and the empty-taker fallback belong to the
    // ordinary quest request.
    inline bool OwnTurnInMaySearchBeyondTakers(bool ownTurnIn)
    {
        return !ownTurnIn;
    }

    // A full log with a quest this bot can reward skips the 5% allow roll.
    inline bool QuestTurnInSkipsAllowRoll(bool selfCanReward, bool questLogFull)
    {
        return selfCanReward && questLogFull;
    }
}

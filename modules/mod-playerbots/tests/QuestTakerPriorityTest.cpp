#include "playerbot/QuestTakerPriority.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

// Standalone priority test. It calls the same functions as TravelStrategy
// and RequestQuestTravelTargetAction. canReward is Player::CanRewardQuest
// for this bot. questLogFull is free quest log slots == 0 (20 slots taken).

namespace
{
    int failed = 0;

    void expect(bool condition, const char* name)
    {
        std::cout << (condition ? "PASS " : "FAIL ") << name << std::endl;
        if (!condition)
            failed++;
    }

    bool near(float value, float expected)
    {
        return std::fabs(value - expected) < 0.001f;
    }

    struct Candidate
    {
        const char* name;
        float relevance;
        bool active;
    };

    const Candidate* winner(const std::vector<Candidate>& candidates)
    {
        const Candidate* best = nullptr;
        for (auto const& candidate : candidates)
        {
            if (!candidate.active)
                continue;
            if (!best || candidate.relevance > best->relevance)
                best = &candidate;
        }
        return best;
    }
}

int main()
{
    using ai::QuestTravelFetchKind;
    using ai::QuestTravelRelevance;
    using ai::QuestTravelSourceIsOwnTurnIn;
    using ai::IncludeInOwnTurnInSearch;
    using ai::OwnTurnInMaySearchBeyondTakers;
    using ai::QuestTurnInSkipsAllowRoll;

    const float quest = QuestTravelRelevance(false, false);
    const float taker = QuestTravelRelevance(true, false);
    const float full = QuestTravelRelevance(true, true);

    expect(near(quest, 6.36f), "ordinary quest travel stays 6.36");
    expect(near(taker, 6.66f), "own turn-in is 6.66");
    expect(near(full, 6.82f), "full log turn-in is 6.82");
    expect(near(QuestTravelRelevance(false, true), 6.36f), "a full log without a rewardable quest stays 6.36");

    const std::vector<Candidate> ravanne = {
        Candidate{"repair", 6.93f, false},
        Candidate{"money mail", 6.79f, false},
        Candidate{"mail", 6.60f, false},
        Candidate{"quest taker", taker, true},
        Candidate{"gather mining", 6.50f, true},
        Candidate{"gather skinning", 6.50f, true},
        Candidate{"quest", quest, true},
    };
    expect(std::string(winner(ravanne)->name) == "quest taker", "Ravanne turn-in beats mining and skinning");

    const std::vector<Candidate> malurith = {
        Candidate{"mail", 6.60f, true},
        Candidate{"quest taker", taker, true},
        Candidate{"quest", quest, true},
    };
    expect(std::string(winner(malurith)->name) == "quest taker", "Malurith turn-in beats mail");

    const std::vector<Candidate> noTurnIn = {
        Candidate{"gather mining", 6.50f, true},
        Candidate{"quest", quest, true},
    };
    expect(std::string(winner(noTurnIn)->name) == "gather mining", "without a rewardable quest, mining stays above quest travel");

    const std::vector<Candidate> mailWins = {
        Candidate{"mail", 6.60f, true},
        Candidate{"quest", quest, true},
    };
    expect(std::string(winner(mailWins)->name) == "mail", "without a rewardable quest, mail stays above quest travel");

    const std::vector<Candidate> fullLog = {
        Candidate{"repair", 6.93f, true},
        Candidate{"quest taker", full, true},
        Candidate{"money mail", 6.79f, true},
        Candidate{"mail", 6.60f, true},
        Candidate{"gather mining", 6.50f, true},
    };
    expect(std::string(winner(fullLog)->name) == "repair", "repair stays above a full-log turn-in");

    const std::vector<Candidate> fullLogNoRepair = {
        Candidate{"quest taker", full, true},
        Candidate{"money mail", 6.79f, true},
        Candidate{"money quest", 6.78f, true},
        Candidate{"mail", 6.60f, true},
    };
    expect(std::string(winner(fullLogNoRepair)->name) == "quest taker", "a full log turn-in beats money-mail");

    expect(!IncludeInOwnTurnInSearch(true, false, QuestTravelFetchKind::Taker), "Ravanne quest 35 is rewarded and is not searched");
    expect(IncludeInOwnTurnInSearch(true, true, QuestTravelFetchKind::Taker), "Ravanne quest 37 is her own taker");
    expect(!IncludeInOwnTurnInSearch(false, true, QuestTravelFetchKind::Taker), "Malurith's quest 35 does not raise Ravanne's search");
    expect(IncludeInOwnTurnInSearch(true, true, QuestTravelFetchKind::Taker), "Malurith quest 35 is his own taker");
    expect(!IncludeInOwnTurnInSearch(true, true, QuestTravelFetchKind::Objective), "an own objective is not part of the raised search");
    expect(!IncludeInOwnTurnInSearch(true, true, QuestTravelFetchKind::Giver), "an own quest giver is not part of the raised search");

    expect(QuestTravelSourceIsOwnTurnIn("and::{has strategy::rpg quest,has quest to turn in}"), "6.66 source is own turn-in");
    expect(QuestTravelSourceIsOwnTurnIn("and::{has strategy::rpg quest,has quest to turn in,quest log full}"), "6.82 source is own turn-in");
    expect(!QuestTravelSourceIsOwnTurnIn("has strategy::rpg quest"), "ordinary quest travel is not own turn-in");
    expect(!QuestTravelSourceIsOwnTurnIn("and::{has strategy::rpg quest,should get money}"), "money quest travel is not own turn-in");

    expect(!OwnTurnInMaySearchBeyondTakers(true), "an empty own turn-in does not fall back to a giver");
    expect(OwnTurnInMaySearchBeyondTakers(false), "ordinary quest travel may still search objectives and givers");

    expect(QuestTurnInSkipsAllowRoll(true, true), "a full log with a rewardable quest skips the allow roll");
    expect(!QuestTurnInSkipsAllowRoll(true, false), "a turn-in with free slots keeps the allow roll");
    expect(!QuestTurnInSkipsAllowRoll(false, true), "a full log without a rewardable quest keeps the allow roll");

    if (failed)
    {
        std::cout << failed << " failed" << std::endl;
        return 1;
    }

    std::cout << "all passed" << std::endl;
    return 0;
}

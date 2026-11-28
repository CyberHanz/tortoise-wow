#pragma once

#include <cstdint>
#include <string>

// What the LLM behavior director may express. This is the complete output
// vocabulary: the model cannot name actions, spells, coordinates, strategies
// or commands, because nothing outside these fields is ever read.
enum class LlmBehaviorGoal : uint8_t
{
    NONE = 0,
    QUEST,
    GRIND,
    GATHER,
    VENDOR,
    REPAIR,
    REST,
    TRAVEL,
    RPG,
    MAX
};

// Quest plan (AiPlayerbot.LlmBehavior.QuestPlan.*): what a plan step asks
// the native quest travel to look for.
enum class LlmPlanStepKind : uint8_t
{
    NONE = 0,
    TURN_IN,
    OBJECTIVE,
    PICKUP,
    MAX
};

// Logging only; has no effect on what the bot does.
enum class LlmPlanIntent : uint8_t
{
    NONE = 0,
    CLASS_CHAIN,
    CLUSTER,
    TURN_IN,
    LEVEL_UP,
    MAX
};

struct LlmPlanStep
{
    uint32_t questId = 0;
    LlmPlanStepKind kind = LlmPlanStepKind::NONE;
};

const uint32_t LLM_MAX_PLAN_STEPS = 5;

struct LlmBehaviorDecision
{
    LlmBehaviorGoal goal = LlmBehaviorGoal::NONE;
    uint32_t preferredQuest = 0;      // 0 = none
    bool avoidCurrentTarget = false;
    uint32_t ttlSec = 0;              // 0 = not given, the configured default applies

    // Quest plan, in order. As parsed: only the shape is checked here; the
    // director keeps a step only when exactly this id and kind were offered.
    LlmPlanStep plan[LLM_MAX_PLAN_STEPS];
    uint32_t planCount = 0;
    LlmPlanIntent intent = LlmPlanIntent::NONE;
};

// Pure text <-> decision conversion. No game state, no I/O: safe on the
// worker thread.
namespace LlmBehaviorProtocol
{
    enum class ParseStatus : uint8_t
    {
        OK,
        INVALID_JSON,     // not JSON, or not the expected shape
        INVALID_CHOICE    // well-formed, but a value outside what was offered
    };

    inline uint32_t GoalBit(LlmBehaviorGoal goal) { return 1u << uint32_t(goal); }

    const char* GoalName(LlmBehaviorGoal goal);                         // lower case, as used in the prompt
    bool GoalFromName(const std::string& name, LlmBehaviorGoal& goal);  // case-insensitive

    const char* StepKindName(LlmPlanStepKind kind);                     // "turn_in", "objective", "pickup"
    bool StepKindFromName(const std::string& name, LlmPlanStepKind& kind);
    const char* IntentName(LlmPlanIntent intent);

    // `httpBody` is the body of the endpoint's answer. Understands the Ollama
    // (/api/chat, /api/generate) and OpenAI-compatible (/v1/chat/completions)
    // envelopes. `offeredGoals` is the GoalBit() mask of the goals this bot
    // was offered; any other goal is rejected. `detail` receives a static
    // description of the first problem found.
    ParseStatus ParseDecision(const std::string& httpBody, uint32_t offeredGoals, LlmBehaviorDecision& decision, const char*& detail);
}

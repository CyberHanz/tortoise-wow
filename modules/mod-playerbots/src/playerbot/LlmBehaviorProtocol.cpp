#include "LlmBehaviorProtocol.h"

#include "rapidjson/document.h"

#include <cctype>

namespace
{
    const char* const goalNames[uint32_t(LlmBehaviorGoal::MAX)] =
    {
        "none",
        "quest",
        "grind",
        "gather",
        "vendor",
        "repair",
        "rest",
        "travel",
        "rpg"
    };

    const char* const stepKindNames[uint32(LlmPlanStepKind::MAX)] =
    {
        "none",
        "turn_in",
        "objective",
        "pickup"
    };

    const char* const intentNames[uint32(LlmPlanIntent::MAX)] =
    {
        "none",
        "class_chain",
        "cluster",
        "turn_in",
        "level_up"
    };

    std::string LowerCase(const std::string& text)
    {
        std::string lower;
        lower.reserve(text.size());
        for (char c : text)
            lower += char(std::tolower((unsigned char)c));

        return lower;
    }

    // The model's own answer has to stay small; anything bigger is not the
    // one-line object that was asked for.
    const size_t MAX_DECISION_LENGTH = 2048;

    // Cuts `text` down to its outermost {...}. Drops whatever surrounds the
    // object: markdown code fences around the model's answer, or a chunk-size
    // line around a single-chunk HTTP body.
    bool OutermostObject(const std::string& text, std::string& object)
    {
        size_t const first = text.find('{');
        size_t const last = text.rfind('}');

        if (first == std::string::npos || last == std::string::npos || last < first)
            return false;

        object = text.substr(first, last - first + 1);
        return true;
    }

    // Finds the text the model produced inside the endpoint's envelope.
    // Returns false when the envelope has none of the known shapes.
    bool ModelContent(const rapidjson::Document& envelope, std::string& content)
    {
        // Ollama /api/chat: {"message":{"content":"..."}}
        if (envelope.HasMember("message") && envelope["message"].IsObject())
        {
            const rapidjson::Value& message = envelope["message"];
            if (message.HasMember("content") && message["content"].IsString())
            {
                content = message["content"].GetString();
                return true;
            }
        }

        // OpenAI-compatible: {"choices":[{"message":{"content":"..."}}]}
        if (envelope.HasMember("choices") && envelope["choices"].IsArray() && envelope["choices"].Size() > 0)
        {
            const rapidjson::Value& choice = envelope["choices"][rapidjson::SizeType(0)];
            if (choice.IsObject() && choice.HasMember("message") && choice["message"].IsObject())
            {
                const rapidjson::Value& message = choice["message"];
                if (message.HasMember("content") && message["content"].IsString())
                {
                    content = message["content"].GetString();
                    return true;
                }
            }
        }

        // Ollama /api/generate: {"response":"..."}
        if (envelope.HasMember("response") && envelope["response"].IsString())
        {
            content = envelope["response"].GetString();
            return true;
        }

        return false;
    }
}

const char* LlmBehaviorProtocol::GoalName(LlmBehaviorGoal goal)
{
    return goal < LlmBehaviorGoal::MAX ? goalNames[uint32_t(goal)] : "none";
}

bool LlmBehaviorProtocol::GoalFromName(const std::string& name, LlmBehaviorGoal& goal)
{
    std::string lower;
    lower.reserve(name.size());
    for (char c : name)
        lower += char(std::tolower((unsigned char)c));

    for (uint32_t i = 0; i < uint32_t(LlmBehaviorGoal::MAX); ++i)
    {
        if (lower == goalNames[i])
        {
            goal = LlmBehaviorGoal(i);
            return true;
        }
    }

    return false;
}

const char* LlmBehaviorProtocol::StepKindName(LlmPlanStepKind kind)
{
    return kind < LlmPlanStepKind::MAX ? stepKindNames[uint32(kind)] : "none";
}

bool LlmBehaviorProtocol::StepKindFromName(const std::string& name, LlmPlanStepKind& kind)
{
    std::string const lower = LowerCase(name);

    // "none" is not a step.
    for (uint32 i = 1; i < uint32(LlmPlanStepKind::MAX); ++i)
    {
        if (lower == stepKindNames[i])
        {
            kind = LlmPlanStepKind(i);
            return true;
        }
    }

    return false;
}

const char* LlmBehaviorProtocol::IntentName(LlmPlanIntent intent)
{
    return intent < LlmPlanIntent::MAX ? intentNames[uint32(intent)] : "none";
}

LlmBehaviorProtocol::ParseStatus LlmBehaviorProtocol::ParseDecision(const std::string& httpBody, uint32_t offeredGoals, LlmBehaviorDecision& decision, const char*& detail)
{
    decision = LlmBehaviorDecision();

    std::string envelopeText;
    if (!OutermostObject(httpBody, envelopeText))
    {
        detail = "response is not JSON";
        return ParseStatus::INVALID_JSON;
    }

    rapidjson::Document envelope;
    envelope.Parse(envelopeText.c_str());

    if (envelope.HasParseError() || !envelope.IsObject())
    {
        detail = "response is not JSON";
        return ParseStatus::INVALID_JSON;
    }

    std::string content;
    if (!ModelContent(envelope, content))
    {
        detail = "response has no model content";
        return ParseStatus::INVALID_JSON;
    }

    if (content.size() > MAX_DECISION_LENGTH)
    {
        detail = "answer too long";
        return ParseStatus::INVALID_JSON;
    }

    std::string answerText;
    if (!OutermostObject(content, answerText))
    {
        detail = "answer is not a JSON object";
        return ParseStatus::INVALID_JSON;
    }

    rapidjson::Document answer;
    answer.Parse(answerText.c_str());

    if (answer.HasParseError() || !answer.IsObject())
    {
        detail = "answer is not a JSON object";
        return ParseStatus::INVALID_JSON;
    }

    if (!answer.HasMember("goal") || !answer["goal"].IsString())
    {
        detail = "answer has no goal";
        return ParseStatus::INVALID_JSON;
    }

    LlmBehaviorGoal goal = LlmBehaviorGoal::NONE;
    if (!GoalFromName(answer["goal"].GetString(), goal))
    {
        detail = "unknown goal";
        return ParseStatus::INVALID_CHOICE;
    }

    // "none" is always acceptable: it states that there is no preference.
    if (goal != LlmBehaviorGoal::NONE && !(offeredGoals & GoalBit(goal)))
    {
        detail = "goal was not offered";
        return ParseStatus::INVALID_CHOICE;
    }

    LlmBehaviorDecision parsed;
    parsed.goal = goal;

    if (answer.HasMember("preferred_quest") && !answer["preferred_quest"].IsNull())
    {
        if (!answer["preferred_quest"].IsUint())
        {
            detail = "preferred_quest is not a quest id";
            return ParseStatus::INVALID_CHOICE;
        }

        parsed.preferredQuest = answer["preferred_quest"].GetUint();
    }

    if (answer.HasMember("avoid_current_target") && !answer["avoid_current_target"].IsNull())
    {
        if (!answer["avoid_current_target"].IsBool())
        {
            detail = "avoid_current_target is not true or false";
            return ParseStatus::INVALID_CHOICE;
        }

        parsed.avoidCurrentTarget = answer["avoid_current_target"].GetBool();
    }

    if (answer.HasMember("ttl_sec") && !answer["ttl_sec"].IsNull())
    {
        if (!answer["ttl_sec"].IsUint())
        {
            detail = "ttl_sec is not a number of seconds";
            return ParseStatus::INVALID_CHOICE;
        }

        parsed.ttlSec = answer["ttl_sec"].GetUint();
    }

    // Quest plan. Only the shape is checked here (an array of {id, kind});
    // whether each step was offered is decided on the bot's own thread.
    // Steps past LLM_MAX_PLAN_STEPS are ignored.
    if (answer.HasMember("plan") && !answer["plan"].IsNull())
    {
        const rapidjson::Value& plan = answer["plan"];

        if (!plan.IsArray())
        {
            detail = "plan is not a list";
            return ParseStatus::INVALID_CHOICE;
        }

        for (rapidjson::SizeType i = 0; i < plan.Size() && parsed.planCount < LLM_MAX_PLAN_STEPS; ++i)
        {
            const rapidjson::Value& step = plan[i];

            if (!step.IsObject() || !step.HasMember("id") || !step["id"].IsUint() || !step["id"].GetUint()
                || !step.HasMember("kind") || !step["kind"].IsString())
            {
                detail = "plan step is not {id, kind}";
                return ParseStatus::INVALID_CHOICE;
            }

            LlmPlanStep parsedStep;
            parsedStep.questId = step["id"].GetUint();

            if (!StepKindFromName(step["kind"].GetString(), parsedStep.kind))
            {
                detail = "plan step has an unknown kind";
                return ParseStatus::INVALID_CHOICE;
            }

            parsed.plan[parsed.planCount++] = parsedStep;
        }
    }

    // Logging only: an unknown intent is "none", not an error.
    if (answer.HasMember("intent") && answer["intent"].IsString())
    {
        std::string const intent = LowerCase(answer["intent"].GetString());
        for (uint32 i = 1; i < uint32(LlmPlanIntent::MAX); ++i)
            if (intent == intentNames[i])
                parsed.intent = LlmPlanIntent(i);
    }

    decision = parsed;
    detail = "";
    return ParseStatus::OK;
}

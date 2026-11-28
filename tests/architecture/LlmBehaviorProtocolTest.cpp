#include "../../modules/mod-playerbots/src/playerbot/LlmBehaviorProtocol.h"

#include <cstdlib>
#include <iostream>
#include <string>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace LlmBehaviorProtocol;

int main()
{
    uint32_t const offered = GoalBit(LlmBehaviorGoal::QUEST) | GoalBit(LlmBehaviorGoal::GRIND) | GoalBit(LlmBehaviorGoal::GATHER);

    LlmBehaviorDecision decision;
    const char* detail = "";

    auto parse = [&](const std::string& body)
    {
        return ParseDecision(body, offered, decision, detail);
    };

    // The three envelopes an endpoint may answer with.
    CHECK(parse(R"({"model":"x","message":{"role":"assistant","content":"{\"goal\":\"quest\",\"preferred_quest\":1234,\"avoid_current_target\":false,\"ttl_sec\":60}"},"done":true})") == ParseStatus::OK);
    CHECK(decision.goal == LlmBehaviorGoal::QUEST && decision.preferredQuest == 1234 && !decision.avoidCurrentTarget && decision.ttlSec == 60);

    CHECK(parse(R"({"choices":[{"index":0,"message":{"role":"assistant","content":"```json\n{\"goal\":\"GRIND\"}\n```"}}]})") == ParseStatus::OK);
    CHECK(decision.goal == LlmBehaviorGoal::GRIND && decision.preferredQuest == 0 && decision.ttlSec == 0);

    CHECK(parse(R"({"response":"{\"goal\":\"gather\",\"avoid_current_target\":true}"})") == ParseStatus::OK);
    CHECK(decision.goal == LlmBehaviorGoal::GATHER && decision.avoidCurrentTarget);

    // "none" needs no offer; a single-chunk transfer encoding around the body is tolerated.
    CHECK(parse("9a\r\n{\"message\":{\"content\":\"{\\\"goal\\\":\\\"none\\\"}\"}}\r\n0\r\n\r\n") == ParseStatus::OK);
    CHECK(decision.goal == LlmBehaviorGoal::NONE);

    // Not JSON, or not the expected shape.
    CHECK(parse("") == ParseStatus::INVALID_JSON);
    CHECK(parse("error") == ParseStatus::INVALID_JSON);
    CHECK(parse("{not json}") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"error":"model not found"})") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"message":{"content":"I think the bot should quest."}})") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\""}})") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"message":{"content":"{\"preferred_quest\":5}"}})") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"message":{"content":"{\"goal\":5}"}})") == ParseStatus::INVALID_JSON);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"pad\":\")" + std::string(3000, 'a') + R"(\"}"}})") == ParseStatus::INVALID_JSON);

    // Well-formed, but outside what the bot was offered or of the wrong type.
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"cast fireball\"}"}})") == ParseStatus::INVALID_CHOICE);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"vendor\"}"}})") == ParseStatus::INVALID_CHOICE);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"preferred_quest\":-4}"}})") == ParseStatus::INVALID_CHOICE);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"preferred_quest\":\"12; DROP TABLE\"}"}})") == ParseStatus::INVALID_CHOICE);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"ttl_sec\":1.5}"}})") == ParseStatus::INVALID_CHOICE);
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"avoid_current_target\":\"yes\"}"}})") == ParseStatus::INVALID_CHOICE);

    // A rejected answer leaves no partial decision behind.
    CHECK(decision.goal == LlmBehaviorGoal::NONE && decision.preferredQuest == 0 && !decision.avoidCurrentTarget);

    // Anything else the model adds is never read.
    CHECK(parse(R"({"message":{"content":"{\"goal\":\"quest\",\"action\":\"teleport\",\"x\":1,\"strategy\":\"+pvp\"}"}})") == ParseStatus::OK);
    CHECK(decision.goal == LlmBehaviorGoal::QUEST);

    for (uint32_t i = 0; i < uint32_t(LlmBehaviorGoal::MAX); ++i)
    {
        LlmBehaviorGoal goal = LlmBehaviorGoal::MAX;
        CHECK(GoalFromName(GoalName(LlmBehaviorGoal(i)), goal) && goal == LlmBehaviorGoal(i));
    }

    return 0;
}

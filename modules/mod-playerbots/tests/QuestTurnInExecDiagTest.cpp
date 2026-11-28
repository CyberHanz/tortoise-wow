// QUEST_TURNIN_EXEC_DIAG_20261027: pure rule of the end-quest execution diag.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestTurnInExecDiagTest.cpp
#include "playerbot/TurnInReliable.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    using namespace ai::organic_turnin;
    // (b)+(c): RewardQuest ran and m_rewarded is set -> reward done, DB row follows at the next save.
    CHECK(std::strcmp(EndQuestExecResult(true, true), "rewarded_in_memory") == 0);
    CHECK(std::strcmp(EndQuestExecResult(false, true), "rewarded_in_memory_other_path") == 0);
    CHECK(std::strcmp(EndQuestExecResult(true, false), "executed_not_rewarded") == 0);
    CHECK(std::strcmp(EndQuestExecResult(false, false), "not_executed") == 0);
    // the throttle shared with the t12u diag
    CHECK(TurnInDiagDue(5, 0, TURNIN_DIAG_INTERVAL_MS));
    CHECK(!TurnInDiagDue(59999, 1, TURNIN_DIAG_INTERVAL_MS));
    // the N1 keep counter is untouched by this change
    CHECK(NextFailures(3, true) == 0);
    std::printf("%s QuestTurnInExecDiagTest failures=%d\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}

#pragma once
// AI_ENGINE_BOOKKEEPING_20261108: pure rules of the engine bookkeeping
// optimization (#1 of claude/ai-generic-engine-cost-analysis-20261108.md),
// unit-tested in tests/AiEngineBookkeepingTest.cpp.

#include <string>

namespace ai
{
namespace engine_bookkeeping
{
    struct LineContext
    {
        bool fullTrace = false;       // AiPlayerbot.EngineFullActionTrace
        bool testMode = false;        // Engine::testMode (test.log)
        bool logInGroupOnly = true;   // AiPlayerbot.LogInGroupOnly
        bool inGroup = false;         // bot->GetGroup()
        bool actionLog = false;       // AiPlayerbot.EnableActionLog (per-bot file)
        bool detailLog = false;       // sLog.HasLogLevelOrHigher(LOG_LVL_DETAIL)
    };

    // Would anything read the LogAction line that starts with this format?
    // "A:" lines: GetLastAction (LiveExporter, "action" command), behavior
    // trace. Other lines: only the full trace, test mode, or the detail server
    // log / per-bot action log - which LogAction skips for a bot outside a
    // group when LogInGroupOnly is set.
    inline bool LineWanted(char const* format, LineContext const& c)
    {
        if (format[0] == 'A' && format[1] == ':')
            return true;
        if (c.fullTrace || c.testMode)
            return true;
        if (c.logInGroupOnly && !c.inGroup)
            return false;
        return c.actionLog || c.detailLog;
    }

    // Compact trace ("A:" lines only): keep the newest whole lines whose total
    // length (with their '|') is at most 512, and always the newest line.
    // The old buffer held a suffix of all lines of at most 512 characters (or
    // one longer line), so its "A:" lines always fit in here: everything
    // GetLastAction's readers found in the old buffer is still found.
    inline void TrimCompact(std::string& s)
    {
        if (s.size() <= 512)
            return;
        size_t cut = s.find('|', s.size() - 512);
        if (cut == std::string::npos)
        {
            cut = s.rfind('|');                // newest line alone is longer than 512
            if (cut == std::string::npos)
                return;
        }
        s.erase(0, cut);
    }

    // In place, identical result to the old
    //   s = s.substr(512); pos = s.find("|"); s = pos == npos ? "" : s.substr(pos);
    inline void TrimLastAction(std::string& s)
    {
        if (s.size() <= 512)
            return;
        size_t const pos = s.find('|', 512);
        if (pos == std::string::npos)
            s.clear();
        else
            s.erase(0, pos);
    }
}
}

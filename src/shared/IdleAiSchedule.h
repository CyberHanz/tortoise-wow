#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// One map's idle-AI round-robin. Selection only: the caller keeps the CPU
// budget, the minimum, and who is admitted. Bots are sorted by GUID.
//
// fair == false is the old cursor (it moves only when pass 2 executes). With
// the budget already spent by pass 1, that cursor stays put and the same low
// GUID window is served again as soon as it is old enough. Production always
// passes true: the cursor moves to the furthest bot either pass actually ran.
namespace IdleAiSchedule
{
struct Bot
{
    uint32_t guid = 0;
    uint32_t dueAge = 0;
    bool serviced = false;
};

struct Pick
{
    size_t index = 0;
    bool pass1 = false;
};

class Batch
{
public:
    Batch(std::vector<Bot>& bots, uint32_t cursorGuid, size_t count, size_t minimum,
          uint32_t maxDeferral, bool fair)
        : m_bots(bots), m_cursor(cursorGuid), m_count(count), m_minimum(minimum),
          m_maxDeferral(maxDeferral), m_fair(fair)
    {
        if (bots.empty())
        {
            m_phase = Phase::Done;
            return;
        }
        auto const next = std::upper_bound(bots.begin(), bots.end(), cursorGuid,
            [](uint32_t guid, Bot const& bot) { return guid < bot.guid; });
        m_start = next == bots.end() ? 0 : size_t(next - bots.begin());
    }

    // stopPass2 is the caller's "minimum already met and the CPU budget is spent".
    // Pass 1 ignores it, so the minimum is still filled.
    bool Next(Pick& pick, bool stopPass2)
    {
        if (m_phase == Phase::Pass1)
        {
            while (m_n < m_bots.size() && m_processed < m_minimum)
            {
                size_t const offset = m_n;
                size_t const index = (m_start + offset) % m_bots.size();
                ++m_n;
                Bot& bot = m_bots[index];
                if (bot.dueAge < m_maxDeferral)
                    continue;
                bot.serviced = true;
                ++m_processed;
                ++m_pass1;
                Note(offset);
                pick = {index, true};
                return true;
            }
            m_phase = Phase::Pass2;
        }
        while (m_phase == Phase::Pass2 && m_scanned < m_bots.size() && m_processed < m_count)
        {
            if (stopPass2)
            {
                m_timeBreak = true;
                m_phase = Phase::Done;
                return false;
            }
            size_t const offset = m_scanned;
            size_t const index = (m_start + offset) % m_bots.size();
            ++m_scanned;
            Bot& bot = m_bots[index];
            if (bot.serviced)
                continue;
            bot.serviced = true;
            ++m_processed;
            Note(offset);
            if (!m_fair)
                m_cursor = bot.guid;
            pick = {index, false};
            return true;
        }
        m_phase = Phase::Done;
        return false;
    }

    uint32_t Cursor() const
    {
        if (m_fair && m_ran)
            return m_bots[(m_start + m_furthest) % m_bots.size()].guid;
        return m_cursor;
    }
    bool TimeBreak() const { return m_timeBreak; }
    size_t Processed() const { return m_processed; }
    size_t Pass1() const { return m_pass1; }

private:
    enum class Phase { Pass1, Pass2, Done };

    void Note(size_t offset)
    {
        if (!m_ran || offset > m_furthest)
            m_furthest = offset;
        m_ran = true;
    }

    std::vector<Bot>& m_bots;
    uint32_t m_cursor;
    size_t m_count;
    size_t m_minimum;
    uint32_t m_maxDeferral;
    bool m_fair;
    size_t m_start = 0;
    size_t m_n = 0;
    size_t m_scanned = 0;
    size_t m_processed = 0;
    size_t m_pass1 = 0;
    size_t m_furthest = 0;
    bool m_ran = false;
    bool m_timeBreak = false;
    Phase m_phase = Phase::Pass1;
};
}

#ifndef MANGOS_TESTBOT_WAVE_SCHEDULE_H
#define MANGOS_TESTBOT_WAVE_SCHEDULE_H

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

// Pure decisions for the staged TESTBOT inflow (AiPlayerbot.TestbotWave*).
// No database and no MaNGOS types: the architecture test includes this header
// directly. RandomPlayerbotMgr owns the state and uses it on the world thread.
//
// Waves are numbered 1..waveCount. Wave 0 means "no wave" and is never
// released. The default layout is 10 waves of 1000 (10000 bots). Nothing
// stored yet restores wave 1 only. After that, one call opens at most the
// next wave, and only when releasePercent of that one frontier wave is at
// releaseLevel. Earlier waves are not added together. Offline members count
// the same as online ones. A login batch cannot start a closed wave, and it
// cannot start more released bots than the ramp ceiling still has room for.
namespace ai
{
struct TestbotWaveConfig
{
    bool enabled = false;
    uint32_t waveCount = 10;
    uint32_t waveSize = 1000;
    uint32_t releaseLevel = 8;
    // Percent of the frontier wave alone. 90 means 900 of a full 1000.
    uint32_t releasePercent = 90;
    uint32_t loginsPerMinute = 400;

    bool Valid() const
    {
        return waveCount >= 1 && waveCount <= 64 && waveSize > 0 &&
            releaseLevel > 0 && releasePercent >= 1 && releasePercent <= 100 &&
            loginsPerMinute > 0;
    }
};

struct TestbotWaveAssignment
{
    std::unordered_map<uint32_t, uint32_t> waveOf;
    // Rows that must be persisted: guids that had no stored wave.
    std::vector<std::pair<uint32_t, uint32_t>> added;
    // Index = wave number, size waveCount + 1. Index 0 is unused.
    std::vector<uint32_t> membersPerWave;
    // Characters that fit in no wave. They are never released.
    uint32_t unassigned = 0;
};

struct TestbotWaveSchedule
{
    // A stored wave is kept, also above waveSize (a lowered size does not move
    // anyone). Stored waves above waveCount stay in place and are ignored.
    // The rest is sorted by guid and fills waves 1..waveCount in order, up to
    // waveSize members each, so a gap left by a deleted character is filled
    // first and new characters land behind the existing ones.
    static TestbotWaveAssignment Assign(std::vector<uint32_t> guids,
        std::unordered_map<uint32_t, uint32_t> const& stored, TestbotWaveConfig const& config)
    {
        TestbotWaveAssignment out;
        out.membersPerWave.assign(size_t(config.waveCount) + 1, 0);
        std::sort(guids.begin(), guids.end());
        guids.erase(std::unique(guids.begin(), guids.end()), guids.end());

        std::vector<uint32_t> open;
        for (uint32_t guid : guids)
        {
            auto found = stored.find(guid);
            if (found == stored.end() || found->second == 0)
            {
                open.push_back(guid);
                continue;
            }
            out.waveOf[guid] = found->second;
            if (found->second <= config.waveCount)
                ++out.membersPerWave[found->second];
        }

        uint32_t wave = 1;
        for (uint32_t guid : open)
        {
            while (wave <= config.waveCount && out.membersPerWave[wave] >= config.waveSize)
                ++wave;
            if (wave > config.waveCount)
            {
                ++out.unassigned;
                continue;
            }
            out.waveOf[guid] = wave;
            out.added.emplace_back(guid, wave);
            ++out.membersPerWave[wave];
        }
        return out;
    }

    // Level progress does not care whether the character is logged in.
    static bool CountsTowardRelease(uint32_t level, uint32_t releaseLevel)
    {
        return releaseLevel > 0 && level >= releaseLevel;
    }

    struct LevelSample
    {
        uint32_t wave = 0;
        uint32_t level = 0;
        bool online = false;
    };

    // `online` is part of the sample so a caller cannot drop offline bots
    // without this function changing. It is not read.
    static uint32_t CountReached(std::vector<LevelSample> const& samples, uint32_t wave, uint32_t releaseLevel)
    {
        uint32_t count = 0;
        for (LevelSample const& sample : samples)
        {
            if (sample.wave == wave && CountsTowardRelease(sample.level, releaseLevel))
                ++count;
        }
        return count;
    }

    // True when `reached` is at least releasePercent of this wave's own
    // members. An empty wave never qualifies. Other waves are not arguments.
    static bool FrontierReady(uint32_t members, uint32_t reached, TestbotWaveConfig const& config)
    {
        if (!members || config.releasePercent < 1 || config.releasePercent > 100)
            return false;
        return uint64_t(reached) * 100u >= uint64_t(members) * config.releasePercent;
    }

    // Stored 0 is first activation: wave 1, and the levels already saved do
    // not open the waves behind it. A stored frontier is clamped and kept.
    static uint32_t RestoredReleased(uint32_t stored, TestbotWaveConfig const& config)
    {
        if (!config.waveCount)
            return 0;
        if (stored == 0)
            return 1;
        return std::min(stored, config.waveCount);
    }

    // At most one wave beyond `stored`. `members` and `reached` are the
    // frontier wave only (index == stored), including offline members.
    static uint32_t Released(uint32_t stored, uint32_t members, uint32_t reached, TestbotWaveConfig const& config)
    {
        if (!config.waveCount)
            return 0;
        if (stored == 0)
            return 1;
        const uint32_t released = std::min(stored, config.waveCount);
        if (released < config.waveCount && FrontierReady(members, reached, config))
            return released + 1;
        return released;
    }

    // Same rule, indexed so the caller cannot pass a sum of several waves.
    static uint32_t ReleasedFrontier(uint32_t stored,
        std::vector<uint32_t> const& membersPerWave,
        std::vector<uint32_t> const& reachedPerWave,
        TestbotWaveConfig const& config)
    {
        if (!stored)
            return Released(0, 0, 0, config);
        uint32_t const frontier = std::min(stored, config.waveCount);
        uint32_t const members = frontier < membersPerWave.size() ? membersPerWave[frontier] : 0;
        uint32_t const reached = frontier < reachedPerWave.size() ? reachedPerWave[frontier] : 0;
        return Released(frontier, members, reached, config);
    }

    static bool IsReleased(uint32_t wave, uint32_t released)
    {
        return wave != 0 && wave <= released;
    }

    // One candidate in a login batch. A closed wave is not started. A full
    // ramp is not started either.
    static bool MayStartLogin(uint32_t wave, uint32_t released, uint32_t admitted, uint32_t ceiling)
    {
        return IsReleased(wave, released) && admitted < ceiling;
    }

    // `candidateWaves` is the batch order. Closed waves are skipped and do
    // not use a slot. Released ones stop at the ramp ceiling, so the batch
    // cannot pull the next wave or run ahead of the ramp.
    static uint32_t AdmitBatch(std::vector<uint32_t> const& candidateWaves,
        uint32_t released, uint32_t admitted, uint32_t ceiling)
    {
        uint32_t started = 0;
        uint32_t now = admitted;
        for (uint32_t wave : candidateWaves)
        {
            if (!IsReleased(wave, released))
                continue;
            if (!MayStartLogin(wave, released, now, ceiling))
                break;
            ++now;
            ++started;
        }
        return started;
    }

    // One stored TESTBOT. `wave` is MIN(value) of its testbot_wave rows.
    // `level` is characters.level and is counted for offline bots too.
    struct StoredMember
    {
        uint32_t guid = 0;
        uint32_t wave = 0;
        uint32_t level = 0;
    };

    // Repack of stored rows when they are not `waveCount` chunks of `waveSize`.
    // Characters, GUIDs, levels and quests are not part of this result.
    struct Migration
    {
        bool needed = false;
        // Guid, new wave. Only rows whose wave number changes.
        std::vector<std::pair<uint32_t, uint32_t>> changed;
        std::unordered_map<uint32_t, uint32_t> waveOf;
        // Index = wave number. oldCounts grows to the highest stored wave.
        std::vector<uint32_t> oldCounts;
        std::vector<uint32_t> newCounts;
        std::vector<uint32_t> newReached;
        uint32_t overflow = 0;
        uint32_t oldFrontier = 0;
        // Meaningful when `needed`. Otherwise the caller keeps the stored frontier.
        uint32_t newFrontier = 1;
    };

    // Order is the stored wave, then guid. That keeps each existing wave's
    // cohort together and the guid order inside it. A layout already packed
    // this way (full waves of waveSize, one short tail, overflow above
    // waveCount) needs nothing. The frontier is the stable 90% chain of the
    // new waves: wave 1, then the next only while that one wave is ready and
    // every member of the next wave was already inside the old frontier.
    // The following runtime check therefore does not open one more wave.
    static Migration Plan(std::vector<StoredMember> members, uint32_t oldFrontier, TestbotWaveConfig const& config)
    {
        Migration out;
        out.oldFrontier = oldFrontier;
        // Same rule as the loader: duplicate rows keep MIN(wave).
        std::unordered_map<uint32_t, StoredMember> byGuid;
        for (StoredMember const& member : members)
        {
            if (member.wave == 0 || member.guid == 0)
                continue;
            auto found = byGuid.find(member.guid);
            if (found == byGuid.end() || member.wave < found->second.wave)
                byGuid[member.guid] = member;
        }
        members.clear();
        members.reserve(byGuid.size());
        for (auto const& entry : byGuid)
            members.push_back(entry.second);
        std::sort(members.begin(), members.end(), [](StoredMember const& a, StoredMember const& b)
        {
            if (a.wave != b.wave)
                return a.wave < b.wave;
            return a.guid < b.guid;
        });

        uint32_t maxOld = 0;
        for (StoredMember const& member : members)
            if (member.wave > maxOld)
                maxOld = member.wave;
        out.oldCounts.assign(size_t(maxOld) + 1, 0);
        for (StoredMember const& member : members)
            ++out.oldCounts[member.wave];

        out.newCounts.assign(size_t(config.waveCount) + 1, 0);
        out.newReached.assign(size_t(config.waveCount) + 1, 0);
        if (!config.waveCount || !config.waveSize)
        {
            out.newFrontier = 0;
            return out;
        }

        bool needed = false;
        for (size_t i = 0; i < members.size(); ++i)
        {
            uint32_t const expected = uint32_t(i / config.waveSize) + 1;
            if (expected <= config.waveCount)
            {
                if (members[i].wave != expected)
                    needed = true;
            }
            else if (members[i].wave <= config.waveCount)
                needed = true;
        }
        out.needed = needed;
        if (!needed)
        {
            out.newFrontier = RestoredReleased(oldFrontier, config);
            return out;
        }

        std::vector<char> previously(size_t(config.waveCount) + 1, 1);
        for (size_t i = 0; i < members.size(); ++i)
        {
            uint32_t const expected = uint32_t(i / config.waveSize) + 1;
            uint32_t const neu = expected <= config.waveCount ? expected : config.waveCount + 1;
            StoredMember const& member = members[i];
            out.waveOf[member.guid] = neu;
            if (member.wave != neu)
                out.changed.emplace_back(member.guid, neu);
            bool const wasReleased = member.wave >= 1 && member.wave <= oldFrontier;
            if (neu <= config.waveCount)
            {
                ++out.newCounts[neu];
                if (!wasReleased)
                    previously[neu] = 0;
                if (CountsTowardRelease(member.level, config.releaseLevel))
                    ++out.newReached[neu];
            }
            else
                ++out.overflow;
        }

        uint32_t frontier = 1;
        while (frontier < config.waveCount)
        {
            if (!FrontierReady(out.newCounts[frontier], out.newReached[frontier], config))
                break;
            uint32_t const next = frontier + 1;
            if (!out.newCounts[next] || !previously[next])
                break;
            frontier = next;
        }
        out.newFrontier = frontier;
        return out;
    }
};

// Online ceiling for released TESTBOTs. `admitted` is online plus pending
// logins. The ceiling grows by at most perMinute per minute, stays at most
// perMinute ahead of admitted, and never above cap. A cap below the current
// ceiling is applied at once, so a lowered bot_count stops further admission.
// Bots already online are not logged out here. Growth that could not be used
// is dropped, so a stall does not turn into a burst afterwards. Once the
// ceiling is reached a bot that logs out frees its slot for a replacement
// without waiting for the ramp.
struct TestbotWaveRamp
{
    uint32_t ceiling = 0;
    uint64_t carry = 0;

    void Advance(uint32_t elapsedMs, uint32_t admitted, uint32_t cap, uint32_t perMinute)
    {
        if (ceiling < admitted)
            ceiling = admitted;
        if (ceiling > cap)
            ceiling = cap;
        if (!perMinute)
            return;

        uint64_t const limit = std::min<uint64_t>(cap, uint64_t(admitted) + perMinute);
        if (ceiling >= limit)
        {
            carry = 0;
            return;
        }

        carry += uint64_t(elapsedMs) * perMinute;
        uint64_t const steps = carry / 60000u;
        carry %= 60000u;
        uint64_t const next = std::min<uint64_t>(uint64_t(ceiling) + steps, limit);
        ceiling = uint32_t(next);
        if (ceiling >= limit)
            carry = 0;
    }

    bool MayAdmit(uint32_t admitted) const
    {
        return admitted < ceiling;
    }
};
}

#endif

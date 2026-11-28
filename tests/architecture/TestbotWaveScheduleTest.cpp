#include "../../modules/mod-playerbots/src/playerbot/TestbotWaveSchedule.h"

#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

using ai::TestbotWaveAssignment;
using ai::TestbotWaveConfig;
using ai::TestbotWaveRamp;
using ai::TestbotWaveSchedule;

static void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static TestbotWaveConfig Default()
{
    TestbotWaveConfig config;
    config.enabled = true;
    return config;
}

static std::vector<uint32_t> Range(uint32_t first, uint32_t count)
{
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < count; ++i)
        out.push_back(first + i);
    return out;
}

static void TestDefaultsMatchTheRequest()
{
    TestbotWaveConfig const config;
    Require(!config.enabled, "the scheduler is off unless configured");
    Require(config.waveCount == 10 && config.waveSize == 1000, "ten waves of 1000");
    Require(config.releaseLevel == 8 && config.releasePercent == 90, "90 percent of one wave at level 8 opens the next");
    Require(config.loginsPerMinute == 400, "400 new logins per minute");
    Require(config.Valid(), "defaults are valid");
    Require(config.waveCount * config.waveSize == 10000, "the schedule covers 10000 bots");

    TestbotWaveConfig bad = config;
    bad.releasePercent = 0;
    Require(!bad.Valid(), "zero percent would release on an empty count");
    bad = config;
    bad.releasePercent = 101;
    Require(!bad.Valid(), "a percent above 100 is invalid");
    bad = config;
    bad.waveCount = 0;
    Require(!bad.Valid(), "zero waves is invalid");
    bad = config;
    bad.loginsPerMinute = 0;
    Require(!bad.Valid(), "a zero login rate would never admit anyone");
}

static void TestFreshAssignmentFillsWavesInGuidOrder()
{
    TestbotWaveConfig const config = Default();
    std::vector<uint32_t> guids = Range(1000, 10000);
    // Unsorted input with a duplicate: the result must not depend on order.
    std::swap(guids[0], guids[9999]);
    guids.push_back(1500);

    TestbotWaveAssignment const result = TestbotWaveSchedule::Assign(guids, {}, config);
    Require(result.added.size() == 10000, "every character gets a wave once");
    Require(result.unassigned == 0, "10000 characters fit in 10 x 1000");
    for (uint32_t wave = 1; wave <= 10; ++wave)
        Require(result.membersPerWave[wave] == 1000, "each wave holds exactly 1000");
    Require(result.waveOf.at(1000) == 1 && result.waveOf.at(1999) == 1, "lowest guids are wave 1");
    Require(result.waveOf.at(2000) == 2, "guid 1001 in order starts wave 2");
    Require(result.waveOf.at(10999) == 10, "highest guid is wave 10");
}

static void TestStoredAssignmentSurvivesRestartAndChanges()
{
    TestbotWaveConfig const config = Default();
    TestbotWaveAssignment const first = TestbotWaveSchedule::Assign(Range(1, 10000), {}, config);
    std::unordered_map<uint32_t, uint32_t> stored(first.waveOf.begin(), first.waveOf.end());

    // Restart with the same characters: nothing new, nothing moves.
    TestbotWaveAssignment const again = TestbotWaveSchedule::Assign(Range(1, 10000), stored, config);
    Require(again.added.empty(), "a restart writes no new rows");
    Require(again.waveOf == first.waveOf, "a restart keeps every wave");

    // A deleted wave-1 character leaves a gap; a new character fills it and
    // nobody else moves.
    std::vector<uint32_t> guids = Range(2, 9999);
    guids.push_back(20000);
    stored.erase(1);
    TestbotWaveAssignment const changed = TestbotWaveSchedule::Assign(guids, stored, config);
    Require(changed.added.size() == 1 && changed.added[0].first == 20000, "only the new character is written");
    Require(changed.waveOf.at(20000) == 1, "the new character fills the wave-1 gap");
    Require(changed.waveOf.at(1000) == 1 && changed.waveOf.at(1001) == 2, "existing members keep their wave");
}

static void TestOverflowAndOutOfRangeStoredWaves()
{
    TestbotWaveConfig config = Default();
    TestbotWaveAssignment const over = TestbotWaveSchedule::Assign(Range(1, 10005), {}, config);
    Require(over.unassigned == 5, "characters beyond 10 x 1000 stay unassigned");
    Require(over.waveOf.count(10005) == 0, "an unassigned character has no wave");

    // A lowered wave count keeps stored rows; they are simply never released.
    config.waveCount = 3;
    std::unordered_map<uint32_t, uint32_t> stored = { { 1, 5 }, { 2, 1 } };
    TestbotWaveAssignment const lowered = TestbotWaveSchedule::Assign({ 1, 2, 3 }, stored, config);
    Require(lowered.waveOf.at(1) == 5, "a stored wave above the count is kept, not rewritten");
    Require(lowered.added.size() == 1 && lowered.waveOf.at(3) == 1, "only the unstored character is assigned");
    Require(!TestbotWaveSchedule::IsReleased(5, 3), "a wave above the count is never released");
    Require(!TestbotWaveSchedule::IsReleased(0, 5), "wave 0 is never released");
}

static void TestReleaseRule()
{
    TestbotWaveConfig const config = Default();
    Require(TestbotWaveSchedule::RestoredReleased(0, config) == 1, "activation opens wave 1 only");
    Require(TestbotWaveSchedule::Released(0, 1000, 1000, config) == 1, "activation ignores levels already saved");
    Require(TestbotWaveSchedule::Released(1, 1000, 899, config) == 1, "899 of wave 1 is below 90 percent");
    Require(TestbotWaveSchedule::Released(1, 1000, 900, config) == 2, "900 of wave 1 opens exactly wave 2");

    // Wave 2's own members decide wave 3. Wave 1 being complete is not an input.
    Require(TestbotWaveSchedule::Released(2, 1000, 0, config) == 2, "wave 2 at zero stays the frontier");
    Require(TestbotWaveSchedule::Released(2, 1000, 899, config) == 2, "899 of wave 2 does not open wave 3");
    Require(TestbotWaveSchedule::Released(2, 1000, 900, config) == 3, "one check opens the next wave only");
    Require(TestbotWaveSchedule::Released(9, 1000, 900, config) == 10, "the ninth step opens the last thousand");
    Require(TestbotWaveSchedule::Released(10, 1000, 1000, config) == 10, "10000 bots is the end of the schedule");
    Require(TestbotWaveSchedule::Released(1, 0, 0, config) == 1, "an empty frontier never qualifies");
    Require(TestbotWaveSchedule::Released(1, 10, 8, config) == 1, "8 of 10 is under 90 percent");
    Require(TestbotWaveSchedule::Released(1, 10, 9, config) == 2, "9 of 10 is 90 percent");

    Require(TestbotWaveSchedule::RestoredReleased(4, config) == 4, "a restart keeps the stored frontier");
    Require(TestbotWaveSchedule::RestoredReleased(40, config) == 10, "a stored frontier is clamped to the wave count");
    uint32_t restored = TestbotWaveSchedule::RestoredReleased(1, config);
    restored = TestbotWaveSchedule::Released(restored, 1000, 1000, config);
    Require(restored == 2, "restored progress opens one wave, not the rest");
}

static void TestFrontierIsOneWaveAndCountsOffline()
{
    TestbotWaveConfig const config = Default();
    std::vector<TestbotWaveSchedule::LevelSample> levels;
    for (uint32_t i = 0; i < 1000; ++i)
        levels.push_back({ 1, 8, false });
    for (uint32_t i = 0; i < 1000; ++i)
        levels.push_back({ 2, 1, true });
    levels.push_back({ 1, 7, false });
    levels.push_back({ 2, 8, false });

    Require(TestbotWaveSchedule::CountReached(levels, 1, config.releaseLevel) == 1000,
        "offline wave-1 bots at the stored level 8 count");
    Require(TestbotWaveSchedule::CountReached({ { 1, 7, false } }, 1, config.releaseLevel) == 0,
        "a stored level 7 does not count toward level 8");
    Require(TestbotWaveSchedule::CountReached(levels, 2, config.releaseLevel) == 1,
        "one offline wave-2 bot counts, the online level-1 bots do not");

    std::vector<uint32_t> members = { 0, 1000, 1000, 1000 };
    std::vector<uint32_t> reached = { 0, 1000, 0, 1000 };
    Require(TestbotWaveSchedule::ReleasedFrontier(1, members, reached, config) == 2,
        "wave 1 at 90 percent opens wave 2");
    Require(TestbotWaveSchedule::ReleasedFrontier(2, members, reached, config) == 2,
        "wave 1 and wave 3 together do not open wave 3 while wave 2 is short");
    reached[2] = 900;
    Require(TestbotWaveSchedule::ReleasedFrontier(2, members, reached, config) == 3,
        "wave 2's own 90 percent opens wave 3");

    // Wave 1 already complete must not open wave 3 while wave 2 is one short.
    std::vector<uint32_t> early = { 0, 1000, 1000, 1000 };
    std::vector<uint32_t> earlyReached = { 0, 1000, 899, 1000 };
    Require(TestbotWaveSchedule::ReleasedFrontier(2, early, earlyReached, config) == 2,
        "wave 3 stays closed until the immediately previous wave is at 90 percent level 8");
    Require(TestbotWaveSchedule::Released(1, 1000, 1000, config) == 2,
        "a finished wave 1 opens wave 2 and does not skip to wave 3");
}

static void TestLoginBatchCannotSkipWaves()
{
    std::vector<uint32_t> const later(500, 2);
    Require(TestbotWaveSchedule::AdmitBatch(later, 1, 0, 1000) == 0,
        "a batch of wave 2 starts nobody while wave 1 is the frontier");

    std::vector<uint32_t> mixed = { 2, 2, 1, 3, 1, 2, 1 };
    Require(TestbotWaveSchedule::AdmitBatch(mixed, 1, 0, 2) == 2,
        "closed waves are skipped and the ramp ceiling still holds");

    std::vector<uint32_t> const wave1(1000, 1);
    Require(TestbotWaveSchedule::AdmitBatch(wave1, 1, 0, 20) == 20,
        "a batch cannot run ahead of the ramp into the rest of the wave");
    Require(TestbotWaveSchedule::AdmitBatch(wave1, 1, 20, 20) == 0,
        "a full ramp starts no further wave-1 login");
    Require(!TestbotWaveSchedule::MayStartLogin(2, 1, 0, 1000), "wave 2 is not a legal login");
    Require(TestbotWaveSchedule::MayStartLogin(1, 1, 19, 20), "wave 1 still has ramp room");
}

static std::vector<TestbotWaveSchedule::StoredMember> Cohort(uint32_t waves, uint32_t size, uint32_t level)
{
    std::vector<TestbotWaveSchedule::StoredMember> out;
    uint32_t guid = 1;
    for (uint32_t wave = 1; wave <= waves; ++wave)
    {
        for (uint32_t i = 0; i < size; ++i)
        {
            TestbotWaveSchedule::StoredMember member;
            member.guid = guid++;
            member.wave = wave;
            member.level = level;
            out.push_back(member);
        }
    }
    return out;
}

static void TestMigrationRepacksCohortsAndStopsTheFrontier()
{
    TestbotWaveConfig config = Default();
    std::vector<TestbotWaveSchedule::StoredMember> oldWaves = Cohort(5, 2000, 1);
    // Input order must not matter. The pack sorts by stored wave, then guid.
    std::swap(oldWaves.front(), oldWaves.back());

    TestbotWaveSchedule::Migration const packed = TestbotWaveSchedule::Plan(oldWaves, 5, config);
    Require(packed.needed, "5 x 2000 does not match 10 x 1000");
    Require(packed.oldCounts.size() == 6 && packed.oldCounts[1] == 2000 && packed.oldCounts[5] == 2000,
        "the old layout is five full waves");
    Require(packed.newFrontier == 1, "level 1 cohorts do not keep frontier 5");
    Require(packed.overflow == 0 && packed.changed.size() == 9000, "the first 1000 guids of wave 1 stay put");
    Require(packed.waveOf.at(1) == 1 && packed.waveOf.at(1000) == 1, "the lowest guids of old wave 1 stay wave 1");
    Require(packed.waveOf.at(1001) == 2 && packed.waveOf.at(2000) == 2, "the rest of old wave 1 becomes wave 2");
    Require(packed.waveOf.at(2001) == 3 && packed.waveOf.at(10000) == 10, "later cohorts follow in order");
    for (uint32_t wave = 1; wave <= 10; ++wave)
        Require(packed.newCounts[wave] == 1000, "each new wave holds 1000");

    std::vector<TestbotWaveSchedule::StoredMember> again;
    again.reserve(oldWaves.size());
    for (TestbotWaveSchedule::StoredMember const& member : oldWaves)
    {
        TestbotWaveSchedule::StoredMember stored = member;
        stored.wave = packed.waveOf.at(member.guid);
        again.push_back(stored);
    }
    TestbotWaveSchedule::Migration const second = TestbotWaveSchedule::Plan(again, packed.newFrontier, config);
    Require(!second.needed, "the same layout is not migrated twice");
    Require(TestbotWaveSchedule::ReleasedFrontier(packed.newFrontier, packed.newCounts, packed.newReached, config) == packed.newFrontier,
        "the migrated frontier does not open another wave on the next check");

    std::vector<TestbotWaveSchedule::StoredMember> mostlyReady = Cohort(5, 2000, 1);
    for (TestbotWaveSchedule::StoredMember& member : mostlyReady)
    {
        if (member.guid <= 900)
            member.level = 8;
    }
    TestbotWaveSchedule::Migration const opened = TestbotWaveSchedule::Plan(mostlyReady, 5, config);
    Require(opened.needed && opened.newFrontier == 2, "900 of the new wave 1 opens wave 2 only");
    Require(opened.newReached[1] == 900 && opened.newReached[2] == 0, "offline level 8s in that wave count, the next wave does not");
    Require(TestbotWaveSchedule::ReleasedFrontier(opened.newFrontier, opened.newCounts, opened.newReached, config) == 2,
        "wave 2 is not ready, so the next check stays there");

    std::vector<TestbotWaveSchedule::StoredMember> almost = Cohort(5, 2000, 1);
    for (TestbotWaveSchedule::StoredMember& member : almost)
    {
        if (member.guid <= 899)
            member.level = 8;
    }
    Require(TestbotWaveSchedule::Plan(almost, 5, config).newFrontier == 1, "899 of 1000 does not open wave 2");

    std::vector<TestbotWaveSchedule::StoredMember> leveled = Cohort(5, 2000, 8);
    TestbotWaveSchedule::Migration const allReady = TestbotWaveSchedule::Plan(leveled, 5, config);
    Require(allReady.newFrontier == 10, "every new wave at level 8 has a stable frontier of 10");
    Require(TestbotWaveSchedule::ReleasedFrontier(allReady.newFrontier, allReady.newCounts, allReady.newReached, config) == 10,
        "a full schedule does not grow after migration");

    // Old frontier 1 released only the first 2000. Those become new waves 1 and 2.
    // Wave 3 is the old second cohort and stays closed even though wave 2 is ready.
    TestbotWaveSchedule::Migration const capped = TestbotWaveSchedule::Plan(leveled, 1, config);
    Require(capped.newFrontier == 2, "a new wave outside the old frontier is not released");

    TestbotWaveConfig tiny;
    tiny.enabled = true;
    tiny.waveCount = 4;
    tiny.waveSize = 1;
    tiny.releaseLevel = 5;
    tiny.releasePercent = 90;
    tiny.loginsPerMinute = 20;
    std::vector<TestbotWaveSchedule::StoredMember> scrambled = {
        { 20, 2, 1 },
        { 9, 1, 1 },
        { 5, 2, 1 },
        { 2, 1, 5 }
    };
    TestbotWaveSchedule::Migration const order = TestbotWaveSchedule::Plan(scrambled, 2, tiny);
    Require(order.waveOf.at(2) == 1 && order.waveOf.at(9) == 2, "old wave 1 keeps its guid order");
    Require(order.waveOf.at(5) == 3 && order.waveOf.at(20) == 4, "old wave 2 follows old wave 1");
    Require(order.waveOf.count(2) + order.waveOf.count(9) + order.waveOf.count(5) + order.waveOf.count(20) == 4,
        "every guid is still assigned");

    TestbotWaveConfig narrow = Default();
    narrow.waveCount = 2;
    narrow.waveSize = 2;
    std::vector<TestbotWaveSchedule::StoredMember> five = Cohort(1, 5, 1);
    five.push_back(TestbotWaveSchedule::StoredMember{ 1, 4, 1 });
    TestbotWaveSchedule::Migration const overflow = TestbotWaveSchedule::Plan(five, 1, narrow);
    Require(overflow.needed && overflow.overflow == 1 && overflow.waveOf.at(1) == 1 && overflow.waveOf.at(5) == 3,
        "MIN(wave) keeps guid 1, and the fifth bot sits above the schedule");
    std::vector<TestbotWaveSchedule::StoredMember> replay;
    for (uint32_t guid = 1; guid <= 5; ++guid)
    {
        TestbotWaveSchedule::StoredMember member;
        member.guid = guid;
        member.wave = overflow.waveOf.at(guid);
        member.level = 1;
        replay.push_back(member);
    }
    Require(!TestbotWaveSchedule::Plan(replay, overflow.newFrontier, narrow).needed,
        "overflow above the wave count is not repacked again");
}

static void TestRampLimitsNewLogins()
{
    TestbotWaveRamp ramp;
    uint32_t admitted = 0;
    // Ten minutes in 500 ms passes, every slot used at once.
    for (uint32_t pass = 0; pass < 1200; ++pass)
    {
        ramp.Advance(500, admitted, 2000, 20);
        while (ramp.MayAdmit(admitted))
            ++admitted;
    }
    Require(admitted == 200, "20 per minute for 10 minutes");

    ramp.Advance(60u * 60u * 1000u, admitted, 2000, 20);
    Require(ramp.ceiling <= admitted + 20, "a long gap does not become a burst");

    for (uint32_t pass = 0; pass < 100000; ++pass)
    {
        ramp.Advance(500, admitted, 2000, 20);
        while (ramp.MayAdmit(admitted))
            ++admitted;
    }
    Require(admitted == 2000 && ramp.ceiling == 2000, "the ramp stops at the released cap");

    // A bot logs out at the cap: the replacement does not wait for the ramp.
    --admitted;
    ramp.Advance(500, admitted, 2000, 20);
    Require(ramp.MayAdmit(admitted), "a freed slot is refilled at once");
}

static void TestRampStallAndRestart()
{
    TestbotWaveRamp ramp;
    // Logins stall (database backpressure): the ceiling stays 20 ahead.
    for (uint32_t pass = 0; pass < 1200; ++pass)
        ramp.Advance(500, 0, 2000, 20);
    Require(ramp.ceiling == 20, "a stall never runs more than one minute ahead");

    // Bots already online stay in; the ramp never pushes them out.
    TestbotWaveRamp fresh;
    fresh.Advance(0, 1500, 2000, 20);
    Require(fresh.ceiling == 1500 && !fresh.MayAdmit(1500), "online bots raise the ceiling, no new slot yet");

    // A released wave raises the cap; growth continues at the same rate.
    TestbotWaveRamp opened;
    opened.Advance(0, 2000, 2000, 20);
    opened.Advance(60000, 2000, 4000, 20);
    Require(opened.ceiling == 2020, "a new wave also ramps at 20 per minute");
}

int main()
{
    try
    {
        TestDefaultsMatchTheRequest();
        TestFreshAssignmentFillsWavesInGuidOrder();
        TestStoredAssignmentSurvivesRestartAndChanges();
        TestOverflowAndOutOfRangeStoredWaves();
        TestReleaseRule();
        TestFrontierIsOneWaveAndCountsOffline();
        TestLoginBatchCannotSkipWaves();
        TestMigrationRepacksCohortsAndStopsTheFrontier();
        TestRampLimitsNewLogins();
        TestRampStallAndRestart();
    }
    catch (std::exception const& error)
    {
        std::cerr << "TestbotWaveScheduleTest failed: " << error.what() << std::endl;
        return 1;
    }
    std::cout << "TestbotWaveScheduleTest passed" << std::endl;
    return 0;
}

#include "../../modules/mod-playerbots/src/playerbot/BotPopulationPolicy.h"

#include <iostream>
#include <stdexcept>
#include <string>

using ai::BotPopulationPolicy;
using ai::BotPopulation;
using ai::NameReservationState;
using ai::PopulationMode;

static void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static BotPopulationPolicy Legacy()
{
    BotPopulationPolicy policy;
    policy.legacyPrefix = "RNDBOT";
    policy.protectedGuids = BotPopulationPolicy::ParseGuids("970,2190");
    return policy;
}

static BotPopulationPolicy TestPopulation()
{
    BotPopulationPolicy policy = Legacy();
    policy.loginPrefixes = BotPopulationPolicy::ParsePrefixes("TESTBOT");
    policy.createPrefix = "TESTBOT";
    policy.preservedPrefixes = BotPopulationPolicy::ParsePrefixes("RNDBOT");
    policy.organicProgression = true;
    policy.pinnedGuids = BotPopulationPolicy::ParseGuids("970,2190");
    return policy;
}

static void TestLegacyPoolStaysPut()
{
    const BotPopulationPolicy policy = Legacy();
    Require(!policy.IsolationEnabled(), "empty extra prefixes keep the legacy pool");
    Require(!policy.OrganicApplies(), "organic flag alone is not configured here");
    Require(policy.ExplicitPurgeAllowed(), "legacy purge command stays available");
    Require(policy.IsLoginAccount("RNDBOT0"), "legacy login accepts RNDBOT0");
    Require(policy.IsLoginAccount("rndbot12"), "legacy login is case-insensitive");
    Require(policy.IsCreateAccount("RNDBOT499"), "legacy creation stays on RNDBOT");
    Require(!policy.IsLoginAccount("TESTBOT0"), "TESTBOT is not in the legacy pool");
    Require(!policy.IsPreservedAccount("RNDBOT1"), "legacy RNDBOT is not preserved until configured");
    Require(policy.MayRandomizeOrRelevel("RNDBOT1", 50), "legacy bots can still be randomized");
    Require(policy.MayGrantArtificialProgress("RNDBOT1", 50), "legacy bots keep taxi and teleport");
    Require(policy.MayRandomizeOrRelevel("RNDBOT1", 970), "ProtectedBotGuids does not freeze gameplay");
    Require(policy.MayGrantArtificialProgress("RNDBOT1", 970), "ProtectedBotGuids does not strip taxi or quests");
    Require(!policy.MayDeleteOrReset("RNDBOT1", 2190), "default protected guid is not deleted");
    Require(policy.MayDeleteOrReset("RNDBOT1", 50), "an ordinary legacy character stays a legal delete target");
    Require(!policy.MayDeleteOrReset("Hans", 50), "a player account is not a bot delete target");
    Require(policy.AccountCountAfterRaise(100, 4000, 9, true) == 445, "legacy auto-create still raises the account count");
    Require(policy.AccountCountAfterRaise(500, 4000, 9, true) == 500, "legacy count is kept when it already fits");
}

static void TestOrganicFlagCannotFreezeLegacy()
{
    BotPopulationPolicy policy = Legacy();
    policy.organicProgression = true;
    Require(!policy.IsolationEnabled(), "organic without a create prefix is not isolation");
    Require(!policy.OrganicApplies(), "organic waits for an explicit create prefix");
    Require(policy.MayGrantArtificialProgress("RNDBOT4", 80), "RNDBOT progress stays available");
    Require(policy.MayRandomizeOrRelevel("RNDBOT4", 80), "RNDBOT level stays under the old rules");
}

static void TestPrefixBoundary()
{
    Require(BotPopulationPolicy::MatchesAccountPrefix("RNDBOT0", "RNDBOT"), "digit suffix matches");
    Require(BotPopulationPolicy::MatchesAccountPrefix("RNDBOT", "rndbot"), "exact prefix matches");
    Require(!BotPopulationPolicy::MatchesAccountPrefix("RNDBOTX", "RNDBOT"), "a letter suffix is a different account");
    Require(!BotPopulationPolicy::MatchesAccountPrefix("TESTBOT0", "RNDBOT"), "TESTBOT is not RNDBOT");
    Require(!BotPopulationPolicy::MatchesAccountPrefix("XRNDBOT0", "RNDBOT"), "the prefix must be the start");
    Require(!BotPopulationPolicy::MatchesAccountPrefix("RNDBOT0", ""), "an empty prefix matches nothing");
    Require(!BotPopulationPolicy::IsSafePrefix("RND BOT"), "spaces are rejected");
    Require(!BotPopulationPolicy::IsSafePrefix("RND%"), "LIKE wildcards are rejected");
    const std::vector<std::string> parsed = BotPopulationPolicy::ParsePrefixes("TESTBOT, RND BOT,RNDBOT");
    Require(parsed.size() == 2 && parsed[0] == "TESTBOT" && parsed[1] == "RNDBOT", "unsafe prefix tokens are dropped");
    const auto guids = BotPopulationPolicy::ParseGuids("970, 2190,abc");
    Require(guids.count(970) == 1 && guids.count(2190) == 1 && guids.size() == 2, "guid list keeps only numbers");
}

static void TestPinnedDoesNotJoinThePool()
{
    const BotPopulationPolicy policy = TestPopulation();
    Require(policy.MayAutoLogin("Hans", 970, true), "pinned Ravanne may log in");
    Require(policy.MayAutoLogin("Hans", 2190, true), "pinned Malurith may log in");
    Require(!policy.MayAddAccountToPool("Hans"), "their account stays out of the random pool");
    Require(!policy.MayAutoLogin("Hans", 971, false), "another character on that account stays offline");
    Require(!policy.IsLoginAccount("Hans"), "the account name is not a login prefix");
    Require(!policy.MayCreateAccount("Hans"), "no character is created on that account");
    Require(!policy.MayDeleteOrReset("Hans", 970), "protected guid is not deleted");
    Require(!policy.MayDeleteOrReset("Hans", 2190), "protected guid is not reset");
    Require(policy.MayRandomizeOrRelevel("Hans", 2190), "protection does not stop Ravanne or Malurith from playing");
}

static void TestPinAndProtectStayDistinct()
{
    BotPopulationPolicy policy = TestPopulation();
    policy.pinnedGuids = BotPopulationPolicy::ParseGuids("12345");
    policy.protectedGuids = BotPopulationPolicy::ParseGuids("555");
    Require(policy.IsPinnedGuid(12345), "12345 is pinned");
    Require(!policy.IsProtectedGuid(12345), "pin does not protect");
    Require(policy.IsProtectedGuid(555), "555 is protected");
    Require(!policy.IsPinnedGuid(555), "protection does not pin");
    Require(!policy.MayAutoLogin("Hans", 555, false), "protection does not log a character in");
    Require(policy.MayAutoLogin("TESTBOT3", 555, false), "protection does not remove a login-prefix character");
    Require(policy.MayDeleteOrReset("TESTBOT3", 12345), "a pinned create-prefix character is still a legal delete target");
    Require(!policy.MayDeleteOrReset("TESTBOT3", 555), "a protected create-prefix character is not");
    Require(!policy.ExplicitPurgeAllowed(), "isolation still refuses the purge command");
}

static void TestCreateAndPreserve()
{
    const BotPopulationPolicy policy = TestPopulation();
    Require(policy.IsolationEnabled(), "the test profile enables isolation");
    Require(!policy.IsLoginAccount("RNDBOT42"), "RNDBOT stays offline during the test");
    Require(!policy.MayAutoLogin("RNDBOT42", 8000, false), "a stored add-event cannot admit RNDBOT");
    Require(policy.IsLoginAccount("TESTBOT7"), "TESTBOT is the login population");
    Require(policy.MayAutoLogin("TESTBOT7", 9000, false), "TESTBOT characters may log in");
    Require(policy.IsCreateAccount("TESTBOT0"), "new characters are created on TESTBOT");
    Require(policy.MayCreateAccount("TESTBOT111"), "the last test account is a create target");
    Require(!policy.IsCreateAccount("RNDBOT0"), "creation does not touch RNDBOT");
    Require(!policy.MayCreateAccount("RNDBOT0"), "preserved accounts are not creation targets");
    Require(!policy.MayDeleteOrReset("RNDBOT15", 100), "RNDBOT is not deleted or reset");
    Require(!policy.MayRandomizeOrRelevel("RNDBOT15", 100), "RNDBOT is not randomized or releveled");
    Require(!policy.MayGrantArtificialProgress("RNDBOT15", 100), "RNDBOT gains no artificial progress");
    Require(policy.MayDeleteOrReset("TESTBOT4", 100), "TESTBOT remains the only legal delete target");
    Require(!policy.MayRandomizeOrRelevel("TESTBOT4", 100), "organic TESTBOT is not releveled");
    Require(!policy.MayGrantArtificialProgress("TESTBOT4", 100), "organic TESTBOT gets no taxi, teleport or quest injection");
    Require(policy.AccountCountAfterRaise(112, 1008, 9, true) == 112, "isolation does not raise 112 accounts");
    Require(policy.AccountCountAfterRaise(112, 4000, 9, true) == 112, "a higher max does not create extra test accounts");
    Require(112u * 9u == 1008u, "112 classic accounts hold 1008 characters");
}

static void TestReunionDoesNotMoveAccounts()
{
    BotPopulationPolicy policy = TestPopulation();
    policy.loginPrefixes = BotPopulationPolicy::ParsePrefixes("TESTBOT,RNDBOT");
    Require(policy.IsLoginAccount("TESTBOT3"), "TESTBOT still logs in");
    Require(policy.IsLoginAccount("RNDBOT42"), "RNDBOT can log in again from the same account name");
    Require(!policy.IsCreateAccount("RNDBOT42"), "RNDBOT accounts are not moved or recreated");
    Require(policy.IsCreateAccount("TESTBOT11"), "new characters still go to TESTBOT");
    Require(!policy.MayDeleteOrReset("RNDBOT42", 100), "reunion does not make RNDBOT deletable");
    Require(!policy.MayRandomizeOrRelevel("RNDBOT42", 100), "reunion does not randomize RNDBOT");
    Require(!policy.MayGrantArtificialProgress("TESTBOT3", 100), "TESTBOT stays organic");
    Require(!policy.ExplicitPurgeAllowed(), "purge stays refused while isolation is configured");
    Require(policy.MayAddAccountToPool("RNDBOT42"), "the same RNDBOT username joins the pool");
    Require(!policy.MayAddAccountToPool("Hans"), "the pinned account is still not a pool account");
}

static BotPopulationPolicy Mode(PopulationMode mode, uint32_t percent = 25)
{
    BotPopulationPolicy policy = Legacy();
    policy.pinnedGuids = BotPopulationPolicy::ParseGuids("970,2190");
    policy.rndbotPercent = percent;
    policy.rndbotAccountCount = 900;
    policy.testbotAccountCount = 1112;
    policy.testbotCharacterLimit = 10000;
    policy.organicProgression = true;
    policy.testbotNativeTaxi = true;
    Require(policy.ApplyMode(mode, "TESTBOT"), "mode applies with RNDBOT/TESTBOT");
    return policy;
}

static void TestModeParsing()
{
    PopulationMode mode = PopulationMode::Mix;
    Require(BotPopulationPolicy::ParseMode("", mode) && mode == PopulationMode::Legacy, "empty mode is legacy");
    Require(BotPopulationPolicy::ParseMode(" testbot ", mode) && mode == PopulationMode::Testbot, "mode is case-insensitive");
    Require(BotPopulationPolicy::ParseMode("RNDBOT", mode) && mode == PopulationMode::Rndbot, "RNDBOT parses");
    Require(BotPopulationPolicy::ParseMode("Mix", mode) && mode == PopulationMode::Mix, "MIX parses");
    Require(!BotPopulationPolicy::ParseMode("BOTH", mode), "unknown mode is rejected");

    BotPopulationPolicy same = Legacy();
    Require(!same.ApplyMode(PopulationMode::Testbot, "rndbot"), "TESTBOT prefix may not equal RNDBOT");
    BotPopulationPolicy nested = Legacy();
    Require(!nested.ApplyMode(PopulationMode::Testbot, "RNDBOT1"), "a TESTBOT prefix inside RNDBOT digits is rejected");
    BotPopulationPolicy legacy = Legacy();
    Require(legacy.ApplyMode(PopulationMode::Legacy, "TESTBOT"), "legacy mode is accepted");
    Require(!legacy.IsolationEnabled() && legacy.createPrefix.empty(), "legacy mode leaves the old fields alone");
}

static void TestTestbotMode()
{
    const BotPopulationPolicy policy = Mode(PopulationMode::Testbot);
    Require(policy.IsolationEnabled(), "TESTBOT mode isolates");
    Require(policy.IsLoginAccount("TESTBOT0") && !policy.IsLoginAccount("RNDBOT0"), "only TESTBOT logs in");
    Require(policy.MayCreateAccount("TESTBOT1111") && !policy.MayCreateAccount("RNDBOT1"), "only TESTBOT is created");
    Require(!policy.MayDeleteOrReset("RNDBOT10", 50), "RNDBOT is never a delete target");
    Require(policy.MayRandomizeOrRelevel("RNDBOT10", 50), "RNDBOT keeps its current rules, it is not preserved");
    Require(!policy.MayRandomizeOrRelevel("TESTBOT10", 50), "organic TESTBOT is not releveled");
    Require(!policy.MayGrantArtificialProgress("TESTBOT10", 50), "organic TESTBOT gets no taxi, teleport or quests");
    Require(policy.CreatePopulationUsesNativeTaxi(), "TESTBOT uses native taxi");
    Require(policy.PopulationOfAccount("TESTBOT5") == BotPopulation::Testbot, "TESTBOT5 is testbot");
    Require(policy.PopulationOfAccount("rndbot5") == BotPopulation::Rndbot, "rndbot5 is rndbot");
    Require(policy.PopulationOfAccount("Hans") == BotPopulation::None, "a player account is no population");
    Require(policy.OnlineQuota(BotPopulation::Testbot, 6500) == 6500, "TESTBOT mode gives the whole target to TESTBOT");
    Require(policy.OnlineQuota(BotPopulation::Rndbot, 6500) == 0, "TESTBOT mode gives RNDBOT nothing");
    Require(!policy.QuotaAllowsLogin(BotPopulation::Rndbot, 0, 6500), "RNDBOT cannot log in");
    Require(!policy.QuotaAllowsLogin(BotPopulation::None, 0, 6500), "unknown accounts cannot log in");
    Require(!policy.ExplicitPurgeAllowed(), "purge stays refused");
    Require(policy.MayAutoLogin("Hans", 970, true) && !policy.MayAddAccountToPool("Hans"), "pinned Ravanne logs in alone");
    Require(!policy.MayDeleteOrReset("Hans", 970) && !policy.MayDeleteOrReset("TESTBOT1", 2190), "970 and 2190 stay protected");
}

static void TestRndbotMode()
{
    const BotPopulationPolicy policy = Mode(PopulationMode::Rndbot);
    Require(policy.IsLoginAccount("RNDBOT899") && !policy.IsLoginAccount("TESTBOT0"), "only RNDBOT logs in");
    Require(!policy.MayCreateTestbots(), "RNDBOT mode creates nothing");
    Require(!policy.MayCreateAccount("RNDBOT0"), "RNDBOT mode never creates RNDBOT characters");
    Require(policy.MayRandomizeOrRelevel("RNDBOT1", 77), "RNDBOT gameplay rules are unchanged");
    Require(policy.MayGrantArtificialProgress("RNDBOT1", 77), "RNDBOT keeps its configured cheats");
    Require(policy.OnlineQuota(BotPopulation::Rndbot, 6500) == 6500, "RNDBOT mode gives the whole target to RNDBOT");
    Require(policy.TestbotCreateBudget(0) == 0, "RNDBOT mode has no TESTBOT budget");
}

static void TestMixMode()
{
    const BotPopulationPolicy policy = Mode(PopulationMode::Mix, 25);
    Require(policy.IsLoginAccount("RNDBOT1") && policy.IsLoginAccount("TESTBOT1"), "both populations log in");
    Require(policy.OnlineQuota(BotPopulation::Rndbot, 6500) == 1625, "25% of 6500 is 1625 RNDBOT");
    Require(policy.OnlineQuota(BotPopulation::Testbot, 6500) == 4875, "the rest is TESTBOT");
    Require(policy.OnlineQuota(BotPopulation::Rndbot, 101) + policy.OnlineQuota(BotPopulation::Testbot, 101) == 101, "quotas add up");
    Require(policy.QuotaAllowsLogin(BotPopulation::Rndbot, 1624, 6500), "below quota may log in");
    Require(!policy.QuotaAllowsLogin(BotPopulation::Rndbot, 1625, 6500), "at quota may not log in");
    Require(policy.QuotaExcess(BotPopulation::Rndbot, 1700, 6500) == 75, "excess is reported");
    Require(policy.QuotaExcess(BotPopulation::Testbot, 10, 6500) == 0, "no excess below quota");
    const BotPopulationPolicy none = Mode(PopulationMode::Mix, 0);
    Require(none.OnlineQuota(BotPopulation::Rndbot, 6500) == 0, "0% keeps RNDBOT offline");
    const BotPopulationPolicy all = Mode(PopulationMode::Mix, 150);
    Require(all.OnlineQuota(BotPopulation::Testbot, 6500) == 0, "percent is clamped to 100");
    Require(!policy.MayDeleteOrReset("RNDBOT1", 50), "MIX does not make RNDBOT deletable");
}

static void TestTestbotBudget()
{
    BotPopulationPolicy policy = Mode(PopulationMode::Testbot);
    Require(policy.TestbotAccountsNeeded(9) == 1112, "10000 bots need all 1112 accounts");
    Require(policy.TestbotCreateBudget(0) == 10000, "empty start may create 10000");
    Require(policy.TestbotCreateBudget(9990) == 10, "resume creates only the rest");
    Require(policy.TestbotCreateBudget(10000) == 0, "the limit is never passed");
    Require(policy.TestbotCreateBudget(12000) == 0, "more existing characters is not negative");
    policy.testbotCharacterLimit = 100;
    Require(policy.TestbotAccountsNeeded(9) == 12, "100 bots need 12 accounts");
    Require(policy.TestbotCreateBudget(37) == 63, "100 test: 37 made, 63 left");
    policy.testbotCharacterLimit = 10000;
    policy.testbotCreateBatch = 1000;
    Require(policy.TestbotCreateBudget(100) == 1000, "a batch caps one start");
    Require(policy.TestbotCreateBudget(9500) == 500, "the batch never passes the limit");
}

static void TestExplicitTestbotPurge()
{
    const BotPopulationPolicy isolated = TestPopulation();
    Require(!isolated.ExplicitPurgeAllowed(), "older isolation still blocks the generic purge commands");
    Require(isolated.MayPurgeTestbotCharacter("TESTBOT4", 100), "numbered TESTBOT stays a target under isolation");
    Require(isolated.MayPurgeTestbotCharacter("testbot12", 101), "the account check is case-insensitive");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOT", 102), "the bare prefix is not a numbered account");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOTX", 103), "a letter suffix is not a target");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOT1X", 104), "digits must be the whole suffix");
    Require(!isolated.MayPurgeTestbotCharacter("MYTESTBOT1", 105), "the prefix must be the start");
    Require(!isolated.MayPurgeTestbotCharacter("RNDBOT4", 106), "preserved RNDBOT is not a target");
    Require(!isolated.MayPurgeTestbotCharacter("Hans", 107), "a player account is not a target");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOT1", 970), "Ravanne is not a target");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOT1", 2190), "Malurith is not a target");
    Require(!isolated.MayPurgeTestbotCharacter("Hans", 970), "Ravanne stays untouched on a player account");
    Require(!isolated.MayPurgeTestbotCharacter("RNDBOT0", 2190), "Malurith stays untouched on RNDBOT");
    Require(!isolated.MayPurgeTestbotCharacter("TESTBOT3", 0), "guid 0 is not a target");

    const BotPopulationPolicy mode = Mode(PopulationMode::Testbot);
    Require(!mode.ExplicitPurgeAllowed(), "TESTBOT mode still refuses purge-green, purge-overfull and purge-to-target");
    Require(mode.MayPurgeTestbotCharacter("TESTBOT0", 400), "TESTBOT mode allows the explicit character purge");
    Require(!mode.MayPurgeTestbotCharacter("RNDBOT10", 50), "RNDBOT stays out of the explicit purge");

    BotPopulationPolicy unprotected = Mode(PopulationMode::Testbot);
    unprotected.protectedGuids.clear();
    Require(!unprotected.MayPurgeTestbotCharacter("TESTBOT1", 970), "970 is refused without ProtectedBotGuids");
    Require(!unprotected.MayPurgeTestbotCharacter("TESTBOT1", 2190), "2190 is refused without ProtectedBotGuids");
    Require(unprotected.MayPurgeTestbotCharacter("TESTBOT1", 100), "an ordinary TESTBOT character stays eligible");

    BotPopulationPolicy guarded = Mode(PopulationMode::Testbot);
    guarded.protectedGuids.insert(555);
    Require(!guarded.MayPurgeTestbotCharacter("TESTBOT2", 555), "ProtectedBotGuids are skipped");
    Require(guarded.MayPurgeTestbotCharacter("TESTBOT2", 556), "another TESTBOT character stays eligible");

    BotPopulationPolicy collision = Legacy();
    collision.legacyPrefix = "TESTBOT";
    Require(!collision.MayPurgeTestbotCharacter("TESTBOT1", 100), "a TESTBOT legacy prefix blocks the purge");
}

static void TestNameReservation()
{
    Require(BotPopulationPolicy::NameKey("Ravanne") == BotPopulationPolicy::NameKey("rAVANNE"), "names compare case-insensitively");
    Require(BotPopulationPolicy::ReconcileReservation(NameReservationState::Reserved, true) == NameReservationState::Created, "a saved character confirms its name");
    Require(BotPopulationPolicy::ReconcileReservation(NameReservationState::Reserved, false) == NameReservationState::Abandoned, "an unsaved reservation is abandoned");
    Require(BotPopulationPolicy::ReconcileReservation(NameReservationState::Created, false) == NameReservationState::Abandoned, "a lost character never frees its name");
    Require(BotPopulationPolicy::ReconcileReservation(NameReservationState::Abandoned, false) == NameReservationState::Abandoned, "abandoned stays abandoned");
}

// Fix A: configured item and gold cheats are withdrawn from organic TESTBOT
// only. Taxi/quest keep their existing rule; repair and breath stay.
static void TestOrganicCheatBits()
{
    using P = BotPopulationPolicy;
    const uint32_t repair = 1u << 7, breath = 1u << 10;
    const uint32_t configured = P::CheatTaxi | P::CheatGold | P::CheatItem | P::CheatQuest | repair | breath;

    for (PopulationMode mode : { PopulationMode::Testbot, PopulationMode::Mix, PopulationMode::Rndbot })
    {
        const BotPopulationPolicy policy = Mode(mode);

        // Organic TESTBOT: no taxi, quest, item or gold.
        const bool testbotProgress = policy.MayGrantArtificialProgress("TESTBOT12", 500);
        const uint32_t testbot = P::AllowedCheatBits(configured, testbotProgress, policy.IsOrganicCreateAccount("TESTBOT12"));
        Require(!(testbot & P::CheatItem), "organic TESTBOT has no item cheat");
        Require(!(testbot & P::CheatGold), "organic TESTBOT has no gold cheat");
        Require(!(testbot & P::CheatTaxi) && !(testbot & P::CheatQuest), "organic TESTBOT still has no taxi or quest cheat");
        Require((testbot & repair) && (testbot & breath), "organic TESTBOT keeps repair and breath");

        // RNDBOT: every configured bit stays, in every mode.
        const bool rndbotProgress = policy.MayGrantArtificialProgress("RNDBOT12", 600);
        const uint32_t rndbot = P::AllowedCheatBits(configured, rndbotProgress, policy.IsOrganicCreateAccount("RNDBOT12"));
        Require(rndbot == configured, "RNDBOT keeps every configured cheat bit");

        // Protected/pinned 970 on RNDBOT is not organic either.
        Require(!policy.IsOrganicCreateAccount("RNDBOT0"), "a pinned RNDBOT character is not organic");
    }

    // Organic switched off: TESTBOT is an ordinary create population again.
    BotPopulationPolicy plain = Mode(PopulationMode::Testbot);
    plain.organicProgression = false;
    Require(!plain.IsOrganicCreateAccount("TESTBOT1"), "TestbotOrganicProgression=0 keeps the configured cheats");
    Require(P::AllowedCheatBits(configured, plain.MayGrantArtificialProgress("TESTBOT1", 1), false) == configured,
        "non-organic TESTBOT keeps item and gold");

    // Older isolation keys: a preserved RNDBOT loses taxi/quest exactly as
    // before, but keeps item and gold.
    const BotPopulationPolicy preserved = TestPopulation();
    const uint32_t kept = P::AllowedCheatBits(configured, preserved.MayGrantArtificialProgress("RNDBOT3", 50),
        preserved.IsOrganicCreateAccount("RNDBOT3"));
    Require((kept & P::CheatItem) && (kept & P::CheatGold), "a preserved RNDBOT keeps item and gold");
    Require(!(kept & P::CheatTaxi) && !(kept & P::CheatQuest), "a preserved RNDBOT has no taxi or quest, as before");

    // Legacy pool: nothing is withdrawn at all.
    const BotPopulationPolicy legacy = Legacy();
    Require(P::AllowedCheatBits(configured, legacy.MayGrantArtificialProgress("RNDBOT1", 1),
        legacy.IsOrganicCreateAccount("RNDBOT1")) == configured, "legacy pool keeps every cheat bit");

    // Pure function edges.
    Require(P::AllowedCheatBits(0, false, true) == 0, "no bits stay no bits");
    Require(P::AllowedCheatBits(repair, false, true) == repair, "repair alone is never withdrawn");
}

// Fix B: factory gear after creation is refused for organic TESTBOT only.
static void TestOrganicGear()
{
    for (PopulationMode mode : { PopulationMode::Testbot, PopulationMode::Mix, PopulationMode::Rndbot })
    {
        const BotPopulationPolicy policy = Mode(mode);
        Require(!policy.MayGenerateGear("TESTBOT7"), "organic TESTBOT gets no factory gear");
        Require(!policy.MayGenerateGear("testbot1111"), "the check is case-insensitive");
        Require(policy.MayGenerateGear("RNDBOT7"), "RNDBOT keeps factory gear");
        Require(policy.MayGenerateGear("Hans"), "a player account is not an organic create account");
    }

    BotPopulationPolicy plain = Mode(PopulationMode::Testbot);
    plain.organicProgression = false;
    Require(plain.MayGenerateGear("TESTBOT7"), "non-organic TESTBOT keeps the old gear behaviour");

    Require(TestPopulation().MayGenerateGear("RNDBOT3"), "a preserved RNDBOT is not newly blocked by fix B");
    Require(!TestPopulation().MayGenerateGear("TESTBOT3"), "organic TESTBOT under the older keys is blocked too");
    Require(Legacy().MayGenerateGear("RNDBOT1"), "legacy pool keeps factory gear");
}

int main()
{
    try
    {
        TestLegacyPoolStaysPut();
        TestOrganicFlagCannotFreezeLegacy();
        TestPrefixBoundary();
        TestPinnedDoesNotJoinThePool();
        TestPinAndProtectStayDistinct();
        TestCreateAndPreserve();
        TestReunionDoesNotMoveAccounts();
        TestModeParsing();
        TestTestbotMode();
        TestRndbotMode();
        TestMixMode();
        TestTestbotBudget();
        TestExplicitTestbotPurge();
        TestNameReservation();
        TestOrganicCheatBits();
        TestOrganicGear();
        std::cout << "Bot population policy passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Bot population policy failed: " << error.what() << '\n';
        return 1;
    }
}

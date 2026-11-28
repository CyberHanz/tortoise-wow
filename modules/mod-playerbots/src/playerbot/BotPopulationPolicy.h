#ifndef MANGOS_BOT_POPULATION_POLICY_H
#define MANGOS_BOT_POPULATION_POLICY_H

#include <cctype>
#include <cstdint>
#include <exception>
#include <string>
#include <unordered_set>
#include <vector>

// Pure decisions for separating bot populations. No database and no MaNGOS
// types: the architecture test includes this header directly.
//
// Pinned characters may be logged in. That does not put their account in the
// random pool and it does not protect them from deletion.
// Protected GUIDs are a maintenance belt only: delete and reset skip them.
// That does not log them in and it does not change taxi, teleport or leveling.
//
// AiPlayerbot.PopulationMode (RNDBOT, TESTBOT, MIX) is a front end for the
// same prefix fields. ApplyMode() only fills loginPrefixes/createPrefix, so
// every existing decision below keeps working unchanged. Legacy (empty mode)
// leaves the fields exactly as the older keys set them.
namespace ai
{
enum class PopulationMode : uint8_t
{
    Legacy = 0,
    Rndbot = 1,
    Testbot = 2,
    Mix = 3
};

enum class BotPopulation : uint8_t
{
    None = 0,
    Rndbot = 1,
    Testbot = 2
};

// Stored in ai_playerbot_testbot_names.state. A name never goes back to the
// free pool, whatever its state.
enum class NameReservationState : uint8_t
{
    Reserved = 0,
    Created = 1,
    Abandoned = 2
};

struct BotPopulationPolicy
{
    std::string legacyPrefix = "rndbot";
    std::vector<std::string> loginPrefixes;
    std::string createPrefix;
    std::vector<std::string> preservedPrefixes;
    std::unordered_set<uint32_t> protectedGuids;
    std::unordered_set<uint32_t> pinnedGuids;
    bool organicProgression = false;

    // PopulationMode front end. Zero/empty values mean "not configured".
    PopulationMode mode = PopulationMode::Legacy;
    uint32_t rndbotPercent = 100;
    uint32_t rndbotAccountCount = 0;
    uint32_t testbotAccountCount = 0;
    uint32_t testbotCharacterLimit = 0;
    // Most characters one start may create (0 = no cap). Lets the 100 to
    // 10000 scale-up run in steps; every start resumes where it stopped.
    uint32_t testbotCreateBatch = 0;
    bool testbotNativeTaxi = false;

    // Explicit login, create or preserved prefixes. Organic alone does not
    // switch the legacy pool off.
    bool IsolationEnabled() const
    {
        return !loginPrefixes.empty() || !createPrefix.empty() || !preservedPrefixes.empty();
    }

    // Organic rules apply only to an explicitly configured create prefix, so a
    // lone flag cannot freeze the existing legacy population.
    bool OrganicApplies() const
    {
        return organicProgression && !createPrefix.empty();
    }

    bool ExplicitPurgeAllowed() const
    {
        return !IsolationEnabled();
    }

    bool ModeConfigured() const
    {
        return mode != PopulationMode::Legacy;
    }

    // Case-insensitive. Empty or LEGACY keeps the older prefix keys in charge.
    static bool ParseMode(const std::string& text, PopulationMode& out)
    {
        std::string value;
        for (unsigned char c : text)
        {
            if (!std::isspace(c))
                value.push_back(static_cast<char>(std::toupper(c)));
        }
        if (value.empty() || value == "LEGACY")
            out = PopulationMode::Legacy;
        else if (value == "RNDBOT")
            out = PopulationMode::Rndbot;
        else if (value == "TESTBOT")
            out = PopulationMode::Testbot;
        else if (value == "MIX")
            out = PopulationMode::Mix;
        else
            return false;
        return true;
    }

    static const char* ModeName(PopulationMode value)
    {
        switch (value)
        {
            case PopulationMode::Rndbot: return "RNDBOT";
            case PopulationMode::Testbot: return "TESTBOT";
            case PopulationMode::Mix: return "MIX";
            default: return "LEGACY";
        }
    }

    static const char* PopulationName(BotPopulation value)
    {
        switch (value)
        {
            case BotPopulation::Rndbot: return "rndbot";
            case BotPopulation::Testbot: return "testbot";
            default: return "none";
        }
    }

    // Maps a mode onto the existing fields. legacyPrefix is the RNDBOT
    // prefix. The TESTBOT prefix is the only create prefix in every mode, so
    // no mode can add characters to RNDBOT. Nothing is preserved: a logged-in
    // RNDBOT keeps its current gameplay rules, and isolation already keeps
    // RNDBOT out of delete, reset and purge. Returns false when the prefixes
    // are unusable; the caller must then not start the bots.
    bool ApplyMode(PopulationMode value, const std::string& testbotPrefix)
    {
        mode = value;
        if (value == PopulationMode::Legacy)
            return true;
        if (!IsSafePrefix(legacyPrefix) || !IsSafePrefix(testbotPrefix) ||
            EqualPrefix(legacyPrefix, testbotPrefix) ||
            MatchesAccountPrefix(testbotPrefix, legacyPrefix) ||
            MatchesAccountPrefix(legacyPrefix, testbotPrefix))
            return false;

        createPrefix = testbotPrefix;
        preservedPrefixes.clear();
        loginPrefixes.clear();
        if (value == PopulationMode::Rndbot || value == PopulationMode::Mix)
            loginPrefixes.push_back(legacyPrefix);
        if (value == PopulationMode::Testbot || value == PopulationMode::Mix)
            loginPrefixes.push_back(testbotPrefix);
        if (rndbotPercent > 100)
            rndbotPercent = 100;
        return true;
    }

    BotPopulation PopulationOfAccount(const std::string& username) const
    {
        if (ModeConfigured() && MatchesAccountPrefix(username, createPrefix))
            return BotPopulation::Testbot;
        if (MatchesAccountPrefix(username, legacyPrefix))
            return BotPopulation::Rndbot;
        return BotPopulation::None;
    }

    bool PopulationMayLogin(BotPopulation value) const
    {
        switch (mode)
        {
            case PopulationMode::Rndbot: return value == BotPopulation::Rndbot;
            case PopulationMode::Testbot: return value == BotPopulation::Testbot;
            case PopulationMode::Mix: return value != BotPopulation::None;
            default: return value == BotPopulation::Rndbot;
        }
    }

    // Online share of `target`. MIX rounds the RNDBOT share to the nearest
    // bot and gives TESTBOT the rest; the two always add up to target.
    uint32_t OnlineQuota(BotPopulation value, uint32_t target) const
    {
        if (!ModeConfigured())
            return value == BotPopulation::None ? 0 : target;
        if (!PopulationMayLogin(value))
            return 0;
        if (mode != PopulationMode::Mix)
            return target;
        const uint32_t percent = rndbotPercent > 100 ? 100 : rndbotPercent;
        const uint32_t rndbot = static_cast<uint32_t>((uint64_t(target) * percent + 50) / 100);
        return value == BotPopulation::Rndbot ? rndbot : target - rndbot;
    }

    bool QuotaAllowsLogin(BotPopulation value, uint32_t onlineInPopulation, uint32_t target) const
    {
        if (!ModeConfigured())
            return true;
        return onlineInPopulation < OnlineQuota(value, target);
    }

    uint32_t QuotaExcess(BotPopulation value, uint32_t onlineInPopulation, uint32_t target) const
    {
        if (!ModeConfigured())
            return 0;
        const uint32_t quota = OnlineQuota(value, target);
        return onlineInPopulation > quota ? onlineInPopulation - quota : 0;
    }

    bool MayCreateTestbots() const
    {
        return mode == PopulationMode::Testbot || mode == PopulationMode::Mix;
    }

    // Accounts actually needed for the character limit. 100 bots need 12
    // classic accounts, not all 1112.
    uint32_t TestbotAccountsNeeded(uint32_t charsPerAccount) const
    {
        if (!MayCreateTestbots() || !charsPerAccount)
            return 0;
        const uint32_t need = testbotCharacterLimit / charsPerAccount +
            (testbotCharacterLimit % charsPerAccount ? 1u : 0u);
        return need < testbotAccountCount ? need : testbotAccountCount;
    }

    // How many characters may still be made. Existing characters always
    // count, so a restart never goes past the limit.
    uint32_t TestbotCreateBudget(uint32_t existingTestbots) const
    {
        if (!MayCreateTestbots() || existingTestbots >= testbotCharacterLimit)
            return 0;
        const uint32_t remaining = testbotCharacterLimit - existingTestbots;
        return testbotCreateBatch && testbotCreateBatch < remaining ? testbotCreateBatch : remaining;
    }

    // Organic progression already strips taxi; the native-taxi flag can ask
    // for the same on its own.
    bool CreatePopulationUsesNativeTaxi() const
    {
        return OrganicApplies() || (ModeConfigured() && testbotNativeTaxi);
    }

    // ASCII lower case. Character names compare case-insensitively.
    static std::string NameKey(const std::string& name)
    {
        std::string key = name;
        for (char& c : key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return key;
    }

    // After an interrupted run: a reserved or created row is "created" only
    // if the character really exists. Otherwise the name is abandoned, never
    // returned to the pool.
    static NameReservationState ReconcileReservation(NameReservationState stored, bool characterExists)
    {
        (void)stored;
        return characterExists ? NameReservationState::Created : NameReservationState::Abandoned;
    }

    std::string EffectiveCreatePrefix() const
    {
        return createPrefix.empty() ? legacyPrefix : createPrefix;
    }

    std::vector<std::string> EffectiveLoginPrefixes() const
    {
        if (!loginPrefixes.empty())
            return loginPrefixes;
        if (!legacyPrefix.empty())
            return {legacyPrefix};
        return {};
    }

    static bool EqualPrefix(const std::string& left, const std::string& right)
    {
        if (left.size() != right.size())
            return false;
        for (size_t i = 0; i < left.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(left[i])) !=
                std::tolower(static_cast<unsigned char>(right[i])))
                return false;
        }
        return true;
    }

    // Alphanumeric only, so a prefix cannot change the LIKE pattern.
    static bool IsSafePrefix(const std::string& prefix)
    {
        if (prefix.empty() || prefix.size() > 16)
            return false;
        for (unsigned char c : prefix)
        {
            if (!std::isalnum(c))
                return false;
        }
        return true;
    }

    // Prefix plus an optional all-digit suffix. "RNDBOT" matches "RNDBOT0"
    // and "rndbot12", not "RNDBOTX", "TESTBOT" or "XRNDBOT".
    static bool MatchesAccountPrefix(const std::string& username, const std::string& prefix)
    {
        if (!IsSafePrefix(prefix) || username.size() < prefix.size())
            return false;
        for (size_t i = 0; i < prefix.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(username[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i])))
                return false;
        }
        for (size_t i = prefix.size(); i < username.size(); ++i)
        {
            if (!std::isdigit(static_cast<unsigned char>(username[i])))
                return false;
        }
        return true;
    }

    // Prefix plus at least one digit. "TESTBOT0" matches; bare "TESTBOT" does not.
    static bool MatchesNumberedAccount(const std::string& username, const std::string& prefix)
    {
        return username.size() > prefix.size() && MatchesAccountPrefix(username, prefix);
    }

    // rndbot purge-testbots. ExplicitPurgeAllowed stays false, so the other
    // purge commands remain refused while isolation is on. This decision is
    // the only one that command may use.
    // Targets are accounts named exactly TESTBOT plus digits. RNDBOT, player
    // accounts, Ravanne (970), Malurith (2190) and ProtectedBotGuids are not
    // targets. A legacy prefix of TESTBOT refuses everyone, so the command
    // cannot be aimed at the RNDBOT population by renaming that prefix.
    bool MayPurgeTestbotCharacter(const std::string& username, uint32_t guid) const
    {
        if (!guid || guid == 970u || guid == 2190u || IsProtectedGuid(guid))
            return false;
        if (EqualPrefix(legacyPrefix, "TESTBOT"))
            return false;
        return MatchesNumberedAccount(username, "TESTBOT");
    }

    static std::vector<std::string> ParsePrefixes(const std::string& text)
    {
        std::vector<std::string> out;
        std::string token;
        auto flush = [&]()
        {
            const size_t begin = token.find_first_not_of(" \t");
            const size_t end = token.find_last_not_of(" \t");
            if (begin != std::string::npos)
            {
                const std::string piece = token.substr(begin, end - begin + 1);
                if (IsSafePrefix(piece))
                    out.push_back(piece);
            }
            token.clear();
        };
        for (char c : text)
        {
            if (c == ',')
                flush();
            else
                token.push_back(c);
        }
        flush();
        return out;
    }

    static std::unordered_set<uint32_t> ParseGuids(const std::string& text)
    {
        std::unordered_set<uint32_t> out;
        std::string token;
        auto flush = [&]()
        {
            const size_t begin = token.find_first_not_of(" \t");
            const size_t end = token.find_last_not_of(" \t");
            if (begin != std::string::npos)
            {
                const std::string piece = token.substr(begin, end - begin + 1);
                bool digits = !piece.empty();
                for (unsigned char c : piece)
                    digits = digits && std::isdigit(c) != 0;
                if (digits)
                {
                    try
                    {
                        const unsigned long value = std::stoul(piece);
                        if (value <= 0xFFFFFFFFul)
                            out.insert(static_cast<uint32_t>(value));
                    }
                    catch (const std::exception&)
                    {
                    }
                }
            }
            token.clear();
        };
        for (char c : text)
        {
            if (c == ',')
                flush();
            else
                token.push_back(c);
        }
        flush();
        return out;
    }

    bool IsLoginAccount(const std::string& username) const
    {
        for (const std::string& prefix : EffectiveLoginPrefixes())
        {
            if (MatchesAccountPrefix(username, prefix))
                return true;
        }
        return false;
    }

    bool IsCreateAccount(const std::string& username) const
    {
        return MatchesAccountPrefix(username, EffectiveCreatePrefix());
    }

    bool IsPreservedPrefix(const std::string& prefix) const
    {
        for (const std::string& preserved : preservedPrefixes)
        {
            if (EqualPrefix(preserved, prefix))
                return true;
        }
        return false;
    }

    bool IsPreservedAccount(const std::string& username) const
    {
        for (const std::string& prefix : preservedPrefixes)
        {
            if (MatchesAccountPrefix(username, prefix))
                return true;
        }
        return false;
    }

    bool IsManagedAccount(const std::string& username) const
    {
        return MatchesAccountPrefix(username, legacyPrefix) ||
            IsLoginAccount(username) || IsCreateAccount(username) || IsPreservedAccount(username);
    }

    bool IsProtectedGuid(uint32_t guid) const
    {
        return protectedGuids.find(guid) != protectedGuids.end();
    }

    bool IsPinnedGuid(uint32_t guid) const
    {
        return pinnedGuids.find(guid) != pinnedGuids.end();
    }

    // `pinned` is resolved by the caller. A pinned character may log in even
    // when the account is not a login account.
    bool MayAutoLogin(const std::string& username, uint32_t guid, bool pinned) const
    {
        (void)guid;
        if (pinned)
            return true;
        return IsLoginAccount(username);
    }

    // Pinning one character must not make the account a random-pool account.
    bool MayAddAccountToPool(const std::string& username) const
    {
        return IsLoginAccount(username);
    }

    bool MayCreateAccount(const std::string& username) const
    {
        return IsCreateAccount(username) && !IsPreservedAccount(username);
    }

    bool MayDeleteOrReset(const std::string& username, uint32_t guid) const
    {
        if (IsProtectedGuid(guid) || IsPreservedAccount(username))
            return false;
        return IsCreateAccount(username);
    }

    bool MayRandomizeOrRelevel(const std::string& username, uint32_t guid) const
    {
        return !ProgressionLocked(username, guid);
    }

    bool MayGrantArtificialProgress(const std::string& username, uint32_t guid) const
    {
        return !ProgressionLocked(username, guid);
    }

    // Cheat bits, same values as BotCheatMask in PlayerbotAIConfig.h
    // (PlayerbotAI.cpp static_asserts that they match).
    static constexpr uint32_t CheatTaxi = 1u << 0;
    static constexpr uint32_t CheatGold = 1u << 1;
    static constexpr uint32_t CheatItem = 1u << 5;
    static constexpr uint32_t CheatQuest = 1u << 12;

    // Withdrawn when artificial progress is not allowed (preserved accounts
    // and the organic create prefix). Unchanged since population isolation.
    static constexpr uint32_t ProgressCheatBits = CheatTaxi | CheatQuest;
    // Withdrawn only from the organic create population (TESTBOT): items and
    // gold must come from loot, quests, vendors, crafting and trade.
    // Preserved and other populations (RNDBOT) keep them.
    static constexpr uint32_t OrganicEconomyCheatBits = CheatItem | CheatGold;

    // Configured cheat bits a bot may use. Repair, breath and the others are
    // never touched here; chat-command cheats are applied by the caller.
    static uint32_t AllowedCheatBits(uint32_t bits, bool allowsArtificialProgress, bool organicCreateAccount)
    {
        if (!allowsArtificialProgress)
            bits &= ~ProgressCheatBits;
        if (organicCreateAccount)
            bits &= ~OrganicEconomyCheatBits;
        return bits;
    }

    bool IsOrganicCreateAccount(const std::string& username) const
    {
        return OrganicApplies() && IsCreateAccount(username);
    }

    // Factory gear (UpdateGearSpells / InitEquipment) after creation. Only
    // the organic create population is excluded; everything else, preserved
    // RNDBOT included, keeps its current behaviour.
    bool MayGenerateGear(const std::string& username) const
    {
        return !IsOrganicCreateAccount(username);
    }

    // Legacy mode still raises the account count to fit MaxRandomBots.
    // Isolation never raises it, so a preserved population cannot grow and a
    // test population cannot silently exceed the configured account budget.
    uint32_t AccountCountAfterRaise(uint32_t configured, uint32_t maxBots, uint32_t charsPerAccount, bool autoCreate) const
    {
        if (!autoCreate || charsPerAccount == 0 || IsolationEnabled())
            return configured;
        const uint32_t need = maxBots / charsPerAccount + (maxBots % charsPerAccount ? 1u : 0u);
        return configured < need ? need : configured;
    }

private:
    bool ProgressionLocked(const std::string& username, uint32_t guid) const
    {
        (void)guid;
        // Same contract as AiPlayerbot.ProtectedBotGuids on this core:
        // maintenance immunity is not a gameplay freeze.
        if (IsPreservedAccount(username))
            return true;
        return OrganicApplies() && IsCreateAccount(username);
    }
};
}

#endif

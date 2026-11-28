
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/AiEngineCostDiag.h" // AI_ENGINE_COST_DIAG_20261108
#include "playerbot/PartySearchDiag.h"
#include "PlayerbotPhase0.h" // PLAYERBOT_RUNTIME_V2_PHASE0_20261111
#include "playerbot/AiValueMemo.h" // AI_ENGINE_VALUE_MEMO_20261108
#include "playerbot/playerbot.h"
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include "BotLog.h"
#include "RandomPlayerbotFactory.h"
#include "AccountMgr.h"
#include "playerbot/PlayerbotFactory.h"
#include "RandomItemMgr.h"
#include "World/WorldState.h"
#include "playerbot/PlayerbotHelpMgr.h"
#include "playerbot/strategy/actions/CheatAction.h"

#include "playerbot/TravelMgr.h"
#include "Maps/PathFinder.h" // BOT_STEEP_SLOPES_C1_20261002
#include "playerbot/LavaRingFixBot.h" // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_SWIM_TERRAIN_GUARD

// SWIM_TERRAIN_GUARD_20261026: handed to PathInfo::SetSwimTerrainGuard. Asked
// by the core at most once per PathInfo, and only when a swim shortcut is
// about to be taken. Applies to synthetic bot sessions.
// AiPlayerbot.OrganicSwimTerrainGuard stays the master switch.
static bool OrganicSwimTerrainGuardUnit(Unit const* unit)
{
    if (!unit || unit->GetTypeId() != TYPEID_PLAYER)
        return false;
    Player const* player = static_cast<Player const*>(unit);
    return ai::GenericBotFixApplies(const_cast<Player*>(player));
}

#include <iostream>
#include <numeric>
#include <iomanip>
#include <filesystem>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <boost/algorithm/string.hpp>
#include <regex>
#include <fstream>
#include <sstream>
#include "PlayerbotLoginMgr.h"

std::vector<std::string> ConfigAccess::GetValues(const std::string& name) const
{
    // The original cmangos implementation iterates m_entries
    // (unordered_map populated by cmangos's own Config parser). Penqle's Config (which
    // ConfigAccess is reinterpret_cast'd onto) has a totally different layout — that
    // map doesn't exist at this offset, and iterating it segfaults.
    //
    // Bot uses GetValues for multi-value keys: LoginCriteria, WorldBuff. Both
    // downstream call sites handle an empty result by skipping the optional feature.
    // Returning empty here is safe; full multi-value parsing against Penqle's Config
    // is a future enhancement (would need to iterate the underlying ACE_Configuration_Heap
    // and pattern-match on the key prefix).
    (void)name;
    return {};
}

INSTANTIATE_SINGLETON_1(PlayerbotAIConfig);

namespace
{
bool ReadRequiredPopulationValue(Config& source, char const* key, uint32& value)
{
    ACE_TString rawValue;
    if (!source.GetValueHelper(key, rawValue))
    {
        sLog.outError("PLAYERBOT_CONFIG_ERROR file='%s' missing required key '%s'. Random bots will not start.",
            source.GetFilename().c_str(), key);
        return false;
    }

    std::string const raw = rawValue.c_str();
    char* end = nullptr;
    errno = 0;
    unsigned long long const parsed = std::strtoull(raw.c_str(), &end, 10);
    while (end && *end && std::isspace(static_cast<unsigned char>(*end)))
        ++end;

    if (errno == ERANGE || end == raw.c_str() || (end && *end) ||
        parsed > std::numeric_limits<uint32>::max())
    {
        sLog.outError("PLAYERBOT_CONFIG_ERROR file='%s' key='%s' has invalid unsigned integer value '%s'. Random bots will not start.",
            source.GetFilename().c_str(), key, raw.c_str());
        return false;
    }

    value = static_cast<uint32>(parsed);
    return true;
}
}

PlayerbotAIConfig::PlayerbotAIConfig()
: enabled(false)
{
}

template <class T>
void LoadList(std::string value, T &list)
{
    list.clear();
    std::vector<std::string> ids = split(value, ',');
    for (std::vector<std::string>::iterator i = ids.begin(); i != ids.end(); i++)
    {
        std::string string = *i;
        if (string.empty())
            continue;

        uint32 id = atoi(string.c_str());

        list.push_back(id);
    }
}

template <class T>
void LoadListString(std::string value, T& list)
{
    list.clear();
    std::vector<std::string> strings = split(value, ',');
    for (std::vector<std::string>::iterator i = strings.begin(); i != strings.end(); i++)
    {
        std::string string = *i;
        if (string.empty())
            continue;

        list.push_back(string);
    }
}

inline ParsedUrl parseUrl(const std::string& url) {
    std::regex urlRegex(R"((http|https)://([^:/]+)(:([0-9]+))?(/.*)?)");
    std::smatch match;
    if (!std::regex_match(url, match, urlRegex)) {
        throw std::invalid_argument("Invalid URL format");
    }

    ParsedUrl parsed;
    parsed.hostname = match[2];
    parsed.https = match[1] == "https";
    parsed.port = parsed.https ? 443 : (match[4].length() ? std::stoi(match[4]) : 80);
    parsed.path = match[5].length() ? match[5] : std::string("/");
    return parsed;
}

bool PlayerbotAIConfig::Initialize()
{
    sLog.outString("Initializing AI Playerbot by ike3, based on the original Playerbot by blueboy");

    // Resolve exactly one bot configuration file. The former fallback chain could
    // accept a stale aiplayerbot.conf from the process working directory after the
    // intended file failed to load. The server then appeared healthy but silently
    // used MinRandomBots=50 / MaxRandomBots=200, making every requested population
    // look "stuck" around 150-200. Relative paths are now anchored to the directory
    // of the mangosd.conf that was actually selected, and the absolute result is
    // printed so an operator can prove which file controls the process.
    std::filesystem::path mainConfigPath = sConfig.GetFilename();
    if (mainConfigPath.is_relative())
        mainConfigPath = std::filesystem::absolute(mainConfigPath);
    mainConfigPath = mainConfigPath.lexically_normal();

    std::filesystem::path botConfigPath = sConfig.GetStringDefault("AiPlayerbot.ConfigFile", "");
    if (botConfigPath.empty())
        botConfigPath = mainConfigPath.parent_path() / "aiplayerbot.conf";
    else if (botConfigPath.is_relative())
        botConfigPath = mainConfigPath.parent_path() / botConfigPath;

    botConfigPath = std::filesystem::absolute(botConfigPath).lexically_normal();
    std::string const botConfigFile = botConfigPath.string();

    if (!config.SetSource(botConfigFile, "PlayerBots_"))
    {
        sLog.outError("AI Playerbot is Disabled. Unable to load the selected configuration file '%s'. No fallback file will be used.",
            botConfigFile.c_str());
        enabled = false;
        return false;
    }

    sLog.outString("Bot configuration read from %s.", config.GetFilename().c_str());

    enabled = config.GetBoolDefault("AiPlayerbot.Enabled", false);
    if (!enabled)
    {
        sLog.outString("AI Playerbot is Disabled in aiplayerbot.conf");
        return false;
    }

    ConfigAccess* configA = reinterpret_cast<ConfigAccess*>(&config);

    BarGoLink::SetOutputState(config.GetBoolDefault("AiPlayerbot.ShowProgressBars", false));
    globalCoolDown = (uint32) config.GetIntDefault("AiPlayerbot.GlobalCooldown", 500);
    maxWaitForMove = config.GetIntDefault("AiPlayerbot.MaxWaitForMove", 3000);
    expireActionTime = config.GetIntDefault("AiPlayerbot.ExpireActionTime", 5000);
    dispelAuraDuration = config.GetIntDefault("AiPlayerbot.DispelAuraDuration", 2000);
    reactDelay = (uint32) config.GetIntDefault("AiPlayerbot.ReactDelay", 100);
    // CMaNGOS bounded retries, applied only to autonomous noncombat Execute
    // failures AFTER native prerequisites/eligibility have been evaluated.
    failedActionRetryBase = uint32(std::max(0, std::min(2000, config.GetIntDefault("AiPlayerbot.FailedActionRetryBase", 250))));
    failedActionRetryMax = uint32(std::max(0, std::min(10000, config.GetIntDefault("AiPlayerbot.FailedActionRetryMax", 2000))));
    if (failedActionRetryBase && failedActionRetryMax)
        failedActionRetryMax = std::max(failedActionRetryBase, failedActionRetryMax);
    failedActionCacheTtl = uint32(std::max(1000, std::min(300000, config.GetIntDefault("AiPlayerbot.FailedActionCacheTtl", 30000))));
    failedActionCacheMaxEntries = uint32(std::max(1, std::min(256, config.GetIntDefault("AiPlayerbot.FailedActionCacheMaxEntries", 64))));
    pathFailureRetryMs = uint32(std::max(250, std::min(30000, config.GetIntDefault("AiPlayerbot.PathFailureRetryMs", 3000))));
    // MOVEMENT_LIFECYCLE_20261001
    movementLifecycle = config.GetBoolDefault("AiPlayerbot.MovementLifecycle", true);
    movementPartialFallback = config.GetBoolDefault("AiPlayerbot.MovementPartialFallback", true);
    movementPartialFallbackMaxLength = std::max(5.0f, std::min(100.0f,
        config.GetFloatDefault("AiPlayerbot.MovementPartialFallbackMaxLength", 40.0f)));
    // BOT_STEEP_SLOPES_C1_20261002: the rule itself lives in the core
    // (PathInfo); this is its only switch. PathInfo objects that already exist
    // keep the decision they were created with.
    excludeSteepSlopes = config.GetBoolDefault("AiPlayerbot.ExcludeSteepSlopes", false);
    PathInfo::SetMachineDrivenNoSteepSlopes(excludeSteepSlopes);
    sLog.outString("AiPlayerbot.ExcludeSteepSlopes = %u", excludeSteepSlopes ? 1u : 0u);

    // SWIM_TERRAIN_GUARD_20261026: the rule lives in the core (PathInfo,
    // SwimTerrainGuard.h); the predicate limits it to organic TESTBOTs.
    organicSwimTerrainGuard = config.GetBoolDefault("AiPlayerbot.OrganicSwimTerrainGuard", true);
    PathInfo::SetSwimTerrainGuard(organicSwimTerrainGuard ? &OrganicSwimTerrainGuardUnit : nullptr);
    sLog.outString("AiPlayerbot.OrganicSwimTerrainGuard = %u", organicSwimTerrainGuard ? 1u : 0u);

    // NAV_UNSTUCK_20261015
    navUnstuckEnabled = config.GetBoolDefault("AiPlayerbot.NavUnstuck.Enable", false);
    navUnstuckDryRun = config.GetBoolDefault("AiPlayerbot.NavUnstuck.DryRun", true);
    navUnstuckMaxPerMinute = config.GetIntDefault("AiPlayerbot.NavUnstuck.MaxPerMinute", 10);
    sLog.outString("AiPlayerbot.NavUnstuck.Enable = %u DryRun = %u MaxPerMinute = %u",
        navUnstuckEnabled ? 1u : 0u, navUnstuckDryRun ? 1u : 0u, navUnstuckMaxPerMinute);
    passiveDelay = (uint32) config.GetIntDefault("AiPlayerbot.PassiveDelay", 4000);
    valueCacheCleanupInterval = (uint32) std::max<int32>(1000,
        config.GetIntDefault("AiPlayerbot.ValueCacheCleanupInterval", 60000));
    memoryTelemetryInterval = (uint32) std::max<int32>(10000,
        config.GetIntDefault("AiPlayerbot.MemoryTelemetryInterval", 60000));
    repeatDelay = (uint32) config.GetIntDefault("AiPlayerbot.RepeatDelay", 5000);
    errorDelay = (uint32) config.GetIntDefault("AiPlayerbot.ErrorDelay", 5000);
    rpgDelay = (uint32) config.GetIntDefault("AiPlayerbot.RpgDelay", 3000);
    // RPG_REPEAT_GUARD_20261122: no idle revisit of a just left rpg target for
    // RpgRevisitDelay s; idle actions at one target end after RpgMaxIdleTime s.
    rpgRevisitDelay = (uint32) std::max<int32>(0, config.GetIntDefault("AiPlayerbot.RpgRevisitDelay", 300));
    rpgMaxIdleTime = (uint32) std::max<int32>(0, config.GetIntDefault("AiPlayerbot.RpgMaxIdleTime", 30));
    // TRAVEL_PROGRESS_20261122: bounded TRAVEL extensions while the bot is still on its way.
    travelProgressMaxExtensions = (uint32) std::min<int32>(20, std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TravelProgressMaxExtensions", 6)));
    sitDelay = (uint32) config.GetIntDefault("AiPlayerbot.SitDelay", 30000);
    returnDelay = (uint32) config.GetIntDefault("AiPlayerbot.ReturnDelay", 7000);
    lootDelay = (uint32)config.GetIntDefault("AiPlayerbot.LootDelayDelay", 750);

    farDistance = config.GetFloatDefault("AiPlayerbot.FarDistance", 20.0f);
    sightDistance = config.GetFloatDefault("AiPlayerbot.SightDistance", 75.0f);
    spellDistance = config.GetFloatDefault("AiPlayerbot.SpellDistance", 25.0f);
    shootDistance = config.GetFloatDefault("AiPlayerbot.ShootDistance", 25.0f);
    // 125 was three times the reach of any heal in this expansion, and it fed
    // target selection, the out-of-range trigger and the approach action alike -
    // so a healer sixty yards away believed it was in position, never closed the
    // gap, and every cast failed.
    healDistance = config.GetFloatDefault("AiPlayerbot.HealDistance", 30.0f);
    healDistanceBg = config.GetFloatDefault("AiPlayerbot.HealDistanceBg", 25.0f);
    reactDistance = config.GetFloatDefault("AiPlayerbot.ReactDistance", 150.0f);
    maxFreeMoveDistance = config.GetFloatDefault("AiPlayerbot.MaxFreeMoveDistance", 150.0f);
    freeMoveDelay = config.GetFloatDefault("AiPlayerbot.FreeMoveDelay", 30.0f);
    grindDistance = config.GetFloatDefault("AiPlayerbot.GrindDistance", 75.0f);
    aggroDistance = config.GetFloatDefault("AiPlayerbot.AggroDistance", 22.0f);
    lootDistance = config.GetFloatDefault("AiPlayerbot.LootDistance", 25.0f);
    groupMemberLootDistance = config.GetFloatDefault("AiPlayerbot.GroupMemberLootDistance", 15.0f);
    groupMemberLootDistanceWithActiveMaster = config.GetFloatDefault("AiPlayerbot.GroupMemberLootDistanceWithActiveMaster", 10.0f);
    gatheringDistance = config.GetFloatDefault("AiPlayerbot.GatheringDistance", 15.0f);
    groupMemberGatheringDistance = config.GetFloatDefault("AiPlayerbot.GroupMemberGatheringDistance", 10.0f);
    groupMemberGatheringDistanceWithActiveMaster = config.GetFloatDefault("AiPlayerbot.GroupMemberGatheringDistanceWithActiveMaster", 5.0f);
    fleeDistance = config.GetFloatDefault("AiPlayerbot.FleeDistance", 8.0f);
    tooCloseDistance = config.GetFloatDefault("AiPlayerbot.TooCloseDistance", 5.0f);
    meleeDistance = config.GetFloatDefault("AiPlayerbot.MeleeDistance", 1.5f);
    followDistance = config.GetFloatDefault("AiPlayerbot.FollowDistance", 1.5f);
    raidFollowDistance = config.GetFloatDefault("AiPlayerbot.RaidFollowDistance", 5.0f);
    wanderMinDistance = config.GetFloatDefault("AiPlayerbot.WanderMinDistance", 5.0f);
    wanderMaxDistance = config.GetFloatDefault("AiPlayerbot.WanderMaxDistance", 50.0f);
    whisperDistance = config.GetFloatDefault("AiPlayerbot.WhisperDistance", 6000.0f);
    contactDistance = config.GetFloatDefault("AiPlayerbot.ContactDistance", 0.5f);
    aoeRadius = config.GetFloatDefault("AiPlayerbot.AoeRadius", 5.0f);
    rpgDistance = config.GetFloatDefault("AiPlayerbot.RpgDistance", 80.0f);
    proximityDistance = config.GetFloatDefault("AiPlayerbot.ProximityDistance", 20.0f);
    walkDistance = config.GetFloatDefault("AiPlayerbot.WalkDistance", 5.0f);

    criticalHealth = config.GetIntDefault("AiPlayerbot.CriticalHealth", 20);
    lowHealth = config.GetIntDefault("AiPlayerbot.LowHealth", 50);
    mediumHealth = config.GetIntDefault("AiPlayerbot.MediumHealth", 70);
    almostFullHealth = config.GetIntDefault("AiPlayerbot.AlmostFullHealth", 90);
    lowMana = config.GetIntDefault("AiPlayerbot.LowMana", 15);
    mediumMana = config.GetIntDefault("AiPlayerbot.MediumMana", 40);

    randomGearMaxLevel = config.GetIntDefault("AiPlayerbot.RandomGearMaxLevel", 500);
    randomGearMaxDiff = config.GetIntDefault("AiPlayerbot.RandomGearMaxDiff", 9);
    randomGearUpgradeEnabled = config.GetBoolDefault("AiPlayerbot.RandomGearUpgradeEnabled", true);
    randomBotFactoryOnce = config.GetBoolDefault("AiPlayerbot.RandomBotFactoryOnce", false);
    randomBotPersistentLocation = config.GetBoolDefault("AiPlayerbot.RandomBotPersistentLocation", false);
    randomGearTabards = config.GetBoolDefault("AiPlayerbot.RandomGearTabards", false);
    randomGearTabardsChance = config.GetFloatDefault("AiPlayerbot.RandomGearTabardsChance", 0.1f);
    randomGearTabardsReplaceGuild = config.GetBoolDefault("AiPlayerbot.RandomGearTabardsReplaceGuild", false);
    randomGearTabardsUnobtainable = config.GetBoolDefault("AiPlayerbot.RandomGearTabardsUnobtainable", false);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomGearBlacklist", ""), randomGearBlacklist);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomGearWhitelist", ""), randomGearWhitelist);
    randomGearProgression = config.GetBoolDefault("AiPlayerbot.RandomGearProgression", true);
    randomGearLoweringChance = config.GetFloatDefault("AiPlayerbot.RandomGearLoweringChance", 0.15f);
    randomBotMaxLevelChance = config.GetFloatDefault("AiPlayerbot.RandomBotMaxLevelChance", 0.15f);
    rollBadItemsWithPlayer = config.GetBoolDefault("AiPlayerbot.RollBadItemsWithPlayer", false);
    randomBotRpgChance = config.GetFloatDefault("AiPlayerbot.RandomBotRpgChance", 0.35f);
    usePotionChance = config.GetFloatDefault("AiPlayerbot.UsePotionChance", 1.0f);
    attackEmoteChance = config.GetFloatDefault("AiPlayerbot.AttackEmoteChance", 0.0f);

    jumpNoCombatChance = config.GetFloatDefault("AiPlayerbot.JumpNoCombatChance", 0.5f);
    jumpMeleeInCombatChance = config.GetFloatDefault("AiPlayerbot.JumpMeleeInCombatChance", 0.5f);
    jumpRandomChance = config.GetFloatDefault("AiPlayerbot.JumpRandomChance", 0.20f);
    jumpInPlaceChance = config.GetFloatDefault("AiPlayerbot.JumpInPlaceChance", 0.50f);
    jumpBackwardChance = config.GetFloatDefault("AiPlayerbot.JumpBackwardChance", 0.10f);
    jumpHeightLimit = config.GetFloatDefault("AiPlayerbot.JumpHeightLimit", 60.f);
    jumpVSpeed = config.GetFloatDefault("AiPlayerbot.JumpVSpeed", 7.96f);
    jumpHSpeed = config.GetFloatDefault("AiPlayerbot.JumpHSpeed", 7.0f);
    jumpInBg = config.GetBoolDefault("AiPlayerbot.JumpInBg", false);
    jumpWithPlayer = config.GetBoolDefault("AiPlayerbot.JumpWithPlayer", false);
    jumpFollow = config.GetBoolDefault("AiPlayerbot.JumpFollow", true);
    jumpChase = config.GetBoolDefault("AiPlayerbot.JumpChase", true);
    useKnockback = config.GetBoolDefault("AiPlayerbot.UseKnockback", true);

    iterationsPerTick = config.GetIntDefault("AiPlayerbot.IterationsPerTick", 100);

    allowGuildBots = config.GetBoolDefault("AiPlayerbot.AllowGuildBots", true);
    allowMultiAccountAltBots = config.GetBoolDefault("AiPlayerbot.AllowMultiAccountAltBots", true);

    randomBotMapsAsString = config.GetStringDefault("AiPlayerbot.RandomBotMaps", "0,1,530,571");
    LoadList<std::vector<uint32> >(randomBotMapsAsString, randomBotMaps);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotQuestItems", "6948,5175,5176,5177,5178,16309,12382,13704,11000,22754"), randomBotQuestItems);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotSpellIds", "54197"), randomBotSpellIds);
	LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.PvpProhibitedZoneIds", "2255,656,2361,2362,2363,976,35,2268,3425,392,541,1446,3828,3712,3738,3565,3539,3623,4152,3988,4658,4284,4418,4436,4275,4323"), pvpProhibitedZoneIds);

#ifndef MANGOSBOT_ZERO
    // disable pvp near dark portal if event is active
    if (sWorldState.GetExpansion() == EXPANSION_NONE)
        pvpProhibitedZoneIds.insert(pvpProhibitedZoneIds.begin(), 72);
#endif

    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotQuestIds", "7848,3802,5505,6502,7761,9378"), randomBotQuestIds);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.ImmuneSpellIds", ""), immuneSpellIds);

    botAutologin = BotAutoLogin(config.GetIntDefault("AiPlayerbot.BotAutologin", 0));
    randomBotAutologin = config.GetBoolDefault("AiPlayerbot.RandomBotAutologin", true);
    randomBotAutoCreate = config.GetBoolDefault("AiPlayerbot.RandomBotAutoCreate", true);
    if (!ReadRequiredPopulationValue(config, "AiPlayerbot.MinRandomBots", minRandomBots) ||
        !ReadRequiredPopulationValue(config, "AiPlayerbot.MaxRandomBots", maxRandomBots))
    {
        enabled = false;
        return false;
    }

    if (minRandomBots > maxRandomBots)
    {
        sLog.outError("PLAYERBOT_CONFIG_ERROR file='%s' MinRandomBots=%u is greater than MaxRandomBots=%u. Random bots will not start.",
            config.GetFilename().c_str(), minRandomBots, maxRandomBots);
        enabled = false;
        return false;
    }
    randomBotUpdateInterval = config.GetIntDefault("AiPlayerbot.RandomBotUpdateInterval", 1 * 1000);
    randomBotCountChangeMinInterval = config.GetIntDefault("AiPlayerbot.RandomBotCountChangeMinInterval", 1 * 1800);
    randomBotCountChangeMaxInterval = config.GetIntDefault("AiPlayerbot.RandomBotCountChangeMaxInterval", 2 * 3600);
    randomBotTimedLogout = config.GetBoolDefault("AiPlayerbot.RandomBotTimedLogout", true);
    randomBotTimedOffline = config.GetBoolDefault("AiPlayerbot.RandomBotTimedOffline", false);
    minRandomBotInWorldTime = config.GetIntDefault("AiPlayerbot.MinRandomBotInWorldTime", 1 * 1800);
    maxRandomBotInWorldTime = config.GetIntDefault("AiPlayerbot.MaxRandomBotInWorldTime", 6 * 3600);
    minRandomBotRandomizeTime = config.GetIntDefault("AiPlayerbot.MinRandomBotRandomizeTime", 6 * 3600);
    maxRandomBotRandomizeTime = config.GetIntDefault("AiPlayerbot.MaxRandomRandomizeTime", 24 * 3600);
    minRandomBotChangeStrategyTime = config.GetIntDefault("AiPlayerbot.MinRandomBotChangeStrategyTime", 1800);
    maxRandomBotChangeStrategyTime = config.GetIntDefault("AiPlayerbot.MaxRandomBotChangeStrategyTime", 2 * 3600);
    minRandomBotReviveTime = config.GetIntDefault("AiPlayerbot.MinRandomBotReviveTime", 60);
    maxRandomBotReviveTime = config.GetIntDefault("AiPlayerbot.MaxRandomReviveTime", 300);
    enableRandomTeleports = config.GetBoolDefault("AiPlayerbot.EnableRandomTeleports", true);

    // While nobody real is waiting, bots keep at most this many instances of one
    // battleground type and bracket running. Was hardcoded to 1.
    bgMaxInstancesPerBracket = config.GetIntDefault("AiPlayerbot.BgMaxInstancesPerBracket", 1);

    // "bgTypeId:botsPerTeam", comma separated. 1 Alterac, 2 Warsong, 3 Arathi,
    // 4 arena, 5 Sunnyglade on this realm - check battleground_template before
    // copying these numbers anywhere else.
    {
        std::string caps = config.GetStringDefault("AiPlayerbot.BgBotTeamCap", "");
        std::stringstream ss(caps);
        std::string pair;
        while (std::getline(ss, pair, ','))
        {
            const size_t colon = pair.find(':');
            if (colon == std::string::npos)
                continue;

            try
            {
                bgBotTeamCap[std::stoul(pair.substr(0, colon))] = std::stoul(pair.substr(colon + 1));
            }
            catch (const std::exception&)
            {
                sLog.outError("AiPlayerbot.BgBotTeamCap: cannot read '%s'", pair.c_str());
            }
        }
    }

    // Comma separated character names. A pinned bot is kept logged in and is
    // exempt from the random relocation the manager applies to everyone else,
    // so its run can be followed from one level to the next.
    {
        std::string names = config.GetStringDefault("AiPlayerbot.PinnedBots", "");
        std::stringstream ss(names);
        std::string name;
        while (std::getline(ss, name, ','))
        {
            size_t b = name.find_first_not_of(" 	");
            size_t e = name.find_last_not_of(" 	");
            if (b != std::string::npos)
                pinnedBotNames.push_back(name.substr(b, e - b + 1));
        }
    }

    // Comma separated character guids (low guid) that bot maintenance must
    // never delete or reset. Rebuilt on every (re)load.
    {
        std::list<uint32> guids;
        LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.ProtectedBotGuids", ""), guids);
        protectedBotGuids.clear();
        for (uint32 guid : guids)
            if (guid)
                protectedBotGuids.insert(guid);
    }
    enableMinimalMove = config.GetBoolDefault("AiPlayerbot.EnableMinimalMove", true);
    
    randomBotTeleportDistance = config.GetIntDefault("AiPlayerbot.RandomBotTeleportDistance", 1000);
    transportTeleportType = config.GetIntDefault("AiPlayerbot.TransportTeleportType", 2);
    randomBotTeleportNearPlayer = config.GetBoolDefault("AiPlayerbot.RandomBotTeleportNearPlayer", false);
    randomBotTeleportNearPlayerMaxAmount = config.GetIntDefault("AiPlayerbot.RandomBotTeleportNearPlayerMaxAmount", 0);
    randomBotTeleportNearPlayerMaxAmountRadius = config.GetFloatDefault("AiPlayerbot.RandomBotTeleportNearPlayerMaxAmountRadius", 0.0f);
    randomBotTeleportMinInterval = config.GetIntDefault("AiPlayerbot.RandomBotTeleportTeleportMinInterval", 2 * 3600);
    randomBotTeleportMaxInterval = config.GetIntDefault("AiPlayerbot.RandomBotTeleportTeleportMaxInterval", 48 * 3600);
    randomBotsMaxLoginsPerInterval = config.GetIntDefault("AiPlayerbot.RandomBotsMaxLoginsPerInterval", 10);
    randomBotLoginDbQueueLimit = std::max<uint32>(16,
        config.GetIntDefault("AiPlayerbot.RandomBotLoginDbQueueLimit", 256));
    randomBotsPerInterval = config.GetIntDefault("AiPlayerbot.RandomBotsPerInterval", 0);
    minRandomBotsPriceChangeInterval = config.GetIntDefault("AiPlayerbot.MinRandomBotsPriceChangeInterval", 2 * 3600);
    maxRandomBotsPriceChangeInterval = config.GetIntDefault("AiPlayerbot.MaxRandomBotsPriceChangeInterval", 48 * 3600);
    //Auction house settings
    shouldQueryAHListingsOutsideOfAH = config.GetBoolDefault("AiPlayerbot.ShouldQueryAHListingsOutsideOfAH", true);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.AhOverVendorItemIds", ""), ahOverVendorItemIds);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.VendorOverAHItemIds", ""), vendorOverAHItemIds);
    botCheckAllAuctionListings = config.GetBoolDefault("AiPlayerbot.BotCheckAllAuctionListings", false);
    testbotAllowAuctionBuy = config.GetBoolDefault("AiPlayerbot.TestbotAllowAuctionBuy", false);
    sLog.outString("TestbotAllowAuctionBuy: %s.", testbotAllowAuctionBuy ? "on" : "off");
    disableProfessions = config.GetBoolDefault("AiPlayerbot.DisableProfessions", false); // DISABLE_PROFESSIONS_20261104
    sLog.outString("DisableProfessions: %s.", disableProfessions ? "on" : "off"); // DISABLE_PROFESSIONS_20261104
    // QUEST_SCRIPT_ITEM_SOURCE_20261108: default = the script item sources of
    // this world database (npc 80900 gives item 80865 through gossip). Data
    // only; the AI code has no ids. An empty value switches the sources off.
    questScriptItemSources = ai::quest_script_item::Parse(config.GetStringDefault("AiPlayerbot.QuestScriptItemSources", "80900:80865"));
    skipQuestsWithoutItemSource = config.GetBoolDefault("AiPlayerbot.SkipQuestsWithoutItemSource", true);
    sLog.outString("QuestScriptItemSources: %u, SkipQuestsWithoutItemSource: %s.", uint32(questScriptItemSources.size()), skipQuestsWithoutItemSource ? "on" : "off");
    botsSaveEpics = config.GetBoolDefault("AiPlayerbot.BotsSaveEpics", true);
    //
    randomBotJoinLfg = config.GetBoolDefault("AiPlayerbot.RandomBotJoinLfg", true);
    logRandomBotJoinLfg = config.GetBoolDefault("AiPlayerbot.LogRandomBotJoinLfg", false);
    randomBotJoinBG = config.GetBoolDefault("AiPlayerbot.RandomBotJoinBG", true);
    randomBotAutoJoinBG = config.GetBoolDefault("AiPlayerbot.RandomBotAutoJoinBG", false);
    randomBotBracketCount = config.GetIntDefault("AiPlayerbot.RandomBotBracketCount", 3);
    logInGroupOnly = config.GetBoolDefault("AiPlayerbot.LogInGroupOnly", true);
    logValuesPerTick = config.GetBoolDefault("AiPlayerbot.LogValuesPerTick", false);
    fleeingEnabled = config.GetBoolDefault("AiPlayerbot.FleeingEnabled", true);
    summonAtInnkeepersEnabled = config.GetBoolDefault("AiPlayerbot.SummonAtInnkeepersEnabled", true);
    randomBotMinLevel = config.GetIntDefault("AiPlayerbot.RandomBotMinLevel", 1);
    randomBotMaxLevel = config.GetIntDefault("AiPlayerbot.RandomBotMaxLevel", 255);
    randomBotLoginAtStartup = config.GetBoolDefault("AiPlayerbot.RandomBotLoginAtStartup", true);
    randomBotTeleLevel = config.GetIntDefault("AiPlayerbot.RandomBotTeleLevel", 5);
    openGoSpell = config.GetIntDefault("AiPlayerbot.OpenGoSpell", 6477);

    randomChangeMultiplier = config.GetFloatDefault("AiPlayerbot.RandomChangeMultiplier", 1.0);

    randomBotCombatStrategies = config.GetStringDefault("AiPlayerbot.RandomBotCombatStrategies", "-threat,+custom::say");
    randomBotNonCombatStrategies = config.GetStringDefault("AiPlayerbot.RandomBotNonCombatStrategies", "+custom::say");
    randomBotReactStrategies = config.GetStringDefault("AiPlayerbot.RandomBotReactStrategies", "");
    randomBotDeadStrategies = config.GetStringDefault("AiPlayerbot.RandomBotDeadStrategies", "");
    combatStrategies = config.GetStringDefault("AiPlayerbot.CombatStrategies", "");
    nonCombatStrategies = config.GetStringDefault("AiPlayerbot.NonCombatStrategies", "+return,+delayed roll");
    reactStrategies = config.GetStringDefault("AiPlayerbot.ReactStrategies", "");
    deadStrategies = config.GetStringDefault("AiPlayerbot.DeadStrategies", "");

    commandPrefix = config.GetStringDefault("AiPlayerbot.CommandPrefix", "");
    commandSeparator = config.GetStringDefault("AiPlayerbot.CommandSeparator", "\\\\");

    commandServerPort = config.GetIntDefault("AiPlayerbot.CommandServerPort", 0);
    perfMonEnabled = config.GetBoolDefault("AiPlayerbot.PerfMonEnabled", false);
    // AI_BATCH_PROFILE_20261105: exclusive background-AI batch walls; default off.
    aiBatchProfileEnabled = config.GetBoolDefault("AiPlayerbot.AiBatchProfileEnabled", false);
    BgAi::SetEnabled(aiBatchProfileEnabled);
    BgAi::targetScanDiagEnabled.store(config.GetBoolDefault("AiPlayerbot.PossibleTargetsScanDiag", false),
                                     std::memory_order_relaxed);
    PlayerbotPhase0::enabled.store(config.GetBoolDefault("AiPlayerbot.RuntimeV2.Phase0", false),
                                   std::memory_order_relaxed);
    ai::party_search_diag::enabled.store(config.GetBoolDefault("AiPlayerbot.PartySearchDiag", false),
                                        std::memory_order_relaxed);
    // AI_ENGINE_COST_DIAG_20261108: generic engine-cost counters (AiEngineCostDiag.h).
    engineCostDiag = config.GetBoolDefault("AiPlayerbot.EngineCostDiag", false);
    // AI_ENGINE_BOOKKEEPING_20261108 / AI_ENGINE_VALUE_MEMO_20261108
    engineFullActionTrace = config.GetBoolDefault("AiPlayerbot.EngineFullActionTrace", false);
    engineValueMemo = config.GetBoolDefault("AiPlayerbot.EngineValueMemo", true);
    ai::value_memo::SetEnabled(engineValueMemo);
    ai::engine_cost_diag::SetEnabled(engineCostDiag);
    bExplicitDbStoreSave = config.GetBoolDefault("AiPlayerbot.ExplicitDbStoreSave", false);

    randomBotLoginWithPlayer = config.GetBoolDefault("AiPlayerbot.RandomBotLoginWithPlayer", false);
    asyncBotLogin = config.GetBoolDefault("AiPlayerbot.AsyncBotLogin", false);
    preloadHolders = config.GetBoolDefault("AiPlayerbot.PreloadHolders", false);
    
    freeRoomForNonSpareBots = config.GetIntDefault("AiPlayerbot.FreeRoomForNonSpareBots", 1);

    loginBotsNearPlayerRange = config.GetIntDefault("AiPlayerbot.LoginBotsNearPlayerRange", 1000);
    
    LoadListString<std::vector<std::string> >(config.GetStringDefault("AiPlayerbot.DefaultLoginCriteria", "maxbots,spareroom,offline"), defaultLoginCriteria);

    std::vector<std::string> criteriaValues = configA->GetValues("AiPlayerbot.LoginCriteria");
    std::sort(criteriaValues.begin(), criteriaValues.end());
    loginCriteria.clear();
    for (auto& value : criteriaValues)
    {
        loginCriteria.push_back({});
        LoadListString<std::vector<std::string> >(config.GetStringDefault(value, ""), loginCriteria.back());
    }

    if (criteriaValues.empty())
    {
        loginCriteria.push_back({ "group" });
        loginCriteria.push_back({ "arena" });
        loginCriteria.push_back({ "bg" });
        loginCriteria.push_back({ "guild" });
        loginCriteria.push_back({ "logoff,classrace,level,online" });
        loginCriteria.push_back({ "logoff,classrace,level" });
        loginCriteria.push_back({ "logoff,classrace" });
    }
    

    // There is no level 0, but the array has that slot and GetLevelBucketSize
    // indexes it with whatever it is handed - so give it a defined value.
    levelProbability[0] = 0;

    for (uint32 level = 1; level <= PLAYER_STRONG_MAX_LEVEL; ++level)
    {
        levelProbability[level] = config.GetIntDefault("AiPlayerbot.LevelProbability." + std::to_string(level), 100);
    }

    sLog.outString("Loading Race/Class probabilities");

    classRaceProbabilityTotal = 0;

    useFixedClassRaceCounts = config.GetBoolDefault("AiPlayerbot.ClassRace.UseFixedClassRaceCounts", false);
    RandomPlayerbotFactory factory(0);

    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        //Set race defaults
        if (race > 0)
        {
            int rProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb.0." + std::to_string(race), 100);

            for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
            {
                classRaceProbability[cls][race] = rProb;
            }
        }
    }

    //Class overrides
    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        int cProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb." + std::to_string(cls), -1);

        if (cProb >= 0)
        {
            for (uint32 race = 1; race < MAX_RACES; ++race)
            {
                classRaceProbability[cls][race] = cProb;
            }
        }
    }

    //Race Class overrides
    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            int rcProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb." + std::to_string(cls) + "." + std::to_string(race), -1);
            if (rcProb >= 0)
                classRaceProbability[cls][race] = rcProb;

            if (!factory.isAvailableRace(cls, race))
            {
                // Dropped without a word until now, so an entry naming a
                // combination that cannot exist looked like it had been accepted
                // and the bots simply came out as something else.
                if (rcProb > 0)
                    sLog.outError("AiPlayerbot.ClassRaceProb.%u.%u is set to %d, but that class cannot be that race. Ignoring it - those bots will be created as another race.",
                        cls, race, rcProb);

                classRaceProbability[cls][race] = 0;
            }
            else
                classRaceProbabilityTotal += classRaceProbability[cls][race];
        }
    }

    if (useFixedClassRaceCounts)
    {

        // Warn about unsupported config keys
        for (uint32 race = 1; race < MAX_RACES; ++race)
        {
            std::string raceKey = "AiPlayerbot.ClassRaceProb.0." + std::to_string(race);
            int val = config.GetIntDefault(raceKey.c_str(), -1);
            if (val >= 0)
                sLog.outError("Fixed class/race counts does not yet support '%s' (race-only). This config entry will be ignored.", raceKey.c_str());
        }

        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            std::string classKey = "AiPlayerbot.ClassRaceProb." + std::to_string(cls);
            int val = config.GetIntDefault(classKey.c_str(), -1);
            if (val >= 0)
                sLog.outError("Fixed class/race counts does not yet support '%s' (class-only). This config entry will be ignored.", classKey.c_str());
        }

        //Parse and build fixedClassRacesCounts
        {
            for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
	    {
	        for (uint32 race = 1; race < MAX_RACES; ++race)
	        {
		    std::string key = "AiPlayerbot.ClassRaceProb." + std::to_string(cls) + "." + std::to_string(race);
		    int count = config.GetIntDefault(key, -1);

		    if (count >= 0 && !factory.isAvailableRace(cls, race))
		        sLog.outError("AiPlayerbot.ClassRaceProb.%u.%u asks for %d bots, but that class cannot be that race. Ignoring it.",
		            cls, race, count);
		    else if (count >= 0)
		    {
		        fixedClassRaceCounts[{cls, race}] = count;
		    }
	        }
	    }
        }
    }

    botCheatMask = uint32(CheatAction::GetCheatMask(config.GetStringDefault("AiPlayerbot.BotCheats", "taxi,item,breath")));

    rndBotCheatMask = uint32(CheatAction::GetCheatMask(config.GetStringDefault("AiPlayerbot.RndBotCheats", "taxi,item,breath")));    
    randomBotNativeTaxi = config.GetBoolDefault("AiPlayerbot.RandomBotNativeTaxi", true);
    randomBotTaxiDiscoverDistance = config.GetFloatDefault("AiPlayerbot.RandomBotTaxiDiscoverDistance", 40.0f);

    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.AllowedLogFiles", ""), allowedLogFiles);
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.DebugFilter", "add gathering loot,check values,emote,check mount state,jump"), debugFilter);

    worldBuffs.clear();

    //Get all config values starting with AiPlayerbot.WorldBuff
    std::vector<std::string> values = configA->GetValues("AiPlayerbot.WorldBuff");

    if (values.size())
    {
        sLog.outString("Loading WorldBuffs");
        BarGoLink wbuffBar(values.size());

        for (auto value : values)
        {
            std::vector<std::string> ids = split(value, '.');
            std::vector<uint32> params = { 0,0,0,0,0,0 };

            //Extract faction, class, spec, minlevel, maxlevel
            for (uint8 i = 0; i < 6; i++)
                if (ids.size() > i + 2)
                    params[i] = stoi(ids[i + 2]);

            //Get list of buffs for this combination.
            std::list<uint32> buffs;
            LoadList<std::list<uint32>>(config.GetStringDefault(value, ""), buffs);

            //Store buffs for later application.
            for (auto buff : buffs)
            {
                worldBuff wb = { buff, params[0], params[1], params[2], params[3], params[4], params[5] };
                worldBuffs.push_back(wb);
            }

            wbuffBar.step();
        }
    }

    randomBotAccountPrefix = config.GetStringDefault("AiPlayerbot.RandomBotAccountPrefix", "rndbot");
    population.legacyPrefix = randomBotAccountPrefix;
    population.loginPrefixes = BotPopulationPolicy::ParsePrefixes(
        config.GetStringDefault("AiPlayerbot.RandomBotLoginAccountPrefixes", ""));
    {
        std::vector<std::string> createTokens = BotPopulationPolicy::ParsePrefixes(
            config.GetStringDefault("AiPlayerbot.RandomBotCreateAccountPrefix", ""));
        if (createTokens.size() > 1)
            sLog.outError("PLAYERBOT_POPULATION: RandomBotCreateAccountPrefix has more than one prefix. Using '%s'.",
                createTokens.front().c_str());
        if (!createTokens.empty())
            population.createPrefix = createTokens.front();
    }
    population.preservedPrefixes = BotPopulationPolicy::ParsePrefixes(
        config.GetStringDefault("AiPlayerbot.RandomBotPreservedAccountPrefixes", ""));
    // ProtectedBotGuids is already loaded into protectedBotGuids. It stays a
    // maintenance belt and is not copied here, so its gameplay contract holds.
    population.pinnedGuids = BotPopulationPolicy::ParseGuids(
        config.GetStringDefault("AiPlayerbot.PinnedBotGuids", ""));
    population.organicProgression = config.GetBoolDefault("AiPlayerbot.RandomBotOrganicProgression", false);

#ifdef MANGOSBOT_TWO
    uint32 const charactersPerBotAccount = 10;
#else
    uint32 const charactersPerBotAccount = 9;
#endif

    // Live TESTBOT exporter. Off unless both an interval and a path are set.
    // Values below 1000 ms are raised to 1000 ms.
    liveExportInterval = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.LiveExportInterval", 0));
    if (liveExportInterval && liveExportInterval < 1000)
        liveExportInterval = 1000;
    liveExportPath = config.GetStringDefault("AiPlayerbot.LiveExportPath", "");
    liveExportSchedulerInfo = config.GetBoolDefault("AiPlayerbot.LiveExportSchedulerInfo", true);
    liveExportSchedulerActive = liveExportSchedulerInfo && liveExportInterval && !liveExportPath.empty();
    if (liveExportInterval && !liveExportPath.empty())
        sLog.outString("PLAYERBOT_LIVE_EXPORT_CONFIG interval_ms=%u path='%s'", liveExportInterval, liveExportPath.c_str());

    // AiPlayerbot.PopulationMode: RNDBOT, TESTBOT or MIX. It only fills the
    // policy fields above (ApplyMode), so login, create, delete, organic and
    // pin/protect decisions all keep going through BotPopulationPolicy.
    // Empty keeps the older prefix keys exactly as they were.
    {
        // Reset first: a reload to an empty mode must not keep the old one.
        population.mode = ai::PopulationMode::Legacy;
        population.rndbotPercent = 100;
        population.rndbotAccountCount = 0;
        population.testbotAccountCount = 0;
        population.testbotCharacterLimit = 0;
        population.testbotNativeTaxi = false;
        population.testbotCreateBatch = 0;

        std::string const modeText = config.GetStringDefault("AiPlayerbot.PopulationMode", "");
        ai::PopulationMode mode = ai::PopulationMode::Legacy;
        if (!BotPopulationPolicy::ParseMode(modeText, mode))
        {
            sLog.outError("PLAYERBOT_CONFIG_ERROR file='%s' AiPlayerbot.PopulationMode='%s' is not RNDBOT, TESTBOT or MIX. Random bots will not start.",
                config.GetFilename().c_str(), modeText.c_str());
            enabled = false;
            return false;
        }

        if (mode != ai::PopulationMode::Legacy)
        {
            if (population.IsolationEnabled())
                sLog.outError("PLAYERBOT_POPULATION: PopulationMode=%s replaces RandomBotLoginAccountPrefixes, RandomBotCreateAccountPrefix and RandomBotPreservedAccountPrefixes.",
                    BotPopulationPolicy::ModeName(mode));

            uint32 rndbotAccounts = 0, testbotAccounts = 0, testbotCharacters = 0;
            if (!ReadRequiredPopulationValue(config, "AiPlayerbot.RndbotAccountCount", rndbotAccounts) ||
                !ReadRequiredPopulationValue(config, "AiPlayerbot.TestbotAccountCount", testbotAccounts) ||
                !ReadRequiredPopulationValue(config, "AiPlayerbot.TestbotCharacterCount", testbotCharacters))
            {
                enabled = false;
                return false;
            }

            uint32 rndbotPercent = mode == ai::PopulationMode::Rndbot ? 100u : 0u;
            if (mode == ai::PopulationMode::Mix &&
                !ReadRequiredPopulationValue(config, "AiPlayerbot.PopulationRndbotPercent", rndbotPercent))
            {
                enabled = false;
                return false;
            }
            if (rndbotPercent > 100)
            {
                sLog.outError("PLAYERBOT_POPULATION: PopulationRndbotPercent=%u is above 100, using 100.", rndbotPercent);
                rndbotPercent = 100;
            }

            population.rndbotAccountCount = rndbotAccounts;
            population.testbotAccountCount = testbotAccounts;
            population.testbotCharacterLimit = testbotCharacters;
            population.rndbotPercent = rndbotPercent;
            population.organicProgression = config.GetBoolDefault("AiPlayerbot.TestbotOrganicProgression", true);
            population.testbotNativeTaxi = config.GetBoolDefault("AiPlayerbot.TestbotNativeTaxi", true);
            population.testbotCreateBatch = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotCreateBatch", 0));
            populationLogInterval = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.PopulationLogInterval", 300)) * 1000u;

            std::string const testbotPrefix = config.GetStringDefault("AiPlayerbot.TestbotAccountPrefix", "TESTBOT");
            if (!population.ApplyMode(mode, testbotPrefix))
            {
                sLog.outError("PLAYERBOT_CONFIG_ERROR file='%s' PopulationMode=%s needs two different alphanumeric prefixes; RandomBotAccountPrefix='%s' TestbotAccountPrefix='%s'. Random bots will not start.",
                    config.GetFilename().c_str(), BotPopulationPolicy::ModeName(mode),
                    population.legacyPrefix.c_str(), testbotPrefix.c_str());
                enabled = false;
                return false;
            }

            if (uint64(testbotAccounts) * charactersPerBotAccount < testbotCharacters)
                sLog.outError("PLAYERBOT_POPULATION: TestbotAccountCount=%u holds only %llu characters; TestbotCharacterCount=%u will not be reached.",
                    testbotAccounts, static_cast<unsigned long long>(uint64(testbotAccounts) * charactersPerBotAccount), testbotCharacters);
            if (!population.organicProgression && mode != ai::PopulationMode::Rndbot)
                sLog.outError("PLAYERBOT_POPULATION: TestbotOrganicProgression=0. TESTBOT characters follow the normal random-bot level, teleport and quest rules.");

            sLog.outString("PLAYERBOT_POPULATION_MODE mode=%s rndbot_prefix=%s testbot_prefix=%s rndbot_percent=%u rndbot_accounts=%u testbot_accounts=%u testbot_characters=%u organic=%u native_taxi=%u",
                BotPopulationPolicy::ModeName(mode), population.legacyPrefix.c_str(), population.createPrefix.c_str(),
                population.OnlineQuota(ai::BotPopulation::Rndbot, 100), rndbotAccounts, testbotAccounts, testbotCharacters,
                population.OrganicApplies() ? 1u : 0u, population.CreatePopulationUsesNativeTaxi() ? 1u : 0u);
        }
    }

    // Staged TESTBOT inflow. Off unless explicitly enabled; when off nothing
    // in the login path changes. Wave layout is fixed when the manager first
    // loads it, so WaveCount/WaveSize changes need a restart.
    {
        testbotWave = ai::TestbotWaveConfig();
        testbotWave.enabled = config.GetBoolDefault("AiPlayerbot.TestbotWaveEnabled", false);
        testbotWave.waveCount = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotWaveCount", 10));
        testbotWave.waveSize = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotWaveSize", 1000));
        testbotWave.releaseLevel = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotWaveReleaseLevel", 8));
        testbotWave.releasePercent = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotWaveReleasePercent", 90));
        testbotWave.loginsPerMinute = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.TestbotWaveLoginsPerMinute", 400));
        if (testbotWave.enabled)
        {
            if (!testbotWave.Valid())
            {
                sLog.outError("PLAYERBOT_TESTBOT_WAVE disabled: invalid values count=%u size=%u release_level=%u release_percent=%u logins_per_minute=%u (count 1-64, release_percent 1-100, others > 0).",
                    testbotWave.waveCount, testbotWave.waveSize, testbotWave.releaseLevel,
                    testbotWave.releasePercent, testbotWave.loginsPerMinute);
                testbotWave.enabled = false;
            }
            else if (!population.MayCreateTestbots())
            {
                sLog.outError("PLAYERBOT_TESTBOT_WAVE disabled: PopulationMode=%s has no TESTBOT population (use TESTBOT or MIX).",
                    BotPopulationPolicy::ModeName(population.mode));
                testbotWave.enabled = false;
            }
            else if (asyncBotLogin)
            {
                sLog.outError("PLAYERBOT_TESTBOT_WAVE disabled: AsyncBotLogin=1. Only the RandomPlayerbotMgr login path is gated.");
                testbotWave.enabled = false;
            }
        }
        if (testbotWave.enabled)
            sLog.outString("PLAYERBOT_TESTBOT_WAVE_CONFIG count=%u size=%u release_level=%u release_percent=%u logins_per_minute=%u max_roster=%llu",
                testbotWave.waveCount, testbotWave.waveSize, testbotWave.releaseLevel, testbotWave.releasePercent,
                testbotWave.loginsPerMinute, static_cast<unsigned long long>(uint64(testbotWave.waveCount) * testbotWave.waveSize));
    }

    uint32 configuredAccountCount = 0;
    if (population.ModeConfigured())
    {
        // The factory walks create-prefix accounts 0..randomBotAccountCount-1.
        // In a population mode that is TESTBOT, sized to the character limit
        // (12 accounts for 100 bots). RNDBOT mode creates nothing.
        configuredAccountCount = population.TestbotAccountsNeeded(charactersPerBotAccount);
    }
    else if (!ReadRequiredPopulationValue(config, "AiPlayerbot.RandomBotAccountCount", configuredAccountCount))
    {
        enabled = false;
        return false;
    }

    uint32 const requiredAccountCount = maxRandomBots / charactersPerBotAccount +
        (maxRandomBots % charactersPerBotAccount ? 1u : 0u);

    randomBotAccountCount = population.AccountCountAfterRaise(
        configuredAccountCount, maxRandomBots, charactersPerBotAccount, randomBotAutoCreate);
    // A population mode sizes TESTBOT from TestbotCharacterCount, not from
    // MaxRandomBots, so the single-pool warnings below do not apply to it.
    if (!population.ModeConfigured() && !population.IsolationEnabled() && randomBotAutoCreate && configuredAccountCount < requiredAccountCount)
    {
        sLog.outString("PLAYERBOT_POPULATION: RandomBotAccountCount=%u cannot hold MaxRandomBots=%u; auto-create is enabled, so the effective account count is raised to %u.",
            configuredAccountCount, maxRandomBots, randomBotAccountCount);
    }
    else if (!population.ModeConfigured() && population.IsolationEnabled() && randomBotAutoCreate && configuredAccountCount < requiredAccountCount)
    {
        sLog.outError("PLAYERBOT_POPULATION: isolation is enabled, so RandomBotAccountCount stays %u and is not raised to %u.",
            configuredAccountCount, requiredAccountCount);
    }

    uint64 const botCapacity = uint64(randomBotAccountCount) * charactersPerBotAccount;
    sLog.outString("PLAYERBOT_POPULATION file='%s' min=%u max=%u configured_accounts=%u effective_accounts=%u character_capacity=%llu auto_create=%u",
        config.GetFilename().c_str(), minRandomBots, maxRandomBots,
        configuredAccountCount, randomBotAccountCount,
        static_cast<unsigned long long>(botCapacity), randomBotAutoCreate ? 1u : 0u);

    if (!population.ModeConfigured() && !randomBotAutoCreate && botCapacity < maxRandomBots)
        sLog.outError("PLAYERBOT_POPULATION: configured capacity is only %llu characters for a target of %u; enable RandomBotAutoCreate or add more bot accounts.",
            static_cast<unsigned long long>(botCapacity), maxRandomBots);
    deleteRandomBotAccounts = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotAccounts", false);
    randomBotGuildCount = config.GetIntDefault("AiPlayerbot.RandomBotGuildCount", 20);
    deleteRandomBotGuilds = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotGuilds", false);

    //arena
    randomBotArenaTeamCount = config.GetIntDefault("AiPlayerbot.RandomBotArenaTeamCount", 20);
    deleteRandomBotArenaTeams = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotArenaTeams", false);

    //cosmetics (by lidocain)
    randomBotShowCloak = config.GetBoolDefault("AiPlayerbot.RandomBotShowCloak", false);
    randomBotShowHelmet = config.GetBoolDefault("AiPlayerbot.RandomBotShowHelmet", false);

	//SPP switches
    enableGreet = config.GetBoolDefault("AiPlayerbot.EnableGreet", false);
	disableRandomLevels = config.GetBoolDefault("AiPlayerbot.DisableRandomLevels", false);
    instantRandomize = config.GetBoolDefault("AiPlayerbot.InstantRandomize", true);
    randomBotRandomPassword = config.GetBoolDefault("AiPlayerbot.RandomBotRandomPassword", true);
    playerbotsXPrate = config.GetFloatDefault("AiPlayerbot.XPRate", 1.0f);
    disableBotOptimizations = config.GetBoolDefault("AiPlayerbot.DisableBotOptimizations", false);
    disableActivityPriorities = config.GetBoolDefault("AiPlayerbot.DisableActivityPriorities", false);
    forceActiveWhenNearPlayer = config.GetBoolDefault("AiPlayerbot.ForceActiveWhenNearPlayer", false);
    limitCombatActivity = config.GetBoolDefault("AiPlayerbot.LimitCombatActivity", false);
    guildOrderAlwaysActive = config.GetBoolDefault("AiPlayerbot.GuildOrderAlwaysActive", true);
    botActiveAlone = config.GetIntDefault("AiPlayerbot.botActiveAlone", 10);
    diffWithPlayer = config.GetIntDefault("AiPlayerbot.DiffWithPlayer", 100);
    diffEmpty = config.GetIntDefault("AiPlayerbot.DiffEmpty", 200);
    RandombotsWalkingRPG = config.GetBoolDefault("AiPlayerbot.RandombotsWalkingRPG", false);
    RandombotsWalkingRPGInDoors = config.GetBoolDefault("AiPlayerbot.RandombotsWalkingRPG.InDoors", false);
    minEnchantingBotLevel = config.GetIntDefault("AiPlayerbot.minEnchantingBotLevel", 60);
    randombotStartingLevel = config.GetIntDefault("AiPlayerbot.randombotStartingLevel", 5);
    gearscorecheck = config.GetBoolDefault("AiPlayerbot.GearScoreCheck", false);
    levelCheck = config.GetIntDefault("AiPlayerbot.LevelCheck", 30);
	randomBotPreQuests = config.GetBoolDefault("AiPlayerbot.PreQuests", true);
    randomBotSayWithoutMaster = config.GetBoolDefault("AiPlayerbot.RandomBotSayWithoutMaster", false);
    randomBotInvitePlayer = config.GetBoolDefault("AiPlayerbot.RandomBotInvitePlayer", true);
    randomBotGroupNearby = config.GetBoolDefault("AiPlayerbot.RandomBotGroupNearby", true);
    randomBotRaidNearby = config.GetBoolDefault("AiPlayerbot.RandomBotRaidNearby", true);
    randomBotGuildNearby = config.GetBoolDefault("AiPlayerbot.RandomBotGuildNearby", true);
    inviteChat = config.GetBoolDefault("AiPlayerbot.InviteChat", true);
    botsSilent = config.GetBoolDefault("AiPlayerbot.BotsSilent", false);
    enableActionLog = config.GetBoolDefault("AiPlayerbot.EnableActionLog", false);
    behaviorTrace = config.GetBoolDefault("AiPlayerbot.BehaviorTrace", false);
    partyStallTrace = config.GetBoolDefault("AiPlayerbot.PartyStallTrace", false);
    behaviorTraceMap = config.GetIntDefault("AiPlayerbot.BehaviorTraceMap", 0);
    behaviorTraceX = config.GetFloatDefault("AiPlayerbot.BehaviorTraceX", -800.0f);
    behaviorTraceY = config.GetFloatDefault("AiPlayerbot.BehaviorTraceY", -530.0f);
    behaviorTraceRadius = std::max(1.0f, std::min(500.0f, config.GetFloatDefault("AiPlayerbot.BehaviorTraceRadius", 200.0f)));
    botLogFile = config.GetStringDefault("AiPlayerbot.BotLogFile", "bots.log");
    {
        std::string logsDir = sConfig.GetStringDefault("LogsDir");
        bool botLogDebug = config.GetBoolDefault("AiPlayerbot.BotLogDebug", false);
        BotLog::Instance().Initialize(botLogFile.c_str(), logsDir.c_str(), botLogDebug);
    }
    enableOffSpecStrategies = config.GetBoolDefault("AiPlayerbot.EnableOffSpecStrategies", true);
    useWanderAsDefaultFollowStrategy = config.GetBoolDefault("AiPlayerbot.UseWanderAsDefaultFollowStrategy", true);
    defaultFormation = config.GetStringDefault("AiPlayerbot.DefaultFormation", "near");

    guildMaxBotLimit = config.GetIntDefault("AiPlayerbot.GuildMaxBotLimit", 1000);

    ////////////////////////////
    enableBroadcasts = config.GetBoolDefault("AiPlayerbot.EnableBroadcasts", true);

    //broadcastChanceMaxValue is used in urand(1, broadcastChanceMaxValue) for broadcasts,
    //lowering it will increase the chance, setting it to 0 will disable broadcasts
    //for internal use, not intended to be change by the user
    broadcastChanceMaxValue = enableBroadcasts ? 30000 : 0;

    //all broadcast chances should be in range 1-broadcastChanceMaxValue, value of 0 will disable this particular broadcast
    //setting value to max does not guarantee the broadcast, as there are some internal randoms as well
    broadcastToGuildGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGuildGlobalChance", 30000);
    broadcastToWorldGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToWorldGlobalChance", 30000);
    broadcastToGeneralGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGeneralGlobalChance", 30000);
    broadcastToTradeGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToTradeGlobalChance", 30000);
    broadcastToLFGGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToLFGGlobalChance", 30000);
    broadcastToLocalDefenseGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToLocalDefenseGlobalChance", 30000);
    broadcastToWorldDefenseGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToWorldDefenseGlobalChance", 30000);
    broadcastToGuildRecruitmentGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGuildRecruitmentGlobalChance", 30000);
    broadcastToSayGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToSayGlobalChance", 30000);
    broadcastToYellGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToYellGlobalChance", 30000);

    // NO_BOT_YELL_20261018 - see BotYell.h
    botYellMode = config.GetIntDefault("AiPlayerbot.BotYellMode", 0);
    botYellReplyCooldown = config.GetIntDefault("AiPlayerbot.BotYellReplyCooldown", 60);
    botYellReplyGlobalMax = config.GetIntDefault("AiPlayerbot.BotYellReplyGlobalMax", 3);
    botYellReplyGlobalWindow = config.GetIntDefault("AiPlayerbot.BotYellReplyGlobalWindow", 10);

    broadcastChanceLootingItemPoor = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemPoor", 30);
    broadcastChanceLootingItemNormal = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemNormal", 300);
    broadcastChanceLootingItemUncommon = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemUncommon", 10000);
    broadcastChanceLootingItemRare = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemRare", 20000);
    broadcastChanceLootingItemEpic = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemEpic", 30000);
    broadcastChanceLootingItemLegendary = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemLegendary", 30000);
    broadcastChanceLootingItemArtifact = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemArtifact", 30000);

    broadcastChanceQuestAccepted = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestAccepted", 6000);
    broadcastChanceQuestUpdateObjectiveCompleted = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateObjectiveCompleted", 300);
    broadcastChanceQuestUpdateObjectiveProgress = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateObjectiveProgress", 300);
    broadcastChanceQuestUpdateFailedTimer = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateFailedTimer", 300);
    broadcastChanceQuestUpdateComplete = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateComplete", 1000);
    broadcastChanceQuestTurnedIn = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestTurnedIn", 10000);

    broadcastChanceKillNormal = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillNormal", 30);
    broadcastChanceKillElite = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillElite", 300);
    broadcastChanceKillRareelite = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillRareelite", 3000);
    broadcastChanceKillWorldboss = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillWorldboss", 20000);
    broadcastChanceKillRare = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillRare", 10000);
    broadcastChanceKillUnknown = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillUnknown", 100);
    broadcastChanceKillPet = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillPet", 10);
    broadcastChanceKillPlayer = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillPlayer", 30);

    broadcastChanceLevelupGeneric = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupGeneric", 20000);
    broadcastChanceLevelupTenX = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupTenX", 30000);
    broadcastChanceLevelupMaxLevel = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupMaxLevel", 30000);

    broadcastChanceSuggestInstance = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestInstance", 5000);
    broadcastChanceSuggestQuest = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestQuest", 10000);
    broadcastChanceSuggestGrindMaterials = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestGrindMaterials", 5000);
    broadcastChanceSuggestGrindReputation = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestGrindReputation", 5000);
    broadcastChanceSuggestSell = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSell", 300);
    broadcastChanceSuggestSomething = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSomething", 30000);

    broadcastChanceSuggestSomethingToxic = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSomethingToxic", 0);

    broadcastChanceSuggestToxicLinks = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestToxicLinks", 0);
    toxicLinksPrefix = config.GetStringDefault("AiPlayerbot.ToxicLinksPrefix", "gnomes");

    broadcastChanceSuggestThunderfury = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestThunderfury", 1);

    //does not depend on global chance
    broadcastChanceGuildManagement = config.GetIntDefault("AiPlayerbot.BroadcastChanceGuildManagement", 30000);
    ////////////////////////////

    toxicLinksRepliesChance = config.GetIntDefault("AiPlayerbot.ToxicLinksRepliesChance", 30); //0-100
    thunderfuryRepliesChance = config.GetIntDefault("AiPlayerbot.ThunderfuryRepliesChance", 40); //0-100
    guildRepliesRate = config.GetIntDefault("AiPlayerbot.GuildRepliesRate", 100); //0-100
    guildMaxResponders = config.GetIntDefault("AiPlayerbot.GuildMaxResponders", 4); //0 = unlimited
    partyInterjectionChance = config.GetIntDefault("AiPlayerbot.PartyInterjectionChance", 10); //0-100

    botAcceptDuelMinimumLevel = config.GetIntDefault("AiPlayerbot.BotAcceptDuelMinimumLevel", 10);
    // Duel watchdog (DuelWatchdog.h), seconds; 0 switches that check off.
    duelUnstartedTimeout = (uint32)std::max(0, config.GetIntDefault("AiPlayerbot.DuelUnstartedTimeout", 60));
    duelMaxDuration = (uint32)std::max(0, config.GetIntDefault("AiPlayerbot.DuelMaxDuration", 300));

    randomBotFormGuild = config.GetBoolDefault("AiPlayerbot.RandomBotFormGuild", true);

    boostFollow = config.GetBoolDefault("AiPlayerbot.BoostFollow", false);
    turnInRpg = config.GetBoolDefault("AiPlayerbot.TurnInRpg", false);
    shareTargets = config.GetBoolDefault("AiPlayerbot.ShareTargets", true);
    globalSoundEffects = config.GetBoolDefault("AiPlayerbot.GlobalSoundEffects", false);
    nonGmFreeSummon = config.GetBoolDefault("AiPlayerbot.NonGmFreeSummon", false);

    //SPP automation
    autoPickReward = config.GetStringDefault("AiPlayerbot.AutoPickReward", "no");
    autoEquipUpgradeLoot = config.GetBoolDefault("AiPlayerbot.AutoEquipUpgradeLoot", false);
    syncQuestWithPlayer = config.GetBoolDefault("AiPlayerbot.SyncQuestWithPlayer", false);
    syncQuestForPlayer = config.GetBoolDefault("AiPlayerbot.SyncQuestForPlayer", false);
    autoTrainSpells = config.GetStringDefault("AiPlayerbot.AutoTrainSpells", "no");
    autoPickTalents = config.GetStringDefault("AiPlayerbot.AutoPickTalents", "no");
    // Default ON for this core. cmangos learns class spells in
    // Player::learnClassLevelSpells; on vmangos that function is an empty stub
    // (Player.h), so without the trainer walk a bot never gets anything past its
    // level-1 starting spells (report 2026-09-05: a level-21 priest without Renew).
    autoLearnTrainerSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnTrainerSpells", true);
    autoLearnQuestSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnQuestSpells", false);
    autoLearnDroppedSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnDroppedSpells", false);
    autoDoQuests = config.GetBoolDefault("AiPlayerbot.AutoDoQuests", true);
    syncLevelWithPlayers = config.GetBoolDefault("AiPlayerbot.SyncLevelWithPlayers", false);
    syncLevelMaxAbove = config.GetIntDefault("AiPlayerbot.SyncLevelMaxAbove", 5);
    syncLevelNoPlayer = config.GetIntDefault("AiPlayerbot.SyncLevelNoPlayer", randombotStartingLevel);
    syncAltLevelToMaster = config.GetBoolDefault("AiPlayerbot.SyncAltLevelToMaster", false);
    tweakValue = config.GetIntDefault("AiPlayerbot.TweakValue", 0);
    talentsInPublicNote = config.GetBoolDefault("AiPlayerbot.TalentsInPublicNote", false);
    respawnModNeutral = config.GetFloatDefault("AiPlayerbot.RespawnModNeutral", 10.0f);
    respawnModHostile = config.GetFloatDefault("AiPlayerbot.RespawnModHostile", 5.0f);
    respawnModThreshold = config.GetIntDefault("AiPlayerbot.RespawnModThreshold", 10);
    respawnModMax = config.GetIntDefault("AiPlayerbot.RespawnModMax", 18);
    respawnModForPlayerBots = config.GetBoolDefault("AiPlayerbot.RespawnModForPlayerBots", false);
    respawnModForInstances = config.GetBoolDefault("AiPlayerbot.RespawnModForInstances", false);
    respawnModMinDelay = config.GetIntDefault("AiPlayerbot.RespawnModMinDelay", 120); // RESPAWN_FLOOR_20261019

    //LLM START
    llmEnabled = config.GetIntDefault("AiPlayerbot.LLMEnabled", 1);
    llmApiEndpoint = config.GetStringDefault("AiPlayerbot.LLMApiEndpoint", "http://127.0.0.1:5001/api/v1/generate");
    try {
        llmEndPointUrl = parseUrl(llmApiEndpoint);
    }
    catch (const std::invalid_argument& e) {
        sLog.outError("Unable to parse LLMApiEndpoint url: %s", e.what());
    }
    llmApiKey = config.GetStringDefault("AiPlayerbot.LLMApiKey", "");    
    llmApiJson = config.GetStringDefault("AiPlayerbot.LLMApiJson", "{ \"max_length\": 100, \"prompt\": \"[<pre prompt>]<context> <prompt> <post prompt>\"}");
    llmContextLength = config.GetIntDefault("AiPlayerbot.LLMContextLength", 4096);
    llmGenerationTimeout = config.GetIntDefault("AiPlayerbot.LLMGenerationTimeout", 30);
    llmMaxSimultaniousGenerations = config.GetIntDefault("AiPlayerbot.LLMMaxSimultaniousGenerations", 100);

    // LLM behavior director. Endpoint, api key and model fall back to the
    // chat LLM settings so nothing has to be configured twice.
    llmBehaviorEnabled = config.GetBoolDefault("AiPlayerbot.LlmBehavior.Enable", false);
    llmBehaviorLog = config.GetBoolDefault("AiPlayerbot.LlmBehavior.Log", true);
    {
        std::string const behaviorEndpoint = config.GetStringDefault("AiPlayerbot.LlmBehavior.Endpoint", "");

        llmBehaviorEndPointUrl = llmEndPointUrl;
        llmBehaviorApiKey = config.GetStringDefault("AiPlayerbot.LlmBehavior.ApiKey", behaviorEndpoint.empty() ? llmApiKey.c_str() : "");

        if (!behaviorEndpoint.empty())
        {
            try {
                llmBehaviorEndPointUrl = parseUrl(behaviorEndpoint);
            }
            catch (const std::invalid_argument& e) {
                sLog.outError("Unable to parse LlmBehavior.Endpoint url: %s", e.what());
                llmBehaviorEndPointUrl.hostname.clear();
            }
        }
    }
    // An empty value means "not set" for these three, the same as leaving
    // the line out.
    llmBehaviorModel = config.GetStringDefault("AiPlayerbot.LlmBehavior.Model", "");
    if (llmBehaviorModel.empty())
        llmBehaviorModel = config.GetStringDefault("AiPlayerbot.LLMModel", "");

    // Quest plan: the director offers native valid quest candidates and
    // accepts an ordered plan of up to MaxSteps of them. Off by default; with
    // it off nothing below changes.
    llmQuestPlanEnabled = config.GetBoolDefault("AiPlayerbot.LlmBehavior.QuestPlan.Enable", false);
    llmQuestPlanMaxSteps = std::min<uint32>(5, std::max<uint32>(1, config.GetIntDefault("AiPlayerbot.LlmBehavior.QuestPlan.MaxSteps", 5)));

    llmBehaviorApiJson = config.GetStringDefault("AiPlayerbot.LlmBehavior.ApiJson", "");
    if (llmBehaviorApiJson.empty())
    {
        // A plan of several steps does not fit in 80 tokens.
        if (llmQuestPlanEnabled)
            llmBehaviorApiJson = "{\"model\":\"<model>\",\"messages\":[{\"role\":\"system\",\"content\":\"<system>\"},{\"role\":\"user\",\"content\":\"<state>\"}],\"stream\":false,\"think\":false,\"format\":\"json\",\"options\":{\"temperature\":0.2,\"num_predict\":200}}";
        else
            llmBehaviorApiJson = "{\"model\":\"<model>\",\"messages\":[{\"role\":\"system\",\"content\":\"<system>\"},{\"role\":\"user\",\"content\":\"<state>\"}],\"stream\":false,\"think\":false,\"format\":\"json\",\"options\":{\"temperature\":0.2,\"num_predict\":80}}";
    }

    llmBehaviorSystemPrompt = config.GetStringDefault("AiPlayerbot.LlmBehavior.SystemPrompt", "");
    if (llmBehaviorSystemPrompt.empty() && llmQuestPlanEnabled)
        llmBehaviorSystemPrompt =
            "You advise one World of Warcraft bot on what to focus on next. The game AI does all the playing; you only state a preference. "
            "The user message is the bot's current state as JSON. quest_candidates are the only quests the game currently allows; each has an id and a kind "
            "(turn_in, objective or pickup), a distance in yards and a cluster: candidates in the same cluster are close together. "
            "Answer with exactly one JSON object and nothing else: "
            "{\"goal\": one of the values in candidates, "
            "\"plan\": an ordered list of up to 5 steps {\"id\": a quest_candidates id, \"kind\": that candidate's kind}, or an empty list, "
            "\"intent\": one of class_chain, cluster, turn_in, level_up, none, "
            "\"avoid_current_target\": true only if current_target has failed_moves above 0 and should be given up for now, otherwise false, "
            "\"ttl_sec\": how long the plan should last, 30 to 300}. "
            "Never use an id or kind that is not in quest_candidates. Hand in turn_in candidates early, keep class_quest candidates in the plan, "
            "put steps of the same cluster next to each other, and avoid repeating a goal that just failed.";
    else if (llmBehaviorSystemPrompt.empty())
        llmBehaviorSystemPrompt =
            "You advise one World of Warcraft bot on what to focus on next. The game AI does all the playing; you only state a preference. "
            "The user message is the bot's current state as JSON. Answer with exactly one JSON object and nothing else: "
            "{\"goal\": one of the values in candidates, \"preferred_quest\": the id of one quest from quests or 0, "
            "\"avoid_current_target\": true only if current_target has failed_moves above 0 and should be given up for now, otherwise false, "
            "\"ttl_sec\": how long the preference should last, 30 to 300}. "
            "Prefer handing in complete quests, selling or repairing when bags are full or durability is low, and avoid repeating a goal that just failed.";

    llmBehaviorConnectTimeout = config.GetIntDefault("AiPlayerbot.LlmBehavior.ConnectTimeout", 3);
    llmBehaviorTimeoutMs = config.GetIntDefault("AiPlayerbot.LlmBehavior.TimeoutMs", 8000);
    llmBehaviorUnavailableBackoffMin = config.GetIntDefault("AiPlayerbot.LlmBehavior.UnavailableBackoffMin", 30);
    llmBehaviorUnavailableBackoffMax = config.GetIntDefault("AiPlayerbot.LlmBehavior.UnavailableBackoffMax", 60);
    if (llmBehaviorUnavailableBackoffMax < llmBehaviorUnavailableBackoffMin)
        llmBehaviorUnavailableBackoffMax = llmBehaviorUnavailableBackoffMin;
    llmBehaviorGlobalMinRequestIntervalMs = config.GetIntDefault("AiPlayerbot.LlmBehavior.GlobalMinRequestIntervalMs", 5000);
    llmBehaviorMinDecisionInterval = config.GetIntDefault("AiPlayerbot.LlmBehavior.MinDecisionInterval", 60);
    llmBehaviorDecisionTtl = config.GetIntDefault("AiPlayerbot.LlmBehavior.DecisionTtl", 60);
    llmBehaviorDecisionTtlMax = config.GetIntDefault("AiPlayerbot.LlmBehavior.DecisionTtlMax", 300);
    llmBehaviorMaxConcurrentRequests = config.GetIntDefault("AiPlayerbot.LlmBehavior.MaxConcurrentRequests", 1);
    llmBehaviorMaxQueueSize = config.GetIntDefault("AiPlayerbot.LlmBehavior.MaxQueueSize", 16);
    llmBehaviorMaxQueueWait = config.GetIntDefault("AiPlayerbot.LlmBehavior.MaxQueueWait", 15);
    llmBehaviorIdleTriggerSeconds = config.GetIntDefault("AiPlayerbot.LlmBehavior.IdleTriggerSeconds", 60);
    llmBehaviorEvalInterval = config.GetIntDefault("AiPlayerbot.LlmBehavior.EvalInterval", 5);
    llmBehaviorTargetFailRetries = config.GetIntDefault("AiPlayerbot.LlmBehavior.TargetFailRetries", 4);
    llmBehaviorBagFullPercent = config.GetIntDefault("AiPlayerbot.LlmBehavior.BagFullPercent", 90);
    llmBehaviorDurabilityLowPercent = config.GetIntDefault("AiPlayerbot.LlmBehavior.DurabilityLowPercent", 25);
    llmBehaviorFailureBackoffMax = config.GetIntDefault("AiPlayerbot.LlmBehavior.FailureBackoffMax", 900);
    llmBehaviorFocusGuid = config.GetIntDefault("AiPlayerbot.LlmBehavior.FocusGuid", 0);

    if (llmBehaviorEnabled && (llmBehaviorEndPointUrl.hostname.empty() || llmBehaviorModel.empty()))
    {
        sLog.outError("AiPlayerbot.LlmBehavior.Enable is set but %s. LLM behavior stays off.",
            llmBehaviorModel.empty() ? "no model is configured (AiPlayerbot.LlmBehavior.Model or AiPlayerbot.LLMModel)" : "no usable endpoint is configured (AiPlayerbot.LlmBehavior.Endpoint or AiPlayerbot.LLMApiEndpoint)");
        llmBehaviorEnabled = false;
    }

    // MemPalace episodic/semantic conversation memory.
    memPalaceEnabled = config.GetBoolDefault("AiPlayerbot.MemPalaceEnabled", false);

    sLog.outString(
        "MEMPalace CONFIG DEBUG: rawEnabled='%s' parsedEnabled=%u",
        config.GetStringDefault("AiPlayerbot.MemPalaceEnabled", "<missing>").c_str(),
        memPalaceEnabled ? 1u : 0u);

    memPalaceApiEndpoint = config.GetStringDefault("AiPlayerbot.MemPalaceApiEndpoint", "http://127.0.0.1:8765/mcp");

    sLog.outString(
        "MEMPalace CONFIG DEBUG: endpoint='%s'",
        memPalaceApiEndpoint.c_str());
    try {
        memPalaceEndPointUrl = parseUrl(memPalaceApiEndpoint);
    }
    catch (const std::invalid_argument& e) {
        sLog.outError("Unable to parse MemPalaceApiEndpoint url: %s", e.what());
        memPalaceEnabled = false;
    }
    memPalaceToken = config.GetStringDefault("AiPlayerbot.MemPalaceToken", "");
    memPalaceTimeout = config.GetIntDefault("AiPlayerbot.MemPalaceTimeout", 3);
    memPalaceMaxResults = config.GetIntDefault("AiPlayerbot.MemPalaceMaxResults", 3);
    memPalaceMaxDistance = config.GetFloatDefault("AiPlayerbot.MemPalaceMaxDistance", 0.60f);
        
    
    llmPrePrompt = config.GetStringDefault("AiPlayerbot.LLMPrePrompt", "You are a roleplaying character in World of Warcraft: <expansion name>. Your name is <bot name>. The <other type> <other name> is speaking to you <channel name> and is an <other gender> <other race> <other class> of level <other level>. You are level <bot level> and play as a <bot gender> <bot race> <bot class> that is currently in <bot subzone> <bot zone>. Answer as a roleplaying character. Limit responses to 100 characters.");

    llmPreRpgPrompt = config.GetStringDefault("AiPlayerbot.LLMRpgPrompt", "In World of Warcraft: <expansion name> in <bot zone> <bot subzone> stands <bot type> <bot name> a level <bot level> <bot gender> <bot race> <bot class>."
        " Standing nearby is <unit type> <unit name> <unit subname> a level <unit level> <unit gender> <unit race> <unit faction> <unit class>. Answer as a roleplaying character. Limit responses to 100 characters.");



    llmPrompt = config.GetStringDefault("AiPlayerbot.LLMPrompt", "<receiver name>:<initial message>");
    llmPostPrompt = config.GetStringDefault("AiPlayerbot.LLMPostPrompt", "<sender name>:");

    llmResponseStartPattern = config.GetStringDefault("AiPlayerbot.LLMResponseStartPattern", R"(("text":\s*"))");
    llmResponseEndPattern = config.GetStringDefault("AiPlayerbot.LLMResponseEndPattern", R"(("|\b(?!<sender name>\b)(\w+):))");
    llmResponseDeletePattern = config.GetStringDefault("AiPlayerbot.LLMResponseDeletePattern", R"((\\n|<sender name>:|\\[^ ]+))");
    llmResponseSplitPattern = config.GetStringDefault("AiPlayerbot.LLMResponseSplitPattern", R"((\*.*?\*)|(\[.*?\])|(\'.*\')|([^\*\[\] ][^\*\[\]]+?[.?!]))");

    if (false) //Disable for release
    {
        sLog.outError("# AiPlayerbot.LLMResponseStartPattern = %s", llmResponseStartPattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseEndPattern = %s", llmResponseEndPattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseDeletePattern = %s", llmResponseDeletePattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseSplitPattern = %s", llmResponseSplitPattern.c_str());
    }

    try {
        std::regex pattern(llmResponseStartPattern);
    }
    catch (const std::regex_error& e) {        
        sLog.outError("Regex error in %s: %s", llmResponseStartPattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseEndPattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseEndPattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseDeletePattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseDeletePattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseSplitPattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseSplitPattern.c_str(), e.what());
    }

    llmGlobalContext = config.GetBoolDefault("AiPlayerbot.LLMGlobalContext", false);
    // BOT_CHAT_BUDGET_20261019: LLMBotToBotChatChance is no longer the switch
    // that turns every bot-to-bot reply off. BotChatBudget::Decide() allows a
    // reply in party and dungeon and refuses open-world and combat smalltalk.
    // LLMRpgAIChatChance stays a chance, but the default is off and the
    // trigger only fires for a real quest/repair/vendor reason.
    llmBotToBotChatChance = config.GetIntDefault("AiPlayerbot.LLMBotToBotChatChance", 0);
    llmRpgAIChatChance = config.GetIntDefault("AiPlayerbot.LLMRpgAIChatChance", 0);

    std::list<std::string> blockedChannels;
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.LLMBlockedReplyChannels", ""), blockedChannels);
    std::map<std::string, ChatChannelSource> sourceName;
    sourceName["guild"] = ChatChannelSource::SRC_GUILD;
    sourceName["world"] = ChatChannelSource::SRC_WORLD;
    sourceName["general"] = ChatChannelSource::SRC_GENERAL;
    sourceName["trade"] = ChatChannelSource::SRC_TRADE;
    sourceName["lfg"] = ChatChannelSource::SRC_LOOKING_FOR_GROUP;
    sourceName["ldefence"] = ChatChannelSource::SRC_LOCAL_DEFENSE;
    sourceName["wdefence"] = ChatChannelSource::SRC_WORLD_DEFENSE;
    sourceName["grecruitement"] = ChatChannelSource::SRC_GUILD_RECRUITMENT;
    sourceName["say"] = ChatChannelSource::SRC_SAY;
    sourceName["whisper"] = ChatChannelSource::SRC_WHISPER;
    sourceName["emote"] = ChatChannelSource::SRC_EMOTE;
    sourceName["temote"] = ChatChannelSource::SRC_TEXT_EMOTE;
    sourceName["yell"] = ChatChannelSource::SRC_YELL;
    sourceName["party"] = ChatChannelSource::SRC_PARTY;
    sourceName["raid"] = ChatChannelSource::SRC_RAID;

    for (auto& channelName : blockedChannels)
        llmBlockedReplyChannels.insert(sourceName[channelName]);

    {
        std::string promptsFile = config.GetStringDefault("AiPlayerbot.LLMDefaultPromptsFile", "llm_character_card");
        LoadLLMDefaultPrompts(promptsFile);
    }

    // Gear progression system
    gearProgressionSystemEnabled = config.GetBoolDefault("AiPlayerbot.GearProgressionSystem.Enable", false);

    // Gear progression phase
    for (uint8 phase = 0; phase < MAX_GEAR_PROGRESSION_LEVEL; phase++)
    {
        std::ostringstream os; os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << ".MinItemLevel";
        gearProgressionSystemItemLevels[phase][0] = config.GetIntDefault(os.str().c_str(), 9999999);
        os.str(""); os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << ".MaxItemLevel";
        gearProgressionSystemItemLevels[phase][1] = config.GetIntDefault(os.str().c_str(), 9999999);

        // Gear progression class
        for (uint8 cls = 1; cls < MAX_CLASSES; cls++)
        {
            // Gear progression spec
            for (uint8 spec = 0; spec < 4; spec++)
            {
                // Gear progression slot
                for (uint8 slot = 0; slot < SLOT_EMPTY; slot++)
                {
                    std::ostringstream os; os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << "." << std::to_string(cls) << "." << std::to_string(spec) << "." << std::to_string(slot);
                    gearProgressionSystemItems[phase][cls][spec][slot] = config.GetIntDefault(os.str().c_str(), -1);
                }
            }
        }
    }

    sLog.outString("Loading free bots.");
    selfBotLevel = BotSelfBotLevel(config.GetIntDefault("AiPlayerbot.SelfBotLevel", uint32(BotSelfBotLevel::GM_ONLY)));
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.ToggleAlwaysOnlineAccounts", ""), toggleAlwaysOnlineAccounts);
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.ToggleAlwaysOnlineChars", ""), toggleAlwaysOnlineChars);

    for (std::string& nm : toggleAlwaysOnlineAccounts)
        std::transform(nm.begin(), nm.end(), nm.begin(), toupper);

    for (std::string& nm : toggleAlwaysOnlineChars)
    {
        std::transform(nm.begin(), nm.end(), nm.begin(), tolower);
        nm[0] = toupper(nm[0]);
    }

    loadFreeAltBotAccounts();

    targetPosRecalcDistance = config.GetFloatDefault("AiPlayerbot.TargetPosRecalcDistance", 0.1f),

    sLog.outString("Loading area levels.");
    sTravelMgr.LoadAreaLevels();
    travelLevelGuard = config.GetBoolDefault("AiPlayerbot.TravelLevelGuard", true);
    travelLevelGuardMargin = config.GetIntDefault("AiPlayerbot.TravelLevelGuardMargin", 5);
    startZoneLockMaxLevel = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.StartZoneLockMaxLevel", 5));
    startZoneLockReturnTeleport = config.GetBoolDefault("AiPlayerbot.StartZoneLockReturnTeleport", true);
    sLog.outString("StartZoneLock: organic bots below level %u stay in their racial start area%s; return teleport %s.",
        startZoneLockMaxLevel, startZoneLockMaxLevel ? "" : " (disabled)", startZoneLockReturnTeleport ? "on" : "off");
    deathLoop.enabled = config.GetBoolDefault("AiPlayerbot.DeathLoop.Enable", true);
    deathLoop.deaths = config.GetIntDefault("AiPlayerbot.DeathLoop.Deaths", 5);
    deathLoop.radius = config.GetFloatDefault("AiPlayerbot.DeathLoop.Radius", 100.0f);
    deathLoop.clusterGapSeconds = config.GetIntDefault("AiPlayerbot.DeathLoop.ClusterGapMinutes", 30) * 60;
    deathLoop.avoidSeconds = config.GetIntDefault("AiPlayerbot.DeathLoop.AvoidMinutes", 30) * 60;
    deathLoop.avoidRadius = std::max(deathLoop.radius, config.GetFloatDefault("AiPlayerbot.DeathLoop.AvoidRadius", 150.0f));
    deathLoop.escalateDeaths = config.GetIntDefault("AiPlayerbot.DeathLoop.EscalateDeaths", 7);
    deathLoop.routeChecks = config.GetIntDefault("AiPlayerbot.DeathLoop.RouteChecks", 3);
    deathLoop.corpseGiveUpDeaths = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.DeathLoop.CorpseGiveUpDeaths", 3)); // DEATH_LOOP_CORPSE_GIVEUP_20261030
    deathLoop.weakNoPull = config.GetBoolDefault("AiPlayerbot.DeathLoop.WeakNoPull", true); // DEATH_LOOP_WEAK_NO_PULL_20261030
    deathLoop.weakNoPullDurability = (uint32)std::min<int32>(100, std::max<int32>(0, config.GetIntDefault("AiPlayerbot.DeathLoop.WeakNoPullDurability", 20)));
    repairCheckLog = config.GetBoolDefault("AiPlayerbot.RepairCheckLog", true); // REPAIR_CHECK_DIAG_20261030
    // FACILITY_TRAVEL_LIMIT_20261030
    facilityTravel.enabled = config.GetBoolDefault("AiPlayerbot.FacilityTravel.Enable", true);
    facilityTravel.maxLevel = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.FacilityTravel.MaxLevel", 10));
    facilityTravel.maxDistance = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.FacilityTravel.MaxDistance", 1500.0f));
    facilityTravel.backoffSeconds = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.FacilityTravel.BackoffMinutes", 10)) * 60;
    // TESTBOT_LEVELING_V1_20261031: second facility tier above MaxLevel.
    facilityTravel.highLevelMaxLevel = (uint32)std::max<int32>(0, config.GetIntDefault("AiPlayerbot.FacilityTravel.HighLevelMaxLevel", 30));
    facilityTravel.highLevelMaxDistance = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.FacilityTravel.HighLevelMaxDistance", 3000.0f));
    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): organic TESTBOT leveling pace.
    {
        auto& t = testbotLeveling;
        auto u = [this](char const* key, int32 def) { return (uint32)std::max<int32>(0, config.GetIntDefault(key, def)); };
        auto pct = [&u](char const* key, int32 def) { return std::min<uint32>(100, u(key, def)); };
        t.enabled = config.GetBoolDefault("AiPlayerbot.TestbotLeveling.Enable", true);
        t.watchdog = config.GetBoolDefault("AiPlayerbot.TestbotLeveling.Watchdog", true);
        t.watchdogRepeats = u("AiPlayerbot.TestbotLeveling.WatchdogRepeats", 4);
        t.watchdogMinSeconds = u("AiPlayerbot.TestbotLeveling.WatchdogMinSeconds", 300);
        t.watchdogProgressYards = std::max(5.0f, config.GetFloatDefault("AiPlayerbot.TestbotLeveling.WatchdogProgressYards", 40.0f));
        t.watchdogNearYards = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.TestbotLeveling.WatchdogNearYards", 120.0f));
        t.blacklistSeconds = u("AiPlayerbot.TestbotLeveling.BlacklistMinutes", 30) * 60;
        t.blacklistMaxSeconds = std::max(t.blacklistSeconds, u("AiPlayerbot.TestbotLeveling.BlacklistMaxMinutes", 240) * 60);
        t.routeDeaths = u("AiPlayerbot.TestbotLeveling.RouteDeaths", 2);
        t.routeDeathWindowSeconds = u("AiPlayerbot.TestbotLeveling.RouteDeathWindowMinutes", 60) * 60;
        t.greySkip = config.GetBoolDefault("AiPlayerbot.TestbotLeveling.GreySkip", true);
        t.greyQuestMinDiff = std::max<uint32>(1, u("AiPlayerbot.TestbotLeveling.GreyQuestMinDiff", 6));
        t.greyQuestTravelMaxDistance = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.TestbotLeveling.GreyQuestTravelMaxDistance", 600.0f));
        t.greyQuestKeepPermille = std::min<uint32>(1001, u("AiPlayerbot.TestbotLeveling.GreyQuestKeepPermille", 500));
        t.greyCompleteDropFreeSlots = std::min<uint32>(20, u("AiPlayerbot.TestbotLeveling.GreyCompleteDropFreeSlots", 3)); // V1b
        t.followerLeave = config.GetBoolDefault("AiPlayerbot.TestbotLeveling.FollowerLeave", true);
        t.followerLeaveLevelDiff = u("AiPlayerbot.TestbotLeveling.FollowerLeaveLevelDiff", 3);
        t.followerLeaveCompleteQuests = u("AiPlayerbot.TestbotLeveling.FollowerLeaveCompleteQuests", 2);
        t.followerRejoinSeconds = u("AiPlayerbot.TestbotLeveling.FollowerRejoinMinutes", 20) * 60;
        t.pullGuard = config.GetBoolDefault("AiPlayerbot.TestbotLeveling.PullGuard", true);
        t.maxPullLevelDiff = config.GetIntDefault("AiPlayerbot.TestbotLeveling.MaxPullLevelDiff", 2);
        t.maxAdds = u("AiPlayerbot.TestbotLeveling.MaxAdds", 1);
        t.addRadius = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.TestbotLeveling.AddRadius", 15.0f));
        t.restHealthPct = pct("AiPlayerbot.TestbotLeveling.RestHealthPct", 60);
        t.restManaPct = pct("AiPlayerbot.TestbotLeveling.RestManaPct", 40);
        t.restMaxSeconds = u("AiPlayerbot.TestbotLeveling.RestMaxSeconds", 120); // V1b
        t.deathsPerHour = u("AiPlayerbot.TestbotLeveling.DeathsPerHour", 4);
        t.cautiousSeconds = u("AiPlayerbot.TestbotLeveling.CautiousMinutes", 30) * 60;
        t.cautiousMaxPullLevelDiff = config.GetIntDefault("AiPlayerbot.TestbotLeveling.CautiousMaxPullLevelDiff", 0);
        t.cautiousMaxAdds = u("AiPlayerbot.TestbotLeveling.CautiousMaxAdds", 0);
        t.cautiousRestHealthPct = pct("AiPlayerbot.TestbotLeveling.CautiousRestHealthPct", 80);
        t.cautiousRestManaPct = pct("AiPlayerbot.TestbotLeveling.CautiousRestManaPct", 60);
        t.logIntervalSeconds = u("AiPlayerbot.TestbotLeveling.LogIntervalSeconds", 60);
        sLog.outString("TestbotLeveling %s: %s; watchdog %s (%u picks/%u s, blacklist %u-%u min, route deaths %u), grey skip %s (quest diff %u, near %.0f yd), "
            "grey complete drop at <=%u free slots, follower leave %s (+%u lvl / %u complete, rejoin %u min), pull guard %s (+%d lvl, %u adds/%.0f yd, rest %u%%/%u%% max %u s), deaths/h %u -> cautious %u min, "
            "facility tier 2 up to level %u within %.0f yd.",
            ai::testbot_leveling::Marker, t.enabled ? "on" : "off", t.watchdog ? "on" : "off", t.watchdogRepeats, t.watchdogMinSeconds,
            t.blacklistSeconds / 60, t.blacklistMaxSeconds / 60, t.routeDeaths, t.greySkip ? "on" : "off", t.greyQuestMinDiff, t.greyQuestTravelMaxDistance,
            t.greyCompleteDropFreeSlots, t.followerLeave ? "on" : "off", t.followerLeaveLevelDiff, t.followerLeaveCompleteQuests, t.followerRejoinSeconds / 60,
            t.pullGuard ? "on" : "off", t.maxPullLevelDiff, t.maxAdds, t.addRadius, t.restHealthPct, t.restManaPct, t.restMaxSeconds, t.deathsPerHour, t.cautiousSeconds / 60,
            facilityTravel.highLevelMaxLevel, facilityTravel.highLevelMaxDistance);
    }
    // FACILITY_VISIT_20261030
    facilityVisitFocus = config.GetBoolDefault("AiPlayerbot.FacilityVisit.Focus", true);
    facilityVisitLog = config.GetBoolDefault("AiPlayerbot.FacilityVisit.Log", true);
    sLog.outString("FacilityTravel: organic bots up to level %u search optional facilities within %.0f yd, back-off %u min%s.",
        facilityTravel.maxLevel, facilityTravel.maxDistance, facilityTravel.backoffSeconds / 60,
        (facilityTravel.enabled && facilityTravel.maxDistance > 0.0f) ? "" : " (disabled)");
    if (deathLoop.deaths < 2)
        deathLoop.enabled = false;
    // ENV_HAZARD_ENDPOINT_20261020
    envHazardAvoidEnable = config.GetBoolDefault("AiPlayerbot.EnvHazardAvoid.Enable", false);
    envHazardAvoidMargin = std::max(0.0f, std::min(5.0f, config.GetFloatDefault("AiPlayerbot.EnvHazardAvoid.Margin", 1.0f)));
    envHazardAvoidLog = config.GetBoolDefault("AiPlayerbot.EnvHazardAvoid.Log", false);
    sLog.outString("EnvHazardAvoid: %s, margin %.1f yd, log %s.", envHazardAvoidEnable ? "on" : "off",
        envHazardAvoidMargin, envHazardAvoidLog ? "on" : "off");
    // TRAVEL_DEADLOCK_RECOVERY_20261024
    travelDeadlockRecovery = config.GetBoolDefault("AiPlayerbot.TravelDeadlockRecovery", false);
    sLog.outString("TravelDeadlockRecovery: %s.", travelDeadlockRecovery ? "on" : "off");
    // ORGANIC_DIAG_M6_20261025
    organicQuestDiag = config.GetBoolDefault("AiPlayerbot.OrganicQuestDiag", false);
    sLog.outString("OrganicQuestDiag: %s.", organicQuestDiag ? "on" : "off");
    // TRAVEL_GRAPH_REPAIR_20261031: read before LoadMobLevelGrid (route grid) and the travel graph.
    {
        auto& r = routeSafety;
        auto u = [this](char const* key, int32 def) { return (uint32)std::max<int32>(0, config.GetIntDefault(key, def)); };
        r.enabled = config.GetBoolDefault("AiPlayerbot.RouteSafety.Enable", true);
        r.mobMargin = u("AiPlayerbot.RouteSafety.MobMargin", 10);
        r.guardMargin = u("AiPlayerbot.RouteSafety.GuardMargin", 5);
        r.minSpawns = std::max<uint32>(1, u("AiPlayerbot.RouteSafety.MinSpawns", 5));
        r.densify = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.RouteSafety.DensifyYards", 50.0f));
        r.arrivalRadius = std::max(100.0f, config.GetFloatDefault("AiPlayerbot.RouteSafety.ArrivalRadius", 600.0f));
        r.graveyardTrapRadius = std::max(0.0f, config.GetFloatDefault("AiPlayerbot.RouteSafety.GraveyardTrapRadius", 120.0f));
        r.destinationNodeRange = std::max(100.0f, config.GetFloatDefault("AiPlayerbot.RouteSafety.DestinationNodeRange", 1000.0f));
        r.logIntervalSeconds = u("AiPlayerbot.RouteSafety.LogIntervalSeconds", 300);

        auto& g = graphRepair;
        g.enabled = config.GetBoolDefault("AiPlayerbot.TravelGraphRepair.Enable", true);
        g.coverage = config.GetBoolDefault("AiPlayerbot.TravelGraphRepair.Coverage", true);
        g.persist = config.GetBoolDefault("AiPlayerbot.TravelGraphRepair.Persist", false);
        g.dockRadius = std::min(100.0f, std::max(5.0f, config.GetFloatDefault("AiPlayerbot.TravelGraphRepair.DockRadius", 40.0f)));
        g.coverRadius = std::max(50.0f, config.GetFloatDefault("AiPlayerbot.TravelGraphRepair.CoverRadius", 300.0f));
        g.mergeRadius = std::max(10.0f, config.GetFloatDefault("AiPlayerbot.TravelGraphRepair.MergeRadius", 150.0f));
        g.linkRadius = std::min(2000.0f, std::max(100.0f, config.GetFloatDefault("AiPlayerbot.TravelGraphRepair.LinkRadius", 1500.0f)));
        g.linkCount = std::max<uint32>(1, u("AiPlayerbot.TravelGraphRepair.LinkCount", 8));
        g.connectRadius = std::min(4000.0f, std::max(g.linkRadius, config.GetFloatDefault("AiPlayerbot.TravelGraphRepair.ConnectRadius", 2500.0f)));
        g.connectAttempts = std::min<uint32>(200, u("AiPlayerbot.TravelGraphRepair.ConnectAttempts", 32));
        g.dropUnconnected = config.GetBoolDefault("AiPlayerbot.TravelGraphRepair.DropUnconnected", true);

        sLog.outString("RouteSafety (%s): %s; autonomous open-world bots avoid walk links with mobs > L+%u or a hostile guard >= L+%u, "
            "vessel hops judged by arrival (%.0f yd), graveyard traps within %.0f yd. TravelGraphRepair: %s (coverage %s, %s).",
            ai::route_safety::Marker(), r.enabled ? "on" : "off", r.mobMargin, r.guardMargin, r.arrivalRadius, r.graveyardTrapRadius,
            g.enabled ? "on" : "off", g.coverage ? "on" : "off", g.persist ? "persist" : "runtime only");
    }
    sTravelMgr.LoadMobLevelGrid();
    sLog.outString("Loading spellIds.");
    ChatHelper::PopulateSpellNameList();
    ItemUsageValue::PopulateProfessionReagentIds();
    ItemUsageValue::PopulateSoldByVendorItemIds();
    ItemUsageValue::PopulateReagentItemIdsForCraftableItemIds();

    PlayerbotFactory::Init();
    sRandomItemMgr.Init();
    sPlayerbotTextMgr.LoadBotTexts();
    sPlayerbotTextMgr.LoadBotTextChance();
    sPlayerbotHelpMgr.LoadBotHelpTexts();

    LoadTalentSpecs();

    if (sPlayerbotAIConfig.autoDoQuests)
    {
        sLog.outString("Loading Quest Detail Data...");
        sTravelMgr.LoadQuestTravelTable();
    }

    sLog.outString("Loading named locations...");
    sRandomPlayerbotMgr.LoadNamedLocations();

    if (sPlayerbotAIConfig.randomBotJoinBG)
        sRandomPlayerbotMgr.LoadBattleMastersCache();

    sLog.outString("---------------------------------------");
    sLog.outString("        AI Playerbot initialized       ");
    sLog.outString("---------------------------------------");
    sLog.outString();

    return true;
}

void PlayerbotAIConfig::AddRandomBotAccount(uint32 id)
{
    std::unique_lock<std::shared_mutex> lock(randomBotAccountMutex);
    AddRandomBotAccountLocked(id);
}

void PlayerbotAIConfig::AddRandomBotAccountLocked(uint32 id) const
{
    if (randomBotAccountIds.insert(id).second)
        randomBotAccounts.push_back(id);
    nonRandomBotAccounts.erase(id);
}

bool PlayerbotAIConfig::IsInRandomAccountList(uint32 id) const
{
    {
        std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
        if (randomBotAccountIds.count(id))
            return true;
        if (nonRandomBotAccounts.count(id))
            return false;
    }

    // Slow path: classify the username against the configured login prefixes.
    // Cache result either way. Query off the lock so a map-thread miss does
    // not block the hot read path.
    auto qr = LoginDatabase.PQuery("SELECT username FROM account WHERE id = %u", id);
    std::string username;
    if (qr)
        username = qr->Fetch()[0].GetCppString();

    std::unique_lock<std::shared_mutex> lock(randomBotAccountMutex);
    if (randomBotAccountIds.count(id))
        return true;
    if (nonRandomBotAccounts.count(id))
        return false;

    if (!username.empty())
        ClassifyBotAccountLocked(id, username);
    else
        nonRandomBotAccounts.insert(id);
    return randomBotAccountIds.count(id) != 0;
}

void PlayerbotAIConfig::ClassifyBotAccountLocked(uint32 id, const std::string& username) const
{
    if (!id || username.empty())
        return;

    if (population.IsPreservedAccount(username))
        preservedBotAccountIds.insert(id);
    if (population.OrganicApplies() && population.IsCreateAccount(username))
        organicBotAccountIds.insert(id);
    if (population.IsCreateAccount(username))
        createBotAccountIds.insert(id);
    switch (population.PopulationOfAccount(username))
    {
        case ai::BotPopulation::Rndbot: rndbotPopulationAccountIds.insert(id); break;
        case ai::BotPopulation::Testbot: testbotPopulationAccountIds.insert(id); break;
        default: break;
    }
    if (population.IsLoginAccount(username))
        AddRandomBotAccountLocked(id);
    else
        nonRandomBotAccounts.insert(id);
}

void PlayerbotAIConfig::NoteBotAccount(uint32 id, const std::string& username)
{
    std::unique_lock<std::shared_mutex> lock(randomBotAccountMutex);
    ClassifyBotAccountLocked(id, username);
}

bool PlayerbotAIConfig::AllowsArtificialProgress(uint32 accountId, uint32 guid) const
{
    (void)guid;
    // ProtectedBotGuids stays a maintenance belt. Preservation and the
    // organic create-prefix are the only progression locks, and only
    // after isolation is explicitly configured.
    if (!population.IsolationEnabled())
        return true;
    if (!accountId)
        return false;

    {
        std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
        if (preservedBotAccountIds.count(accountId) || organicBotAccountIds.count(accountId))
            return false;
        if (randomBotAccountIds.count(accountId) || nonRandomBotAccounts.count(accountId) ||
            createBotAccountIds.count(accountId))
            return true;
    }

    // One classification per unknown account, then the sets above answer.
    IsInRandomAccountList(accountId);
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    return preservedBotAccountIds.count(accountId) == 0 && organicBotAccountIds.count(accountId) == 0;
}

bool PlayerbotAIConfig::AllowsRandomizeOrRelevel(uint32 accountId, uint32 guid) const
{
    // Protected GUIDs, preserved accounts and the organic create-prefix
    // population share this denial. Pinning is not part of it.
    return AllowsArtificialProgress(accountId, guid);
}

bool PlayerbotAIConfig::IsOrganicCreateBotAccount(uint32 accountId) const
{
    if (!accountId || !population.OrganicApplies())
        return false;

    {
        std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
        if (organicBotAccountIds.count(accountId))
            return true;
        if (randomBotAccountIds.count(accountId) || nonRandomBotAccounts.count(accountId) ||
            createBotAccountIds.count(accountId) || preservedBotAccountIds.count(accountId))
            return false;
    }

    // Same one-time classification as AllowsArtificialProgress.
    IsInRandomAccountList(accountId);
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    return organicBotAccountIds.count(accountId) != 0;
}

bool PlayerbotAIConfig::IsPreservedBotAccount(uint32 id) const
{
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    return preservedBotAccountIds.count(id) != 0;
}

bool PlayerbotAIConfig::IsCreateBotAccount(uint32 id) const
{
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    return createBotAccountIds.count(id) != 0;
}

ai::BotPopulation PlayerbotAIConfig::PopulationOfAccountId(uint32 accountId) const
{
    if (!accountId)
        return ai::BotPopulation::None;

    {
        std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
        if (testbotPopulationAccountIds.count(accountId))
            return ai::BotPopulation::Testbot;
        if (rndbotPopulationAccountIds.count(accountId))
            return ai::BotPopulation::Rndbot;
        if (randomBotAccountIds.count(accountId) || nonRandomBotAccounts.count(accountId))
            return ai::BotPopulation::None;
    }

    // One username lookup for an account nobody classified yet.
    IsInRandomAccountList(accountId);
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    if (testbotPopulationAccountIds.count(accountId))
        return ai::BotPopulation::Testbot;
    if (rndbotPopulationAccountIds.count(accountId))
        return ai::BotPopulation::Rndbot;
    return ai::BotPopulation::None;
}

bool PlayerbotAIConfig::UsesNativeTaxi(uint32 accountId) const
{
    // Only the create (TESTBOT) population in a population mode. The global
    // RandomBotNativeTaxi switch keeps working on its own in HasCheat and
    // the factory, exactly as before.
    if (!population.ModeConfigured() || !population.CreatePopulationUsesNativeTaxi())
        return false;
    return PopulationOfAccountId(accountId) == ai::BotPopulation::Testbot;
}

uint32 PlayerbotAIConfig::PopulationAccountCount(ai::BotPopulation value) const
{
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    switch (value)
    {
        case ai::BotPopulation::Rndbot: return uint32(rndbotPopulationAccountIds.size());
        case ai::BotPopulation::Testbot: return uint32(testbotPopulationAccountIds.size());
        default: return 0;
    }
}

std::vector<uint32> PlayerbotAIConfig::CopyRandomBotAccountIds() const
{
    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    return std::vector<uint32>(randomBotAccountIds.begin(), randomBotAccountIds.end());
}

void PlayerbotAIConfig::LoadPopulationAccounts()
{
    if (!population.IsolationEnabled() || populationAccountsLoaded)
        return;
    populationAccountsLoaded = true;

    std::vector<std::string> prefixes = population.EffectiveLoginPrefixes();
    auto addUnique = [&](const std::string& prefix)
    {
        if (!BotPopulationPolicy::IsSafePrefix(prefix))
            return;
        for (const std::string& existing : prefixes)
        {
            if (BotPopulationPolicy::EqualPrefix(existing, prefix))
                return;
        }
        prefixes.push_back(prefix);
    };
    for (const std::string& prefix : population.preservedPrefixes)
        addUnique(prefix);
    addUnique(population.EffectiveCreatePrefix());
    // A population mode also classifies the RNDBOT accounts that do not log
    // in, so accounts and characters can be reported per population.
    // ClassifyBotAccountLocked still admits only login prefixes to the pool.
    if (population.ModeConfigured())
        addUnique(population.legacyPrefix);

    if (population.ModeConfigured() && !population.MayCreateTestbots())
    {
        sLog.outString("PLAYERBOT_POPULATION: mode %s creates no characters; %s accounts are classified but stay offline.",
            BotPopulationPolicy::ModeName(population.mode), population.EffectiveCreatePrefix().c_str());
    }
    else if (!population.IsLoginAccount(population.EffectiveCreatePrefix() + "0"))
    {
        sLog.outError("PLAYERBOT_POPULATION: create prefix '%s' is not a login prefix. New characters will be created but not logged in.",
            population.EffectiveCreatePrefix().c_str());
    }

    for (const std::string& prefix : prefixes)
    {
        if (!BotPopulationPolicy::IsSafePrefix(prefix))
        {
            sLog.outError("PLAYERBOT_POPULATION: ignoring unsafe account prefix '%s'", prefix.c_str());
            continue;
        }

        // One query per prefix, not per character. The digit-boundary check
        // below drops accidental LIKE hits such as RNDBOTX.
        auto result = LoginDatabase.PQuery(
            "SELECT id, username FROM account WHERE LOWER(username) LIKE LOWER('%s%%')",
            prefix.c_str());
        if (!result)
            continue;

        do
        {
            Field* fields = result->Fetch();
            const uint32 id = fields[0].GetUInt32();
            const std::string username = fields[1].GetCppString();
            if (!BotPopulationPolicy::MatchesAccountPrefix(username, prefix))
                continue;
            NoteBotAccount(id, username);
        }
        while (result->NextRow());
    }

    std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
    sLog.outString("PLAYERBOT_POPULATION isolation=1 login_accounts=%u preserved_accounts=%u organic_accounts=%u create_prefix=%s organic=%u",
        uint32(randomBotAccountIds.size()), uint32(preservedBotAccountIds.size()),
        uint32(organicBotAccountIds.size()), population.EffectiveCreatePrefix().c_str(),
        population.OrganicApplies() ? 1u : 0u);
    if (population.ModeConfigured())
    {
        sLog.outString("PLAYERBOT_POPULATION_ACCOUNTS mode=%s rndbot_accounts=%u rndbot_configured=%u rndbot_login=%u testbot_accounts=%u testbot_configured=%u testbot_login=%u",
            BotPopulationPolicy::ModeName(population.mode),
            uint32(rndbotPopulationAccountIds.size()), population.rndbotAccountCount,
            population.PopulationMayLogin(ai::BotPopulation::Rndbot) ? 1u : 0u,
            uint32(testbotPopulationAccountIds.size()), population.testbotAccountCount,
            population.PopulationMayLogin(ai::BotPopulation::Testbot) ? 1u : 0u);
        if (population.rndbotAccountCount && rndbotPopulationAccountIds.size() != population.rndbotAccountCount)
            sLog.outError("PLAYERBOT_POPULATION: found %u %s accounts, RndbotAccountCount is %u. Nothing is created or deleted to match.",
                uint32(rndbotPopulationAccountIds.size()), population.legacyPrefix.c_str(), population.rndbotAccountCount);
    }
}

bool PlayerbotAIConfig::IsFreeAltBot(uint32 guid)
{
    for (auto bot : freeAltBots)
        if (bot.second == guid)
            return true;

    return false;
}

bool PlayerbotAIConfig::IsInRandomQuestItemList(uint32 id)
{
    return find(randomBotQuestItems.begin(), randomBotQuestItems.end(), id) != randomBotQuestItems.end();
}

bool PlayerbotAIConfig::IsInPvpProhibitedZone(uint32 id)
{
	return find(pvpProhibitedZoneIds.begin(), pvpProhibitedZoneIds.end(), id) != pvpProhibitedZoneIds.end();
}

std::string PlayerbotAIConfig::GetValue(std::string name)
{
    std::ostringstream out;

    if (name == "GlobalCooldown")
        out << globalCoolDown;
    else if (name == "ReactDelay")
        out << reactDelay;

    else if (name == "SightDistance")
        out << sightDistance;
    else if (name == "SpellDistance")
        out << spellDistance;
    else if (name == "ReactDistance")
        out << reactDistance;
    else if (name == "GrindDistance")
        out << grindDistance;
    else if (name == "LootDistance")
        out << lootDistance;
    else if (name == "FleeDistance")
        out << fleeDistance;

    else if (name == "CriticalHealth")
        out << criticalHealth;
    else if (name == "LowHealth")
        out << lowHealth;
    else if (name == "MediumHealth")
        out << mediumHealth;
    else if (name == "AlmostFullHealth")
        out << almostFullHealth;
    else if (name == "LowMana")
        out << lowMana;

    else if (name == "IterationsPerTick")
        out << iterationsPerTick;

    return out.str();
}

void PlayerbotAIConfig::SetValue(std::string name, std::string value)
{
    std::istringstream out(value, std::istringstream::in);

    if (name == "GlobalCooldown")
        out >> globalCoolDown;
    else if (name == "ReactDelay")
        out >> reactDelay;

    else if (name == "SightDistance")
        out >> sightDistance;
    else if (name == "SpellDistance")
        out >> spellDistance;
    else if (name == "ReactDistance")
        out >> reactDistance;
    else if (name == "GrindDistance")
        out >> grindDistance;
    else if (name == "LootDistance")
        out >> lootDistance;
    else if (name == "FleeDistance")
        out >> fleeDistance;

    else if (name == "CriticalHealth")
        out >> criticalHealth;
    else if (name == "LowHealth")
        out >> lowHealth;
    else if (name == "MediumHealth")
        out >> mediumHealth;
    else if (name == "AlmostFullHealth")
        out >> almostFullHealth;
    else if (name == "LowMana")
        out >> lowMana;

    else if (name == "IterationsPerTick")
        out >> iterationsPerTick;
}

void PlayerbotAIConfig::loadFreeAltBotAccounts()
{
    bool allCharsOnline = (selfBotLevel == BotSelfBotLevel::ALWAYS_ACTIVE);

    freeAltBots.clear();

    auto results = LoginDatabase.PQuery("SELECT username, id FROM account where username not like '%s%%'", randomBotAccountPrefix.c_str());
    if (results)
    {
        do
        {
            bool accountToggle = false;

            Field* fields = results->Fetch();
            std::string accountName = fields[0].GetString();
            uint32 accountId = fields[1].GetUInt32();

            // Never treat a bot population account as a player alt. The SQL
            // excludes only the legacy prefix; TESTBOT would otherwise qualify
            // once that prefix is no longer the one in the NOT LIKE clause.
            if (population.IsManagedAccount(accountName))
                continue;

            if (std::find(toggleAlwaysOnlineAccounts.begin(), toggleAlwaysOnlineAccounts.end(), accountName) != toggleAlwaysOnlineAccounts.end())
                accountToggle = true;

            auto result = CharacterDatabase.PQuery("SELECT name, guid FROM characters WHERE account = '%u'", accountId);
            if (!result)
                continue;

            do
            {
                bool charToggle = false;

                Field* fields = result->Fetch();
                std::string charName = fields[0].GetString();
                uint32 guid = fields[1].GetUInt32();

                BotAlwaysOnline always = BotAlwaysOnline(sRandomPlayerbotMgr.GetValue(guid, "always"));

                if (always == BotAlwaysOnline::DISABLED_BY_COMMAND)
                    continue;

                if (std::find(toggleAlwaysOnlineChars.begin(), toggleAlwaysOnlineChars.end(), charName) != toggleAlwaysOnlineChars.end())
                    charToggle = true;

                bool thisCharAlwaysOnline = allCharsOnline;

                if (accountToggle || charToggle)
                    thisCharAlwaysOnline = !thisCharAlwaysOnline;

                if ((thisCharAlwaysOnline && always != BotAlwaysOnline::DISABLED_BY_COMMAND) || always == BotAlwaysOnline::ACTIVE)
                {
                    sLog.outString("Enabling always online for %s", charName.c_str());
                    freeAltBots.push_back(std::make_pair(accountId, guid));
                }

            } while (result->NextRow());


        } while (results->NextRow());
    }
}

std::string PlayerbotAIConfig::GetTimestampStr()
{
    time_t t = time(nullptr);
    tm* aTm = localtime(&t);
    //       YYYY   year
    //       MM     month (2 digits 01-12)
    //       DD     day (2 digits 01-31)
    //       HH     hour (2 digits 00-23)
    //       MM     minutes (2 digits 00-59)
    //       SS     seconds (2 digits 00-59)
    char buf[20];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", aTm);

    return std::string(buf);
}

bool PlayerbotAIConfig::openLog(std::string fileName, char const* mode, bool haslog)
{
    if (!haslog && !hasLog(fileName))
        return false;

    auto logFileIt = logFiles.find(fileName);
    if (logFileIt == logFiles.end())
    {
        logFiles.insert(make_pair(fileName, std::make_pair(nullptr, false)));
        logFileIt = logFiles.find(fileName);
    }

    FILE* file = logFileIt->second.first;
    bool fileOpen = logFileIt->second.second;

    if (fileOpen) //close log file
        fclose(file);

    std::string m_logsDir = sConfig.GetStringDefault("LogsDir");
    if (!m_logsDir.empty())
    {
        if ((m_logsDir.at(m_logsDir.length() - 1) != '/') && (m_logsDir.at(m_logsDir.length() - 1) != '\\'))
            m_logsDir.append("/");
    }


    file = fopen((m_logsDir + fileName).c_str(), mode);

    // fopen fails whenever the logs directory does not exist yet, which on a
    // fresh install it usually does not. This used to mark the file open all the
    // same and return true, so log() fetched a null handle back out of the map
    // and handed it to fputs. That is a segfault on the very first bot event -
    // during startup, which makes it read as "the server dies on boot" rather
    // than "a log file could not be opened".
    if (!file)
    {
        sLog.outError("Could not open bot log file %s%s (%s). Logging to it is off for this run.",
            m_logsDir.c_str(), fileName.c_str(), strerror(errno));

        logFileIt->second.first = nullptr;
        logFileIt->second.second = false;

        return false;
    }

    logFileIt->second.first = file;
    logFileIt->second.second = true;

    return true;
}

void PlayerbotAIConfig::log(std::string fileName, const char* line)
{
    if (!line)
        return;

    std::lock_guard<std::mutex> guard(m_logMtx);

    if (!isLogOpen(fileName))
        if (!openLog(fileName, "a"))
            return;

    FILE* file = logFiles.find(fileName)->second.first;
    if (!file)
        return;
    if (!file)
        return;

    fputs(line, file);
    fputc('\n', file);
    fflush(file);

    fflush(stdout);
}

void PlayerbotAIConfig::logf(std::string fileName, const char* format, ...)
{
    if (!format)
        return;

    std::lock_guard<std::mutex> guard(m_logMtx);

    if (!isLogOpen(fileName))
        if (!openLog(fileName, "a"))
            return;

    FILE* file = logFiles.find(fileName)->second.first;

    va_list ap;
    va_start(ap, format);
    vfprintf(file, format, ap);
    va_end(ap);
    fputc('\n', file);
    fflush(file);

    fflush(stdout);
}

void PlayerbotAIConfig::logEvent(PlayerbotAI* ai, std::string eventName, std::string info1, std::string info2)
{
    if (hasLog("bot_events.csv"))
    {
        Player* bot = ai->GetBot();

        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
        out << bot->GetName() << ",";
        out << eventName << ",";
        out << std::fixed << std::setprecision(2);
        WorldPosition(bot).printWKT(out);

        out << std::to_string(bot->getRace()) << ",";
        out << std::to_string(bot->getClass()) << ",";
        float subLevel = ai->GetLevelFloat();

        out << subLevel << ",";

        out << "\"" << info1 << "\",";
        out << "\"" << info2 << "\"";

        log("bot_events.csv", out.str().c_str());
    }
};

void PlayerbotAIConfig::logEvent(PlayerbotAI* ai, std::string eventName, ObjectGuid guid, std::string info2)
{
    std::string info1 = "";

    Unit* victim;
    if (guid)
    {
        victim = ai->GetUnit(guid);
        if (victim)
            info1 = victim->GetName();
    }

    logEvent(ai, eventName, info1, info2);
};

bool PlayerbotAIConfig::CanLogAction(PlayerbotAI* ai, std::string actionName, bool isExecute, std::string lastActionName)
{
    bool forRpg = (actionName.find("rpg") == 0) && ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT);

    if (!forRpg)
    {
        if (isExecute && !ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
            return false;

        if (!isExecute && !ai->HasStrategy("debug action", BotState::BOT_STATE_NON_COMBAT))
            return false;

        if ((lastActionName == actionName) && (actionName == "melee"))
        {
            return false;
        }
    }

    return std::find(debugFilter.begin(), debugFilter.end(), actionName) == debugFilter.end();
}

void PlayerbotAIConfig::LoadTalentSpecs()
{
    sLog.outString("Loading TalentSpecs");

    uint32 maxSpecLevel = 0;

    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        classSpecs[cls] = ClassSpecs(1 << (cls - 1));
        for (uint32 spec = 0; spec < MAX_LEVEL; ++spec)
        {
            std::ostringstream os; os << "AiPlayerbot.PremadeSpecName." << cls << "." << spec;
            std::string specName = config.GetStringDefault(os.str().c_str(), "");
            if (!specName.empty())
            {
                std::ostringstream os; os << "AiPlayerbot.PremadeSpecProb." << cls << "." << spec;
                int probability = config.GetIntDefault(os.str().c_str(), 100);

                TalentPath talentPath(spec, specName, probability);

                for (uint32 level = 10; level <= 100; level++)
                {
                    std::ostringstream os; os << "AiPlayerbot.PremadeSpecLink." << cls << "." << spec << "." << level;
                    std::string specLink = config.GetStringDefault(os.str().c_str(), "");
                    specLink = specLink.substr(0, specLink.find("#", 0));
                    specLink = specLink.substr(0, specLink.find(" ", 0));

                    if (!specLink.empty())
                    {
                        if (maxSpecLevel < level)
                            maxSpecLevel = level;

                        std::ostringstream out;

                        //Ignore bad specs.
                        if (!classSpecs[cls].baseSpec.CheckTalentLink(specLink, &out))
                        {
                            sLog.outErrorDb("Error with premade spec link: %s", specLink.c_str());
                            sLog.outErrorDb("%s", out.str().c_str());
                            continue;
                        }

                        TalentSpec linkSpec(&classSpecs[cls].baseSpec, specLink);

                        if (!linkSpec.CheckTalents(TalentSpec::LeveltoPoints(level), &out))
                        {
                            sLog.outErrorDb("Error with premade spec: %s", specLink.c_str());
                            sLog.outErrorDb("%s", out.str().c_str());
                            continue;
                        }


                        talentPath.talentSpec.push_back(linkSpec);
                    }

                    {
                        //Glyphs

                        using GlyphPriority = std::pair<std::string, uint32>;
                        using GlyphPriorityList = std::vector<GlyphPriority>;
                        using GlyphPriorityLevelMap = std::unordered_map<uint32, GlyphPriorityList>;
                        using GlyphPrioritySpecMap = std::unordered_map<uint32, GlyphPriorityLevelMap>;

                        std::ostringstream os; os << "AiPlayerbot.PremadeSpecGlyp." << cls << "." << spec << "." << level;

                        std::string glyphList = config.GetStringDefault(os.str().c_str(), "");
                        glyphList = glyphList.substr(0, glyphList.find("#", 0));
                        boost::trim_right(glyphList);

                        if (!glyphList.empty())
                        {
                            Tokens premadeSpecGlyphs = Qualified::getMultiQualifiers(glyphList, ",");

                            for (auto& glyph : premadeSpecGlyphs)
                            {
                                Tokens tokens = Qualified::getMultiQualifiers(glyph, "|");
                                std::string glyphName = "Glyph of " + tokens[0];
                                uint32 talentId = tokens.size() > 1 ? stoi(tokens[1]) : 0;

                                bool glyphFound = false;
                                for (auto& itemId : sRandomItemMgr.GetGlyphs(1 << (cls - 1)))
                                {
                                    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

                                    if (!proto)
                                        continue;

                                    if (proto->Name1 == glyphName)
                                    {
                                        glyphPriorityMap[cls][spec][level].push_back(std::make_pair(itemId, talentId));
                                        glyphFound = true;
                                        break;
                                    }
                                }

                                if (!glyphFound)
                                {
                                    sLog.outError("%s is not found for class %d (spec %d level %d)", glyphName.c_str(), cls, spec, level);
                                }

                            }
                        }
                    }
                }

                //Only add paths that have atleast 1 spec.
                if (talentPath.talentSpec.size() > 0)
                    classSpecs[cls].talentPath.push_back(talentPath);
            }
        }
    }

    if (classSpecs[1].talentPath.empty())
        sLog.outErrorDb("No premade specs found!!");
    else
    {
        if (maxSpecLevel < DEFAULT_MAX_LEVEL && randomBotMaxLevel < DEFAULT_MAX_LEVEL)
            sLog.outErrorDb("!!!!!!!!!!! randomBotMaxLevel and the talentspec levels are below this expansions max level. Please check if you have the correct config file!!!!!!");

    }
}

void PlayerbotAIConfig::LoadLLMDefaultPrompts(const std::string& fileName)
{
    std::ifstream file(fileName);
    if (!file.is_open())
    {
        sLog.outString("LLM default prompts file '%s' not found or unreadable.", fileName.c_str());
        return;
    }

    std::string line;
    uint32 loaded = 0;

    std::string likePattern = std::string("manual saved string::llmdefaultprompt>%");
    CharacterDatabase.escape_string(likePattern);

    while (std::getline(file, line))
    {
        boost::trim(line);
        if (line.empty() || line.front() == '#')
            continue;

        size_t delim = line.find("::");
        if (delim == std::string::npos)
        {
            sLog.outError("LLM prompts file '%s' contains invalid line (missing '::'): %s", fileName.c_str(), line.c_str());
            continue;
        }

        std::string name = line.substr(0, delim);
        std::string text = line.substr(delim + 2);
        boost::trim(name);
        boost::trim(text);

        if (name.empty())
        {
            sLog.outError("LLM prompts file '%s' contains empty name: %s", fileName.c_str(), line.c_str());
            continue;
        }

        auto result = CharacterDatabase.PQuery("SELECT guid FROM characters WHERE name = '%s' LIMIT 1", name.c_str());
        if (!result)
        {
            sLog.outError("Character '%s' not found in characters DB while loading '%s'.", name.c_str(), fileName.c_str());
            continue;
        }

        Field* fields = result->Fetch();
        uint32 guid = fields[0].GetUInt32();

        CharacterDatabase.PExecute(
            "DELETE FROM `ai_playerbot_db_store` WHERE `guid` = '%u' AND `key` = '%s' AND `value` LIKE '%s'",
            guid, "value", likePattern.c_str());

        std::string dbValue = std::string("manual saved string::llmdefaultprompt>") + text;
        CharacterDatabase.escape_string(dbValue);

        CharacterDatabase.PExecute(
            "INSERT INTO `ai_playerbot_db_store` (`guid`, `preset`, `key`, `value`) VALUES ('%u', '%s', '%s', '%s')",
            guid, "", "value", dbValue.c_str());

        ++loaded;
    }

    sLog.outString("Loaded %u LLM character personalities from %s", loaded, fileName.c_str());
}

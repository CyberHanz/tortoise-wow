#pragma once

#include <shared_mutex>
#include <set>
#include <unordered_set>
#include <vector>
#include "BotPopulationPolicy.h"
using BotPopulationPolicy = ai::BotPopulationPolicy;
#include "TestbotWaveSchedule.h"
#include "QuestScriptItemSource.h" // QUEST_SCRIPT_ITEM_SOURCE_20261108
#include "Config/Config.h"
#include "Talentspec.h"
#include "SharedDefines.h"
#include "SystemConfig.h"
#include "DeathLoopGuard.h"
#include "FacilityTravelLimit.h" // FACILITY_TRAVEL_LIMIT_20261030
#include "TestbotLeveling.h" // TESTBOT_LEVELING_V1_20261031
#include "RouteSafety.h" // TRAVEL_GRAPH_REPAIR_20261031

class Player;
class PlayerbotMgr;
class ChatHandler;

#if PLATFORM == PLATFORM_WINDOWS
inline std::string _D_AIPLAYERBOT_CONFIG = "aiplayerbot.conf";
#else
inline std::string _D_AIPLAYERBOT_CONFIG = SYSCONFDIR "aiplayerbot.conf";
#endif

enum class BotCheatMask : uint32
{
    none = 0,
    taxi = 1 << 0,
    gold = 1 << 1,
    health = 1 << 2,
    mana = 1 << 3,
    power = 1 << 4,
    item = 1 << 5,
    cooldown = 1 << 6,
    repair = 1 << 7,
    movespeed = 1 << 8,
    attackspeed = 1 << 9,
    breath = 1 << 10,
    glyph = 1 << 11,
    quest = 1 << 12,    
    maxMask = 1 << 13
};

enum class BotAutoLogin : uint32
{
    DISABLED = 0,
    LOGIN_ALL_WITH_MASTER = 1,
    LOGIN_ONLY_ALWAYS_ACTIVE = 2
};

enum class BotSelfBotLevel : uint32
{
    DISABLED = 0,
    GM_ONLY = 1,
    ACTIVE_BY_COMMAND = 2,
    ALWAYS_ALLOWED = 3,
    ACTIVE_BY_LOGIN = 4, 
    ALWAYS_ACTIVE = 5
};

enum class BotAlwaysOnline : uint32
{
    DISABLED = 0,
    ACTIVE = 1,
    DISABLED_BY_COMMAND = 2
};

enum class BotLoginCriteriaType : uint8
{
    RACECLASS = 0,
    LEVEL = 1,
    RANGE_TO_PLAYER = 2,
    MAX_LOGIN_CRITERIA = 3
};

#define MAX_GEAR_PROGRESSION_LEVEL 6

class ConfigAccess
{
private:
    std::string m_filename;
    std::string m_envVarPrefix;
    std::unordered_map<std::string, std::string> m_entries; // keys are converted to lower case.  values cannot be.

public:
    std::vector<std::string> GetValues(const std::string& name) const;
    std::mutex m_configLock;
};

struct ParsedUrl {
    std::string hostname;
    std::string path;
    int port;
    bool https;
};

//GlyphPrioritySpecMap[specId][level] = {{glyphItemId, prereqTalentSpell}};
using GlyphPriority = std::pair<uint32, uint32>;
using GlyphPriorityList = std::vector<GlyphPriority>;
using GlyphPriorityLevelMap = std::unordered_map<uint32, GlyphPriorityList>;
using GlyphPrioritySpecMap = std::unordered_map<uint32, GlyphPriorityLevelMap>;

class PlayerbotAIConfig
{
public:
    PlayerbotAIConfig();
    static PlayerbotAIConfig& instance()
    {
        static PlayerbotAIConfig instance;
        return instance;
    }

public:
    bool Initialize();
    bool IsInRandomAccountList(uint32 id) const;
    bool PopulationIsolationEnabled() const { return population.IsolationEnabled(); }
    bool ExplicitPopulationPurgeAllowed() const { return population.ExplicitPurgeAllowed(); }
    std::string BotCreateAccountPrefix() const { return population.EffectiveCreatePrefix(); }
    bool AllowsArtificialProgress(uint32 accountId, uint32 guid) const;
    bool AllowsRandomizeOrRelevel(uint32 accountId, uint32 guid) const;
    bool IsPreservedBotAccount(uint32 id) const;
    bool IsCreateBotAccount(uint32 id) const;
    // Organic create-prefix account (TestbotOrganicProgression): the TESTBOT
    // population that levels by itself. False for RNDBOT, preserved and
    // player accounts, and whenever organic progression does not apply.
    bool IsOrganicCreateBotAccount(uint32 id) const;
    // Population of a bot account in a PopulationMode (RNDBOT, TESTBOT, or
    // none for players). One username lookup per unknown account.
    ai::BotPopulation PopulationOfAccountId(uint32 accountId) const;
    // Cache-only. Unknown accounts are not classified here, so a buy check
    // never queries the database. Real players, RNDBOTs and AHBot are not
    // in testbotPopulationAccountIds.
    bool AllowsAuctionBuy(uint32 accountId) const
    {
        if (testbotAllowAuctionBuy || !accountId)
            return true;
        std::shared_lock<std::shared_mutex> lock(randomBotAccountMutex);
        return testbotPopulationAccountIds.count(accountId) == 0;
    }
    // TestbotNativeTaxi / organic TESTBOT: no taxi cheat, no factory taxi nodes.
    bool UsesNativeTaxi(uint32 accountId) const;
    uint32 PopulationAccountCount(ai::BotPopulation value) const;
    void NoteBotAccount(uint32 id, const std::string& username);
    void LoadPopulationAccounts();
    std::vector<uint32> CopyRandomBotAccountIds() const;
    void AddRandomBotAccount(uint32 id);
    bool IsFreeAltBot(uint32 guid);
    // ProtectedBotGuids: characters that bot maintenance (bulk deletion,
    // purge, reset, account cleanup) must never delete or reset. Gameplay is
    // not affected - see AiPlayerbot.ProtectedBotGuids in the config.
    bool IsProtectedBot(uint32 guidLow) const { return protectedBotGuids.find(guidLow) != protectedBotGuids.end(); }
    bool IsFreeAltBot(Player* player) {return IsFreeAltBot(player->GetGUIDLow());}
    bool IsInRandomQuestItemList(uint32 id);
	bool IsInPvpProhibitedZone(uint32 id);

    bool enabled;
    // mod-playerbots caps how many bots one account may .add; the dungeon-clear
    // test runner reads it to size its parties. Zero keeps that gate open, the
    // same default mod-playerbots ships.
    uint32 maxAddedBots = 0;
    // mod-playerbots rest threshold: mana percent above which a bot counts as
    // rested. Their shipped default.
    uint32 highMana = 65;
    // mod-playerbots gear ceiling for auto-equip; 0 is their shipped default
    // and means unlimited, which is also the only behaviour this tree has.
    uint32 autoGearScoreLimit = 0;
    uint32 autoGearQualityLimit = 0;  // like autoGearScoreLimit: 0 = no cap (mod-dungeon-clear reads it for its test sidecar)
    bool allowGuildBots;
    bool allowMultiAccountAltBots;
    uint32 pathFailureRetryMs = 3000;
    // MOVEMENT_LIFECYCLE_20261001: movement lifecycle (priority waits,
    // duplicate-move detection, keep valid non-combat splines running) and the
    // bounded, PathFinder-validated partial fallback that replaces the blind
    // synthetic end point. 0 restores the previous behaviour of each part.
    bool movementLifecycle = true;
    bool movementPartialFallback = true;
    float movementPartialFallbackMaxLength = 40.0f;
    // BOT_STEEP_SLOPES_C1_20261002: bots without a client do not plan paths
    // across NAV_STEEP_SLOPES. Handed to the core PathFinder whenever
    // Initialize() reads the config; 0 keeps the previous behaviour.
    bool excludeSteepSlopes = false;
    // SWIM_TERRAIN_GUARD_20261026: bot swim shortcuts check the ADT floor and
    // native WMO liquid in PathInfo and the module's swim steps.
    bool organicSwimTerrainGuard = true;
    // NAV_UNSTUCK_20261015: navmesh-island rescue for random bots (NavUnstuck.h).
    bool navUnstuckEnabled = false;
    bool navUnstuckDryRun = true;
    uint32 navUnstuckMaxPerMinute = 10;
    uint32 failedActionRetryBase = 250, failedActionRetryMax = 2000;
    uint32 failedActionCacheTtl = 30000, failedActionCacheMaxEntries = 64;
    // RPG_REPEAT_GUARD_20261122 (RpgRepeatGuard.h): seconds; 0 = off.
    uint32 rpgRevisitDelay = 300, rpgMaxIdleTime = 30;
    // TRAVEL_PROGRESS_20261122 (TravelProgress.h): 0 = off.
    uint32 travelProgressMaxExtensions = 6;
    uint32 globalCoolDown, reactDelay, maxWaitForMove, expireActionTime, dispelAuraDuration, passiveDelay, repeatDelay,
        errorDelay, rpgDelay, sitDelay, returnDelay, lootDelay, valueCacheCleanupInterval, memoryTelemetryInterval;
    float sightDistance, spellDistance, reactDistance, grindDistance, lootDistance, groupMemberLootDistance, groupMemberLootDistanceWithActiveMaster,
        gatheringDistance, groupMemberGatheringDistance, groupMemberGatheringDistanceWithActiveMaster, shootDistance,
        fleeDistance, tooCloseDistance, meleeDistance, followDistance, raidFollowDistance, wanderMinDistance, wanderMaxDistance, whisperDistance, contactDistance,
        aoeRadius, rpgDistance, targetPosRecalcDistance, farDistance, healDistance, healDistanceBg, aggroDistance, proximityDistance, maxFreeMoveDistance, freeMoveDelay, walkDistance;
    uint32 criticalHealth, lowHealth, mediumHealth, almostFullHealth;
    uint32 lowMana, mediumMana;

    uint32 openGoSpell;
    bool randomBotAutologin;
    BotAutoLogin botAutologin;
    std::string randomBotMapsAsString;
    std::vector<uint32> randomBotMaps;
    std::list<uint32> randomBotQuestItems;
    mutable std::list<uint32> randomBotAccounts;
    std::list<uint32> randomBotSpellIds;
    std::list<uint32> randomBotQuestIds;
    std::list<uint32> immuneSpellIds;
    std::list<std::pair<uint32, uint32>> freeAltBots;
    std::list<std::string> toggleAlwaysOnlineAccounts;
    std::list<std::string> toggleAlwaysOnlineChars;
    bool enableRandomTeleports;
    bool enableMinimalMove;
    uint32 randomBotTeleportDistance;
    bool randomBotTeleportNearPlayer;
    uint32 transportTeleportType;
    uint32 randomBotTeleportNearPlayerMaxAmount;
    float randomBotTeleportNearPlayerMaxAmountRadius;
    uint32 randomBotTeleportMinInterval, randomBotTeleportMaxInterval;
    uint32 randomGearMaxLevel;
    uint32 randomGearMaxDiff;
    bool randomGearUpgradeEnabled;
    bool randomBotFactoryOnce;
    bool randomBotPersistentLocation;
    bool randomGearTabards;
    bool randomGearTabardsReplaceGuild;
    bool randomGearTabardsUnobtainable;
    float randomGearTabardsChance;
    std::list<uint32> randomGearBlacklist;
    std::list<uint32> randomGearWhitelist;
    bool randomGearProgression;
    float randomGearLoweringChance;
    bool rollBadItemsWithPlayer;
    float randomBotMaxLevelChance;
    float randomBotRpgChance;
    float usePotionChance;
    float attackEmoteChance;
    bool randomBotAutoCreate;
    uint32 minRandomBots, maxRandomBots;
    uint32 randomBotUpdateInterval, randomBotCountChangeMinInterval, randomBotCountChangeMaxInterval;
    bool randomBotTimedLogout, randomBotTimedOffline;
    uint32 minRandomBotInWorldTime, maxRandomBotInWorldTime;
    uint32 minRandomBotRandomizeTime, maxRandomBotRandomizeTime;
    uint32 minRandomBotChangeStrategyTime, maxRandomBotChangeStrategyTime;
    uint32 minRandomBotReviveTime, maxRandomBotReviveTime;
    uint32 minRandomBotPvpTime, maxRandomBotPvpTime;
    uint32 randomBotsMaxLoginsPerInterval;
    uint32 randomBotLoginDbQueueLimit;
    uint32 randomBotsPerInterval;
    uint32 minRandomBotsPriceChangeInterval, maxRandomBotsPriceChangeInterval;
    //Auction house settings
    bool shouldQueryAHListingsOutsideOfAH;
    std::list<uint32> ahOverVendorItemIds;
    std::list<uint32> vendorOverAHItemIds;
    bool botCheckAllAuctionListings;
    // AiPlayerbot.TestbotAllowAuctionBuy. Off: classified TESTBOT accounts
    // cannot bid or buy. On: those accounts buy as before. Read again by
    // .rndbot reload. Selling is not affected.
    bool testbotAllowAuctionBuy = false;
    // DISABLE_PROFESSIONS_20261104: AiPlayerbot.DisableProfessions. On: autonomous bots (no human
    // master) do no profession activity (see DisableProfessions.h). Default off.
    bool disableProfessions = false;
    // QUEST_SCRIPT_ITEM_SOURCE_20261108 (QuestScriptItemSource.h):
    // AiPlayerbot.QuestScriptItemSources = "npc:item[:option],..." (npcs whose
    // C++ script gives a quest item through gossip) and
    // AiPlayerbot.SkipQuestsWithoutItemSource (default on). Data, not code.
    std::vector<ai::quest_script_item::Source> questScriptItemSources;
    bool skipQuestsWithoutItemSource = true;
    // Source entry for this npc and item (item 0 = any item of the npc), or nullptr.
    ai::quest_script_item::Source const* QuestScriptItemSourceFor(uint32 npcEntry, uint32 itemId = 0) const
    {
        for (ai::quest_script_item::Source const& source : questScriptItemSources)
            if (source.npcEntry == npcEntry && (!itemId || source.itemId == itemId))
                return &source;
        return nullptr;
    }
    bool botsSaveEpics;
    //
    bool randomBotJoinLfg;
    bool logRandomBotJoinLfg;
    bool randomBotJoinBG;
    bool randomBotAutoJoinBG;
    uint32 randomBotBracketCount;
    bool randomBotLoginAtStartup;
    uint32 randomBotTeleLevel;
    bool logInGroupOnly, logValuesPerTick;
    bool fleeingEnabled;
    bool summonAtInnkeepersEnabled;
    std::string combatStrategies, nonCombatStrategies, reactStrategies, deadStrategies;
    std::string randomBotCombatStrategies, randomBotNonCombatStrategies, randomBotReactStrategies, randomBotDeadStrategies;
    uint32 randomBotMinLevel, randomBotMaxLevel;
    float randomChangeMultiplier;
    std::string premadeLevelSpec[MAX_CLASSES][10][91]; //lvl 10 - 100
    uint32 classRaceProbabilityTotal;
    uint32 classRaceProbability[MAX_CLASSES][MAX_RACES];
    bool useFixedClassRaceCounts;
    using ClassRacePair = std::pair<uint8, uint8>;
    std::map<ClassRacePair, uint32> fixedClassRaceCounts;
    uint32 levelProbability[PLAYER_STRONG_MAX_LEVEL + 1];   // see levelBucket in PlayerbotLoginMgr.h
    ClassSpecs classSpecs[MAX_CLASSES];
    GlyphPrioritySpecMap glyphPriorityMap[MAX_CLASSES];
    bool gearProgressionSystemEnabled;
    uint32 gearProgressionSystemItemLevels[MAX_GEAR_PROGRESSION_LEVEL][2];
    int32 gearProgressionSystemItems[MAX_GEAR_PROGRESSION_LEVEL][MAX_CLASSES][4][SLOT_EMPTY];
    std::string commandPrefix, commandSeparator;
    std::string randomBotAccountPrefix;
    // Character names that stay online and are never teleported away.
    // Resolved to guids by RandomPlayerbotMgr, which has the database.
    std::list<std::string> pinnedBotNames;
    BotPopulationPolicy population;
    // Low guids from AiPlayerbot.ProtectedBotGuids (maintenance safety only).
    std::set<uint32> protectedBotGuids;

    // Bots per team a battleground may fill while no real player is queuing for
    // that bracket, keyed by BattleGroundTypeId. Deliberately below the
    // template maximum so a player who queues later drops into the running
    // match rather than starting a second one. Empty means no cap.
    std::map<uint32, uint32> bgBotTeamCap;

    // -1 when the type is not listed at all, otherwise the configured number.
    // Zero is meaningful: it switches the battleground off for bots entirely,
    // which is what a map disabled by the client patch needs.
    // How many battleground instances of one type and bracket bots may keep
    // running at once while nobody real is waiting. Was hardcoded to 1, which
    // took Warsong from 400 matches a day down to 12.
    uint32 bgMaxInstancesPerBracket;
    int32 GetBgBotTeamCap(uint32 bgTypeId) const
    {
        auto it = bgBotTeamCap.find(bgTypeId);
        return it == bgBotTeamCap.end() ? -1 : (int32)it->second;
    }
    uint32 randomBotAccountCount;
    // PLAYERBOT_POPULATION_ONLINE interval in ms (AiPlayerbot.PopulationLogInterval, seconds). 0 = off.
    uint32 populationLogInterval = 300000;
    // AiPlayerbot.TestbotWave*: staged TESTBOT inflow. Off by default.
    // Wave 1 is the only wave at activation. Each next wave waits until
    // releasePercent of that previous wave, online and offline, is at
    // releaseLevel. Login batches cannot start a closed wave.
    // enabled is cleared when the values are invalid, PopulationMode is not
    // TESTBOT/MIX, or AsyncBotLogin is on (PlayerBotLoginMgr is not gated).
    ai::TestbotWaveConfig testbotWave;
    // Live TESTBOT snapshot exporter (LiveExporter). Interval in ms
    // (AiPlayerbot.LiveExportInterval); 0 = off. An empty
    // AiPlayerbot.LiveExportPath also keeps it off.
    uint32 liveExportInterval = 0;
    std::string liveExportPath;
    // AiPlayerbot.LiveExportSchedulerInfo (default 1): per-bot AI execution and
    // scheduler fields in the live export. Active = option on AND exporter on;
    // only liveExportSchedulerActive gates the counting in DoNextAction.
    bool liveExportSchedulerInfo = true;
    bool liveExportSchedulerActive = false;
    bool deleteRandomBotAccounts;
    uint32 randomBotGuildCount;
    bool deleteRandomBotGuilds;
    uint32 randomBotArenaTeamCount;
    bool deleteRandomBotArenaTeams;
    std::list<uint32> randomBotArenaTeams;
	bool RandombotsWalkingRPG;
	bool RandombotsWalkingRPGInDoors;
    bool boostFollow;
    bool turnInRpg;
    bool globalSoundEffects;
    bool shareTargets;
    std::list<uint32> randomBotGuilds;
	std::list<uint32> pvpProhibitedZoneIds;
    bool enableGreet;
    bool randomBotShowHelmet;
    bool randomBotShowCloak;
    bool disableRandomLevels;
    bool instantRandomize;
    bool gearscorecheck;
    int32 levelCheck;
	bool randomBotPreQuests;
    float playerbotsXPrate;
    bool disableBotOptimizations;
    bool disableActivityPriorities;
    bool forceActiveWhenNearPlayer;
    bool limitCombatActivity;
    bool guildOrderAlwaysActive;
    uint32 botActiveAlone;
    uint32 diffWithPlayer;
    uint32 diffEmpty;
    uint32 minEnchantingBotLevel;
    uint32 randombotStartingLevel;
    bool randomBotSayWithoutMaster;
    bool randomBotInvitePlayer;
    bool randomBotGroupNearby;
    bool randomBotRaidNearby;
    bool randomBotGuildNearby;
    bool randomBotFormGuild;
    bool randomBotRandomPassword;
    bool inviteChat;
    bool botsSilent;
    // Opt-in diagnostic logging: when true, [BOT] log lines and per-bot action
    // log files (logs/bots/<name>_acc<id>_<timestamp>.log) are emitted. Default
    // off so production servers don't pay disk I/O / branch overhead.
    bool enableActionLog;
    bool behaviorTrace = false;
    // Opt-in TW_PARTY_STALL trace. Read once at config load. Default off:
    // the hooks then do one bool test and no allocation, lock, or scan.
    bool partyStallTrace = false;
    uint32 behaviorTraceMap = 0;
    float behaviorTraceX = -800.0f, behaviorTraceY = -530.0f, behaviorTraceRadius = 200.0f;
    // Filename (relative to LogsDir) for the bot subsystem log. When set,
    // all sLog calls from bot .cpp files are redirected there instead of
    // writing to the main server log. Default: "bots.log". Empty = disabled.
    std::string botLogFile;
    bool enableOffSpecStrategies;
    bool useWanderAsDefaultFollowStrategy;
    std::string defaultFormation;

    uint32 guildMaxBotLimit;

    bool enableBroadcasts;
    uint32 broadcastChanceMaxValue;

    uint32 broadcastToGuildGlobalChance;
    uint32 broadcastToWorldGlobalChance;
    uint32 broadcastToGeneralGlobalChance;
    uint32 broadcastToTradeGlobalChance;
    uint32 broadcastToLFGGlobalChance;
    uint32 broadcastToLocalDefenseGlobalChance;
    uint32 broadcastToWorldDefenseGlobalChance;
    uint32 broadcastToGuildRecruitmentGlobalChance;
    uint32 broadcastToSayGlobalChance;
    uint32 broadcastToYellGlobalChance;

    // NO_BOT_YELL_20261018 - see BotYell.h
    uint32 botYellMode;
    uint32 botYellReplyCooldown;
    uint32 botYellReplyGlobalMax;
    uint32 botYellReplyGlobalWindow;

    uint32 broadcastChanceLootingItemPoor;
    uint32 broadcastChanceLootingItemNormal;
    uint32 broadcastChanceLootingItemUncommon;
    uint32 broadcastChanceLootingItemRare;
    uint32 broadcastChanceLootingItemEpic;
    uint32 broadcastChanceLootingItemLegendary;
    uint32 broadcastChanceLootingItemArtifact;

    uint32 broadcastChanceQuestAccepted;
    uint32 broadcastChanceQuestUpdateObjectiveCompleted;
    uint32 broadcastChanceQuestUpdateObjectiveProgress;
    uint32 broadcastChanceQuestUpdateFailedTimer;
    uint32 broadcastChanceQuestUpdateComplete;
    uint32 broadcastChanceQuestTurnedIn;

    uint32 broadcastChanceKillNormal;
    uint32 broadcastChanceKillElite;
    uint32 broadcastChanceKillRareelite;
    uint32 broadcastChanceKillWorldboss;
    uint32 broadcastChanceKillRare;
    uint32 broadcastChanceKillUnknown;
    uint32 broadcastChanceKillPet;
    uint32 broadcastChanceKillPlayer;

    uint32 broadcastChanceLevelupGeneric;
    uint32 broadcastChanceLevelupTenX;
    uint32 broadcastChanceLevelupMaxLevel;

    uint32 broadcastChanceSuggestInstance;
    uint32 broadcastChanceSuggestQuest;
    uint32 broadcastChanceSuggestGrindMaterials;
    uint32 broadcastChanceSuggestGrindReputation;
    uint32 broadcastChanceSuggestSell;
    uint32 broadcastChanceSuggestSomething;

    uint32 broadcastChanceSuggestSomethingToxic;

    uint32 broadcastChanceSuggestToxicLinks;
    std::string toxicLinksPrefix;
    uint32 toxicLinksRepliesChance;

    uint32 broadcastChanceSuggestThunderfury;
    uint32 thunderfuryRepliesChance;

    uint32 broadcastChanceGuildManagement;

    uint32 guildRepliesRate;
    uint32 guildMaxResponders;
    uint32 partyInterjectionChance;

    uint32 botAcceptDuelMinimumLevel;
    uint32 duelUnstartedTimeout = 60;
    uint32 duelMaxDuration = 300;

    bool talentsInPublicNote;
    bool nonGmFreeSummon;

    BotSelfBotLevel selfBotLevel;
    uint32 iterationsPerTick;

    std::string autoPickReward;
    bool autoEquipUpgradeLoot;
    bool syncQuestWithPlayer;
    bool syncQuestForPlayer;
    std::string autoTrainSpells;
    std::string autoPickTalents;
    bool autoLearnTrainerSpells;
    bool autoLearnQuestSpells;
    bool autoLearnDroppedSpells;
    bool autoDoQuests;
    // Native travel level guard (TravelLevelGuard.h).
    bool travelLevelGuard = true;
    uint32 travelLevelGuardMargin = 5;
    // START_ZONE_LOCK_20261018 (StartZoneLock.h): organic bots below this
    // level stay in their racial start area. 0 disables.
    uint32 startZoneLockMaxLevel = 5;
    // START_ZONE_LOCK_20261018 (return): last resort for a locked bot outside
    // its start area, one teleport per session to its playercreateinfo position.
    bool startZoneLockReturnTeleport = true;
    // Native death loop guard (DeathLoopGuard.h), AiPlayerbot.DeathLoop.*.
    ai::DeathLoopConfig deathLoop;
    bool repairCheckLog = true; // REPAIR_CHECK_DIAG_20261030: organic TESTBOT repair gate line in bot_events.csv
    // FACILITY_TRAVEL_LIMIT_20261030 (FacilityTravelLimit.h), AiPlayerbot.FacilityTravel.*.
    ai::facility_travel::FacilityTravelConfig facilityTravel;

    // TRAVEL_GRAPH_REPAIR_20261031 (RouteSafety.h, TravelNavBuilder.h, TravelDockSnap.h)
    ai::route_safety::Config routeSafety;
    struct GraphRepairConfig
    {
        bool enabled = true;        // AiPlayerbot.TravelGraphRepair.Enable
        bool coverage = true;       // AiPlayerbot.TravelGraphRepair.Coverage
        bool persist = false;       // AiPlayerbot.TravelGraphRepair.Persist (save repaired graph with the node store)
        float dockRadius = 40.0f;   // AiPlayerbot.TravelGraphRepair.DockRadius
        float coverRadius = 300.0f; // AiPlayerbot.TravelGraphRepair.CoverRadius
        float mergeRadius = 150.0f; // AiPlayerbot.TravelGraphRepair.MergeRadius
        float linkRadius = 1500.0f; // AiPlayerbot.TravelGraphRepair.LinkRadius
        uint32 linkCount = 8;       // AiPlayerbot.TravelGraphRepair.LinkCount
        // TRAVEL_GRAPH_CONNECT_20261101 (G2d): coverage nodes must join the main network both ways.
        float connectRadius = 2500.0f;  // AiPlayerbot.TravelGraphRepair.ConnectRadius
        uint32 connectAttempts = 32;    // AiPlayerbot.TravelGraphRepair.ConnectAttempts (node pairs per node)
        bool dropUnconnected = true;    // AiPlayerbot.TravelGraphRepair.DropUnconnected
    } graphRepair;
    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h), AiPlayerbot.TestbotLeveling.*.
    ai::testbot_leveling::Config testbotLeveling;
    // FACILITY_VISIT_20261030 (FacilityVisit.h), all bots: AiPlayerbot.FacilityVisit.*.
    bool facilityVisitFocus = true;
    bool facilityVisitLog = true;
    // ENV_HAZARD_ENDPOINT_20261020 (strategy/actions/EnvHazardEndpoint.h):
    // travel / rpg / corpse end points stay out of harmful traps.
    bool envHazardAvoidEnable = false;
    float envHazardAvoidMargin = 1.0f;
    bool envHazardAvoidLog = false;
    // TRAVEL_DEADLOCK_RECOVERY_20261024 (TravelDeadlockRecovery.h): leashed
    // group members start no own travel search, and failed non-quest routes
    // go into the work recovery memory.
    bool travelDeadlockRecovery = false;
    // ORGANIC_DIAG_M6_20261025: temporary NO_ROUTE / quest drop / objective
    // selection lines for organic TESTBOTs (OrganicQuestDiag.h). Default off.
    bool organicQuestDiag = false;
    bool syncLevelWithPlayers;
    uint32 syncLevelMaxAbove, syncLevelNoPlayer;
    bool syncAltLevelToMaster;
    uint32 tweakValue; //Debugging config
    float respawnModNeutral, respawnModHostile;
    uint32 respawnModThreshold, respawnModMax;
    bool respawnModForPlayerBots, respawnModForInstances;
    uint32 respawnModMinDelay; // RESPAWN_FLOOR_20261019: seconds, floor for accelerated respawn (= max unlooted corpse lifetime)

    bool randomBotLoginWithPlayer;
    bool asyncBotLogin, preloadHolders;
    uint32 freeRoomForNonSpareBots;
    uint32 loginBotsNearPlayerRange;
    std::vector<std::string> defaultLoginCriteria;
    std::vector<std::vector<std::string>> loginCriteria;

    bool jumpInBg;
    bool jumpWithPlayer;
    bool jumpFollow;
    bool jumpChase;
    bool useKnockback;
    float jumpNoCombatChance;
    float jumpMeleeInCombatChance;
    float jumpRandomChance;
    float jumpInPlaceChance;
    float jumpBackwardChance;
    float jumpHeightLimit;
    float jumpVSpeed;
    float jumpHSpeed;

    std::mutex m_logMtx;

    std::list<std::string> allowedLogFiles;
    std::list<std::string> debugFilter;

    std::unordered_map <std::string, std::pair<FILE*, bool>> logFiles;

    uint32 botCheatMask = 0;
    uint32 rndBotCheatMask = 0;
    // Random bots learn and use flight paths like players (AiPlayerbot.RandomBotNativeTaxi):
    // no "taxi" cheat for random bots, no factory-granted taxi nodes, paid ambient flights,
    // and flight masters on the way are discovered (strategy/actions/TaxiDiscoveryAction.h).
    bool randomBotNativeTaxi = true;
    float randomBotTaxiDiscoverDistance = 40.0f;

    std::vector<std::string> BotCheatMaskName = { "taxi", "gold", "health", "mana", "power", "item", "cooldown", "repair", "movespeed", "attackspeed", "breath", "glyph", "quest", "maxMask" };

    struct worldBuff{
        uint32 spellId;
        uint32 factionId = 0;
        uint32 classId = 0;
        uint32 specId = 0;
        uint32 minLevel = 0;
        uint32 maxLevel = 0;
        uint32 eventId = 0;
    };

    std::vector<worldBuff> worldBuffs;

    int commandServerPort;
    bool perfMonEnabled;
    bool aiBatchProfileEnabled; // AI_BATCH_PROFILE_20261105
    bool engineCostDiag = false; // AI_ENGINE_COST_DIAG_20261108
    bool engineFullActionTrace = false; // AI_ENGINE_BOOKKEEPING_20261108
    bool engineValueMemo = true; // AI_ENGINE_VALUE_MEMO_20261108
    bool bExplicitDbStoreSave = false;

    //LM BEGIN
    std::string llmApiEndpoint, llmApiKey, llmApiJson, llmPrePrompt, llmPreRpgPrompt, llmPrompt, llmPostPrompt, llmResponseStartPattern, llmResponseEndPattern, llmResponseDeletePattern, llmResponseSplitPattern;
    uint32 llmEnabled, llmContextLength, llmBotToBotChatChance, llmGenerationTimeout, llmMaxSimultaniousGenerations, llmRpgAIChatChance;
    bool llmGlobalContext;
    ParsedUrl llmEndPointUrl;
    std::set<uint32> llmBlockedReplyChannels;
    //LM END

    // LLM behavior director (LlmBehaviorDirector.h). Off unless enabled.
    bool llmBehaviorEnabled = false;
    bool llmBehaviorLog = true;
    std::string llmBehaviorApiKey, llmBehaviorModel, llmBehaviorApiJson, llmBehaviorSystemPrompt;
    ParsedUrl llmBehaviorEndPointUrl;
    uint32 llmBehaviorConnectTimeout = 3;
    uint32 llmBehaviorTimeoutMs = 8000;
    uint32 llmBehaviorUnavailableBackoffMin = 30;
    uint32 llmBehaviorUnavailableBackoffMax = 60;
    uint32 llmBehaviorGlobalMinRequestIntervalMs = 5000;
    uint32 llmBehaviorMinDecisionInterval = 60;
    uint32 llmBehaviorDecisionTtl = 60;
    uint32 llmBehaviorDecisionTtlMax = 300;
    uint32 llmBehaviorMaxConcurrentRequests = 1;
    uint32 llmBehaviorMaxQueueSize = 16;
    uint32 llmBehaviorMaxQueueWait = 15;
    uint32 llmBehaviorIdleTriggerSeconds = 60;
    uint32 llmBehaviorEvalInterval = 5;
    uint32 llmBehaviorTargetFailRetries = 4;
    uint32 llmBehaviorBagFullPercent = 90;
    uint32 llmBehaviorDurabilityLowPercent = 25;
    uint32 llmBehaviorFailureBackoffMax = 900;
    uint32 llmBehaviorFocusGuid = 0;  // 0 = every machine-driven bot may ask; otherwise only this bot
    // Multi-quest planning on top of the director (AiPlayerbot.LlmBehavior.QuestPlan.*), default off.
    bool llmQuestPlanEnabled = false;
    uint32 llmQuestPlanMaxSteps = 5;

    // MemPalace episodic/semantic conversation memory.
    bool memPalaceEnabled;
    std::string memPalaceApiEndpoint, memPalaceToken;
    uint32 memPalaceTimeout, memPalaceMaxResults;
    float memPalaceMaxDistance;
    ParsedUrl memPalaceEndPointUrl;

    uint32 EatDrinkMinDistance = 5;
    uint32 EatDrinkMaxDistance = 1000;

    std::string GetValue(std::string name);
    void SetValue(std::string name, std::string value);

    void loadFreeAltBotAccounts();

    std::string GetTimestampStr();

    bool hasLog(std::string fileName) { return std::find(allowedLogFiles.begin(), allowedLogFiles.end(), fileName) != allowedLogFiles.end(); };
    bool openLog(std::string fileName, char const* mode = "a", bool haslog = false);
    bool isLogOpen(std::string fileName) { auto it = logFiles.find(fileName); return it != logFiles.end() && it->second.second;}
    // Writes the line verbatim. Nearly every caller here hands over text it has
    // already assembled, and a percent sign anywhere in it - a bot name, a mob
    // name, an item name - used to be read as a conversion specifier. glibc
    // printed nonsense; the Microsoft runtime aborted the server.
    void log(std::string fileName, const char* line);

    // The formatting variant, for the callers that actually pass arguments.
#if defined(__GNUC__) || defined(__clang__)
    void logf(std::string fileName, const char* format, ...)
        __attribute__((format(printf, 3, 4)));
#else
    void logf(std::string fileName, const char* format, ...);
#endif

    void logEvent(PlayerbotAI* ai, std::string eventName, std::string info1 = "", std::string info2 = "");
    void logEvent(PlayerbotAI* ai, std::string eventName, ObjectGuid guid, std::string info2);

    bool CanLogAction(PlayerbotAI* ai, std::string actionName, bool isExecute, std::string lastActionName);

private:
    void LoadTalentSpecs();
    void LoadLLMDefaultPrompts(const std::string& fileName);
    void AddRandomBotAccountLocked(uint32 id) const;

    Config config;
    // Membership cache for IsInRandomAccountList(). The list above is kept for
    // iteration order; these sets are the O(1) lookup. A const query may fill
    // the cache once; the mutex already guards those map-thread misses.
    mutable std::shared_mutex randomBotAccountMutex;
    mutable std::unordered_set<uint32> randomBotAccountIds;
    mutable std::unordered_set<uint32> nonRandomBotAccounts;
    mutable std::unordered_set<uint32> preservedBotAccountIds;
    mutable std::unordered_set<uint32> organicBotAccountIds;
    mutable std::unordered_set<uint32> createBotAccountIds;
    mutable std::unordered_set<uint32> rndbotPopulationAccountIds;
    mutable std::unordered_set<uint32> testbotPopulationAccountIds;
    bool populationAccountsLoaded = false;
    void ClassifyBotAccountLocked(uint32 id, const std::string& username) const;
};

#define sPlayerbotAIConfig MaNGOS::Singleton<PlayerbotAIConfig>::Instance()


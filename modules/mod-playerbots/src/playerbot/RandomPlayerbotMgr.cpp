// See PlayerbotMgr.cpp: botpch.h supplied <regex>, and the module build has
// no precompiled header.
#include <regex>
#include <cstdlib>
#include <memory>
#include "DetailedWorkDiagnostics.h"
#include "WorkSlice.h"
#include "PopulationSpatialIndex.h"

#include "Config/Config.h"

#include "playerbot/playerbot.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotFactory.h"
#include "playerbot/PlayerbotFactory.h"
#include "playerbot/QuestGatherDiag.h"
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/PerformanceMonitor.h"
#include "strategy/values/LastMovementValue.h"
#include "AccountMgr.h"
#include "ObjectMgr.h"
#include "Database/DatabaseEnv.h"
#include "PlayerbotAI.h"
#include "BotDiagnostics.h"  // for SC_LOG
#include "Objects/Player.h"
#include "playerbot/AiFactory.h"
#include "PlayerbotCommandServer.h"
#include "MemoryMonitor.h"

#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"
#include "FleeManager.h"
#include "playerbot/ServerFacade.h"

#include "Battlegrounds/BattleGround.h"
#include "Battlegrounds/BattleGroundMgr.h"
#include "Chat/ChannelMgr.h"
#include "Guild/GuildMgr.h"
#include "World/WorldState.h"
#include "PlayerbotLoginMgr.h"
#include "playerbot/LiveExporter.h"
#include "ExecutionWatch.h"
#include "ArchitectureDiagnostics.h"
#include "Util.h"
#include "strategy/Engine.h"
#include "Transports/Transport.h"

#ifndef MANGOSBOT_ZERO
#ifdef CMANGOS
#include "Arena/ArenaTeam.h"
#endif
#ifdef MANGOS
#include "ArenaTeam.h"
#endif
#endif

#include "playerbot/TravelMgr.h"
#include <iomanip>
#include <float.h>

#if PLATFORM == PLATFORM_WINDOWS
#include "windows.h"
#include "psapi.h"
#endif

using namespace ai;
using namespace MaNGOS;

INSTANTIATE_SINGLETON_1(RandomPlayerbotMgr);

#ifdef CMANGOS
#include <boost/thread/thread.hpp>
#endif

#ifdef MANGOS
class PrintStatsThread: public ACE_Task <ACE_MT_SYNCH>
{
public:
    int svc(void) { sRandomPlayerbotMgr.PrintStats(); return 0; }
};
#endif
#ifdef CMANGOS
void PrintStatsThread(uint32 requesterGuid)
{
    sRandomPlayerbotMgr.PrintStats(requesterGuid);
}
#endif

void activatePrintStatsThread(uint32 requesterGuid)
{
#ifdef MANGOS
    PrintStatsThread *thread = new PrintStatsThread();
    thread->activate();
#endif
#ifdef CMANGOS
    boost::thread t(PrintStatsThread, requesterGuid);
    t.detach();
#endif
}

#ifdef MANGOS
class CheckBgQueueThread : public ACE_Task <ACE_MT_SYNCH>
{
public:
    int svc(void) { sRandomPlayerbotMgr.CheckBgQueue(); return 0; }
};
#endif
#ifdef CMANGOS
void CheckBgQueueThread()
{
    sRandomPlayerbotMgr.CheckBgQueue();
}
#endif

void activateCheckBgQueueThread()
{
#ifdef MANGOS
    CheckBgQueueThread *thread = new CheckBgQueueThread();
    thread->activate();
#endif
#ifdef CMANGOS
    boost::thread t(CheckBgQueueThread);
    t.detach();
#endif
}

#ifdef MANGOS
class CheckLfgQueueThread : public ACE_Task <ACE_MT_SYNCH>
{
public:
    int svc(void) { sRandomPlayerbotMgr.CheckLfgQueue(); return 0; }
};
#endif
#ifdef CMANGOS
void CheckLfgQueueThread()
{
    sRandomPlayerbotMgr.CheckLfgQueue();
}
#endif

void activateCheckLfgQueueThread()
{
#ifdef MANGOS
    CheckLfgQueueThread *thread = new CheckLfgQueueThread();
    thread->activate();
#endif
#ifdef CMANGOS
    boost::thread t(CheckLfgQueueThread);
    t.detach();
#endif
}

#ifdef MANGOS
class CheckPlayersThread : public ACE_Task <ACE_MT_SYNCH>
{
public:
    int svc(void) { sRandomPlayerbotMgr.CheckPlayers(); return 0; }
};
#endif
#ifdef CMANGOS
void CheckPlayersThread()
{
    sRandomPlayerbotMgr.CheckPlayers();
}
#endif

void activateCheckPlayersThread()
{
#ifdef MANGOS
    CheckPlayersThread *thread = new CheckPlayersThread();
    thread->activate();
#endif
#ifdef CMANGOS
    boost::thread t(CheckPlayersThread);
    t.detach();
#endif
}

class botPIDImpl
{
public:
    botPIDImpl(double dt, double max, double min, double Kp, double Ki, double Kd);
    ~botPIDImpl();
    double calculate(double setpoint, double pv);
    void adjust(double Kp, double Ki, double Kd) { _Kp = Kp; _Ki = Ki; _Kd = Kd; }
    void reset() { _integral = 0; }

private:
    double _dt;
    double _max;
    double _min;
    double _Kp;
    double _Ki;
    double _Kd;
    double _pre_error;
    double _integral;
};


botPID::botPID(double dt, double max, double min, double Kp, double Ki, double Kd)
{
    pimpl = new botPIDImpl(dt, max, min, Kp, Ki, Kd);
}
void botPID::adjust(double Kp, double Ki, double Kd)
{
    pimpl->adjust(Kp, Ki, Kd);
}
void botPID::reset()
{
    pimpl->reset();
}
double botPID::calculate(double setpoint, double pv)
{
    return pimpl->calculate(setpoint, pv);
}
botPID::~botPID()
{
    delete pimpl;
}


/**
 * Implementation
 */
botPIDImpl::botPIDImpl(double dt, double max, double min, double Kp, double Ki, double Kd) :
    _dt(dt),
    _max(max),
    _min(min),
    _Kp(Kp),
    _Ki(Ki),
    _Kd(Kd),
    _pre_error(0),
    _integral(0)
{
}

double botPIDImpl::calculate(double setpoint, double pv)
{

    // Calculate error
    double error = setpoint - pv;

    // Proportional term
    double Pout = _Kp * error;

    // Integral term
    _integral += error * _dt;

    double Iout = _Ki * _integral;

    // Derivative term
    double derivative = (error - _pre_error) / _dt;
    double Dout = _Kd * derivative;

    // Calculate total output
    double output = Pout + Iout + Dout;

    // Restrict to max/min
    if (output > _max)
    {
        output = _max;
        _integral -= error * _dt; //Stop integral buildup at max
    }
    else if (output < _min)
    {
        output = _min;
        _integral -= error * _dt; //Stop integral buildup at min
    }

    // Save error to previous error
    _pre_error = error;

    return output;
}

botPIDImpl::~botPIDImpl()
{
}

RandomPlayerbotMgr::RandomPlayerbotMgr() 
: PlayerbotHolder()
, processTicks(0)
, loginProgressBar(NULL)
{
    if (sPlayerbotAIConfig.enabled && sPlayerbotAIConfig.randomBotAutologin)
    {
        sPlayerbotCommandServer.Start();
        PrepareTeleportCache();
        PrepareTeleportAreaIndex();

        for (int i = BG_BRACKET_ID_FIRST; i < MAX_BATTLEGROUND_BRACKETS; ++i)
        {
            for (int j = BATTLEGROUND_QUEUE_AV; j < MAX_BATTLEGROUND_QUEUE_TYPES; ++j)
            {
                BgPlayers[j][i][0] = 0;
                BgPlayers[j][i][1] = 0;
                BgBots[j][i][0] = 0;
                BgBots[j][i][1] = 0;
                ArenaBots[j][i][0][0] = 0;
                ArenaBots[j][i][0][1] = 0;
                ArenaBots[j][i][1][0] = 0;
                ArenaBots[j][i][1][1] = 0;
                NeedBots[j][i][0] = false;
                NeedBots[j][i][1] = false;
            }
        }

        //1) Proportional: Amount activity is adjusted based on diff being above or below wanted diff. (100 wanted diff & 0.1 p = 150 diff = -5% activity)
        //2) Integral: Same as proportional but builds up each tick. (100 wanted diff & 0.01 i = 150 diff = -0.5% activity each tick)
        //3) Derative: Based on speed of diff. (+5 diff last tick & 0.05 d = -0.25% activity)
        pid.adjust(0.05,0.001,0.05);
        BgCheckTimer = 0;
        LfgCheckTimer = 0;
        PlayersCheckTimer = 0;
        EventTimeSyncTimer = 0;
        OfflineGroupBotsTimer = 0;
        guildsDeleted = false;
        arenaTeamsDeleted = false;

        std::list<uint32> availableBots = GetBots();

        for (auto& bot : availableBots)
        {
            if(GetEventValue(bot,"login"))
                SetEventValue(bot, "login", 0, 0);
        }

#ifndef MANGOSBOT_ZERO
        // load random bot team members
        auto results = CharacterDatabase.PQuery("SELECT guid FROM arena_team_member");
        if (results)
        {
            sLog.outString("Loading arena team bot members...");
            do
            {
                Field* fields = results->Fetch();
                uint32 lowguid = fields[0].GetUInt32();
                arenaTeamMembers.push_back(lowguid);
            } while (results->NextRow());
        }
#endif
        // sync event timers
        SyncEventTimers();

        for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
        {
            if (!sMapStore.LookupEntry(i))
                continue;

            uint32 mapId = sMapStore.LookupEntry(i)->MapID;
            facingFix[mapId] = {};
        }

        showLoginWarning = true;
    }
}

RandomPlayerbotMgr::~RandomPlayerbotMgr()
{
}

int RandomPlayerbotMgr::GetMaxAllowedBotCount()
{
    return GetEventValue(0, "bot_count");
}

inline void print_line(Unit* bot, const std::vector<std::pair<int, int>> line, bool is_sqDist_greater_200)
{
    std::ostringstream out;
    out << bot->GetName() << ",";
    out << std::fixed << std::setprecision(1);
    out << "\"LINESTRING(";
    for (auto& p : line)
    {
        out << p.first << " " << p.second << (&p == &line.back() ? "" : ",");
    }    
    out << ")\",";
    out << bot->GetOrientation() << ",";
    out << std::to_string(bot->getRace()) << ",";
    out << std::to_string(bot->getClass()) << ",";
    out << (is_sqDist_greater_200 ? "1" : "0");
    sPlayerbotAIConfig.log("player_paths.csv", out.str().c_str());
}

inline void print_path(Unit* bot, std::vector<std::pair<int, int>>& log)
{
    std::vector<std::pair<int, int>> line;

    std::pair<int, int> lastP = {0, 0};

    for (auto& p : log)
    {
        if (lastP.first && lastP.second && pow(lastP.first - p.first, 2) + pow(lastP.second - p.second, 2) > 200 * 200)
        {
            if (line.size()>1)
                print_line(bot, line, false);      //Print previous path.
            print_line(bot, {lastP, p}, true); //Print jump.
            line.clear();
        }
        line.push_back(p);
        lastP = p;
    }
    if (line.size() > 1)
        print_line(bot, line, false); //Print remaining path.
}

void RandomPlayerbotMgr::LogPlayerLocation()
{
    botCount = 0;
    activeBots = 0;
    if (sPlayerbotAIConfig.randomBotAutologin)
    {
        ForEachPlayerbot([&](Player* bot) {
            if (GetBotAI(bot))
            {

                botCount++;
                if (GetBotAI(bot)->AllowActivity(ALL_ACTIVITY))
                {
                    activeBots++;
                }
            }
        });
    }

    for (auto i : GetPlayers())
    {
        Player* bot = i.second;
        if (!bot)
            continue;
        if (GetBotAI(bot))
        {
            botCount++;
            if (GetBotAI(bot)->AllowActivity(ALL_ACTIVITY))
                activeBots++;
        }
    }

    if (sPlayerbotAIConfig.hasLog("player_location.csv"))
    {
        try
        {
            sPlayerbotAIConfig.openLog("player_location.csv", "w");

            if (sPlayerbotAIConfig.hasLog("player_route.csv"))
                sPlayerbotAIConfig.openLog("player_route.csv", "w");

            if (sPlayerbotAIConfig.randomBotAutologin)
            {
                ForEachPlayerbot([&](Player* bot) {
                    std::ostringstream out;
                    out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
                    out << "RND" << ",";
                    out << bot->GetName() << ",";
                    out << std::fixed << std::setprecision(2);
                    WorldPosition(bot).printWKT(out);
                    out << bot->GetOrientation() << ",";
                    out << std::to_string(bot->getRace()) << ",";
                    out << std::to_string(bot->getClass()) << ",";
                    out << bot->GetMapId() << ",";
                    out << bot->GetLevel() << ",";
                    out << bot->GetHealth() << ",";
                    out << bot->GetPowerPercent() << ",";
                    out << bot->GetMoney() << ",";

                    if (GetBotAI(bot))
                    {
                        out << std::to_string(uint8(GetBotAI(bot)->GetGrouperType())) << ",";
                        out << std::to_string(uint8(GetBotAI(bot)->GetGuilderType())) << ",";
                        out << (GetBotAI(bot)->AllowActivity(ALL_ACTIVITY) ? "active" : "inactive") << ",";
                        out << (GetBotAI(bot)->IsActive() ? "active" : "delay") << ",";
                        out << GetBotAI(bot)->HandleRemoteCommand("state") << ",";
                        PlayerbotAI* ai = GetBotAI(bot);
                        AiObjectContext* context = ai->GetAiObjectContext();

                        out << (AI_VALUE(bool, "should get money") ? "should get money" : "has enough money") << ",";

                        if (sPlayerbotAIConfig.hasLog("player_route.csv") && WorldPosition(bot))
                        {
                            LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

                            std::vector<PathNodePoint> fullPath = lastMove.lastPath.getPath();

                            if (!fullPath.empty())
                            {
                                std::vector<std::pair<std::vector<WorldPosition>, bool>> splitPath;

                                bool currentWalkable = fullPath[0].isWalkable();
                                std::vector<WorldPosition> currentSegment;
                                currentSegment.push_back(fullPath[0].point);

                                for (size_t i = 1; i < fullPath.size(); i++)
                                {
                                    bool walkable = fullPath[i].isWalkable();

                                    if (walkable != currentWalkable)
                                    {
                                        // End current segment, start new one beginning with the last point
                                        splitPath.push_back({currentSegment, currentWalkable});
                                        currentSegment.clear();
                                        currentSegment.push_back(fullPath[i - 1].point); // shared junction point
                                        currentWalkable = walkable;
                                    }

                                    currentSegment.push_back(fullPath[i].point);
                                }

                                splitPath.push_back({currentSegment, currentWalkable});

                                uint32 segmentNr = 0;

                                for (auto& [segement, walkable] : splitPath)
                                {
                                    segmentNr++;
                                    std::ostringstream out;
                                    out << bot->GetName() << ",";
                                    out << std::fixed << std::setprecision(1);

                                    out << segmentNr << ",";

                                    WorldPosition().printWKT(segement, out, 1, false);

                                    out << bot->GetOrientation() << ",";
                                    out << std::to_string(bot->getRace()) << ",";
                                    out << std::to_string(bot->getClass()) << ",";
                                    out << (walkable ? "1" : "0") << ",";
                                    out << lastMove.moveEvent.getSource();
                                    sPlayerbotAIConfig.log("player_route.csv", out.str().c_str());
                                }
                            }
                        }
                    }
                    else
                    {
                        out << 0 << "," << 0 << ",err,err,err,err,";
                    }

                    out << (bot->IsInCombat() ? "combat" : "safe") << ",";
                    out << (bot->IsDead() ? (bot->GetCorpse() ? "ghost" : "dead") : "alive") << ",";

                    if (bot->GetGroup())
                        WorldPosition(bot).printWKT({bot, sObjectMgr.GetPlayer(bot->GetGroup()->GetLeaderGuid())}, out, 1);

                    sPlayerbotAIConfig.log("player_location.csv", out.str().c_str());

                    if (sPlayerbotAIConfig.hasLog("player_paths.csv") && WorldPosition(bot))
                    {
                        auto& botMoveLog = playerBotMoveLog[bot->GetObjectGuid().GetCounter()];

                        std::pair<int32, int32> curDisplayPos = std::make_pair(WorldPosition(bot).getDisplayX(), WorldPosition(bot).getDisplayY());

                        botMoveLog.push_back(curDisplayPos);

                        if (botMoveLog.size() > 100)
                        {
                            print_path(bot, botMoveLog);
                            botMoveLog.clear();
                            botMoveLog.push_back(curDisplayPos); //Start next path at current position.
                        }
                    }
                });
            }

            for (auto i : GetPlayers())
            {
                Player* bot = i.second;
                if (!bot)
                    continue;

                std::ostringstream out;
                out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
                out << "PLR" << ",";
                out << bot->GetName() << ",";
                out << std::fixed << std::setprecision(2);
                WorldPosition(bot).printWKT(out);
                out << bot->GetOrientation() << ",";
                out << std::to_string(bot->getRace()) << ",";
                out << std::to_string(bot->getClass()) << ",";
                out << bot->GetMapId() << ",";
                out << bot->GetLevel() << ",";
                out << bot->GetHealth() << ",";
                out << bot->GetPowerPercent() << ",";
                out << bot->GetMoney() << ",";
                if (GetBotAI(bot))
                {
                    out << std::to_string(uint8(GetBotAI(bot)->GetGrouperType())) << ",";
                    out << std::to_string(uint8(GetBotAI(bot)->GetGuilderType())) << ",";
                    out << (GetBotAI(bot)->AllowActivity(ALL_ACTIVITY) ? "active" : "inactive") << ",";
                    out << (GetBotAI(bot)->IsActive() ? "active" : "delay") << ",";
                    out << GetBotAI(bot)->HandleRemoteCommand("state") << ",";
                    PlayerbotAI* ai = GetBotAI(bot);
                    AiObjectContext* context = ai->GetAiObjectContext();

                    out << (AI_VALUE(bool, "should get money") ? "should get money" : "has enough money") << ",";
                }
                else
                {
                    out << 0 << "," << 0 << ",player,player,player,player,";
                }

                out << (bot->IsInCombat() ? "combat" : "safe") << ",";
                out << (bot->IsDead() ? (bot->GetCorpse() ? "ghost" : "dead") : "alive") << ",";

                if (bot->GetGroup())
                    WorldPosition(bot).printWKT({bot, sObjectMgr.GetPlayer(bot->GetGroup()->GetLeaderGuid())}, out, 1);

                sPlayerbotAIConfig.log("player_location.csv", out.str().c_str());

                if (sPlayerbotAIConfig.hasLog("player_paths.csv") && WorldPosition(bot))
                {
                    auto& botMoveLog = playerBotMoveLog[bot->GetObjectGuid().GetCounter()];

                    std::pair<int32, int32> curDisplayPos = std::make_pair(WorldPosition(bot).getDisplayX(), WorldPosition(bot).getDisplayY());

                    botMoveLog.push_back(curDisplayPos);

                    if (botMoveLog.size() > 100)
                    {
                        print_path(bot, botMoveLog);
                        botMoveLog.clear();
                        botMoveLog.push_back(curDisplayPos); //Start next path at current position.
                    }
                }
            }
        }
        catch (...)
        {
            return;
            //This is to prevent some thread-unsafeness. Crashes would happen if bots get added or removed.
            //We really don't care here. Just skip a log. Making this thread-safe is not worth the effort.
        }
    }
    if (sPlayerbotAIConfig.hasLog("transport.csv"))
    {
        sPlayerbotAIConfig.openLog("transport.csv", "w");
        for (auto& [mapId, map] : sMapMgr.Maps())
        {
            for (auto& transport : WorldPosition(map->GetId(), 1, 1).getTransports())
            {
                std::ostringstream out;
                out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
                if (transport->GetName() == nullptr || transport->GetName()[0] == '\0')
                {
                    GameObjectInfo const* data = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());
                    out << data->name << ",";
                }
                else
                    out << transport->GetName() << ",";

                out << transport->GetEntry() << ",";
                out << std::fixed << std::setprecision(2);
                WorldPosition(transport).printWKT(out);
                out << transport->GetOrientation();

                sPlayerbotAIConfig.log("transport.csv", out.str().c_str());
            }
        }
    }
}

void RandomPlayerbotMgr::UpdateAIInternal(uint32 elapsed, bool minimal)
{
    ExecutionWatch::Scope maintenanceWatch(ExecutionWatch::BotMaintenance);
    DetailedWork::Scope managerWork(DetailedWork::Manager);
#ifdef MEMORY_MONITOR
    sMemoryMonitor.Print();
    sMemoryMonitor.LogCount(sConfig.GetStringDefault("LogsDir") + "/" + "memory.csv");
#endif

    // Session/ACK progression has its own world-tick cadence (ManTech), not
    // this throttled population/maintenance timer. See PlayerbotWorldScript.

    if (!sPlayerbotAIConfig.randomBotAutologin || !sPlayerbotAIConfig.enabled)
        return;

    // One relaxed time check on the manager thread. Map threads only add.
    QuestGatherDiag::Flush();

    PruneEventCacheSlice();

    if (!playersLevel)
        playersLevel = sPlayerbotAIConfig.syncLevelNoPlayer;

    {
        ExecutionWatch::Scope watch(ExecutionWatch::BotActivity);
        DetailedWork::Scope work(DetailedWork::Activity);
        ScaleBotActivity();
    }

    // Record private process memory and live per-bot cache size at a low
    // frequency. This distinguishes normal world/grid residency from AI cache
    // growth during long 4k-bot soaks without enabling the high-overhead
    // MEMORY_MONITOR instrumentation.
    static uint32 lastMemoryTelemetry = 0;
    uint32 const telemetryNow = WorldTimer::getMSTime();
    if (!lastMemoryTelemetry ||
        WorldTimer::getMSTimeDiff(lastMemoryTelemetry, telemetryNow) >= sPlayerbotAIConfig.memoryTelemetryInterval)
    {
        DetailedWork::Scope memoryWork(DetailedWork::Memory);
        uint64 cachedValues = 0;
        uint64 cachedActions = 0;
        uint64 cachedTriggers = 0;
        uint64 cachedStrategies = 0;
        uint64 estimatedAiBytes = 0, capabilityEntries = 0;
        ForEachPlayerbot([&](Player* player)
        {
            PlayerbotAI* ai = GetBotAI(player);
            AiObjectContext* context = ai ? ai->GetAiObjectContext() : nullptr;
            if (!context)
                return;

            cachedValues += context->GetCreatedValueCount();
            cachedActions += context->GetCreatedActionCount();
            cachedTriggers += context->GetCreatedTriggerCount();
            cachedStrategies += context->GetCreatedStrategyCount();
            estimatedAiBytes += context->GetEstimatedCacheBytes();
            capabilityEntries += ai->GetSpellCapabilityCacheSize();
        });

        uint64 privateBytes = 0;
#if PLATFORM == PLATFORM_WINDOWS
        PROCESS_MEMORY_COUNTERS_EX counters = {};
        if (GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            privateBytes = counters.PrivateUsage;
#endif
        sLog.outString("PLAYERBOT_MEMORY bots=%u private_mb=%.2f values=%llu actions=%llu triggers=%llu strategies=%llu expired_values_released=%llu",
            GetPlayerbotsAmount(), privateBytes / (1024.0 * 1024.0),
            static_cast<unsigned long long>(cachedValues),
            static_cast<unsigned long long>(cachedActions),
            static_cast<unsigned long long>(cachedTriggers),
            static_cast<unsigned long long>(cachedStrategies),
            static_cast<unsigned long long>(AiObjectContext::GetExpiredValuesReleased()));
        lastMemoryTelemetry = telemetryNow;
        uint64 cachedEvents = 0, expiredEvents = 0;
        size_t eventOwners = 0;
        {
            std::lock_guard<std::mutex> guard(eventCacheMutex);
            for (auto const& entry : eventCache) cachedEvents += entry.second.size();
            eventOwners = eventCache.size();
            expiredEvents = expiredEventsReleased;
        }
        Log::Instance().out(LOG_PERFORMANCE, "PLAYERBOT_CACHE_MEMORY estimated_ai_bytes=%llu spell_capability_entries=%llu event_owners=%zu events=%llu expired_events=%llu",
            static_cast<unsigned long long>(estimatedAiBytes), static_cast<unsigned long long>(capabilityEntries),
            eventOwners, static_cast<unsigned long long>(cachedEvents), static_cast<unsigned long long>(expiredEvents));
        if (TurtleDiagnostics::enabled.load(std::memory_order_relaxed))
            Log::Instance().out(LOG_PERFORMANCE, "TW_DIAG_BOT_COUNTERS failure_cache=%llu failure_cache_peak=%llu skipped_impossible=%llu skipped_failed=%llu expired=%llu evicted=%llu transitions=%llu stale_transition_work=%llu",
                Engine::GetActionFailureCacheEntries(), Engine::GetActionFailureCachePeakEntries(),
                Engine::GetSuppressedImpossibleActions(), Engine::GetSuppressedFailedActions(),
                Engine::GetExpiredActionFailureEntries(), Engine::GetEvictedActionFailureEntries(),
                PlayerbotAI::ConsumeTransitionRequests(), PlayerbotAI::ConsumeDiscardedTransitionWork());
    }

    // PLAYERBOT_POPULATION_ONLINE: online bots per population against the
    // current target, at AiPlayerbot.PopulationLogInterval.
    static uint32 lastPopulationLog = 0;
    if (sPlayerbotAIConfig.population.ModeConfigured() && sPlayerbotAIConfig.populationLogInterval &&
        (!lastPopulationLog ||
         WorldTimer::getMSTimeDiff(lastPopulationLog, telemetryNow) >= sPlayerbotAIConfig.populationLogInterval))
    {
        lastPopulationLog = telemetryNow;
        uint32 online[3] = { 0, 0, 0 };
        uint32 pinned = 0, level1 = 0;
        ForEachPlayerbot([&](Player* bot)
        {
            if (!bot || !bot->GetSession())
                return;
            if (IsPinnedBot(bot->GetGUIDLow()))
            {
                ++pinned;
                return;
            }
            ai::BotPopulation const population = sPlayerbotAIConfig.PopulationOfAccountId(bot->GetSession()->GetAccountId());
            ++online[uint8(population)];
            if (population == ai::BotPopulation::Testbot && bot->GetLevel() == 1)
                ++level1;
        });
        uint32 const target = GetEventValue(0, "bot_count");
        BotPopulationPolicy const& population = sPlayerbotAIConfig.population;
        sLog.outString("PLAYERBOT_POPULATION_ONLINE mode=%s target=%u total=%u rndbot=%u rndbot_quota=%u testbot=%u testbot_quota=%u testbot_level1=%u pinned=%u other=%u",
            BotPopulationPolicy::ModeName(population.mode), target, GetPlayerbotsAmount(),
            online[uint8(ai::BotPopulation::Rndbot)], population.OnlineQuota(ai::BotPopulation::Rndbot, target),
            online[uint8(ai::BotPopulation::Testbot)], population.OnlineQuota(ai::BotPopulation::Testbot, target),
            level1, pinned, online[uint8(ai::BotPopulation::None)]);
    }

    // Live TESTBOT exporter (AiPlayerbot.LiveExportInterval/LiveExportPath).
    // Same loop and population test as PLAYERBOT_POPULATION_ONLINE above. One
    // snapshot is spread over LiveExporter::kSlices consecutive calls by guid;
    // this code only copies values. JSON and file I/O run on the exporter's
    // writer thread. See LiveExporter.h for the threading contract.
    if (sPlayerbotAIConfig.liveExportInterval && !sPlayerbotAIConfig.liveExportPath.empty())
    {
        ai::LiveExporter& exporter = ai::LiveExporter::Instance();
        uint32 slice = 0;
        if (exporter.BeginTick(telemetryNow, sPlayerbotAIConfig.liveExportInterval, sPlayerbotAIConfig.liveExportPath, slice))
        {
            ForEachPlayerbot([&](Player* bot)
            {
                if (!bot || !bot->GetSession())
                    return;
                if (bot->GetGUIDLow() % ai::LiveExporter::kSlices != slice)
                    return;
                if (sPlayerbotAIConfig.PopulationOfAccountId(bot->GetSession()->GetAccountId()) != ai::BotPopulation::Testbot)
                    return;
                exporter.Capture(bot, IsPinnedBot(bot->GetGUIDLow()));
            });
            exporter.EndTick();
        }
    }

    if (sPlayerbotAIConfig.asyncBotLogin)
    {
        DetailedWork::Scope loginWork(DetailedWork::LoginManager);
        auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "AsyncBotLogin");
        sPlayerBotLoginMgr.Update(players);
        pmo.reset();
    }

    DetailedWork::Scope populationWork(DetailedWork::Population);
    ExecutionWatch::Scope populationWatch(ExecutionWatch::BotPopulation);
    uint32 maxAllowedBotCount = GetEventValue(0, "bot_count");
    if (!maxAllowedBotCount || ((uint32)maxAllowedBotCount < sPlayerbotAIConfig.minRandomBots || (uint32)maxAllowedBotCount > sPlayerbotAIConfig.maxRandomBots))
    {
        uint32 const previousBotCount = maxAllowedBotCount;
        maxAllowedBotCount = urand(sPlayerbotAIConfig.minRandomBots, sPlayerbotAIConfig.maxRandomBots);
        SetEventValue(0, "bot_count", maxAllowedBotCount,
            urand(sPlayerbotAIConfig.randomBotCountChangeMinInterval, sPlayerbotAIConfig.randomBotCountChangeMaxInterval));
        sLog.outString("PLAYERBOT_POPULATION_TARGET reconciled persisted=%u configured_min=%u configured_max=%u effective=%u",
            previousBotCount, sPlayerbotAIConfig.minRandomBots,
            sPlayerbotAIConfig.maxRandomBots, maxAllowedBotCount);
    }

    uint32 onlineBotCount = GetPlayerbotsAmount();

    UpdateTestbotWaves();

    // The original manager only stopped admitting bots when a target was
    // lowered; it did not actively converge an already-online population. Drain
    // the surplus in the same bounded batches used for admission. Prefer free
    // bots so a bot currently helping a real player is not torn out from under
    // them. The next manager passes continue until the requested target is met.
    // Logs out up to `excess` free bots (bounded per pass) for which `matches`
    // is true. Shared by the total-target drain, the per-population drain and
    // the TESTBOT wave drain below.
    auto drainWhere = [&](uint32 excess, std::function<bool(Player*)> const& matches) -> uint32
    {
        uint32 logoutBudget = std::max<uint32>(1, sPlayerbotAIConfig.randomBotsMaxLoginsPerInterval);
        logoutBudget = std::min(logoutBudget, excess);

        std::vector<uint32> logoutCandidates;
        logoutCandidates.reserve(logoutBudget);
        ForEachPlayerbot([&](Player* bot)
        {
            if (!bot || logoutCandidates.size() >= logoutBudget || IsPinnedBot(bot->GetGUIDLow()))
                return;

            if (!matches(bot))
                return;

            PlayerbotAI* ai = GetBotAI(bot);
            if (ai && !ai->HasActivePlayerMaster())
                logoutCandidates.push_back(bot->GetGUIDLow());
        });

        for (uint32 guid : logoutCandidates)
        {
            SetEventValue(guid, "add", 0, 0);
            SetEventValue(guid, "login", 0, 0);
            currentBots.remove(guid);
            LogoutPlayerBot(guid);
        }
        return uint32(logoutCandidates.size());
    };
    // Any bot when the population is None.
    auto drainBots = [&](uint32 excess, ai::BotPopulation population) -> uint32
    {
        return drainWhere(excess, [&](Player* bot)
        {
            return population == ai::BotPopulation::None || (bot->GetSession() &&
                sPlayerbotAIConfig.PopulationOfAccountId(bot->GetSession()->GetAccountId()) == population);
        });
    };

    // One logout batch for the whole pass, and never more than the surplus
    // above bot_count (online plus logins already in flight). Wave outsiders
    // take that surplus first. The cap drain then uses what is left, including
    // while outsiders are still online. A second batch in the same pass would
    // step under the limit and the login loop would fill it straight back.
    uint32 const logoutBatch = std::max<uint32>(1, sPlayerbotAIConfig.randomBotsMaxLoginsPerInterval);
    auto surplusAboveCap = [&]() -> uint32
    {
        uint32 const held = onlineBotCount + GetPendingBotLoginCount();
        return held > maxAllowedBotCount ? held - maxAllowedBotCount : 0;
    };
    uint32 logoutLeft = std::min(logoutBatch, surplusAboveCap());

    // TestbotWave: TESTBOTs outside the released waves (for example the
    // population that was online before the scheduler was enabled) log out in
    // the same bounded batches. They are not deleted or reset. This runs
    // before the cap drain so the surplus comes out of those bots: an RNDBOT,
    // a released TESTBOT or a bot with a real player master is not logged out
    // to make room for one.
    if (TestbotWaveActive() && testbotWaveIneligibleOnline && logoutLeft)
    {
        uint32 const removed = drainWhere(logoutLeft, [&](Player* bot)
        {
            WorldSession* session = bot->GetSession();
            if (!session || session->isLogingOut() || IsTestbotWaveEligible(bot->GetGUIDLow()))
                return false;
            return sPlayerbotAIConfig.PopulationOfAccountId(session->GetAccountId()) == ai::BotPopulation::Testbot;
        });
        testbotWaveIneligibleOnline -= std::min(removed, testbotWaveIneligibleOnline);
        logoutLeft -= std::min(logoutLeft, removed);
        if (removed)
        {
            onlineBotCount = GetPlayerbotsAmount();
            sLog.outString("PLAYERBOT_TESTBOT_WAVE_DRAIN removed=%u remaining=%u released=%u/%u",
                removed, testbotWaveIneligibleOnline, testbotWaveReleased, testbotWaveLayout.waveCount);
        }
    }

    // bot_count stays the hard online limit while unreleased TESTBOTs are
    // still logged in. Bots with a real player master are excluded by drainWhere.
    uint32 const scaleSurplus = std::min(logoutLeft, surplusAboveCap());
    if (scaleSurplus)
    {
        uint32 const removed = drainBots(scaleSurplus, ai::BotPopulation::None);

        if (removed)
        {
            onlineBotCount = GetPlayerbotsAmount();
            sLog.outString("PLAYERBOT_POPULATION_SCALE_DOWN removed=%u online=%u target=%u remaining_surplus=%u",
                removed, onlineBotCount, maxAllowedBotCount,
                onlineBotCount > maxAllowedBotCount ? onlineBotCount - maxAllowedBotCount : 0);
        }
    }

    // MIX: a lowered PopulationRndbotPercent or bot_count can leave one
    // population above its share. Drain it the same way, in bounded batches.
    // Checked every 10 s, not every manager pass: one account lookup per
    // online bot.
    static time_t lastPopulationDrain = 0;
    if (sPlayerbotAIConfig.population.mode == ai::PopulationMode::Mix &&
        time(nullptr) >= lastPopulationDrain + 10)
    {
        lastPopulationDrain = time(nullptr);
        uint32 online[3] = { 0, 0, 0 };
        ForEachPlayerbot([&](Player* bot)
        {
            if (bot && bot->GetSession() && !IsPinnedBot(bot->GetGUIDLow()))
                ++online[uint8(sPlayerbotAIConfig.PopulationOfAccountId(bot->GetSession()->GetAccountId()))];
        });

        for (ai::BotPopulation population : { ai::BotPopulation::Rndbot, ai::BotPopulation::Testbot })
        {
            // Only while the total is still above bot_count. Logging a
            // population out at the cap would make the login loop fill the
            // same slots again on this pass.
            uint32 const room = surplusAboveCap();
            if (!room)
                continue;
            uint32 const excess = sPlayerbotAIConfig.population.QuotaExcess(population, online[uint8(population)], maxAllowedBotCount);
            if (!excess)
                continue;
            uint32 const removed = drainBots(std::min(excess, room), population);
            if (removed)
            {
                onlineBotCount = GetPlayerbotsAmount();
                sLog.outString("PLAYERBOT_POPULATION_SCALE_DOWN population=%s removed=%u online=%u quota=%u",
                    BotPopulationPolicy::PopulationName(population), removed, online[uint8(population)] - removed,
                    sPlayerbotAIConfig.population.OnlineQuota(population, maxAllowedBotCount));
            }
        }
        onlineBotCount = GetPlayerbotsAmount();
    }

    std::list<uint32> availableBots = GetBots();
    uint32 availableBotCount = availableBots.size();
    
    SetAIInternalUpdateDelay(sPlayerbotAIConfig.randomBotUpdateInterval);

    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT,
        onlineBotCount < maxAllowedBotCount ? "RandomPlayerbotMgr::Login" : "RandomPlayerbotMgr::UpdateAIInternal");

    if (time(nullptr) > (EventTimeSyncTimer + 30))
        SaveCurTime();

    // TestbotWave lowers the fill target to what the released waves and the
    // login ramp allow, so AddRandomBots does not rescan every account for
    // bots it may not add. A pass that adds nothing backs off for 10 s.
    bool const testbotWaveActive = TestbotWaveActive();
    uint32 const admissionTarget = testbotWaveActive ?
        TestbotWaveAdmissionTarget(maxAllowedBotCount) : maxAllowedBotCount;
    if (availableBotCount < admissionTarget && !sWorld.IsShutdowning())
    {
        bool logInAllowed = true;
        if (sPlayerbotAIConfig.randomBotLoginWithPlayer)
        {
            logInAllowed = !players.empty();
        }

        if (logInAllowed && !testbotWaveActive)
            AddRandomBots();
        else if (logInAllowed && time(nullptr) >= testbotWaveAddBackoffUntil)
        {
            size_t const before = currentBots.size();
            AddRandomBots();
            if (currentBots.size() == before)
                testbotWaveAddBackoffUntil = time(nullptr) + 10;
        }
    }

    // A full random population used to skip this. Pinned characters are a
    // handful of explicit GUIDs, so this stays cheap at the cap too.
    if (!sWorld.IsShutdowning())
        EnsurePinnedBotsOnline();

    if (sPlayerbotAIConfig.syncLevelWithPlayers && players.size())
    {
        if (time(nullptr) > (PlayersCheckTimer + 60))
            CheckPlayers();
    }

    if (sPlayerbotAIConfig.randomBotJoinLfg && players.size())
    {
        if (time(nullptr) > (LfgCheckTimer + 30))
            CheckLfgQueue();
    }

    if (sPlayerbotAIConfig.randomBotJoinBG/* && players.size()*/)
    {
        if (time(nullptr) > (BgCheckTimer + 30))
            CheckBgQueue();
    }

    if (time(nullptr) > (OfflineGroupBotsTimer + 5) && players.size())
        AddOfflineGroupBots();

    populationWork.Finish();
    populationWatch.Finish();
    // Count every candidate, not only successful ProcessBot operations. A
    // skipped/grouped/not-due bot still costs work and must consume the budget.
    // The GUID cursor persists across passes, including failed/no-op attempts.
    uint32 updateBots = sPlayerbotAIConfig.randomBotsPerInterval;
    if (!updateBots)
        updateBots = 64;
    availableBots.sort();
    auto resume = std::find_if(availableBots.begin(), availableBots.end(),
        [this](uint32 guid) { return guid > maintenanceCursorGuid; });
    availableBots.splice(availableBots.end(), availableBots, availableBots.begin(), resume);

    {
        DetailedWork::Scope batchWork(DetailedWork::MaintenanceBatch);
        WorkSlice slice(TurtleDiagnostics::Micros(), updateBots, 5000);
        for (auto bot : availableBots)
        {
            if (!slice.Take(TurtleDiagnostics::Micros()))
                break;
            maintenanceCursorGuid = bot;
            if (GetPlayerBot(bot))
                ProcessBot(bot);
        }
    }

    uint32 maxLogins = BackgroundLoginBudget(sPlayerbotAIConfig.randomBotsMaxLoginsPerInterval);
    uint64 const admitted = uint64(onlineBotCount) + GetPendingBotLoginCount();
    maxLogins = std::min<uint32>(maxLogins, admitted < maxAllowedBotCount ? uint32(maxAllowedBotCount - admitted) : 0);
    size_t const pendingBotDbWork = CharacterDatabase.GetPendingAsyncOperationCount() +
        CharacterDatabase.GetPendingResultCount();
    if (sPlayerbotAIConfig.randomBotLoginDbQueueLimit &&
        pendingBotDbWork >= sPlayerbotAIConfig.randomBotLoginDbQueueLimit)
    {
        maxLogins = 0;
        Log::Instance().out(LOG_PERFORMANCE, "BOT_LOGIN_BACKPRESSURE pending=%u limit=%u online=%u target=%u",
            uint32(pendingBotDbWork), sPlayerbotAIConfig.randomBotLoginDbQueueLimit,
            onlineBotCount, maxAllowedBotCount);
    }
    else if (sPlayerbotAIConfig.randomBotLoginDbQueueLimit)
    {
        maxLogins = std::min<uint32>(maxLogins,
            sPlayerbotAIConfig.randomBotLoginDbQueueLimit - uint32(pendingBotDbWork));
    }

    //Log in bots
    if (sRandomPlayerbotMgr.GetDatabaseDelay("CharacterDatabase") < 10 * IN_MILLISECONDS && !sPlayerbotAIConfig.asyncBotLogin && onlineBotCount < maxAllowedBotCount && maxLogins > 0)
    {
        availableBots.sort();
        auto loginResume = std::find_if(availableBots.begin(), availableBots.end(),
            [this](uint32 guid) { return guid > loginCursorGuid; });
        availableBots.splice(availableBots.end(), availableBots, availableBots.begin(), loginResume);
        WorkSlice loginSlice(TurtleDiagnostics::Micros(), 512, 2000);
        for (auto bot : availableBots)
        {
            if (!loginSlice.Take(TurtleDiagnostics::Micros())) break;
            loginCursorGuid = bot;
            if (GetPlayerBot(bot))
                continue;   

            if (GetEventValue(bot, "login"))
                continue;

            if (onlineBotCount >= maxAllowedBotCount)
                break;

            if (ProcessBot(bot)) {
                --maxLogins;
            }

            if (maxLogins == 0)
                break;
        }
    }

    {
        DetailedWork::Scope work(DetailedWork::FreeBots);
        LoginFreeBots();
    }

    //sLog.outString("[char %d, bot %d]", CharacterDatabase.m_threadBody->m_sqlQueue.size(), CharacterDatabase.m_threadBody->m_sqlQueue.size());
   
    {
        DetailedWork::Scope work(DetailedWork::LocationLog);
        LogPlayerLocation();
    }

    {
        DetailedWork::Scope work(DetailedWork::Facing);
        DelayedFacingFix();
    }

    {
        DetailedWork::Scope work(DetailedWork::AuctionMirror);
        MirrorAh();
    }

    for (auto& [mapId, map] : sMapMgr.Maps())
    {
        sPerformanceMonitor.Init(map->GetId(), map->GetInstanceId());
    }

    //Ping character database.
    CharacterDatabase.AsyncPQuery(&RandomPlayerbotMgr::DatabasePing, sWorld.GetCurrentMSTime(), std::string("CharacterDatabase"), "SELECT 1");

    PlayerbotHolder::UpdateAIInternal(elapsed, minimal);
}

// Owner-thread admission only. Existing bots and player-directed companions are
// never logged out by this optional guard. Zero thresholds disable it completely.
uint32 RandomPlayerbotMgr::BackgroundLoginBudget(uint32 requested)
{
    uint32 const soft = sWorld.getConfig(CONFIG_UINT32_ADAPTIVE_MEMORY_SOFT);
    uint32 const hard = sWorld.getConfig(CONFIG_UINT32_ADAPTIVE_MEMORY_HARD);
    if (!soft && !hard) { memoryAdmissionPaused = false; return requested; }
    uint32 const now = WorldTimer::getMSTime();
    if (!memoryAdmissionSampleMs || WorldTimer::getMSTimeDiff(memoryAdmissionSampleMs, now) >= 1000)
    {
        memoryAdmissionSampleMs = now;
        memoryAdmissionMb = uint32(Memory::GetProcessMemory() / (1024ULL * 1024ULL));
        uint32 recover = sWorld.getConfig(CONFIG_UINT32_ADAPTIVE_MEMORY_RECOVER);
        if (hard && (!recover || recover >= hard))
            recover = soft && soft < hard ? soft : hard * 9 / 10;
        bool const wasPaused = memoryAdmissionPaused;
        if (!hard) memoryAdmissionPaused = false;
        else if (memoryAdmissionMb >= hard) memoryAdmissionPaused = true;
        else if (memoryAdmissionPaused && memoryAdmissionMb <= recover) memoryAdmissionPaused = false;
        if (wasPaused != memoryAdmissionPaused)
            Log::Instance().out(LOG_PERFORMANCE, "BOT_MEMORY_ADMISSION paused=%u memory_mb=%u soft_mb=%u hard_mb=%u recover_mb=%u",
                memoryAdmissionPaused ? 1 : 0, memoryAdmissionMb, soft, hard, recover);
    }
    if (memoryAdmissionPaused) return 0;
    // Steady per-bot cache expiry already runs on map owners; do not walk and
    // mutate every bot's AI cache from the global login manager under pressure.
    return soft && memoryAdmissionMb >= soft && requested ? std::max<uint32>(1, requested / 2) : requested;
}

// AiPlayerbot.TestbotWave*. Decisions live in TestbotWaveSchedule.h. Wave rows
// use ai_playerbot_random_bots: event 'testbot_wave' per character and
// 'testbot_wave_released' on bot 0. That table has no unique key on
// (owner, bot, event), so values are read with MIN/MAX and a character's wave
// is only written when it has none.
static uint32 const TESTBOT_WAVE_FOREVER = 0x7FFFFFFF;

bool RandomPlayerbotMgr::IsTestbotWaveEligible(uint32 guid) const
{
    auto member = testbotWaveMembers.find(guid);
    return member != testbotWaveMembers.end() &&
        ai::TestbotWaveSchedule::IsReleased(member->second.wave, testbotWaveReleased);
}

bool RandomPlayerbotMgr::TestbotWaveRejectsLogin(uint32 guid)
{
    if (!TestbotWaveActive() || IsPinnedBot(guid) || IsExternallyManaged(guid))
        return false;
    uint32 const accountId = sObjectMgr.GetPlayerAccountIdByGUID(ObjectGuid(HIGHGUID_PLAYER, guid));
    if (sPlayerbotAIConfig.PopulationOfAccountId(accountId) != ai::BotPopulation::Testbot)
        return false;
    return !IsTestbotWaveEligible(guid);
}

void RandomPlayerbotMgr::NoteTestbotWaveLevel(uint32 guid, uint32 level)
{
    auto found = testbotWaveMembers.find(guid);
    if (found == testbotWaveMembers.end())
        return;
    TestbotWaveMember& member = found->second;
    if (member.reached || member.wave >= testbotWaveReached.size())
        return;
    if (!ai::TestbotWaveSchedule::CountsTowardRelease(level, testbotWaveLayout.releaseLevel))
        return;
    member.reached = true;
    ++testbotWaveReached[member.wave];
}

// Saved levels of TESTBOTs that are not in the world. The online walk never
// sees them. One read, no writes, and a character is counted at most once.
void RandomPlayerbotMgr::RefreshTestbotWaveOfflineLevels()
{
    bool anyShort = false;
    for (uint32 wave = 1; wave <= testbotWaveLayout.waveCount && wave < testbotWaveReached.size(); ++wave)
    {
        uint32 const members = wave < testbotWaveMembersPerWave.size() ? testbotWaveMembersPerWave[wave] : 0;
        if (testbotWaveReached[wave] < members)
        {
            anyShort = true;
            break;
        }
    }
    if (!anyShort)
        return;

    std::unique_ptr<QueryResult> result(CharacterDatabase.PQuery(
        "SELECT c.guid, c.level FROM characters c "
        "INNER JOIN ai_playerbot_random_bots w ON w.bot = c.guid AND w.owner = 0 AND w.event = 'testbot_wave' "
        "WHERE c.level >= %u",
        testbotWaveLayout.releaseLevel));
    if (!result)
        return;
    do
    {
        Field* fields = result->Fetch();
        NoteTestbotWaveLevel(fields[0].GetUInt32(), fields[1].GetUInt32());
    } while (result->NextRow());
}

// TESTBOT share of the online target, limited by the login ramp. The RNDBOT
// share (MIX) and pinned characters keep their room.
uint32 RandomPlayerbotMgr::TestbotWaveAdmissionTarget(uint32 botCount)
{
    if (!m_pinnedBotsResolved)
        ResolvePinnedBots();
    uint32 const testbotQuota = sPlayerbotAIConfig.population.OnlineQuota(ai::BotPopulation::Testbot, botCount);
    uint32 const rndbotRoom = botCount > testbotQuota ? botCount - testbotQuota : 0;
    // Pinned characters are logged in on their own and count toward
    // MaxRandomBots. Filling those slots here would put them over the cap
    // once EnsurePinnedBotsOnline runs.
    uint32 const pinned = uint32(m_pinnedBots.size());
    uint32 const room = botCount > pinned ? botCount - pinned : 0;
    uint32 const testbotRoom = std::min(testbotQuota, testbotWaveRamp.ceiling);
    return uint32(std::min<uint64>(room, uint64(rndbotRoom) + testbotRoom));
}

void RandomPlayerbotMgr::RebuildTestbotWaveEligibility()
{
    testbotWaveEligiblePerAccount.clear();
    testbotWaveCap = 0;
    for (auto const& [guid, member] : testbotWaveMembers)
    {
        if (!ai::TestbotWaveSchedule::IsReleased(member.wave, testbotWaveReleased))
            continue;
        ++testbotWaveEligiblePerAccount[member.account];
        ++testbotWaveCap;
    }
}

// One transaction: wave numbers that changed, and every testbot_wave_released
// row. No character, quest, item or name row is written. A failed commit
// leaves the database as it was.
bool RandomPlayerbotMgr::CommitTestbotWaveMigration(ai::TestbotWaveSchedule::Migration const& migration, bool hasReleasedRow)
{
    if (CharacterDatabase.InTransaction())
    {
        sLog.outError("PLAYERBOT_TESTBOT_WAVE_MIGRATE aborted: a character-database transaction is already open");
        return false;
    }
    if (!CharacterDatabase.BeginTransaction())
    {
        sLog.outError("PLAYERBOT_TESTBOT_WAVE_MIGRATE aborted: BeginTransaction failed");
        return false;
    }

    std::unordered_map<uint32, std::vector<uint32>> guidsByWave;
    for (auto const& change : migration.changed)
        guidsByWave[change.second].push_back(change.first);

    for (auto const& entry : guidsByWave)
    {
        std::vector<uint32> const& ids = entry.second;
        for (size_t begin = 0; begin < ids.size(); begin += 250)
        {
            size_t const end = std::min(ids.size(), begin + 250);
            std::ostringstream sql;
            sql << "UPDATE ai_playerbot_random_bots SET `value` = " << entry.first
                << " WHERE owner = 0 AND event = 'testbot_wave' AND bot IN (";
            for (size_t i = begin; i < end; ++i)
                sql << (i == begin ? "" : ",") << ids[i];
            sql << ")";
            CharacterDatabase.Execute(sql.str().c_str());
        }
    }

    if (hasReleasedRow)
    {
        std::ostringstream sql;
        sql << "UPDATE ai_playerbot_random_bots SET `value` = " << migration.newFrontier
            << " WHERE owner = 0 AND bot = 0 AND event = 'testbot_wave_released'";
        CharacterDatabase.Execute(sql.str().c_str());
    }
    else
    {
        uint32 const now = uint32(time(nullptr));
        std::ostringstream sql;
        sql << "INSERT INTO ai_playerbot_random_bots (owner, bot, `time`, validIn, event, `value`, `data`) VALUES (0,0,"
            << now << "," << TESTBOT_WAVE_FOREVER << ",'testbot_wave_released'," << migration.newFrontier << ",NULL)";
        CharacterDatabase.Execute(sql.str().c_str());
    }

    if (!CharacterDatabase.CommitTransactionDirect())
    {
        sLog.outError("PLAYERBOT_TESTBOT_WAVE_MIGRATE commit failed");
        return false;
    }
    return true;
}

// Once per server run, on the first manager pass with the scheduler enabled:
// three reads and, the first time only, the wave rows for every character.
void RandomPlayerbotMgr::LoadTestbotWaves()
{
    testbotWaveLoaded = true;
    testbotWaveLayout = sPlayerbotAIConfig.testbotWave;
    testbotWaveMembers.clear();
    if (!m_pinnedBotsResolved)
        ResolvePinnedBots();

    std::unordered_set<uint32> testbotAccounts;
    for (uint32 accountId : sPlayerbotAIConfig.CopyRandomBotAccountIds())
    {
        if (sPlayerbotAIConfig.PopulationOfAccountId(accountId) == ai::BotPopulation::Testbot)
            testbotAccounts.insert(accountId);
    }

    std::vector<uint32> guids;
    std::unordered_map<uint32, std::pair<uint32, uint32>> characters;
    std::unique_ptr<QueryResult> result(CharacterDatabase.Query("SELECT guid, account, level FROM characters"));
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 const guid = fields[0].GetUInt32();
            uint32 const account = fields[1].GetUInt32();
            if (!testbotAccounts.count(account) || IsPinnedBot(guid))
                continue;
            guids.push_back(guid);
            characters[guid] = { account, fields[2].GetUInt32() };
        } while (result->NextRow());
    }

    std::unordered_map<uint32, uint32> stored;
    result.reset(CharacterDatabase.Query(
        "SELECT bot, MIN(`value`) FROM ai_playerbot_random_bots WHERE owner = 0 AND event = 'testbot_wave' GROUP BY bot"));
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            stored[fields[0].GetUInt32()] = fields[1].GetUInt32();
        } while (result->NextRow());
    }

    uint32 storedReleased = 0;
    bool hasReleasedRow = false;
    // No unique key on (owner, bot, event). The highest released row is the
    // stored frontier. An old testbot_wave_baseline row is not read and is
    // not deleted. Migration rewrites every released row, so MAX cannot keep
    // a value from before the repack.
    result.reset(CharacterDatabase.Query(
        "SELECT COUNT(*), MAX(`value`) FROM ai_playerbot_random_bots WHERE owner = 0 AND bot = 0 AND event = 'testbot_wave_released'"));
    if (result)
    {
        Field* fields = result->Fetch();
        hasReleasedRow = fields[0].GetUInt32() > 0;
        if (hasReleasedRow && !fields[1].IsNULL())
            storedReleased = fields[1].GetUInt32();
    }
    result.reset();

    std::vector<ai::TestbotWaveSchedule::StoredMember> storedMembers;
    storedMembers.reserve(stored.size());
    for (auto const& entry : stored)
    {
        auto character = characters.find(entry.first);
        if (character == characters.end())
            continue;
        ai::TestbotWaveSchedule::StoredMember member;
        member.guid = entry.first;
        member.wave = entry.second;
        member.level = character->second.second;
        storedMembers.push_back(member);
    }
    ai::TestbotWaveSchedule::Migration migration = ai::TestbotWaveSchedule::Plan(
        storedMembers, storedReleased, testbotWaveLayout);
    bool migrated = false;
    if (!migration.needed)
    {
        sLog.outString("PLAYERBOT_TESTBOT_WAVE_MIGRATE layout matches count=%u size=%u frontier=%u",
            testbotWaveLayout.waveCount, testbotWaveLayout.waveSize, storedReleased);
    }
    else
    {
        sLog.outString("PLAYERBOT_TESTBOT_WAVE_MIGRATE old_frontier=%u new_frontier=%u new_count=%u new_size=%u overflow=%u changed=%u",
            migration.oldFrontier, migration.newFrontier, testbotWaveLayout.waveCount, testbotWaveLayout.waveSize,
            migration.overflow, uint32(migration.changed.size()));
        for (uint32 wave = 1; wave < migration.oldCounts.size(); ++wave)
        {
            if (!migration.oldCounts[wave])
                continue;
            sLog.outString("PLAYERBOT_TESTBOT_WAVE_MIGRATE old wave=%u members=%u", wave, migration.oldCounts[wave]);
        }
        for (uint32 wave = 1; wave <= testbotWaveLayout.waveCount; ++wave)
        {
            sLog.outString("PLAYERBOT_TESTBOT_WAVE_MIGRATE new wave=%u members=%u reached_level_%u=%u",
                wave, migration.newCounts[wave], testbotWaveLayout.releaseLevel, migration.newReached[wave]);
        }
        if (CommitTestbotWaveMigration(migration, hasReleasedRow))
        {
            for (auto const& change : migration.changed)
                stored[change.first] = change.second;
            migrated = true;
        }
        else
            sLog.outError("PLAYERBOT_TESTBOT_WAVE_MIGRATE failed; the stored waves and frontier are unchanged");
    }

    ai::TestbotWaveAssignment assignment = ai::TestbotWaveSchedule::Assign(guids, stored, testbotWaveLayout);

    // Bounded statements, queued on the character database worker.
    uint32 const now = uint32(time(nullptr));
    for (size_t begin = 0; begin < assignment.added.size(); begin += 250)
    {
        std::ostringstream sql;
        sql << "INSERT INTO ai_playerbot_random_bots (owner, bot, `time`, validIn, event, `value`, `data`) VALUES ";
        size_t const end = std::min(assignment.added.size(), begin + 250);
        for (size_t i = begin; i < end; ++i)
        {
            sql << (i == begin ? "" : ",") << "(0," << assignment.added[i].first << "," << now << ","
                << TESTBOT_WAVE_FOREVER << ",'testbot_wave'," << assignment.added[i].second << ",NULL)";
        }
        CharacterDatabase.Execute(sql.str().c_str());
    }

    testbotWaveReached.assign(size_t(testbotWaveLayout.waveCount) + 1, 0);
    testbotWaveMembersPerWave = assignment.membersPerWave;
    for (auto const& [guid, wave] : assignment.waveOf)
    {
        TestbotWaveMember member;
        member.account = characters[guid].first;
        member.wave = wave;
        member.reached = false;
        testbotWaveMembers.emplace(guid, member);
        // characters.level covers bots that are offline at startup.
        NoteTestbotWaveLevel(guid, characters[guid].second);
    }

    // No migration: restore the stored frontier and do not walk levels.
    // A migration already stored the stable frontier in the same transaction.
    // The load tick still does not open another wave.
    if (migrated)
        testbotWaveReleased = migration.newFrontier;
    else
    {
        testbotWaveReleased = ai::TestbotWaveSchedule::RestoredReleased(storedReleased, testbotWaveLayout);
        if (testbotWaveReleased != storedReleased)
            SetEventValue(0, "testbot_wave_released", testbotWaveReleased, TESTBOT_WAVE_FOREVER);
    }
    RebuildTestbotWaveEligibility();
    testbotWaveRamp = ai::TestbotWaveRamp();

    sLog.outString("PLAYERBOT_TESTBOT_WAVE_LOAD characters=%u stored=%u new=%u unassigned=%u released=%u/%u stored_released=%u cap=%u migrated=%u",
        uint32(guids.size()), uint32(assignment.waveOf.size() - assignment.added.size()), uint32(assignment.added.size()),
        assignment.unassigned, testbotWaveReleased, testbotWaveLayout.waveCount,
        migrated ? migration.newFrontier : storedReleased, testbotWaveCap, migrated ? 1u : 0u);
    for (uint32 wave = 1; wave <= testbotWaveLayout.waveCount; ++wave)
        sLog.outString("PLAYERBOT_TESTBOT_WAVE_LOAD wave=%u members=%u reached_level_%u=%u released=%u",
            wave, testbotWaveMembersPerWave[wave], testbotWaveLayout.releaseLevel, testbotWaveReached[wave],
            wave <= testbotWaveReleased ? 1u : 0u);
    if (assignment.unassigned)
        sLog.outError("PLAYERBOT_TESTBOT_WAVE: %u TESTBOT characters do not fit in %u waves of %u and will not be logged in.",
            assignment.unassigned, testbotWaveLayout.waveCount, testbotWaveLayout.waveSize);
}

// Every manager pass: ramp arithmetic. Every 5 s: saved levels of offline
// members, then one walk over the online bots for the admitted count,
// drainable TESTBOTs outside the released waves and live levels not saved yet.
void RandomPlayerbotMgr::UpdateTestbotWaves()
{
    if (!sPlayerbotAIConfig.testbotWave.enabled)
        return;
    bool const justLoaded = !testbotWaveLoaded;
    if (justLoaded)
        LoadTestbotWaves();

    uint32 const now = WorldTimer::getMSTime();
    uint32 const elapsed = testbotWaveLastAdvanceMs ? WorldTimer::getMSTimeDiff(testbotWaveLastAdvanceMs, now) : 0;
    testbotWaveLastAdvanceMs = now;

    if (!testbotWaveLastCountMs || WorldTimer::getMSTimeDiff(testbotWaveLastCountMs, now) >= 5000)
    {
        testbotWaveLastCountMs = now;
        // Load already counted characters.level, including offline bots.
        if (!justLoaded)
            RefreshTestbotWaveOfflineLevels();
        uint32 admitted = 0, drainable = 0;
        ForEachPlayerbot([&](Player* bot)
        {
            if (!bot || !bot->GetSession())
                return;
            uint32 const guid = bot->GetGUIDLow();
            auto found = testbotWaveMembers.find(guid);
            if (found != testbotWaveMembers.end())
            {
                TestbotWaveMember& member = found->second;
                NoteTestbotWaveLevel(guid, bot->GetLevel());
                if (ai::TestbotWaveSchedule::IsReleased(member.wave, testbotWaveReleased))
                {
                    ++admitted;
                    return;
                }
            }
            else if (IsPinnedBot(guid) ||
                sPlayerbotAIConfig.PopulationOfAccountId(bot->GetSession()->GetAccountId()) != ai::BotPopulation::Testbot)
                return;

            // Same exemption as the drain: a bot with a real player stays.
            PlayerbotAI* ai = GetBotAI(bot);
            if (ai && !ai->HasActivePlayerMaster())
                ++drainable;
        });
        testbotWaveAdmitted = admitted + GetPendingBotLoginCount();
        testbotWaveIneligibleOnline = drainable;

        // Not on the activation pass: levels loaded with the schedule must not
        // open the next wave in the same tick. One wave per check after that,
        // from the frontier wave alone (offline members included).
        if (!justLoaded && testbotWaveReleased < testbotWaveReached.size())
        {
            uint32 const frontier = testbotWaveReleased;
            uint32 const released = ai::TestbotWaveSchedule::ReleasedFrontier(
                frontier, testbotWaveMembersPerWave, testbotWaveReached, testbotWaveLayout);
            if (released != frontier)
            {
                uint32 const frontierMembers = frontier < testbotWaveMembersPerWave.size() ?
                    testbotWaveMembersPerWave[frontier] : 0;
                sLog.outString("PLAYERBOT_TESTBOT_WAVE_RELEASE wave=%u frontier=%u frontier_members=%u frontier_reached_level_%u=%u release_percent=%u",
                    released, frontier, frontierMembers, testbotWaveLayout.releaseLevel,
                    testbotWaveReached[frontier], testbotWaveLayout.releasePercent);
                testbotWaveReleased = released;
                SetEventValue(0, "testbot_wave_released", released, TESTBOT_WAVE_FOREVER);
                RebuildTestbotWaveEligibility();
            }
        }
    }

    // bot_count is the hard online limit. The released roster can be larger;
    // the ramp must not keep admitting up to that roster.
    uint32 const onlineTarget = GetEventValue(0, "bot_count");
    uint32 const testbotQuota = sPlayerbotAIConfig.population.OnlineQuota(ai::BotPopulation::Testbot, onlineTarget);
    uint32 const rampCap = std::min(testbotWaveCap, testbotQuota);
    testbotWaveRamp.Advance(elapsed, testbotWaveAdmitted, rampCap, testbotWaveLayout.loginsPerMinute);

    if (sPlayerbotAIConfig.populationLogInterval &&
        (!testbotWaveLastLogMs || WorldTimer::getMSTimeDiff(testbotWaveLastLogMs, now) >= sPlayerbotAIConfig.populationLogInterval))
    {
        testbotWaveLastLogMs = now;
        uint32 const last = testbotWaveReleased;
        uint32 const lastMembers = last < testbotWaveMembersPerWave.size() ? testbotWaveMembersPerWave[last] : 0;
        uint32 const lastReached = last < testbotWaveReached.size() ? testbotWaveReached[last] : 0;
        sLog.outString("PLAYERBOT_TESTBOT_WAVE released=%u/%u cap=%u ceiling=%u admitted=%u drainable_outside=%u frontier_members=%u frontier_reached_level_%u=%u release_percent=%u",
            last, testbotWaveLayout.waveCount, testbotWaveCap, testbotWaveRamp.ceiling, testbotWaveAdmitted,
            testbotWaveIneligibleOnline, lastMembers, testbotWaveLayout.releaseLevel,
            lastReached, testbotWaveLayout.releasePercent);
    }
}

void RandomPlayerbotMgr::ScaleBotActivity()
{
    float activityPercentage = getActivityPercentage();

    //if (activityPercentage >= 100.0f || activityPercentage <= 0.0f) pid.reset(); //Stop integer buildup during max/min activity

    //    % increase/decrease                   wanted diff                                         , avg diff
    float activityPercentageMod = pid.calculate(sRandomPlayerbotMgr.GetPlayers().empty() ? sPlayerbotAIConfig.diffEmpty : sPlayerbotAIConfig.diffWithPlayer, sWorld.GetAverageDiff());

    activityPercentage = activityPercentageMod + 50;

    //Cap the percentage between 0 and 100.
    activityPercentage = std::max(0.0f, std::min(100.0f, activityPercentage));

    setActivityPercentage(activityPercentage);

    if (sPlayerbotAIConfig.hasLog("activity_pid.csv"))
    {
        double virtualMemUsedByMe = 0;
#if PLATFORM == PLATFORM_WINDOWS
        PROCESS_MEMORY_COUNTERS_EX pmc;
        GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc));
        virtualMemUsedByMe = pmc.PrivateUsage;
#endif

        std::ostringstream out;
        out << sWorld.GetCurrentMSTime() << ", ";

        out << sWorld.GetCurrentDiff() << ",";
        out << sWorld.GetAverageDiff() << ",";
        out << sWorld.GetMaxDiff() << ",";
        out << virtualMemUsedByMe << ",";
        out << activityPercentage << ",";
        out << activityPercentageMod << ",";
        out << activeBots << ",";
        out << GetPlayerbotsAmount() << ",";

        float totalLevel = 0, totalGold = 0, totalGearscore = 0;

        if (sPlayerbotAIConfig.randomBotAutologin)
        {
            ForEachPlayerbot([&](Player* bot)
            {
                if (GetBotAI(bot)->AllowActivity())
                {
                    std::string bracket = "level:" + std::to_string(bot->GetLevel() / 10);

                    float level = GetBotAI(bot)->GetLevelFloat();
                    totalLevel += level;
                    float gold = bot->GetMoney() / 10000;
                    totalGold += gold;
                    float gearscore = GetBotAI(bot)->GetEquipGearScore(bot, false, false);
                    totalGearscore += gearscore;

                    const uint32 botGuid = bot->GetObjectGuid().GetCounter();
                    PushMetric(botPerformanceMetrics[bracket], botGuid, level);
                    PushMetric(botPerformanceMetrics["gold"], botGuid, gold);
                    PushMetric(botPerformanceMetrics["gearscore"], botGuid, gearscore);
                }
            });
        }

        out << std::fixed << std::setprecision(4);
        out << totalLevel << ",";

        for (uint8 i = 0; i < (DEFAULT_MAX_LEVEL / 10) + 1; i++)
        {
            out << GetMetricDelta(botPerformanceMetrics["level:" + std::to_string(i)]) * 12 * 60 << ",";
        }

        out << totalGold << ",";
        out << GetMetricDelta(botPerformanceMetrics["gold"]) * 12 * 60 << ",";
        out << totalGearscore << ",";
        out << GetMetricDelta(botPerformanceMetrics["gearscore"]) * 12 * 60 << ",";
        //out << CharacterDatabase.m_threadBody->m_sqlQueue.size();

        sPlayerbotAIConfig.log("activity_pid.csv", out.str().c_str());
    }
}

void RandomPlayerbotMgr::LoginFreeBots()
{
    if (!sPlayerbotAIConfig.freeAltBots.empty() && sPlayerbotAIConfig.botAutologin != BotAutoLogin::LOGIN_ONLY_ALWAYS_ACTIVE)
    {
        std::vector<std::pair<uint32, uint32>> botsToRemove;

        for (auto [accountId, botGuid] : sPlayerbotAIConfig.freeAltBots)
        {
            ObjectGuid guid(ObjectGuid(HIGHGUID_PLAYER, botGuid));
            Player* bot = sObjectMgr.GetPlayer(guid, false);

            if (!bot)
            {
                sLog.outDetail("Add player %d", botGuid);
                AddPlayerBot(botGuid, accountId);
            }
            else if (!bot->IsBeingTeleported())
            {
                if (sRandomPlayerbotMgr.GetValue(botGuid, "create levelup"))
                {
                    PlayerbotFactory factory(bot, bot->GetLevel());
                    factory.Randomize(true, false);

                    sRandomPlayerbotMgr.SetValue(botGuid, "create levelup", 0);
                }

                Player* master = nullptr;

                if (sRandomPlayerbotMgr.GetValue(botGuid, "create group"))
                {
                    std::string groupWith = sRandomPlayerbotMgr.GetData(botGuid, "create group");

                    if (!groupWith.empty())
                    {
                        master = sObjectAccessor.FindPlayerByName(groupWith.c_str());

                        if (master)
                        {
                            GetBotAI(bot)->DoSpecificAction("join", Event("create group", "", master));
                        }
                    }

                    sRandomPlayerbotMgr.SetValue(botGuid, "create group", 0);
                }

                if (sRandomPlayerbotMgr.GetValue(botGuid, "create gear"))
                {
                    std::string gear = sRandomPlayerbotMgr.GetData(botGuid, "create gear");
                    if (gear == "empty")
                    {
                        for (uint8 slot = 0; slot < EQUIPMENT_SLOT_END; ++slot)
                        {
                            bot->DestroyItem(INVENTORY_SLOT_BAG_0, slot, true);
                        }
                    }

                    else if (gear == "green" || gear == "uncommon")
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel(), ITEM_QUALITY_UNCOMMON);
                        factory.EquipGear();
                    }
                    else if (gear == "blue" || gear == "rare")
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel(), ITEM_QUALITY_RARE);
                        factory.EquipGear();
                    }
                    else if (gear == "purple" || gear == "epic")
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel(), ITEM_QUALITY_EPIC);
                        factory.EquipGear();
                    }
                    else if (gear == "upgrade")
                    {
                        PlayerbotFactory factory(bot, master ? master->GetLevel() : bot->GetLevel(), ITEM_QUALITY_NORMAL);
                        factory.UpgradeGear(false);
                    }
                    else if (gear == "sync")
                    {
                        PlayerbotFactory factory(bot, master ? master->GetLevel() : bot->GetLevel(), ITEM_QUALITY_NORMAL);
                        factory.UpgradeGear(true);
                    }
                    else if (gear == "best")
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel());
                        factory.EquipGearBest();
                    }
                    else if (gear == "partial")
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel());
                        factory.EquipGearPartialUpgrade();
                    }
                    else
                    {
                        PlayerbotFactory factory(bot, bot->GetLevel());
                        factory.EquipGear();
                    }
                }

                if (GetEventValue(botGuid, "test"))
                {
                    PlayerbotAI* ai = GetBotAI(bot);
                    AiObjectContext* context = ai->GetAiObjectContext();
                    std::string testName = GetEventData(botGuid, "test");
                    testName = std::regex_replace(testName, std::regex("\\'"), "'");
                    std::string strategyName = "test::" + testName;
                    ai->ChangeStrategy("+" + strategyName, BotState::BOT_STATE_NON_COMBAT);
                    SET_AI_VALUE2(bool, "manual bool", "is running test", true);

                    sRandomPlayerbotMgr.SetValue(botGuid, "test", 0);
                }

                if (!IsRandomBot(bot) && GetPlayerBot(guid)) //Place bot in player manager.
                {
                    for (auto& [mGuid, master] : players)
                    {
                        ObjectGuid masterGuid(ObjectGuid(HIGHGUID_PLAYER, mGuid));
                        if (accountId == sObjectMgr.GetPlayerAccountIdByGUID(masterGuid))
                        {
                            PlayerbotMgr* mgr = GetBotMgr(master);
                            if (mgr)
                            {
                                MovePlayerBot(guid, mgr);
                            }
                        }
                    }
                }

                if (master)
                    bot->TeleportTo(WorldPosition(master));

                BotAlwaysOnline always = BotAlwaysOnline(sRandomPlayerbotMgr.GetValue(botGuid, "always"));
                if (always != BotAlwaysOnline::ACTIVE)
                {
                    botsToRemove.push_back({accountId, botGuid});
                }
            }
        }

        sPlayerbotAIConfig.freeAltBots.remove_if([&](const std::pair<uint32, uint32>& entry) {
            return std::find(botsToRemove.begin(), botsToRemove.end(), entry) != botsToRemove.end();
        });
    }
}

void RandomPlayerbotMgr::DelayedFacingFix()
{
    if (!sPlayerbotAIConfig.turnInRpg)
        return;

    for (auto& fMap : facingFix) {
        for (auto& fInstance : fMap.second) {
            for (auto obj : fInstance.second) {
                if (time(0) - obj.second > 5)
                {
                    if (!obj.first.IsCreature())
                        continue;

                    GuidPosition guidP(obj.first, WorldPosition(fMap.first, 0, 0, 0));

                    Creature* unit = guidP.GetCreature(fInstance.first);

                    if (!unit)
                        continue;

                    CreatureData const* data = guidP.GetCreatureData();

                    if (!data)
                        continue;

                    if (unit->GetOrientation() == data->position.orientation)
                        continue;

                    unit->SetFacingTo(data->position.orientation);
                }
            }
        }
        facingFix[fMap.first].clear();
    }
}

void RandomPlayerbotMgr::DatabasePing(QueryResult* result, uint32 pingStart, std::string db)
{
    sRandomPlayerbotMgr.SetDatabaseDelay(db, sWorld.GetCurrentMSTime() - pingStart);
    delete result;
}

void RandomPlayerbotMgr::LoadNamedLocations()
{
    namedLocations.clear();

    auto result = WorldDatabase.Query("SELECT `name`, `map_id`, `position_x`, `position_y`, `position_z`, `orientation` FROM `ai_playerbot_named_location` WHERE `name` NOT LIKE 'FISH_LOCATION%'");

    if (!result)
    {
        sLog.outString(">> Loaded 0 named locations - table is empty!");
        sLog.outString();
        return;
    }

    uint32 count = 0;
    do
    {
        ++count;

        Field* fields = result->Fetch();

        std::string name = fields[0].GetCppString();
        uint32 mapId = fields[1].GetUInt32();
        float positionX = fields[2].GetFloat();
        float positionY = fields[3].GetFloat();
        float positionZ = fields[4].GetFloat();
        float orientation = fields[5].GetFloat();

        AddNamedLocation(name, WorldLocation(mapId, positionX, positionY, positionZ, orientation));
    } while (result->NextRow());

    sLog.outString(">> Loaded %u named locations", count);
    sLog.outString();
}

bool RandomPlayerbotMgr::AddNamedLocation(std::string const& name, WorldLocation const& location)
{
    if (namedLocations.find(name) != namedLocations.end())
    {
        sLog.outError("RandomPlayerbotMgr::AddNamedLocation: Failed to add named location '%s' - already exists!", name.c_str());
        return false;
    }

    namedLocations[name] = location;

    return true;
}

bool RandomPlayerbotMgr::GetNamedLocation(std::string const& name, WorldLocation& location)
{
    auto itr = namedLocations.find(name);
    if (itr == namedLocations.end())
    {
        sLog.outError("RandomPlayerbotMgr::GetNamedLocation: Named location '%s' not found! Please ensure that your ai_playerbot_named_location table is up to date.", name.c_str());
        return false;
    }

    location = itr->second;

    return true;
}

uint32 RandomPlayerbotMgr::AddRandomBots()
{
    uint32 maxAllowedBotCount = GetEventValue(0, "bot_count");    
    bool const testbotWaveActive = TestbotWaveActive();
    uint32 currentAllowedBotCount = testbotWaveActive ?
        TestbotWaveAdmissionTarget(maxAllowedBotCount) : maxAllowedBotCount;

    uint32 maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);
    float currentAvgLevel = 0, wantedAvgLevel = 0, randomAvgLevel = 0;

    if(sPlayerbotAIConfig.asyncBotLogin)
        return 0;
  
    if (currentBots.size() < currentAllowedBotCount)
    {
        if (sPlayerbotAIConfig.syncLevelWithPlayers)
        {
            maxLevel = std::max(sPlayerbotAIConfig.randomBotMinLevel, std::min(playersLevel + sPlayerbotAIConfig.syncLevelMaxAbove, sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL)));

            wantedAvgLevel = maxLevel / 2;
            uint32 botsAmount = 0;
            ForEachPlayerbot([&](Player* bot)
            {
                currentAvgLevel += bot->GetLevel();
                botsAmount++;
            });
                

            if(currentAvgLevel)
            {
                currentAvgLevel = currentAvgLevel / botsAmount;
            }

            randomAvgLevel = (sPlayerbotAIConfig.randomBotMinLevel + std::max(sPlayerbotAIConfig.randomBotMinLevel, std::min(playersLevel+ sPlayerbotAIConfig.syncLevelMaxAbove, sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL)))) / 2;
        }

        currentAllowedBotCount -= currentBots.size();

        // Never build the entire population in one world tick. The old code
        // selected up to all 4,000 bots and wrapped every event mutation in a
        // single transaction, blocking player traffic and deadlocking with
        // concurrent bot-login callbacks. Admit a small activation batch;
        // subsequent manager passes continue filling the target population.
        uint32 const activationBatch = std::max<uint32>(1, sPlayerbotAIConfig.randomBotsMaxLoginsPerInterval * 2);
        currentAllowedBotCount = std::min(currentAllowedBotCount, activationBatch);
        int32 neededAddBots = currentAllowedBotCount;

    // BOTPROBE - temporary. Bots below level 20 are almost never online (2.4%)
    // while those at 30-49 are online 96% of the time, and measurement has ruled
    // out guid order, class, race, the logout event and any level filter. The
    // only gate left is the classRaceAllowed quota, which lives in memory only.
    // Counts every row this loop looks at, by level band and by the reason it
    // was skipped, so the answer comes from one startup instead of another guess.
    uint32 botProbe[7][7] = {};
#define BOTPROBE(b, r) do { botProbe[(b)][(r)]++; } while (0)      

        // AiPlayerbot.PopulationMode: online share per population (MIX uses
        // PopulationRndbotPercent). Pinned characters are outside the quota.
        bool const populationQuota = sPlayerbotAIConfig.population.ModeConfigured();
        uint32 populationOnline[3] = { 0, 0, 0 };
        // TestbotWave: released members per account already in currentBots.
        // An account whose released members are all taken is skipped before
        // its character query.
        std::unordered_map<uint32, uint32> testbotWaveTaken;
        uint32 testbotQueuedEligible = 0;
        if (populationQuota)
        {
            for (uint32 guid : currentBots)
            {
                if (IsPinnedBot(guid))
                    continue;
                ++populationOnline[uint8(sPlayerbotAIConfig.PopulationOfAccountId(
                    sObjectMgr.GetPlayerAccountIdByGUID(ObjectGuid(HIGHGUID_PLAYER, guid))))];
                if (testbotWaveActive && IsTestbotWaveEligible(guid))
                {
                    ++testbotWaveTaken[testbotWaveMembers[guid].account];
                    ++testbotQueuedEligible;
                }
            }
        }
        // Released members already selected, and logins already in flight.
        // Unreleased characters in currentBots do not use this room.
        uint32 testbotBatchAdmitted = std::max(testbotWaveAdmitted, testbotQueuedEligible);
        auto testbotWaveSlotFree = [&]()
        {
            return testbotBatchAdmitted < testbotWaveRamp.ceiling;
        };

        bool enoughBotsForCriteria = true;

        for (uint32 noCriteria = 0; noCriteria < 3; noCriteria++)
        {
            int32  classRaceAllowed[MAX_CLASSES][MAX_RACES] = { 0 };

            for (uint32 race = 1; race < MAX_RACES; ++race)
            {
                for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
                {
                    if (sPlayerbotAIConfig.useFixedClassRaceCounts)
                    {
                        classRaceAllowed[cls][race] = sPlayerbotAIConfig.fixedClassRaceCounts[{cls, race}];
                    }
                    else
                    {
                        if (sPlayerbotAIConfig.classRaceProbability[cls][race])
                            classRaceAllowed[cls][race] = ((sPlayerbotAIConfig.classRaceProbability[cls][race] * maxAllowedBotCount / sPlayerbotAIConfig.classRaceProbabilityTotal) + 1) * (noCriteria + 1);
                    }
                }
            }

            // The account list used to be walked in the same order on every pass
            // while classRaceAllowed is one global quota - so the first accounts
            // spent it and everything behind them was never reached at all.
            // Measured with the counters below before this fix: accounts 14-135
            // were online ~99% of the time, everything from 138 up sat at 4-6%,
            // and their levels followed, 37 against 11, because only the bots the
            // loop could reach ever got to play. That also starved the LFT queue
            // of low level companions. Shuffling per pass gives every account the
            // same chance of being served first.
            std::vector<uint32> accountOrder(sPlayerbotAIConfig.randomBotAccounts.begin(),
                                             sPlayerbotAIConfig.randomBotAccounts.end());
            std::shuffle(accountOrder.begin(), accountOrder.end(), *GetRandomGenerator());

            for (std::vector<uint32>::iterator i = accountOrder.begin(); i != accountOrder.end(); i++)
            {
                uint32 accountId = *i;

                ai::BotPopulation const accountPopulation = populationQuota ?
                    sPlayerbotAIConfig.PopulationOfAccountId(accountId) : ai::BotPopulation::None;
                if (populationQuota && !sPlayerbotAIConfig.population.QuotaAllowsLogin(
                        accountPopulation, populationOnline[uint8(accountPopulation)], maxAllowedBotCount))
                    continue;

                if (testbotWaveActive && accountPopulation == ai::BotPopulation::Testbot)
                {
                    if (!testbotWaveSlotFree())
                        continue;
                    auto eligible = testbotWaveEligiblePerAccount.find(accountId);
                    if (eligible == testbotWaveEligiblePerAccount.end())
                        continue;
                    auto taken = testbotWaveTaken.find(accountId);
                    if (taken != testbotWaveTaken.end() && taken->second >= eligible->second)
                        continue;
                }

                std::unique_ptr<QueryResult> result;

                if (noCriteria == 2)
                {
                    result.reset(CharacterDatabase.PQuery("SELECT guid, level, totaltime, race, class FROM characters WHERE account = '%u'", accountId));
                }
                else
                {
                    bool needToIncrease = wantedAvgLevel && currentAvgLevel + 1 < wantedAvgLevel;
                    bool needToLower = wantedAvgLevel && currentAvgLevel > wantedAvgLevel + 1;
                    bool rndCanIncrease = !sPlayerbotAIConfig.disableRandomLevels && randomAvgLevel > currentAvgLevel;
                    bool rndCanLower = !sPlayerbotAIConfig.disableRandomLevels && randomAvgLevel < currentAvgLevel;

                    std::string query = "SELECT guid, level, totaltime, race, class FROM characters WHERE account = '%u' AND level <= %u";
                    std::string wasRand = sPlayerbotAIConfig.instantRandomize ? "totaltime" : "(level > 1)";

                    if (needToIncrease) //We need more higher level bots.
                    {
                        query += " AND (level > %u";
                        if (rndCanIncrease) //Log in higher level bots or bots that will be randomized.
                            query += " OR !" + wasRand;
                        query += ")";

                        result.reset(CharacterDatabase.PQuery(query.c_str(), accountId, maxLevel, (uint32)wantedAvgLevel));
                    }
                    else
                    {
                        if (needToLower && !rndCanLower) //Do not load unrandomized if it'll only increase level.
                            query += " AND " + wasRand;

                        result.reset(CharacterDatabase.PQuery(query.c_str(), accountId, maxLevel));
                    }
                }

                if (!result)
                    continue;

                do
                {
                    Field* fields = result->Fetch();
                    uint32 guid = fields[0].GetUInt32();
                    uint32 level = fields[1].GetUInt32();
                    uint32 totaltime = fields[2].GetUInt32();
                    uint32 race = fields[3].GetUInt32();
                    uint32 cls = fields[4].GetUInt32();

                    uint32 const band = std::min<uint32>(level / 10, 6);
                    BOTPROBE(band, 0);

                    if (GetEventValue(guid, "add"))
                    {
                        BOTPROBE(band, 1);
                        if (!noCriteria)
                            classRaceAllowed[cls][race]--;
                        continue;
                    }

                    if (GetEventValue(guid, "logout"))
                    {
                        BOTPROBE(band, 2);
                        continue;
                    }

                    if (GetPlayerBot(guid))
                    {
                        BOTPROBE(band, 3);
                        if (!noCriteria)
                            classRaceAllowed[cls][race]--;
                        continue;
                    }

                    if (std::find(currentBots.begin(), currentBots.end(), guid) != currentBots.end())
                    {
                        BOTPROBE(band, 4);
                        if (!noCriteria)
                            classRaceAllowed[cls][race]--;
                        continue;
                    }

                    if (classRaceAllowed[cls][race] <= 0)
                    {
                        BOTPROBE(band, 5);
                        continue;
                    }

                    if (populationQuota && !sPlayerbotAIConfig.population.QuotaAllowsLogin(
                            accountPopulation, populationOnline[uint8(accountPopulation)], maxAllowedBotCount))
                    {
                        BOTPROBE(band, 5);
                        break;
                    }

                    if (testbotWaveActive && accountPopulation == ai::BotPopulation::Testbot)
                    {
                        auto waveMember = testbotWaveMembers.find(guid);
                        uint32 const wave = waveMember == testbotWaveMembers.end() ? 0u : waveMember->second.wave;
                        // AdmitBatch: a closed wave is skipped and does not take a
                        // slot. A full ramp stops this account.
                        if (!ai::TestbotWaveSchedule::MayStartLogin(
                                wave, testbotWaveReleased, testbotBatchAdmitted, testbotWaveRamp.ceiling))
                        {
                            BOTPROBE(band, 5);
                            if (!ai::TestbotWaveSchedule::IsReleased(wave, testbotWaveReleased))
                                continue;
                            break;
                        }
                        ++testbotWaveTaken[accountId];
                    }

                    BOTPROBE(band, 6);
                    SetEventValue(guid, "add", 1, urand(sPlayerbotAIConfig.minRandomBotInWorldTime, sPlayerbotAIConfig.maxRandomBotInWorldTime));
                    SetEventValue(guid, "logout", 0, 0);
                    currentBots.push_back(guid);
                    if (populationQuota)
                        ++populationOnline[uint8(accountPopulation)];
                    if (testbotWaveActive && accountPopulation == ai::BotPopulation::Testbot)
                        ++testbotBatchAdmitted;

                    if(!noCriteria)
                        classRaceAllowed[cls][race]--;

                    if (wantedAvgLevel)
                    {
                        if (sPlayerbotAIConfig.instantRandomize ? totaltime : level > 1)
                            currentAvgLevel += (float)level / currentBots.size();
                        else
                            currentAvgLevel += (float)level + randomAvgLevel; //Use predicted randomized level. This will be wrong but avarage out correct.
                    }

                    currentAllowedBotCount--;
                    neededAddBots--;

                    if (!currentAllowedBotCount)
                        break;

                } while (result->NextRow());

                if (!currentAllowedBotCount)
                    break;
            }

            if (!currentAllowedBotCount)
                break;

            {
        uint32 gesamt = 0;
        for (uint32 b = 0; b < 7; ++b)
            gesamt += botProbe[b][0];

        if (gesamt)
        {
            sLog.outBasic("BOTPROBE: band | seen | has-add | logout | in-world | in-list | quota | taken");
            for (uint32 b = 0; b < 7; ++b)
            {
                if (!botProbe[b][0])
                    continue;
                sLog.outBasic("BOTPROBE: %2u-%2u | %5u | %7u | %6u | %8u | %7u | %5u | %5u",
                    b * 10, b * 10 + 9, botProbe[b][0], botProbe[b][1], botProbe[b][2],
                    botProbe[b][3], botProbe[b][4], botProbe[b][5], botProbe[b][6]);
            }
        }
    }
#undef BOTPROBE

    if (showLoginWarning && neededAddBots > 0)
            {
                sLog.outError("Not enough accounts to meet selection criteria. A random selection of bots was activated to fill the server.");

                if (sPlayerbotAIConfig.syncLevelWithPlayers)
                    sLog.outError("Only bots between level %d and %d are selected to sync with player level", uint32((currentAvgLevel + 1 < wantedAvgLevel) ? wantedAvgLevel : 1), maxLevel);

                ChatHelper chat(nullptr);

                for (uint32 race = 1; race < MAX_RACES; ++race)
                {
                    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
                    {

                            int32 moreWanted = classRaceAllowed[cls][race];
                            if (moreWanted > 0)
                            {
                                if (sPlayerbotAIConfig.useFixedClassRaceCounts)
                                {
                                    int32 totalWanted = sPlayerbotAIConfig.fixedClassRaceCounts[{cls, race}];
                                    sLog.outError("%d %s %ss needed but only %d found.", totalWanted, chat.formatRace(race).c_str(), chat.formatClass(cls).c_str(), totalWanted - moreWanted);
                                }
                                else
                                {
                                    int32 totalWanted = ((sPlayerbotAIConfig.classRaceProbability[cls][race] * maxAllowedBotCount / sPlayerbotAIConfig.classRaceProbabilityTotal) + 1);
                                    float percentage = float(sPlayerbotAIConfig.classRaceProbability[cls][race]) * 100.0f / sPlayerbotAIConfig.classRaceProbabilityTotal;
                                    sLog.outError("%d %s %ss needed to get %3.2f%% of total but only %d found.", totalWanted, chat.formatRace(race).c_str(), chat.formatClass(cls).c_str(), percentage, totalWanted - moreWanted);
                                }
                            }
                        
                    }
                }

                showLoginWarning = false;
            }
        }

        // Account shortage is the configured login pool against the online
        // target, not the bots this pass has not admitted yet. The old test
        // divided that leftover by 9 with integer division, so a gap of 1..8
        // logged "Need 0 more" on every manager pass while the accounts
        // already held the target.
        if (sPlayerbotAIConfig.randomBotAutoCreate && !sPlayerbotAIConfig.useFixedClassRaceCounts)
        {
#ifdef MANGOSBOT_TWO
            uint32 const charsPerAccount = 10;
#else
            uint32 const charsPerAccount = 9;
#endif
            uint64 const accountSlots = uint64(sPlayerbotAIConfig.randomBotAccounts.size()) * charsPerAccount;
            uint32 needAccounts = 0;
            if (accountSlots < maxAllowedBotCount)
                needAccounts = uint32((uint64(maxAllowedBotCount) - accountSlots + charsPerAccount - 1) / charsPerAccount);

            static uint32 loggedAccountNeed = 0;
            if (needAccounts == 0)
                loggedAccountNeed = 0;
            else if (needAccounts != loggedAccountNeed)
            {
                sLog.outError("Not enough random bot accounts available. Need %u more!!", needAccounts);
                loggedAccountNeed = needAccounts;
            }
        }
      
    }

    return currentBots.size();
}

void RandomPlayerbotMgr::LoadBattleMastersCache()
{
    BattleMastersCache.clear();

    sLog.outString("---------------------------------------");
    sLog.outString("          Loading BattleMasters Cache  ");
    sLog.outString("---------------------------------------");
    sLog.outString();

    auto result = WorldDatabase.Query("SELECT `entry`,`bg_template` FROM `battlemaster_entry`");

    uint32 count = 0;

    if (!result)
    {
        sLog.outString(">> Loaded 0 battlemaster entries - table is empty!");
        sLog.outString();
        return;
    }

    do
    {
        ++count;

        Field* fields = result->Fetch();

        uint32 entry = fields[0].GetUInt32();
        uint32 bgTypeId = fields[1].GetUInt32();

        CreatureInfo const* bmaster = sObjectMgr.GetCreatureTemplate(entry);
        if (!bmaster)
            continue;

#ifdef MANGOS
        FactionTemplateEntry const* bmFaction = sFactionTemplateStore.LookupEntry(bmaster->FactionAlliance);
#endif
#ifdef CMANGOS
        FactionTemplateEntry const* bmFaction = sFactionTemplateStore.LookupEntry(bmaster->Faction);
#endif
        uint32 bmFactionId = bmFaction->faction;
#ifdef MANGOS
        FactionEntry const* bmParentFaction = sFactionStore.LookupEntry(bmFactionId);
#endif
#ifdef CMANGOS
#ifdef MANGOSBOT_ONE
        FactionEntry const* bmParentFaction = sFactionStore.LookupEntry<FactionEntry>(bmFactionId);
#else
        FactionEntry const* bmParentFaction = sFactionStore.LookupEntry(bmFactionId);
#endif
#endif
        uint32 bmParentTeam = bmParentFaction->team;
        Team bmTeam = TEAM_BOTH_ALLOWED;
        if (bmParentTeam == 891)
            bmTeam = ALLIANCE;
        if (bmFactionId == 189)
            bmTeam = ALLIANCE;
        if (bmParentTeam == 892)
            bmTeam = HORDE;
        if (bmFactionId == 66)
            bmTeam = HORDE;

        BattleMastersCache[bmTeam][BattleGroundTypeId(bgTypeId)].insert(BattleMastersCache[bmTeam][BattleGroundTypeId(bgTypeId)].end(), entry);
        sLog.outDetail("Cached Battmemaster #%d for BG Type %d (%s)", entry, bgTypeId, bmTeam == ALLIANCE ? "Alliance" : bmTeam == HORDE ? "Horde" : "Neutral");

    } while (result->NextRow());

    sLog.outString(">> Loaded %u battlemaster entries", count);
    sLog.outString();
}

void RandomPlayerbotMgr::CheckBgQueue()
{
    if (!BgCheckTimer)
        BgCheckTimer = time(nullptr);

    if (time(nullptr) < (BgCheckTimer + 30))
    {
        return;
    }
    else
    {
        BgCheckTimer = time(nullptr);
    }

    sLog.outDetail("Checking BG Queue...");

    for (int i = BG_BRACKET_ID_FIRST; i < MAX_BATTLEGROUND_BRACKETS; ++i)
    {
        for (int j = BATTLEGROUND_QUEUE_AV; j < MAX_BATTLEGROUND_QUEUE_TYPES; ++j)
        {
            BgPlayers[j][i][0] = 0;
            BgPlayers[j][i][1] = 0;
            BgBots[j][i][0] = 0;
            BgBots[j][i][1] = 0;
            ArenaBots[j][i][0][0] = 0;
            ArenaBots[j][i][0][1] = 0;
            ArenaBots[j][i][1][0] = 0;
            ArenaBots[j][i][1][1] = 0;
            NeedBots[j][i][0] = false;
            NeedBots[j][i][1] = false;
        }
    }

    for (auto i : players)
    {
        Player* player = i.second;

        if (!player || !player->IsInWorld())
            continue;

        if (!player->InBattleGroundQueue())
            continue;

        if (player->InBattleGround() && player->GetBattleGround()->GetStatus() == STATUS_WAIT_LEAVE)
            continue;

        for (int i = 0; i < PLAYER_MAX_BATTLEGROUND_QUEUES; ++i)
        {
            BattleGroundQueueTypeId queueTypeId = player->GetBattleGroundQueueTypeId(i);
            if (queueTypeId == BATTLEGROUND_QUEUE_NONE)
                continue;

            uint32 TeamId = player->GetTeam() == ALLIANCE ? 0 : 1;

            BattleGroundTypeId bgTypeId = sServerFacade.BgTemplateId(queueTypeId);
#ifndef MANGOSBOT_TWO
            BattleGroundBracketId bracketId = sBattleGroundMgr.GetBattleGroundBracketIdFromLevel(bgTypeId, player->GetLevel());
#endif
#ifdef MANGOSBOT_TWO
            BattleGround* bg = sBattleGroundMgr.GetBattleGroundTemplate(bgTypeId);
            uint32 mapId = bg->GetMapId();
            PvPDifficultyEntry const* pvpDiff = GetBattlegroundBracketByLevel(mapId, player->GetLevel());
            if (!pvpDiff)
                continue;

            BattleGroundBracketId bracketId = pvpDiff->GetBracketId();
#endif
#ifdef MANGOSBOT_TWO
            /* to fix
            if (ArenaType arenaType = sServerFacade.BgArenaType(queueTypeId))
            {
                BattleGroundQueue& bgQueue = sServerFacade.bgQueue(queueTypeId);
                GroupQueueInfo ginfo;
                uint32 tempT = TeamId;

                if (bgQueue.GetPlayerGroupInfoData(player->GetObjectGuid(), &ginfo))
                {
                    if (ginfo.isRated)
                    {
                        for (uint32 arena_slot = 0; arena_slot < MAX_ARENA_SLOT; ++arena_slot)
                        {
                            uint32 arena_team_id = player->GetArenaTeamId(arena_slot);
                            ArenaTeam* arenateam = sObjectMgr.GetArenaTeamById(arena_team_id);
                            if (!arenateam)
                                continue;
                            if (arenateam->GetType() != arenaType)
                                continue;

                            Rating[queueTypeId][bracketId][1] = arenateam->GetRating();
                        }
                    }
                    TeamId = ginfo.isRated ? 1 : 0;
                }
                if (player->InArena())
                {
                    if (player->GetBattleGround()->IsRated())
                        TeamId = 1;
                    else
                        TeamId = 0;
                }
                ArenaBots[queueTypeId][bracketId][TeamId][tempT]++;
            }
         */
#endif
#ifdef MANGOSBOT_ONE
            if (ArenaType arenaType = sServerFacade.BgArenaType(queueTypeId))
            {
                sWorld.GetBGQueue().GetMessager().AddMessage([queueTypeId, playerId = player->GetObjectGuid(), arenaType = arenaType, bracketId = bracketId, tempT = TeamId](BattleGroundQueue* bgQueue)
                    {
                        uint32 TeamId;
                        GroupQueueInfo ginfo;

                        BattleGroundQueueItem* queueItem = &bgQueue->GetBattleGroundQueue(queueTypeId);
                        Player *player = RandomPlayerbotMgr::instance().GetPlayer(playerId);

                        if (!player)
                            return;

                        if (queueItem->GetPlayerGroupInfoData(player->GetObjectGuid(), &ginfo))
                        {
                            if (ginfo.isRated)
                            {
                                for (uint32 arena_slot = 0; arena_slot < MAX_ARENA_SLOT; ++arena_slot)
                                {
                                    uint32 arena_team_id = player->GetArenaTeamId(arena_slot);
                                    ArenaTeam* arenateam = sObjectMgr.GetArenaTeamById(arena_team_id);
                                    if (!arenateam)
                                        continue;
                                    if (arenateam->GetType() != arenaType)
                                        continue;

                                    sRandomPlayerbotMgr.Rating[queueTypeId][bracketId][1] = arenateam->GetRating();
                                }
                            }
                            TeamId = ginfo.isRated ? 1 : 0;
                        }
                        if (player->InArena())
                        {
                            if (player->GetBattleGround()->IsRated()/* && (ginfo.isRated && ginfo.arenaTeamId && ginfo.arenaTeamRating && ginfo.opponentsTeamRating)*/)
                                TeamId = 1;
                            else
                                TeamId = 0;
                        }
                        sRandomPlayerbotMgr.ArenaBots[queueTypeId][bracketId][TeamId][tempT]++;

                    }
                );
            }
#endif
            if (GetBotAI(player))
                BgBots[queueTypeId][bracketId][TeamId]++;
            else
                BgPlayers[queueTypeId][bracketId][TeamId]++;

            if (!player->IsInvitedForBattleGroundQueueType(queueTypeId) && (!player->InBattleGround() || player->GetBattleGround()->GetTypeId() != sServerFacade.BgTemplateId(queueTypeId)))
            {
#ifndef MANGOSBOT_ZERO
                if (ArenaType arenaType = sServerFacade.BgArenaType(queueTypeId))
                {
                    NeedBots[queueTypeId][bracketId][TeamId] = true;
                }
                else
                {
                    NeedBots[queueTypeId][bracketId][0] = true;
                    NeedBots[queueTypeId][bracketId][1] = true;
                }
#else
                NeedBots[queueTypeId][bracketId][0] = true;
                NeedBots[queueTypeId][bracketId][1] = true;
#endif
            }
        }
    }

    ForEachPlayerbot([&](Player* bot)
    {
        if (!bot || !bot->IsInWorld())
            return;

        if (!bot->InBattleGroundQueue())
            return;

        if (!IsFreeBot(bot))
            return;

        if (bot->InBattleGround() && bot->GetBattleGround() && bot->GetBattleGround()->GetStatus() == STATUS_WAIT_LEAVE)
            return;

        for (int i = 0; i < PLAYER_MAX_BATTLEGROUND_QUEUES; ++i)
        {
            BattleGroundQueueTypeId queueTypeId = bot->GetBattleGroundQueueTypeId(i);
            if (queueTypeId == BATTLEGROUND_QUEUE_NONE)
                continue;

            uint32 TeamId = bot->GetTeam() == ALLIANCE ? 0 : 1;

            BattleGroundTypeId bgTypeId = sServerFacade.BgTemplateId(queueTypeId);

#ifndef MANGOSBOT_TWO
            BattleGroundBracketId bracketId = sBattleGroundMgr.GetBattleGroundBracketIdFromLevel(bgTypeId, bot->GetLevel());;
#endif
#ifdef MANGOSBOT_TWO
            BattleGround* bg = sBattleGroundMgr.GetBattleGroundTemplate(bgTypeId);
            uint32 mapId = bg->GetMapId();
            PvPDifficultyEntry const* pvpDiff = GetBattlegroundBracketByLevel(mapId, bot->GetLevel());
            if (!pvpDiff)
                continue;

            BattleGroundBracketId bracketId = pvpDiff->GetBracketId();
#endif
#ifdef MANGOSBOT_TWO
            /* to fix
            ArenaType arenaType = sServerFacade.BgArenaType(queueTypeId);
            if (arenaType != ARENA_TYPE_NONE)
            {
                BattleGroundQueue& bgQueue = sServerFacade.bgQueue(queueTypeId);
                GroupQueueInfo ginfo;
                uint32 tempT = TeamId;
                if (bgQueue.GetPlayerGroupInfoData(bot->GetObjectGuid(), &ginfo))
                {
                    TeamId = ginfo.isRated ? 1 : 0;
                }
                if (bot->InArena())
                {
                    if (bot->GetBattleGround()->IsRated())
                        TeamId = 1;
                    else
                        TeamId = 0;
                }
                ArenaBots[queueTypeId][bracketId][TeamId][tempT]++;
            }
        */
#endif
#ifdef MANGOSBOT_ONE
            ArenaType arenaType = sServerFacade.BgArenaType(queueTypeId);
            if (arenaType != ARENA_TYPE_NONE)
            {
                sWorld.GetBGQueue().GetMessager().AddMessage([queueTypeId, botId = bot->GetObjectGuid(), arenaType = arenaType, bracketId = bracketId, tempT = TeamId](BattleGroundQueue* bgQueue)
                    {
                        uint32 TeamId;
                        GroupQueueInfo ginfo;

                        BattleGroundQueueItem* queueItem = &bgQueue->GetBattleGroundQueue(queueTypeId);
                        Player *bot = RandomPlayerbotMgr::instance().GetPlayer(botId);
                        if (!bot)
                            return;

                        if (queueItem->GetPlayerGroupInfoData(bot->GetObjectGuid(), &ginfo))
                        {
                            TeamId = ginfo.isRated ? 1 : 0;
                        }
                        if (bot->InArena())
                        {
                            if (bot->GetBattleGround()->IsRated()/* && (ginfo.isRated && ginfo.arenaTeamId && ginfo.arenaTeamRating && ginfo.opponentsTeamRating)*/)
                                TeamId = 1;
                            else
                                TeamId = 0;
                        }

                        

                        sRandomPlayerbotMgr.ArenaBots[queueTypeId][bracketId][TeamId][tempT]++;

                    }
                );
            }
#endif
            BgBots[queueTypeId][bracketId][TeamId]++;
        }
    });

    for (int i = BG_BRACKET_ID_FIRST; i < MAX_BATTLEGROUND_BRACKETS; ++i)
    {
        for (int j = BATTLEGROUND_QUEUE_AV; j < MAX_BATTLEGROUND_QUEUE_TYPES; ++j)
        {
            BattleGroundQueueTypeId queueTypeId = BattleGroundQueueTypeId(j);

            if ((BgPlayers[j][i][0] + BgBots[j][i][0] + BgPlayers[j][i][1] + BgBots[j][i][1]) == 0)
                continue;

#ifndef MANGOSBOT_ZERO
            if (ArenaType type = sServerFacade.BgArenaType(queueTypeId))
            {
                sLog.outDetail("ARENA:%s %s: Plr (Skirmish:%d, Rated:%d) Bot (Skirmish:%d, Rated:%d) Total (Skirmish:%d Rated:%d)",
                    type == ARENA_TYPE_2v2 ? "2v2" : type == ARENA_TYPE_3v3 ? "3v3" : "5v5",
                    i == 0 ? "10-19" : i == 1 ? "20-29" : i == 2 ? "30-39" : i == 3 ? "40-49" : i == 4 ? "50-59" : (i == 5 && MAX_BATTLEGROUND_BRACKETS == 6) ? "60" : (i == 5 && MAX_BATTLEGROUND_BRACKETS == 7) ? "60-69" : i == 6 ? (i == 6 && MAX_BATTLEGROUND_BRACKETS == 16) ? "70-79" : "70" : "80",
                    BgPlayers[j][i][0],
                    BgPlayers[j][i][1],
                    BgBots[j][i][0],
                    BgBots[j][i][1],
                    BgPlayers[j][i][0] + BgBots[j][i][0],
                    BgPlayers[j][i][1] + BgBots[j][i][1]
                );
                continue;
            }
#endif
            BattleGroundTypeId bgTypeId = sServerFacade.BgTemplateId(queueTypeId);
            std::string _bgType;
            switch (bgTypeId)
            {
            case BATTLEGROUND_AV:
                _bgType = "AV";
                break;
            case BATTLEGROUND_WS:
                _bgType = "WSG";
                break;
            case BATTLEGROUND_AB:
                _bgType = "AB";
                break;
#ifndef MANGOSBOT_ZERO
            case BATTLEGROUND_EY:
                _bgType = "EotS";
                break;
#endif
#ifdef MANGOSBOT_TWO
            case BATTLEGROUND_RB:
                _bgType = "Random";
                break;
            case BATTLEGROUND_SA:
                _bgType = "SotA";
                break;
            case BATTLEGROUND_IC:
                _bgType = "IoC";
                break;
#endif
            default:
                _bgType = "Other";
                break;
            }
            sLog.outDetail("BG:%s %s: Plr (%d:%d) Bot (%d:%d) Total (A:%d H:%d)",
                _bgType.c_str(),
                i == 0 ? "10-19" : i == 1 ? "20-29" : i == 2 ? "30-39" : i == 3 ? "40-49" : i == 4 ? "50-59" : (i == 5 && MAX_BATTLEGROUND_BRACKETS == 6) ? "60" : (i == 5 && MAX_BATTLEGROUND_BRACKETS == 7) ? "60-69" : i == 6 ? (i == 6 && MAX_BATTLEGROUND_BRACKETS == 16) ? "70-79" : "70" : "80",
                BgPlayers[j][i][0],
                BgPlayers[j][i][1],
                BgBots[j][i][0],
                BgBots[j][i][1],
                BgPlayers[j][i][0] + BgBots[j][i][0],
                BgPlayers[j][i][1] + BgBots[j][i][1]
            );
        }
    }

    sLog.outDetail("BG Queue check finished");
    return;
}

void RandomPlayerbotMgr::CheckLfgQueue()
{
    if (!LfgCheckTimer || time(NULL) > (LfgCheckTimer + 30))
        LfgCheckTimer = time(NULL);

    if (sPlayerbotAIConfig.logRandomBotJoinLfg)
    {
        sLog.outDetail("Checking LFG Queue...");
    }

    // Clear LFG list
    LfgDungeons[HORDE].clear();
    LfgDungeons[ALLIANCE].clear();

    for (auto i : players)
    {
        Player* player = i.second;

        if (!player || !player->IsInWorld())
            continue;

        bool isLFG = false;

#ifdef MANGOSBOT_ZERO
        WorldSafeLocsEntry const* ClosestGrave = player->GetMap()->GetGraveyardManager().GetClosestGraveYard(player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->GetMapId(), player->GetTeam());
        uint32 zoneId = ClosestGrave ? ClosestGrave->ID : 0;

        Group* group = player->GetGroup();
        if (group)
        {
            if (sWorld.GetLFGQueue().IsGroupInQueue(group->GetId()))
            {
                isLFG = true;
                LFGGroupQueueInfo lfgInfo;
                sWorld.GetLFGQueue().GetGroupQueueInfo(&lfgInfo, group->GetId());
                uint32 lfgType = (zoneId << 16) | lfgInfo.areaId;
                LfgDungeons[player->GetTeam()].push_back(lfgType);
            }
        }
        else
        {
            if (sWorld.GetLFGQueue().IsPlayerInQueue(player->GetObjectGuid()))
            {
                isLFG = true;
                LFGPlayerQueueInfo lfgInfo;
                sWorld.GetLFGQueue().GetPlayerQueueInfo(&lfgInfo, player->GetObjectGuid());
                uint32 lfgType = (zoneId << 16) | lfgInfo.areaId;
                LfgDungeons[player->GetTeam()].push_back(lfgType);
            }
        }
#endif

#ifdef MANGOSBOT_ONE
        /* todo: Fix with new system
        WorldSafeLocsEntry const* ClosestGrave = player->GetMap()->GetGraveyardManager().GetClosestGraveYard(player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->GetMapId(), player->GetTeam());
        uint32 zoneId = ClosestGrave ? ClosestGrave->ID : 0;

        Group* group = player->GetGroup();
        if (group && !group->IsFull())
        {
            if (group->IsLeader(player->GetObjectGuid()))
            {
                if (player->GetSession()->m_lfgInfo.queued && player->GetSession()->LookingForGroup_auto_add && player->m_lookingForGroup.more.isAuto())
                {
                    uint32 lfgType = (zoneId << 16) | ((1 << 8) | uint8(player->m_lookingForGroup.more.entry));
                    LfgDungeons[player->GetTeam()].push_back(lfgType);
                    isLFG = true;
                }
            }
        }
        else if (!group)
        {
            for (int i = 0; i < MAX_LOOKING_FOR_GROUP_SLOT; ++i)
                if (!player->m_lookingForGroup.group[i].empty() && player->GetSession()->LookingForGroup_auto_join && player->m_lookingForGroup.group[i].isAuto())
                {
                    isLFG = true;
                    uint32 lfgType = (zoneId << 16) | ((0 << 8) | uint8(player->m_lookingForGroup.group[i].entry));
                    LfgDungeons[player->GetTeam()].push_back(lfgType);
                }

            if (!player->m_lookingForGroup.more.empty() && player->GetSession()->LookingForGroup_auto_add && player->m_lookingForGroup.more.isAuto())
            {
                uint32 lfgType = (zoneId << 16) | ((1 << 8) | uint8(player->m_lookingForGroup.more.entry));
                LfgDungeons[player->GetTeam()].push_back(lfgType);
                isLFG = true;
            }
        }
        */
#endif

#ifdef MANGOSBOT_TWO
        Group* group = player->GetGroup();
        if (group)
        {
            if (group->IsLFGGroup())
            {
                isLFG = true;
                LFGQueueData& lfgData = sWorld.GetLFGQueue().GetQueueData(group->GetObjectGuid());
                if (lfgData.GetState() != LFG_STATE_NONE && lfgData.GetState() < LFG_STATE_DUNGEON)
                {
                    LfgDungeonSet dList = lfgData.GetDungeons();
                    for (auto dungeon : dList)
                    {
                        LfgDungeons[player->GetTeam()].push_back(dungeon);
                    }
                }
            }
        }
        else
        {
            if (player->GetLfgData().GetState() != LFG_STATE_NONE)
            {
                LFGQueueData& lfgData = sWorld.GetLFGQueue().GetQueueData(player->GetObjectGuid());
                isLFG = true;
                if (lfgData.GetState() < LFG_STATE_DUNGEON)
                {
                    LfgDungeonSet dList = lfgData.GetDungeons();
                    for (auto dungeon : dList)
                    {
                        LfgDungeons[player->GetTeam()].push_back(dungeon);
                    }
                }
            }
        }
#endif
    }

#ifdef MANGOSBOT_ONE
    /* todo: Fix with new system
    ForEachPlayerbot([&](Player* bot)
    {
        if (!bot || !bot->IsInWorld())
            return;

        if (LfgDungeons[bot->GetTeam()].empty())
            return;

        WorldSafeLocsEntry const* ClosestGrave = bot->GetMap()->GetGraveyardManager().GetClosestGraveYard(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetMapId(), bot->GetTeam());
        uint32 zoneId = ClosestGrave ? ClosestGrave->ID : 0;

        Group* group = bot->GetGroup();
        if (group && !group->IsFull())
        {
            if (group->IsLeader(bot->GetObjectGuid()))
            {
                if (bot->GetSession()->m_lfgInfo.queued && bot->GetSession()->m_lfgInfo.autofill)
                {
                    uint32 lfgType = (zoneId << 16) | ((1 << 8) | uint8(bot->m_lookingForGroup.more.entry));
                    LfgDungeons[bot->GetTeam()].push_back(lfgType);
                }
            }
        }
        else if (!group)
        {
            if (!bot->m_lookingForGroup.more.empty() && bot->GetSession()->LookingForGroup_auto_add && bot->m_lookingForGroup.more.isAuto())
            {
                uint32 lfgType = (zoneId << 16) | ((1 << 8) | uint8(bot->m_lookingForGroup.more.entry));
                LfgDungeons[bot->GetTeam()].push_back(lfgType);
            }
        }
    });
    */
#endif

    if (sPlayerbotAIConfig.logRandomBotJoinLfg)
    {
       if (LfgDungeons[ALLIANCE].size() || LfgDungeons[HORDE].size())
            sLog.outDetail("LFG Queue check finished. There are real players in queue.");
       else
           sLog.outDetail("LFG Queue check finished. No real players in queue.");
    }
    return;
}

void RandomPlayerbotMgr::AddOfflineGroupBots()
{
    if (!OfflineGroupBotsTimer || time(NULL) > (OfflineGroupBotsTimer + 5))
        OfflineGroupBotsTimer = time(NULL);

    uint32 totalCounter = 0;
    for (const auto& i : players)
    {
        Player* player = i.second;

        if (!player || !player->IsInWorld() || !player->GetGroup())
            continue;

        Group* group = player->GetGroup();
        if (group && group->IsLeader(player->GetObjectGuid()))
        {
            std::vector<uint32> botsToAdd;
            Group::MemberSlotList const& slots = group->GetMemberSlots();
            for (Group::MemberSlotList::const_iterator i = slots.begin(); i != slots.end(); ++i)
            {
                ObjectGuid member = i->guid;
                if (member == player->GetObjectGuid())
                    continue;

                if (!IsFreeBot(member.GetCounter()))
                    continue;

                if (sObjectMgr.GetPlayer(member))
                    continue;

                if (GetPlayerBot(member))
                    continue;

                botsToAdd.push_back(member.GetCounter());
            }

            if (botsToAdd.empty())
                return;

            uint32 maxToAdd = urand(1, 5);
            uint32 counter = 0;
            for (auto& guid : botsToAdd)
            {
                if (counter >= maxToAdd)
                    break;

                if (sPlayerbotAIConfig.IsFreeAltBot(guid))
                {
                    for (auto& bot : sPlayerbotAIConfig.freeAltBots)
                    {
                        if (bot.second == guid)
                        {
                            Player* player = GetPlayerBot(bot.second);
                            if (!player)
                            {
                                AddPlayerBot(bot.second, bot.first);
                            }
                        }
                    }
                }
                else
                    AddRandomBot(guid);

                counter++;
                totalCounter++;
            }
        }
    }

    if (totalCounter)
        sLog.outDetail("Added %u offline bots from groups", totalCounter);
}

Item* RandomPlayerbotMgr::CreateTempItem(uint32 item, uint32 count, Player const* player, uint32 randomPropertyId)
{
    if (count < 1)
        return nullptr;                                        // don't create item at zero count

    if (ItemPrototype const* pProto = sObjectMgr.GetItemPrototype(item))
    {
        if (count > pProto->GetMaxStackSize())
            count = pProto->GetMaxStackSize();

        MANGOS_ASSERT(count != 0 && "pProto->Stackable == 0 but checked at loading already");

        Item* pItem = NewItemOrBag(pProto);
        if (pItem->Create(0, item, player ? player->GetObjectGuid() : ObjectGuid()))
        {
            pItem->SetCount(count);
            if (int32 randId = randomPropertyId ? randomPropertyId : Item::GenerateItemRandomPropertyId(item))
                pItem->SetItemRandomProperties(randId);

            return pItem;
        }
        delete pItem;
    }
    return nullptr;
}

InventoryResult RandomPlayerbotMgr::CanEquipUnseenItem(Player* player, uint8 slot, uint16& dest, uint32 item)
{
    dest = 0;
    Item* pItem = RandomPlayerbotMgr::CreateTempItem(item, 1, player);

    if (pItem)
    {
        InventoryResult result = player->CanEquipItem(slot, dest, pItem, true, false);

        pItem->RemoveFromUpdateQueueOf(player);

        if (!player->GetItemUpdateQueue().empty() && !player->GetItemUpdateQueue().back()) //Prevent queue overflow.
            player->GetItemUpdateQueue().pop_back();

        delete pItem;
        return result;
    }

    return EQUIP_ERR_ITEM_NOT_FOUND;
}

void RandomPlayerbotMgr::SaveCurTime()
{
    if (!EventTimeSyncTimer || time(NULL) > (EventTimeSyncTimer + 60))
        EventTimeSyncTimer = time(NULL);

    SetValue(uint32(0), "current_time", uint32(time(nullptr)));
}

void RandomPlayerbotMgr::SyncEventTimers()
{
    uint32 oldTime = GetValue(uint32(0), "current_time");
    if (oldTime)
    {
        uint32 curTime = time(nullptr);
        uint32 timeDiff = curTime - oldTime;
        CharacterDatabase.PExecute("UPDATE ai_playerbot_random_bots SET time = time + %u WHERE owner = 0 AND bot <> 0", timeDiff);
    }
}

void RandomPlayerbotMgr::CheckPlayers()
{
    if (!PlayersCheckTimer || time(NULL) > (PlayersCheckTimer + 60))
        PlayersCheckTimer = time(NULL);

    sLog.outDetail("Checking Players...");

    uint32 newPlayersLevel = 0;

    for (auto i : players)
    {
        Player* player = i.second;

        if (player->IsGameMaster())
            continue;

        //if (player->GetSession()->GetSecurity() > SEC_PLAYER)
        //    continue;

        if (player->GetLevel() > newPlayersLevel)
            newPlayersLevel = player->GetLevel();
    }

    if(playersLevel!= newPlayersLevel)
        sLog.outDetail("Max player level is %d, max bot level changed from %d to %d", newPlayersLevel, playersLevel, newPlayersLevel);
    else
        sLog.outDetail("Max player level is %d, max bot level set to %d", newPlayersLevel, newPlayersLevel);

    playersLevel = newPlayersLevel;

    return;
}

void RandomPlayerbotMgr::ScheduleRandomize(uint32 bot, uint32 time)
{
    SetEventValue(bot, "randomize", 1, time);
}

// Resolve the configured names once. Deferred rather than done in
// PlayerbotAIConfig::Initialize because that runs before the character database
// is usable, and a name is what a person can reasonably be asked to write in a
// config file.
void RandomPlayerbotMgr::ResolvePinnedBots()
{
    m_pinnedBotsResolved = true;

    for (uint32 guid : sPlayerbotAIConfig.population.pinnedGuids)
    {
        m_pinnedBots.insert(guid);
        sLog.outString("PinnedBotGuids: guid %u will stay online and will not be relocated", guid);
    }
    const bool guidListAuthoritative = !sPlayerbotAIConfig.population.pinnedGuids.empty();

    for (const std::string& name : sPlayerbotAIConfig.pinnedBotNames)
    {
        std::string escaped = name;
        CharacterDatabase.escape_string(escaped);

        auto result = CharacterDatabase.PQuery("SELECT guid FROM characters WHERE name = '%s'", escaped.c_str());
        if (!result)
        {
            sLog.outError("PinnedBots: no character named '%s'", name.c_str());
            continue;
        }

        uint32 guid = result->Fetch()[0].GetUInt32();
        if (guidListAuthoritative && !sPlayerbotAIConfig.population.IsPinnedGuid(guid))
        {
            sLog.outError("PinnedBots: '%s' resolved to guid %u, which is not in PinnedBotGuids. Not pinning that character.",
                name.c_str(), guid);
            continue;
        }
        m_pinnedBots.insert(guid);
        sLog.outString("PinnedBots: '%s' (guid %u) will stay online and will not be relocated", name.c_str(), guid);
    }
}

bool RandomPlayerbotMgr::IsPinnedBot(uint32 guidLow)
{
    if (!m_pinnedBotsResolved)
        ResolvePinnedBots();

    return m_pinnedBots.find(guidLow) != m_pinnedBots.end();
}

// AddRandomBots only tops the population up to MaxRandomBots and stops there, so
// which characters get in is decided once and never revisited. A pinned bot that
// missed the cut would simply never appear, which is why this runs alongside it.
void RandomPlayerbotMgr::EnsurePinnedBotsOnline()
{
    if (!m_pinnedBotsResolved)
        ResolvePinnedBots();

    for (uint32 guid : m_pinnedBots)
    {
        if (!GetPlayerBot(guid))
            AddRandomBot(guid);
    }
}

void RandomPlayerbotMgr::ScheduleTeleport(uint32 bot, uint32 time)
{
    if (!time)
        time = 60 + urand(sPlayerbotAIConfig.randomBotTeleportMinInterval, sPlayerbotAIConfig.randomBotTeleportMaxInterval);
    SetEventValue(bot, "teleport", 1, time);
}

// RandomBotPersistentLocation: drop the periodic change_strategy/teleport
// events of an initialized bot once per server run (DB rows and cache), with
// one diagnostic line. Afterwards ProcessBot never evaluates them for this bot
// again, so nothing is rescheduled or logged per period. Returns true only on
// the call that did the cleanup.
bool RandomPlayerbotMgr::RetireRelocationEvents(Player* player)
{
    uint32 const bot = player->GetGUIDLow();
    {
        std::lock_guard<std::mutex> guard(m_relocationRetiredMutex);
        if (!m_relocationRetired.insert(bot).second)
            return false;
    }

    SetEventValue(bot, "change_strategy", 0, 0);
    SetEventValue(bot, "teleport", 0, 0);
    Log::Instance().out(LOG_BOT_DIAG, "[Relocate] bot=%s guid=%u level=%u map=%u zone=%u events=change_strategy,teleport retired=persistent",
        player->GetName(), bot, player->GetLevel(), player->GetMapId(), player->GetZoneId());
    return true;
}

void RandomPlayerbotMgr::ScheduleChangeStrategy(uint32 bot, uint32 time)
{
    if (!time)
        time = urand(sPlayerbotAIConfig.minRandomBotChangeStrategyTime, sPlayerbotAIConfig.maxRandomBotChangeStrategyTime);
    SetEventValue(bot, "change_strategy", 1, time);
}

bool RandomPlayerbotMgr::AddRandomBot(uint32 bot)
{
    SC_LOG("AddRandomBot entry guid=%u", bot);
    Player* player = GetPlayerBot(bot);
    if (player)
    {
        SC_LOG("AddRandomBot guid=%u already online — returning true", bot);
        return true;
    }

    uint32 accountId = sObjectMgr.GetPlayerAccountIdByGUID(ObjectGuid(HIGHGUID_PLAYER, bot));
    SC_LOG("AddRandomBot guid=%u accountId=%u — checking IsInRandomAccountList", bot, accountId);

    if (!sPlayerbotAIConfig.IsInRandomAccountList(accountId))
    {
        // Login this GUID only. Do not call AddRandomBotAccount: that would
        // pull every character on the account into the random pool.
        if (!accountId || !IsPinnedBot(bot))
        {
            SC_LOG("AddRandomBot guid=%u — NOT in random account list, FAIL", bot);
            sLog.outError("Bot #%d login fail: Not random bot!", bot);
            return false;
        }
        SC_LOG("AddRandomBot guid=%u — pinned exception, account %u stays out of the pool", bot, accountId);
        sLog.outString("PinnedBots: logging in guid %u without adding account %u to the random pool", bot, accountId);
    }

    uint32 loginEv = GetEventValue(bot, "login");
    SC_LOG("AddRandomBot guid=%u — IsInRandomAccountList OK, login event=%u", bot, loginEv);

    // stale-event recovery: if login=1 is set but
    // we already proved (line ~2124, GetPlayerBot returned null) that no
    // actual session exists for this bot, the marker is stale — typically
    // because the previous mangosd crashed mid-tick before the bot's
    // logout cleanup could clear the event. Without this fix, the bot is
    // permanently un-summonable until someone manually `DELETE FROM
    // ai_playerbot_random_bots` and bounces mangosd to clear the in-memory
    // eventCache. We force-reset the event in both DB and cache, then
    // proceed with a fresh login.
    if (loginEv)
    {
        SC_LOG("AddRandomBot guid=%u — login=1 but no live session; treating as stale, force-resetting event", bot);
        SetEventValue(bot, "login", 0, 0);  // updates DB row + eventCache in one call
        loginEv = 0;
    }

    if (!loginEv)
    {
        SC_LOG("AddRandomBot guid=%u — calling AddPlayerBot", bot);
        AddPlayerBot(bot, 0);
        SC_LOG("AddRandomBot guid=%u — AddPlayerBot returned, setting event values", bot);
        SetEventValue(bot, "add", 1, urand(sPlayerbotAIConfig.minRandomBotInWorldTime, sPlayerbotAIConfig.maxRandomBotInWorldTime));
        SetEventValue(bot, "logout", 0, 0);
        SetEventValue(bot, "login", 1, -1);
        uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotReviveTime, sPlayerbotAIConfig.maxRandomBotReviveTime);
        SetEventValue(bot, "update", 1, randomTime);
        currentBots.push_back(bot);
        SC_LOG("AddRandomBot guid=%u — DONE, added to currentBots", bot);
        sLog.outDetail("Random bot added #%d", bot);
    }
    else
    {
        SC_LOG("AddRandomBot guid=%u — login event already set, SKIPPING actual login", bot);
    }

    return true;
}

void RandomPlayerbotMgr::MovePlayerBot(uint32 guid, PlayerbotHolder* newHolder)
{
    if (!sPlayerbotAIConfig.enabled)
        return;

    players[guid] = this->GetPlayerBot(guid);
    PlayerbotHolder::MovePlayerBot(guid, newHolder);
}

bool RandomPlayerbotMgr::ProcessBot(uint32 bot)
{
    DetailedWork::Scope work(DetailedWork::MaintenanceBot, bot);
    ExecutionWatch::Scope watch(ExecutionWatch::BotProcess, 0, 0, bot);
    // A test-harness login is not this manager's bot AT ALL: not just exempt
    // from the timed logout (older guard below), but from Randomize /
    // ResetStrategies / RandomTeleport too. Live (tr-20260822-215152-1): the
    // rotation refresh rebuilt a dc run member's strategies every ~90s and
    // RandomTeleportForLevel ported it out of the Deadmines run onto a
    // Westfall grind spot mid-run.
    if (IsExternallyManaged(bot))
        return false;

    Player* player = GetPlayerBot(bot);
    if (player && sPlayerbotAIConfig.IsFreeAltBot(player))
    {
        return false;
    }

    PlayerbotAI* ai = player ? GetBotAI(player) : NULL;

    bool botsAllowedInWorld = !sPlayerbotAIConfig.randomBotLoginWithPlayer || (!players.empty() && sWorld.GetActiveSessionCount() > 0);

    bool isValid = true;
   
    if (sPlayerbotAIConfig.randomBotTimedLogout && !GetEventValue(bot, "add") && !sPlayerbotAIConfig.asyncBotLogin) // RandomBotInWorldTime is expired.
        isValid = false;
    else if(!botsAllowedInWorld)                                               // Logout if all players logged out
        isValid = false;

    // Pinned characters stay online when the random population logs out.
    if (IsPinnedBot(bot))
        isValid = true;

    //Log out bot
    if (!isValid)
    {
        // An externally-managed login (dc test harness) is not ours to reap -
        // its owner logs it out in its own teardown.
        if (IsExternallyManaged(bot))
            return false;

        if (botsAllowedInWorld && player && player->GetGroup())
        {
            SetEventValue(bot, "add", 1, 120);                                 // Delay logout for 2 minutes while in group.
            return false;
        }

        if (!player || !player->IsInWorld())
            sLog.outDetail("Bot #%d: log out", bot);
        else
            sLog.outDetail("Bot #%d %s:%d <%s>: log out", bot, IsAlliance(player->getRace()) ? "A" : "H", player->GetLevel(), player->GetName());

        currentBots.remove(bot);
        SetEventValue(bot, "add", 0, 0);

        if (!player)
        {
            return false;
        }    

        LogoutPlayerBot(bot);

        if (sPlayerbotAIConfig.randomBotTimedOffline)
        {
            uint32 logout = GetEventValue(bot, "logout");

            if (!logout)
                SetEventValue(bot, "logout", 1, urand(sPlayerbotAIConfig.minRandomBotInWorldTime, sPlayerbotAIConfig.maxRandomBotInWorldTime));
        }

        return false;
    }

    //Log in bot (Added in AddRandomBots)
    if (!player)
    {
        if (!botsAllowedInWorld || !BackgroundLoginBudget(1))
            return false;

        // A closed wave must not finish a login that this batch already
        // marked, and it must not consume a slot in the batch.
        if (TestbotWaveRejectsLogin(bot))
        {
            currentBots.remove(bot);
            SetEventValue(bot, "add", 0, 0);
            if (GetEventValue(bot, "login"))
                SetEventValue(bot, "login", 0, 0);
            return false;
        }

        if (HasPendingBotLogin(bot) || GetEventValue(bot, "login"))
            return true;

        if (sPlayerbotAIConfig.PopulationIsolationEnabled())
        {
            const uint32 accountId = sObjectMgr.GetPlayerAccountIdByGUID(ObjectGuid(HIGHGUID_PLAYER, bot));
            if (!IsPinnedBot(bot) && !sPlayerbotAIConfig.IsInRandomAccountList(accountId))
            {
                currentBots.remove(bot);
                return false;
            }
        }

        // Released TESTBOTs wait until the login ramp has a slot. The batch
        // stops at that ceiling (TestbotWaveSchedule::MayStartLogin).
        if (IsTestbotWaveEligible(bot))
        {
            auto member = testbotWaveMembers.find(bot);
            uint32 const wave = member == testbotWaveMembers.end() ? 0u : member->second.wave;
            if (!ai::TestbotWaveSchedule::MayStartLogin(
                    wave, testbotWaveReleased, testbotWaveAdmitted, testbotWaveRamp.ceiling))
                return false;
            ++testbotWaveAdmitted;
        }

        // Finite retry marker even when holder initialization fails before a
        // callback exists. In-flight holders are tracked separately above.
        SetEventValue(bot, "login", 1, 120);
        AddPlayerBot(bot, 0);

        uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotReviveTime, sPlayerbotAIConfig.maxRandomBotReviveTime);
        SetEventValue(bot, "update", 1, randomTime);

        return true;
    }

    if (!player->IsInWorld() || player->IsBeingTeleported() || player->GetSession()->isLogingOut()) //Skip bots that are in limbo.
        return false;

    if(GetEventValue(bot, "login"))
        SetEventValue(bot, "login", 0, 0); //Bot is no longer loggin in.

    uint32 update = GetEventValue(bot, "update");
    //Update the bot
    if (!update)
    {
        // Group/taxi bots are not eligible for random maintenance. Check before
        // clearing their caches; their expired event otherwise caused repeated
        // cache sweeps on every manager pass without rescheduling the event.
        if (player->GetGroup() || player->IsTaxiFlying())
            return false;

        // Request cleanup on the bot's serialized update path. Deleting value
        // objects from this manager pass races the map worker that evaluates
        // those same values and can corrupt the context's std::map.
        if (ai && !ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
        {
            DetailedWork::Scope cleanup(DetailedWork::BotCacheCleanup, bot);
            ai->RequestValueCacheCleanup();
        }

        //Randomize/teleport bot
        // Note: ProcessBot() itself skips Randomize() (which reassigns level/spec) when
        // disableRandomLevels is set, but still runs ChangeStrategy()/RandomTeleportForLevel()
        // for idle bots - so this must not be skipped wholesale for disableRandomLevels=1.
        bool update = true;
        if (ai)
        {
            if (!sRandomPlayerbotMgr.IsRandomBot(player))
                update = false;

            if (player->GetGroup() && ai->GetGroupMaster() && (!GetBotAI(ai->GetGroupMaster()) || GetBotAI(ai->GetGroupMaster())->IsRealPlayer()))
                update = false;

            DetailedWork::Scope nearby(DetailedWork::BotNearby, bot);
            if (ai->HasPlayerNearby())
                update = false;
        }
        if (update)
            ProcessBot(player);

        uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotReviveTime, sPlayerbotAIConfig.maxRandomBotReviveTime * 5);
        SetEventValue(bot, "update", 1, randomTime);
        return true;
    }

    return false;
}

bool RandomPlayerbotMgr::ProcessBot(Player* player)
{
    // Same harness guard as the guid overload - this one is the entry point
    // for callers that already hold the player.
    if (player && IsExternallyManaged(player->GetGUIDLow()))
        return false;

    if (!player || !player->IsInWorld() || player->IsBeingTeleported() || player->GetSession()->isLogingOut())
        return false;

    // OMaNGOS production fix, adapted for our random-bot manager:
    // never relocate a dead/ghost bot. Its dead-state AI owns corpse run,
    // reclaim and spirit-healer recovery. Moving the ghost independently
    // from its corpse can make recovery impossible.
    if (sServerFacade.UnitIsDead(player))
        return false;

    uint32 bot = player->GetGUIDLow();

    if (player->InBattleGround())
        return false;

    if (player->InBattleGroundQueue())
        return false;

    // only teleport idle bots
    bool idleBot = false;
    TravelTarget* target = GetBotAI(player)->GetAiObjectContext()->GetValue<TravelTarget*>("travel target")->Get();
    if (target)
    {
        if (target->GetTravelState() == TravelState::TRAVEL_STATE_IDLE)
            idleBot = true;
    }
    else
        idleBot = true;

    if (idleBot)
    {
        uint32 randomize = GetEventValue(bot, "randomize");
        // Randomize() reassigns level/spec - never call it when levels are pinned
        // (DisableRandomLevels=1). Falls through to the changeStrategy/teleport checks
        // below so idle bots still get RandomTeleportForLevel()'s zone relocation.
        if (!sPlayerbotAIConfig.disableRandomLevels && !randomize &&
            player->GetSession() && sPlayerbotAIConfig.AllowsRandomizeOrRelevel(player->GetSession()->GetAccountId(), bot))
        {
            bool randomiser = true;
            if (player->GetGuildId())
            {
                Guild* guild = sGuildMgr.GetGuildById(player->GetGuildId());
                uint32 accountId = sObjectMgr.GetPlayerAccountIdByGUID(guild->GetLeaderGuid());
                if (!sPlayerbotAIConfig.IsInRandomAccountList(accountId))
                {
                    int32 rank = guild->GetRank(player->GetObjectGuid());
                    randomiser = rank < 4 ? false : true;
                }
            }

            if (randomiser)
            {
                DetailedWork::Scope randomizeWork(DetailedWork::BotRandomize, bot);
                Randomize(player);
                return true;
            }
        }

        // Both branches below teleport the bot - to an inn or to a grind spot -
        // which for a pinned bot means being pulled out of the quest chain it is
        // being watched through. Nothing else about it differs from any other
        // random bot.
        if (IsPinnedBot(bot) ||
            (player->GetSession() && !sPlayerbotAIConfig.AllowsArtificialProgress(player->GetSession()->GetAccountId(), bot)))
            return false;

        // RandomBotPersistentLocation: once the factory has set a character
        // up, the periodic relocation events below never apply to it again
        // (change_strategy picks a random grind spot or inn - possibly another
        // continent - and "teleport" a random grind spot). Its own travel,
        // quest, grind, hearthstone, death and taxi/transport logic decides
        // where it goes. The two events are retired, not rescheduled:
        // rescheduling kept them due forever and re-fired the skip for every
        // bot on every period. First-time setup (InstaRandomize on first
        // login) still places a new bot.
        if (sPlayerbotAIConfig.randomBotPersistentLocation && IsFactoryInitialized(player))
            return RetireRelocationEvents(player);

        uint32 changeStrategy = GetEventValue(bot, "change_strategy");
        if (!changeStrategy)
        {
            if (sPlayerbotAIConfig.enableRandomTeleports)
            {
                sLog.outDetail("Changing strategy for bot #%d %s:%d <%s>", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
                ChangeStrategy(player);
                ScheduleChangeStrategy(bot);
            }
            else
            {
                sLog.outDetail("Changing strategy for bot #%d %s:%d <%s> is supposed to happen, but enableRandomTeleports = false", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
            }
            return true;
        }

        uint32 teleport = GetEventValue(bot, "teleport");
        if (!teleport && players.size())
        {
            if (sPlayerbotAIConfig.enableRandomTeleports)
            {
                sLog.outDetail("Bot #%d %s:%d <%s>: sent to grind", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
                RandomTeleportForLevel(player, true, "teleport_event");
                ScheduleTeleport(bot);
            }
            else
            {
                sLog.outDetail("Bot #%d %s:%d <%s>: supposed to be sent to grind, but enableRandomTeleports = false", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
            }
            return true;
        }
    }

    return false;
}

void RandomPlayerbotMgr::Revive(Player* player)
{
    if (!player)
        return;

    uint32 bot = player->GetGUIDLow();
    bool const wasCorpse = sServerFacade.GetDeathState(player) == CORPSE;

    SetEventValue(bot, "dead", 0, 0);
    SetEventValue(bot, "revive", 0, 0);

    // This function is reached by the explicit rndbot "revive" command.
    // Administrative resurrection is intentional here; normal autonomous
    // death recovery never comes through this path.
    if (sServerFacade.UnitIsDead(player))
    {
        player->ResurrectPlayer(1.0f);
        player->SpawnCorpseBones();

        if (PlayerbotAI* ai = GetBotAI(player))
            ai->ResetStrategies();
    }

    // Administrative resurrection above stays. The relocation is the
    // artificial teleport, so a preserved or organic bot is left where it is.
    if (player->GetSession() && !sPlayerbotAIConfig.AllowsArtificialProgress(player->GetSession()->GetAccountId(), bot))
        return;

    // Preserve the command's previous relocation semantics, but now without
    // depending on Refresh() to perform a hidden resurrection.
    if (wasCorpse)
        RandomTeleport(player, "manual_revive_corpse");
    else
        RandomTeleportForLevel(player, false, "manual_revive");
}

void RandomPlayerbotMgr::RandomTeleport(Player* bot, std::vector<WorldLocation>& locs, bool hearth, bool activeOnly, char const* reason)
{
    if (!bot || !GetBotAI(bot) || locs.empty() ||
        pendingTeleportGuids.count(bot->GetGUIDLow()) ||
        sServerFacade.UnitIsDead(bot))
        return;

    TeleportPlan plan;
    plan.guid = bot->GetGUIDLow();
    plan.map = bot->GetMapId();
    plan.instance = bot->GetInstanceId();
    plan.level = bot->GetLevel();
    plan.race = bot->getRace();
    plan.generation = GetBotAI(bot)->GetTransitionGeneration();
    plan.source = &locs;
    plan.hearth = hearth;
    plan.activeOnly = activeOnly;
    plan.reason = reason ? reason : "random";
    pendingTeleportGuids.insert(plan.guid);
    teleportPlans.push_back(std::move(plan));
}

void RandomPlayerbotMgr::UpdateTeleportPlans()
{
    // One shared world-tick budget, not one budget multiplied by every bot.
    // Cache references are immutable; gameplay references are reacquired each
    // slice. Only the front request owns candidate arrays (bounded memory).
    WorkSlice slice(TurtleDiagnostics::Micros(), 8192, 2000);
    size_t completed = 0;
    size_t deferred = 0;
    while (!teleportPlans.empty() && completed < 16 && deferred < teleportPlans.size())
    {
        auto& plan = teleportPlans.front();

        // A plan commits with TeleportTo() for the bot and its bot group
        // members, which drops any of them off a boat/zeppelin mid-dock or
        // mid-ride. Defer - never cancel - while one of them is aboard:
        // re-snapshot map/instance/generation (a ride may cross a map) and
        // move the plan to the back so it does not block the queue.
        if (Player* planBot = GetPlayerBot(plan.guid))
        {
            bool aboard = planBot->GetTransport() != nullptr;
            if (!aboard && planBot->GetGroup())
                for (GroupReference* gref = planBot->GetGroup()->GetFirstMember(); gref && !aboard; gref = gref->next())
                    if (Player* member = gref->getSource())
                        aboard = member != planBot && member->GetTransport() && GetBotAI(member) && !IsRealPlayer(member);

            if (aboard)
            {
                plan.map = planBot->GetMapId();
                plan.instance = planBot->GetInstanceId();
                if (PlayerbotAI* planAI = GetBotAI(planBot))
                    plan.generation = planAI->GetTransitionGeneration();

                TeleportPlan waiting = std::move(plan);
                teleportPlans.pop_front();
                teleportPlans.push_back(std::move(waiting));
                ++deferred;
                continue;
            }
        }

        if (!AdvanceTeleportPlan(plan, slice))
            break;
        pendingTeleportGuids.erase(plan.guid);
        teleportPlans.pop_front();
        ++completed;
    }
    static uint32 lastReport = 0;
    uint32 const now = WorldTimer::getMSTime();
    if (TurtleDiagnostics::enabled.load(std::memory_order_relaxed) &&
        WorldTimer::getMSTimeDiff(lastReport, now) >= 30000)
    {
        lastReport = now;
        Log::Instance().out(LOG_PERFORMANCE, "TW_TELEPORT_PLANS pending=%zu front_stage=%u front_cursor=%zu work_items=%u",
            teleportPlans.size(), teleportPlans.empty() ? 0 : teleportPlans.front().stage,
            teleportPlans.empty() ? size_t(0) : teleportPlans.front().cursor, slice.Attempts());
    }
}

bool RandomPlayerbotMgr::AdvanceTeleportPlan(TeleportPlan& plan, WorkSlice& slice)
{
    Player* bot = GetPlayerBot(plan.guid);
    if (!bot || !bot->IsInWorld() || !GetBotAI(bot) ||
        bot->GetMapId() != plan.map || bot->GetInstanceId() != plan.instance ||
        bot->GetLevel() != plan.level || bot->getRace() != plan.race ||
        bot->IsBeingTeleported() || bot->InBattleGround() ||
        bot->InBattleGroundQueue() || bot->IsInCombat() ||
        sServerFacade.UnitIsDead(bot) || bot->GetLevel() < 5 ||
        (bot->GetGroup() && !bot->GetGroup()->IsLeader(bot->GetObjectGuid())) ||
        (bot->IsTaxiFlying() && GetBotAI(bot)->HasPlayerNearby()))
        return true;
    if (GetBotAI(bot)->GetTransitionGeneration() != plan.generation)
        return true;
    auto permit = [&]() { return slice.Take(TurtleDiagnostics::Micros()); };
    auto& tlocs = plan.candidates;
    bool const hearth = plan.hearth;
    bool const activeOnly = plan.activeOnly;
    DetailedWork::Scope planWork(DetailedWork::TeleportPlan, plan.guid);
    if (plan.stage == 0)
    {
        // Copy incrementally as well: a large cache cannot monopolize a tick.
        while (plan.cursor < plan.source->size())
        {
            if (!permit()) return false;
            WorldPosition loc((*plan.source)[plan.cursor++]);
            if (std::find(sPlayerbotAIConfig.randomBotMaps.begin(),
                sPlayerbotAIConfig.randomBotMaps.end(), loc.getMapId()) !=
                sPlayerbotAIConfig.randomBotMaps.end())
                tlocs.push_back(loc);
        }
        plan.cursor = 0;
        plan.stage = 1;
    }
    if (plan.stage == 1)
    {
        DetailedWork::Scope work(DetailedWork::TeleportFaction, plan.guid);
        while (plan.cursor < tlocs.size())
        {
            if (!permit()) return false;
            auto const& loc = tlocs[plan.cursor++];
            auto const* area = GetTeleportArea(loc);
            if (area && !((area->homeTeam == AREATEAM_ALLY && bot->GetTeam() == HORDE) ||
                (area->homeTeam == AREATEAM_HORDE && bot->GetTeam() == ALLIANCE)))
                plan.friendly.push_back(loc);
        }
        if (plan.friendly.size() >= tlocs.size() / 4)
            tlocs.swap(plan.friendly);
        plan.friendly.clear();
        plan.cursor = 0;
        plan.stage = 2;
    }
    if (plan.stage == 2)
    {
        if (!permit()) return false;
        DetailedWork::Scope work(DetailedWork::TeleportShuffle, plan.guid);
        // The indexed O(N log N) permutation is a single read-only operation.
        tlocs = WorldPosition(bot).GetNextPoint(std::move(tlocs), 0);
        plan.stage = 3;
    }
    if (plan.stage == 3)
    {
        if (sPlayerbotAIConfig.randomBotTeleportNearPlayer && activeOnly)
        {
            DetailedWork::Scope work(DetailedWork::TeleportActive, plan.guid);
            uint32 const cap = sPlayerbotAIConfig.randomBotTeleportNearPlayerMaxAmount;
            float const radius = sPlayerbotAIConfig.randomBotTeleportNearPlayerMaxAmountRadius;
            if (!plan.occupancy)
            {
                if (!permit()) return false;
                plan.occupancy = std::make_unique<PopulationSpatialIndex>(radius);
                if (cap && radius > 0)
                    ForEachPlayerbot([&](Player* other)
                    {
                        if (other && other->IsInWorld() && !other->IsBeingTeleported())
                            plan.occupancy->Add(other->GetMapId(), other->GetZoneId(),
                                other->GetPositionX(), other->GetPositionY());
                    });
            }
            if (!plan.filter.Advance(tlocs, [&](WorldPosition const& l)
            {
                Map* map = sMapMgr.FindMap(l.getMapId(), 0);
                if (!map || !map->IsContinent() || !map->HasActiveZones()) return true;
                auto const* area = GetTeleportArea(l);
                if (!area) return true;
                uint32 zone = area->zone;
                if (!map->HasActiveZone(zone)) return true;
                return cap && radius > 0 && plan.occupancy->AtLeast(
                    l.getMapId(), zone, l.coord_x, l.coord_y, cap);
            }, permit)) return false;
        }
        plan.stage = 4;
    }
    if (plan.stage == 4)
    {
        DetailedWork::Scope work(DetailedWork::TeleportArea, plan.guid);
        if (!plan.filter.Advance(tlocs, [this, bot](const WorldPosition& l)
    {
        auto const* classification = GetTeleportArea(l);
        // Never turn a missing static entry into synchronous terrain I/O in a
        // running tick. Invalid/new cache destinations require a cache rebuild.
        if (!classification) return true;
        uint32 const zoneId = classification->zone, areaId = classification->area;
        AreaTableEntry const* area = GetAreaEntryByAreaID(areaId);
        if (zoneId && zoneId != areaId)
        {
            AreaTableEntry const* zone = GetAreaEntryByAreaID(zoneId);
            if (!zone)
                return true;

            bool isEnemyZone = false;
            switch (zone->team)
            {
            case AREATEAM_ALLY:
                isEnemyZone = bot->GetTeam() != ALLIANCE;
                break;
            case AREATEAM_HORDE:
                isEnemyZone = bot->GetTeam() != HORDE;
                break;
            default:
                isEnemyZone = false;
                break;
            }
            if (isEnemyZone && (bot->GetLevel() < 21 || (zone->flags & AREA_FLAG_CAPITAL)))
                return true;

            // filter other races zones
            if (bot->GetLevel() < 30)
            {
                if ((zoneId == 12 || zoneId == 40) && bot->getRace() != RACE_HUMAN && bot->getRace() != RACE_HIGH_ELF)
                    return true;
                if ((zoneId == 1 || zoneId == 38) && bot->getRace() != RACE_DWARF && bot->getRace() != RACE_GNOME)
                    return true;
                if ((zoneId == 85 || zoneId == 130) && bot->getRace() != RACE_UNDEAD)
                    return true;
                if ((zoneId == 141 || zoneId == 148) && bot->getRace() != RACE_NIGHTELF)
                    return true;
                if ((zoneId == 14 || zoneId == 17) && !(bot->getRace() == RACE_ORC || bot->getRace() == RACE_TROLL || bot->getRace() == RACE_GOBLIN))
                    return true;
                if ((zoneId == 215) && bot->getRace() != RACE_TAUREN)
                    return true;
                // redridge / duskwood
                if ((zoneId == 44 || zoneId == 10) && bot->GetTeam() != ALLIANCE)
                    return true;
#ifndef MANGOSBOT_ZERO
                if ((zoneId == 3524 || zoneId == 3525) && bot->getRace() != RACE_DRAENEI)
                    return true;
                if ((zoneId == 3430 || zoneId == 3433) && bot->getRace() != RACE_BLOODELF)
                    return true;
#endif
            }
        }

        // Never send bots to custom player-only starting zones (no MMAP support)
        if (zoneId == 5536 || zoneId == 5225)
            return true;

        if (!area)
            return true;

        bool isEnemyZone = false;
        switch (area->team)
        {
        case AREATEAM_ALLY:
            isEnemyZone = bot->GetTeam() != ALLIANCE;
            break;
        case AREATEAM_HORDE:
            isEnemyZone = bot->GetTeam() != HORDE;
            break;
        default:
            isEnemyZone = false;
            break;
        }
        return isEnemyZone && bot->GetLevel() < 21;
        }, permit)) return false;
        plan.stage = 5;
    }
    if (tlocs.empty())
    {
        if (plan.activeOnly)
        {
            plan.activeOnly = false;
            plan.stage = 0;
            plan.cursor = plan.attempt = 0;
            plan.occupancy.reset();
            return false;
        }
        return true;
    }
    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "RandomTeleportByLocations");
    DetailedWork::Scope commitWork(DetailedWork::TeleportCommit, bot->GetGUIDLow());

    for (; plan.cursor < tlocs.size(); ++plan.cursor, plan.attempt = 0)
    {
        for (; plan.attempt < 3; ++plan.attempt)
        {
            if (!permit()) return false;
            size_t const attemtps = plan.attempt;
            WorldLocation loc = tlocs[plan.cursor];

#ifdef MANGOSBOT_ONE
            // Teleport to Dark Portal area if event is in progress
            if (sWorldState.GetExpansion() == EXPANSION_NONE && bot->GetLevel() > 54 && urand(0, 100) > 20)
            {
                if (urand(0, 1))
                    loc = WorldLocation(uint32(0), -11772.43f, -3272.84f, -17.9f, 3.32447f);
                else
                    loc = WorldLocation(uint32(0), -11741.70f, -3130.3f, -11.7936f, 3.32447f);
            }
#endif

            float x = loc.coord_x + (attemtps > 0 ? urand(0, sPlayerbotAIConfig.grindDistance) - sPlayerbotAIConfig.grindDistance / 2 : 0);
            float y = loc.coord_y + (attemtps > 0 ? urand(0, sPlayerbotAIConfig.grindDistance) - sPlayerbotAIConfig.grindDistance / 2 : 0);
            float z = loc.coord_z;

            Map* map = sMapMgr.FindMap(loc.mapid, 0);
            if (!map)
                continue;

            uint32 areaId = sTerrainMgr.GetAreaId(loc.mapid, x, y, z);
            AreaTableEntry const* area = GetAreaEntryByAreaID(areaId);
            if (!area)
                continue;

#ifndef MANGOSBOT_ZERO
            // Do not teleport to outland before portal opening (allow new races zones)
            if (sWorldState.GetExpansion() == EXPANSION_NONE && (loc.mapid == 571 || (loc.mapid == 530 && area->team != 2 && area->team != 4)))
                continue;
#endif

#ifdef MANGOSBOT_TWO
            float ground = map->GetHeight(bot->GetPhaseMask(), x, y, z + 0.5f);
#else
            float ground = map->GetHeight(x, y, z + 0.5f);
#endif
            if (ground <= INVALID_HEIGHT)
                continue;

            z = 0.05f + ground;
            // area_name is a char* (aliased via a union with Name in Map.h), not a
            // locale array - area_name[0] was dereferencing it to a single char and
            // handing that raw value to %s as if it were a pointer, segfaulting the
            // instant the format machinery tried to read a string from it. It can
            // also be null (e.g. custom zones with incomplete DBC data), same
            // nullability WorldPosition::getAreaName() already guards against.
            sLog.outDetail("Random teleporting bot %s to %s %f,%f,%f (%zu/%zu locations)",
                bot->GetName(), area->area_name ? area->area_name : "", x, y, z, attemtps, tlocs.size());

            if (bot->IsTaxiFlying())
                bot->GetMotionMaster()->MovementExpired();

            // A teleport into enemy territory is survivable - the bot leaves
            // again. Binding its home there is not: it hearths back for the
            // rest of its life and the city guards kill it every time. The
            // filter above may hand out an enemy location when too little else
            // is left, so refuse the bind separately from the teleport.
            //
            // Found 2026-08-10: 108 High Elves were bound to Undercity and
            // Orgrimmar this way and averaged 1179 deaths each, against 494
            // for correctly bound bots.
            auto const* home = GetTeleportArea(WorldPosition(loc));
            bool const hostileHome = !home ||
                (home->homeTeam == AREATEAM_ALLY && bot->GetTeam() == HORDE) ||
                (home->homeTeam == AREATEAM_HORDE && bot->GetTeam() == ALLIANCE);

            if (hearth && !hostileHome)
                bot->SetHomebindToLocation(loc, area->ID);

            // The teleport plan may have spent multiple ticks in the queue.
            // Never commit relocation if the bot died in the meantime.
            if (sServerFacade.UnitIsDead(bot))
            {
                sLog.outDetail(
                    "[BOT DEAD] %s: cancelling queued random teleport '%s' because bot is dead",
                    bot->GetName(), plan.reason);
                return true;
            }

            bot->GetMotionMaster()->Clear();
            QuestLevelingDiag::LogRelocate(bot, plan.reason, loc.mapid, x, y, z, plan.hearth);
            bot->TeleportTo(loc.mapid, x, y, z, 0);
            bot->SendHeartBeat();
            GetBotAI(bot)->Reset(true);

            // The queued commit happens after RandomTeleportForRpg returns.
            // Restore its cooldown after Reset, as in the synchronous order.
            if (hearth)
            {
                AiObjectContext* context = GetBotAI(bot)->GetAiObjectContext();
                TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
                QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "random_bot_mgr", "hearth_teleport_cooldown"); // TRAVEL_STEP_DIAG_20261015
                sTravelMgr.SetNullTravelTarget(travelTarget);
                travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
                travelTarget->SetExpireIn(10 * MINUTE * IN_MILLISECONDS);
            }

            if (bot->GetGroup())
            {
                for (GroupReference* gref = bot->GetGroup()->GetFirstMember(); gref; gref = gref->next())
                {
                    Player* member = gref->getSource();
                    PlayerbotAI* ai = member ? GetBotAI(member) : nullptr;
                    // A member whose population may not be relocated
                    // artificially (organic TESTBOT, preserved accounts) does
                    // not ride along on another bot's random teleport. Same
                    // gate as RandomPlayerbotMgr::ProcessBot and Revive.
                    if (ai && member->GetSession() &&
                        !sPlayerbotAIConfig.AllowsArtificialProgress(member->GetSession()->GetAccountId(), member->GetGUIDLow()))
                        continue;
                    if (ai && !IsRealPlayer(member) && bot != member &&
                        !sServerFacade.UnitIsDead(member))
                    {
                        if (member->IsTaxiFlying())
                            member->GetMotionMaster()->MovementExpired();
                        if (hearth && !hostileHome)
                            member->SetHomebindToLocation(loc, area->ID);

                        member->GetMotionMaster()->Clear();
                        QuestLevelingDiag::LogRelocate(member, plan.reason, loc.mapid, x, y, z, plan.hearth);
                        member->TeleportTo(loc.mapid, x, y, z, 0);
                        member->SendHeartBeat();
                        GetBotAI(member)->Reset(true);
                    }

                }
            }
            return true;
        }
    }

    sLog.outError("Cannot teleport bot %s - no locations available", bot->GetName());
    return true;
}
std::vector<std::pair<uint32, uint32>> RandomPlayerbotMgr::RpgLocationsNear(WorldLocation pos, const std::map<uint32, std::map<uint32, std::vector<std::string>>>& areaNames, uint32 radius)
{
    std::vector<std::pair<uint32, uint32>> results;
    float minDist = FLT_MAX;
    WorldPosition areaPos(pos);
    std::string hasZone = "-", wantZone = areaPos.getAreaName(true, true);

    for (uint32 level = 1; level < sPlayerbotAIConfig.randomBotMaxLevel + 1; level++)
    {
        for (uint32 r = 1; r < MAX_RACES; r++)
        {
            uint32 i = 0;
            for (auto p : rpgLocsCacheLevel[r][level])
            {
                std::string currentZone = areaNames.at(level).at(r)[i];
                i++;

                if (currentZone != wantZone && hasZone == wantZone) //If we already have the right id but this location isn't in the right id. Skip it.
                    continue;

                if (currentZone == wantZone && hasZone != wantZone) //If this is the first spot with a good area id use this now.
                    minDist = FLT_MAX;

                float dist = WorldPosition(pos).fDist(p);

                if (dist > radius || dist > minDist)
                    continue;

                if (dist < minDist)
                    results.clear();

                results.push_back(std::make_pair(r, level));

                hasZone = currentZone;

                minDist = dist;
            }
        }
    }

    return results;
}

RandomPlayerbotMgr::TeleportArea const* RandomPlayerbotMgr::GetTeleportArea(WorldPosition const& loc) const
{
    return teleportAreas.Find(loc.getMapId(), loc.coord_x, loc.coord_y, loc.coord_z);
}

void RandomPlayerbotMgr::PrepareTeleportAreaIndex()
{
    // Called only during manager construction, after every source vector is
    // complete and before bot admission. Deduplicate level/race repetitions.
    // Keep only IDs/teams, not terrain handles or live Map/Player pointers.
    uint32 const started = WorldTimer::getMSTime();
    uint32 lastReport = started;
    size_t invalid = 0;
    auto add = [&](WorldLocation const& location)
    {
        WorldPosition loc(location);
        if (!loc.isValid()) { ++invalid; return; }
        if (GetTeleportArea(loc)) return;
        TeleportArea result;
        // Preserve isEnemyHomeZoneFor's area-flag + parent-zone semantics.
        if (auto const* area = loc.GetArea())
        {
            result.homeTeam = area->Team;
            if (result.homeTeam == AREATEAM_NONE && area->ZoneId)
                if (auto const* zone = AreaEntry::GetById(area->ZoneId)) result.homeTeam = zone->Team;
        }
        sTerrainMgr.GetZoneAndAreaId(result.zone, result.area,
            loc.getMapId(), loc.coord_x, loc.coord_y, loc.coord_z);
        teleportAreas.Insert(loc.getMapId(), loc.coord_x, loc.coord_y, loc.coord_z, result);
        uint32 const now = WorldTimer::getMSTime();
        if (WorldTimer::getMSTimeDiff(lastReport, now) >= 5000)
        {
            sLog.outString("TELEPORT_AREA_INDEX preparing unique=%zu elapsed_ms=%u",
                teleportAreas.Size(), WorldTimer::getMSTimeDiff(started, now));
            lastReport = now;
        }
    };
    for (auto const& level : locsPerLevelCache)
        for (auto const& loc : level.second) add(loc);
    for (auto const& race : rpgLocsCacheLevel)
        for (auto const& level : race.second)
            for (auto const& loc : level.second) add(loc);
    sLog.outString("TELEPORT_AREA_INDEX ready unique=%zu invalid=%zu elapsed_ms=%u runtime_terrain_filter=0",
        teleportAreas.Size(), invalid, WorldTimer::getMSTimeDiffToNow(started));
}

void RandomPlayerbotMgr::PrepareTeleportCache()
{
    uint32 maxLevel = sPlayerbotAIConfig.randomBotMaxLevel;
    if (maxLevel > sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL))
        maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);

    auto results = CharacterDatabase.PQuery("SELECT `map_id`, `x`, `y`, `z`, `level` FROM `ai_playerbot_tele_cache`");
    if (results)
    {
        sLog.outString("Loading random teleport caches for %d levels...", maxLevel);
        do
        {
            Field* fields = results->Fetch();
            uint16 mapId = fields[0].GetUInt16();
            float x = fields[1].GetFloat();
            float y = fields[2].GetFloat();
            float z = fields[3].GetFloat();
            uint16 level = fields[4].GetUInt16();
            WorldLocation loc(mapId, x, y, z, 0);
            locsPerLevelCache[level].push_back(loc);
        } while (results->NextRow());
    }
    else
    {
        sLog.outString("Preparing random teleport caches for %d levels...", maxLevel);
        BarGoLink bar(maxLevel);
        for (uint8 level = 1; level <= maxLevel; level++)
        {
            auto results = WorldDatabase.PQuery("SELECT `map`, `position_x`, `position_y`, `position_z` "
                "FROM (SELECT `map`, `position_x`, `position_y`, `position_z`, t.level_max, t.level_min, "
                "%u - (t.level_max + t.level_min) / 2 delta "
                "FROM creature c INNER JOIN creature_template t ON c.id = t.entry WHERE t.type != 8 AND t.npc_flags = 0 AND t.rank = 0 AND NOT (t.flags_extra & 1024 OR t.flags_extra & 65536 OR t.flags_extra & 64 OR t.unit_flags & 256 OR t.unit_flags & 512) AND t.loot_id != 0) q "
                "WHERE delta >= 0 AND delta <= %u AND map in (%s)",
                level,
                sPlayerbotAIConfig.randomBotTeleLevel,
                sPlayerbotAIConfig.randomBotMapsAsString.c_str()
            );
            if (results)
            {
                CharacterDatabase.BeginTransaction();
                do
                {
                    Field* fields = results->Fetch();
                    uint16 mapId = fields[0].GetUInt16();
                    float x = fields[1].GetFloat();
                    float y = fields[2].GetFloat();
                    float z = fields[3].GetFloat();
                    WorldLocation loc(mapId, x, y, z, 0);
                    locsPerLevelCache[level].push_back(loc);

                    CharacterDatabase.PExecute("INSERT INTO `ai_playerbot_tele_cache` (`level`, `map_id`, `x`, `y`, `z`) VALUES (%u, %u, %f, %f, %f)",
                        level, mapId, x, y, z);
                } while (results->NextRow());
                CharacterDatabase.CommitTransaction();
            }
            bar.step();
        }
    }

    sLog.outString("Preparing RPG teleport caches for %d factions...", sFactionTemplateStore.GetNumRows());

    results = WorldDatabase.PQuery("SELECT map, position_x, position_y, position_z, "
        "r.race, r.minl, r.maxl "
        "FROM creature c INNER JOIN ai_playerbot_rpg_races r ON c.id = r.entry "
        "WHERE r.race < 15");

    if (results)
    {
        do
        {
            for (uint32 level = 1; level < sPlayerbotAIConfig.randomBotMaxLevel + 1; level++)
            {
                Field* fields = results->Fetch();
                uint16 mapId = fields[0].GetUInt16();
                float x = fields[1].GetFloat();
                float y = fields[2].GetFloat();
                float z = fields[3].GetFloat();
                //uint32 faction = fields[4].GetUInt32();
                //string name = fields[5].GetCppString();
                uint32 race = fields[4].GetUInt32();
                uint32 minl = fields[5].GetUInt32();
                uint32 maxl = fields[6].GetUInt32();

                if (level > maxl || level < minl) continue;

                WorldLocation loc(mapId, x, y, z, 0);
                for (uint32 r = 1; r < MAX_RACES; r++)
                {
                    if (race == r || race == 0) rpgLocsCacheLevel[r][level].push_back(loc);
                }
            }
            //bar.step();
        } while (results->NextRow());
    }

    sLog.outString("Enhancing RPG teleport cache");

    std::map<uint32, std::map<uint32, std::vector<std::string>>> areaNames;

    for (uint32 level = 1; level < sPlayerbotAIConfig.randomBotMaxLevel + 1; level++)
    {
        for (uint32 r = 1; r < MAX_RACES; r++)
        {
            for (auto p : rpgLocsCacheLevel[r][level])
            {
                areaNames[level][r].push_back(WorldPosition(p).getAreaName(true, true));
            }
        }
    }

    std::vector<std::pair<std::pair<uint32, uint32>, WorldPosition>> newPoints;
    std::vector<std::pair<std::pair<uint32, uint32>, GuidPosition>> innPoints;

    //Static portals.
    for (auto& goData : WorldPosition().getGameObjectsNear(0, 0))
    {
        GuidPosition go(goData);

        auto data = sGOStorage.LookupEntry<GameObjectInfo>(go.GetEntry());

        if (!data)
            continue;

        if (data->type != GAMEOBJECT_TYPE_SPELLCASTER)
            continue;

        const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(data->spellcaster.spellId);

        if (pSpellInfo->EffectTriggerSpell[0])
            pSpellInfo = sServerFacade.LookupSpellInfo(pSpellInfo->EffectTriggerSpell[0]);

        if (pSpellInfo->Effect[0] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[1] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[2] != SPELL_EFFECT_TELEPORT_UNITS)
            continue;

        SpellTargetPosition const* pos = sSpellMgr.GetSpellTargetPosition(pSpellInfo->Id);

        if (!pos)
            continue;

        std::vector<std::pair<uint32, uint32>> ranges = RpgLocationsNear(WorldPosition(pos), areaNames);

        for (auto& range : ranges)
            newPoints.push_back(std::make_pair(std::make_pair(range.first, range.second), pos));
    }

    //Creatures.
    for (auto& creatureData : WorldPosition().getCreaturesNear(0, 0))
    {
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(creatureData->second.creature_id[0]);

        if (!cInfo)
            continue;

        if (cInfo->ExtraFlags & CREATURE_EXTRA_FLAG_INVISIBLE)
            continue;

        std::vector<uint32> allowedNpcFlags;

        allowedNpcFlags.push_back(UNIT_NPC_FLAG_BATTLEMASTER);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_BANKER);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_AUCTIONEER);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_TRAINER);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_VENDOR);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_REPAIR);
        allowedNpcFlags.push_back(UNIT_NPC_FLAG_INNKEEPER);

        for (auto flag : allowedNpcFlags)
        {          
            if ((cInfo->NpcFlags & flag) != 0)
            {
                std::vector<std::pair<uint32, uint32>> ranges = RpgLocationsNear(WorldPosition(creatureData), areaNames);

                if (cInfo->NpcFlags & UNIT_NPC_FLAG_INNKEEPER)
                {
                    for (auto& range : ranges)
                        innPoints.push_back(std::make_pair(std::make_pair(range.first, range.second), creatureData));
                }
                else
                {
                    for (auto& range : ranges)
                        newPoints.push_back(std::make_pair(std::make_pair(range.first, range.second), creatureData));
                }
                break;
            }
        }
    }

    for (auto newPoint : newPoints)
        rpgLocsCacheLevel[newPoint.first.first][newPoint.first.second].push_back(newPoint.second);
    
    for (auto innPoint : innPoints)
        innCacheLevel[innPoint.first.first][innPoint.first.second].push_back(std::make_pair(innPoint.second, innPoint.second));
}

void RandomPlayerbotMgr::PrintTeleportCache()
{
    sPlayerbotAIConfig.openLog("telecache.csv", "w");

    for (auto& l : sRandomPlayerbotMgr.locsPerLevelCache)
    {
        uint32 level = l.first;
        for (auto& p : l.second)
        {
            std::ostringstream out;
            out << level << ",";
            WorldPosition(p).printWKT(out);
            out << "LEVEL" << ",0," << WorldPosition(p).getAreaName(true, true);
            sPlayerbotAIConfig.log("telecache.csv", out.str().c_str());
        }
    }

    for (auto r : sRandomPlayerbotMgr.rpgLocsCacheLevel)
    {
        uint32 race =  r.first;
        for (auto& l : r.second)
        {
            uint32 level = l.first;
            for (auto& p : l.second)
            {
                std::ostringstream out;
                out << level << ",";
                WorldPosition(p).printWKT(out);
                out << "RPG" << "," << race << "," << WorldPosition(p).getAreaName(true, true);
                sPlayerbotAIConfig.log("telecache.csv", out.str().c_str());
            }
        }
    }
}

void RandomPlayerbotMgr::RandomTeleportForLevel(Player* bot, bool activeOnly, char const* reason)
{
    // Death recovery is owned exclusively by the dead-state AI.
    // Never let random relocation or Refresh() interfere with a ghost.
    if (!bot || sServerFacade.UnitIsDead(bot) || bot->InBattleGround())
        return;

    sLog.outDetail("Preparing location to random teleporting bot %s for level %u", bot->GetName(), bot->GetLevel());
    RandomTeleport(bot, locsPerLevelCache[bot->GetLevel()], false, activeOnly, reason);
    Refresh(bot);

    WorldPosition botPos(bot);

    ObjectGuid closestInn;
    float minDistance = -1.0f;
    for (auto& [innGuid, innPosition] : innCacheLevel[bot->getRace()][bot->GetLevel()])
    {
        float distance = botPos.sqDistance(innPosition);
        if (minDistance >= 0 && distance >= minDistance)
            continue;

        minDistance = distance;
        closestInn = innGuid;
    }

    if (closestInn)
    {
        WorldPacket data(SMSG_TRAINER_BUY_SUCCEEDED, (8 + 4));
        data << closestInn;
        data << uint32(3286);                                   // Bind
        bot->GetSession()->SendPacket(data);
    }
}

void RandomPlayerbotMgr::RandomTeleport(Player* bot, char const* reason)
{
    // Do not touch position or call Refresh() for dead/ghost bots.
    if (!bot || sServerFacade.UnitIsDead(bot) || bot->InBattleGround())
        return;

    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "RandomTeleport");
    std::vector<WorldLocation> locs;

    std::list<Unit*> targets;
    float range = sPlayerbotAIConfig.randomBotTeleportDistance;
    MaNGOS::AnyUnitInObjectRangeCheck u_check(bot, range);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(targets, u_check);
    Cell::VisitAllObjects(bot, searcher, range);

    if (!targets.empty())
    {
        for (std::list<Unit *>::iterator i = targets.begin(); i != targets.end(); ++i)
        {
            Unit* unit = *i;
            bot->SetPosition(unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ(), 0);
            FleeManager manager(bot, sPlayerbotAIConfig.sightDistance, 0, true);
            float rx, ry, rz;
            if (manager.CalculateDestination(&rx, &ry, &rz))
            {
                WorldLocation loc(bot->GetMapId(), rx, ry, rz);
                locs.push_back(loc);
            }
        }
    }
    else
    {
        RandomTeleportForLevel(bot, true, reason);
    }

    pmo.reset();

    Refresh(bot);
}

void RandomPlayerbotMgr::InstaRandomize(Player* bot)
{
    if (!bot || !bot->GetSession() ||
        !sPlayerbotAIConfig.AllowsRandomizeOrRelevel(bot->GetSession()->GetAccountId(), bot->GetGUIDLow()))
        return;

    sRandomPlayerbotMgr.Randomize(bot);

    if(bot->GetLevel() > sWorld.getConfig(CONFIG_UINT32_START_PLAYER_LEVEL) &&
        sPlayerbotAIConfig.AllowsArtificialProgress(bot->GetSession()->GetAccountId(), bot->GetGUIDLow()))
        sRandomPlayerbotMgr.RandomTeleportForLevel(bot, false, "insta_randomize");
}

// "Has the factory already set this character up?" - the same test the bot
// login path uses to decide on first-time setup (PlayerbotHolder::OnBotLogin:
// InstaRandomize only while GetTotalPlayedTime() == 0) and the one
// AddRandomBots uses for "was randomized" (wasRand: totaltime with
// InstantRandomize, level > 1 without it). No new heuristic.
bool RandomPlayerbotMgr::IsFactoryInitialized(Player* bot) const
{
    return sPlayerbotAIConfig.instantRandomize ? bot->GetTotalPlayedTime() != 0 : bot->GetLevel() > 1;
}

void RandomPlayerbotMgr::Randomize(Player* bot)
{
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported() || bot->GetSession()->isLogingOut())
        return;

    if (!sPlayerbotAIConfig.AllowsRandomizeOrRelevel(bot->GetSession()->GetAccountId(), bot->GetGUIDLow()))
        return;

    // RandomBotFactoryOnce: the factory is for first-time setup only. An
    // existing character is never run through RandomizeFirst (which re-rolls
    // bots still at <= RandomBotStartingLevel to a new random level) or
    // UpdateGearSpells -> PlayerbotFactory::Randomize(true) (which clears bags,
    // replaces a slot only after the new item is equipped, re-rewards the special
    // quests and can clamp level/XP back). Only the next "randomize" event is
    // scheduled, exactly as the non-upgrade branch below does. Refresh(),
    // cheats, teleports and the bot's own AI are not affected.
    if (sPlayerbotAIConfig.randomBotFactoryOnce && IsFactoryInitialized(bot))
    {
        uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotRandomizeTime, sPlayerbotAIConfig.maxRandomBotRandomizeTime);
        SetEventValue(bot->GetGUIDLow(), "randomize", 1, randomTime);
        Log::Instance().out(LOG_BOT_DIAG, "[FactoryOnce] bot=%s guid=%u level=%u xp=%u played=%u skipped=%s next_in=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), bot->GetUInt32Value(PLAYER_XP),
            bot->GetTotalPlayedTime(),
            bot->GetLevel() <= sPlayerbotAIConfig.randombotStartingLevel ? "RandomizeFirst"
                : (sPlayerbotAIConfig.randomGearUpgradeEnabled ? "UpdateGearSpells" : "none"),
            randomTime);
        return;
    }

    bool initialRandom = false;
    if (bot->GetLevel() <= sPlayerbotAIConfig.randombotStartingLevel)
        initialRandom = true;
#ifdef MANGOSBOT_TWO
    else if (bot->GetLevel() < 60 && bot->getClass() == CLASS_DEATH_KNIGHT)
        initialRandom = true;
#endif

    // give bot random level if is above or below level sync
    if (!initialRandom && players.size() && sPlayerbotAIConfig.syncLevelWithPlayers)
    {
        uint32 maxLevel = std::max(sPlayerbotAIConfig.randomBotMinLevel, std::min(playersLevel + sPlayerbotAIConfig.syncLevelMaxAbove, sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL)));
        if (bot->GetLevel() > maxLevel || (bot->GetLevel() + sPlayerbotAIConfig.syncLevelMaxAbove) < playersLevel)
            initialRandom = true;
    }

    if (initialRandom)
    {
        RandomizeFirst(bot);
        sLog.outDetail("Bot #%d %s:%d <%s>: gear/level randomised", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());
    }
    else if (sPlayerbotAIConfig.randomGearUpgradeEnabled)
    {
        UpdateGearSpells(bot);
        sLog.outDetail("Bot #%d %s:%d <%s>: gear upgraded", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());
    }
    else
    {
        // schedule randomise
        uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotRandomizeTime, sPlayerbotAIConfig.maxRandomBotRandomizeTime);
        SetEventValue(bot->GetGUIDLow(), "randomize", 1, randomTime);
    }

    //SetValue(bot, "version", MANGOSBOT_VERSION);
}

void RandomPlayerbotMgr::UpdateGearSpells(Player* bot)
{
    if (!bot)
        return;

    // Organic create population (TESTBOT): gear comes from gameplay only.
    // One gate for every caller - Randomize, the XpGainAction level-up hook
    // and the "upgrade" console command. Nothing is destroyed, created or
    // scheduled. RNDBOT and every other population are unchanged.
    if (bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
    {
        Log::Instance().out(LOG_BOT_DIAG, "[OrganicGear] bot=%s guid=%u level=%u skipped=UpdateGearSpells",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel());
        return;
    }

    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "UpgradeGear");

    uint32 maxLevel = sPlayerbotAIConfig.randomBotMaxLevel;
    if (maxLevel > sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL))
        maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);

    uint32 lastLevel = GetValue(bot, "level");
    uint32 level = bot->GetLevel();
    PlayerbotFactory factory(bot, level);

    if (sPlayerbotAIConfig.disableRandomLevels)
    {
        // Randomize() exits early when DisableRandomLevels=1 (it would skip gear too).
        // Call UpgradeGear/InitGems directly so bots still get proper equipment.
        sLog.outBasic("Bot #%d <%s> lvl %d: UpdateGearSpells direct path (DisableRandomLevels=1)",
            bot->GetGUIDLow(), bot->GetName(), level);
        factory.UpgradeGearBest();
    }
    else
    {
        factory.Randomize(true, false);
    }

    if (lastLevel != level)
        SetValue(bot, "level", level);

    // schedule randomise
    uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotRandomizeTime, sPlayerbotAIConfig.maxRandomBotRandomizeTime);
    SetEventValue(bot->GetGUIDLow(), "randomize", 1, randomTime);
}

void RandomPlayerbotMgr::RandomizeFirst(Player* bot)
{
    if (!bot || !bot->GetSession() ||
        !sPlayerbotAIConfig.AllowsRandomizeOrRelevel(bot->GetSession()->GetAccountId(), bot->GetGUIDLow()))
        return;

    uint32 maxLevel = sPlayerbotAIConfig.randomBotMaxLevel;
    if (maxLevel > sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL))
        maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);

    // if lvl sync is enabled, max level is limited by online players lvl
    if (sPlayerbotAIConfig.syncLevelWithPlayers)
        maxLevel = std::max(sPlayerbotAIConfig.randomBotMinLevel, std::min(playersLevel+ sPlayerbotAIConfig.syncLevelMaxAbove, sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL)));

    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "RandomizeFirst");
    uint32 level = urand(std::max(uint32(sWorld.getConfig(CONFIG_UINT32_START_PLAYER_LEVEL)), sPlayerbotAIConfig.randomBotMinLevel), maxLevel);

#ifdef MANGOSBOT_TWO
    if (bot->getClass() == CLASS_DEATH_KNIGHT)
        level = urand(std::max(bot->GetLevel(), sWorld.getConfig(CONFIG_UINT32_START_HEROIC_PLAYER_LEVEL)), std::max(sWorld.getConfig(CONFIG_UINT32_START_HEROIC_PLAYER_LEVEL), maxLevel));
#endif

    if (urand(0, 100) < 100 * sPlayerbotAIConfig.randomBotMaxLevelChance && level < maxLevel)
        level = maxLevel;

#ifndef MANGOSBOT_ZERO
    if (sWorldState.GetExpansion() == EXPANSION_NONE && level > 60)
        level = 60;
#endif

#ifdef MANGOSBOT_TWO
    // do not allow level down death knights
    if (bot->getClass() == CLASS_DEATH_KNIGHT && level < sWorld.getConfig(CONFIG_UINT32_START_HEROIC_PLAYER_LEVEL))
        return;

    // only randomise death knights to min lvl 60
    if (bot->getClass() == CLASS_DEATH_KNIGHT && level < 60)
        level = 60;
#endif

    if (level == sWorld.getConfig(CONFIG_UINT32_START_PLAYER_LEVEL))
        return;

    SetValue(bot, "level", level);
    PlayerbotFactory factory(bot, level);
    factory.Randomize(false, false);

    // schedule randomise
    uint32 randomTime = urand(sPlayerbotAIConfig.minRandomBotRandomizeTime, sPlayerbotAIConfig.maxRandomBotRandomizeTime);
    SetEventValue(bot->GetGUIDLow(), "randomize", 1, randomTime);

    bool hasPlayer = GetBotAI(bot)->HasRealPlayerMaster();
    GetBotAI(bot)->Reset(!hasPlayer);

    if (bot->GetGroup() && !hasPlayer)
        bot->RemoveFromGroup();
}

uint32 RandomPlayerbotMgr::GetZoneLevel(uint16 mapId, float teleX, float teleY, float teleZ)
{
	uint32 maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);

	uint32 level;
    auto results = WorldDatabase.PQuery("SELECT AVG(t.level_min) minlevel, AVG(t.level_max) maxlevel FROM creature c "
            "INNER JOIN creature_template t ON c.id = t.entry "
            "WHERE map = '%u' AND t.level_min > 1 AND abs(position_x - '%f') < '%u' AND abs(position_y - '%f') < '%u'",
            mapId, teleX, sPlayerbotAIConfig.randomBotTeleportDistance / 2, teleY, sPlayerbotAIConfig.randomBotTeleportDistance / 2);

    if (results)
    {
        Field* fields = results->Fetch();
        uint8 minLevel = fields[0].GetUInt8();
        uint8 maxLevel = fields[1].GetUInt8();
        level = urand(minLevel, maxLevel);
        if (level > maxLevel)
            level = maxLevel;
    }
    else
    {
        level = urand(1, maxLevel);
    }

    return level;
}

void RandomPlayerbotMgr::Refresh(Player* bot)
{
    DetailedWork::Scope refreshWork(DetailedWork::BotRefresh, bot->GetGUIDLow());
    if (bot->IsBeingTeleportedFar() || !bot->IsInWorld())
        return;

    // OMaNGOS-style death ownership: Refresh is maintenance for living bots.
    // Resurrection is handled by corpse reclaim / spirit healer, never here.
    if (sServerFacade.UnitIsDead(bot))
        return;

    if (sPlayerbotAIConfig.disableRandomLevels)
        return;

    if (bot->InBattleGround())
        return;

    sLog.outDetail("Refreshing bot #%d <%s>", bot->GetGUIDLow(), bot->GetName());
    auto pmo = sPerformanceMonitor.start(PERF_MON_RNDBOT, "Refresh");

    GetBotAI(bot)->Reset();

    bot->DurabilityRepairAll(false, 1.0f
#ifndef MANGOSBOT_ZERO
        , false
#endif
    );
	bot->SetHealthPercent(100);
	bot->SetPvP(true);

    PlayerbotFactory factory(bot, bot->GetLevel());
    factory.Refresh();

    if (bot->GetMaxPower(POWER_MANA) > 0)
        bot->SetPower(POWER_MANA, bot->GetMaxPower(POWER_MANA));

    if (bot->GetMaxPower(POWER_ENERGY) > 0)
        bot->SetPower(POWER_ENERGY, bot->GetMaxPower(POWER_ENERGY));

    uint32 money = bot->GetMoney();
    bot->SetMoney(money + 500 * sqrt(urand(1, bot->GetLevel() * 5)));
}

bool RandomPlayerbotMgr::IsRandomBot(Player* bot)
{
    if (bot && GetBotAI(bot))
    {
        if (GetBotAI(bot)->IsRealPlayer())
            return false;
    }
    if (bot)
    {
        if (sPlayerbotAIConfig.IsInRandomAccountList(bot->GetSession()->GetAccountId()))
            return true;

        return IsRandomBot(bot->GetGUIDLow());
    }

    return false;
}

bool RandomPlayerbotMgr::IsRandomBot(uint32 bot)
{
    ObjectGuid guid = ObjectGuid(HIGHGUID_PLAYER, bot);
    if (sPlayerbotAIConfig.IsInRandomAccountList(sObjectMgr.GetPlayerAccountIdByGUID(guid)))
        return true;

    // A stored add-event must not keep a preserved character in the pool.
    if (sPlayerbotAIConfig.PopulationIsolationEnabled())
        return false;

    return GetEventValue(bot, "add");
}

std::list<uint32> RandomPlayerbotMgr::GetBots()
{
    if (!currentBots.empty()) return currentBots;

    if (sPlayerbotAIConfig.PopulationIsolationEnabled())
    {
        // One join, then an in-memory membership test. Event rows are left in
        // place so a later login-prefix change can admit the same characters.
        auto results = CharacterDatabase.Query(
            "SELECT r.bot, c.account FROM ai_playerbot_random_bots r "
            "LEFT JOIN characters c ON c.guid = r.bot "
            "WHERE r.owner = 0 AND r.event = 'add'");
        if (results)
        {
            do
            {
                Field* fields = results->Fetch();
                const uint32 bot = fields[0].GetUInt32();
                const uint32 accountId = fields[1].GetUInt32();
                if (IsPinnedBot(bot) || (accountId && sPlayerbotAIConfig.IsInRandomAccountList(accountId)))
                    currentBots.push_back(bot);
            } while (results->NextRow());
        }
        return currentBots;
    }

    auto results = CharacterDatabase.Query(
            "SELECT bot FROM ai_playerbot_random_bots WHERE owner = 0 AND event = 'add'");

    if (results)
    {
        do
        {
            Field* fields = results->Fetch();
            uint32 bot = fields[0].GetUInt32();
            currentBots.push_back(bot);
        } while (results->NextRow());
    }

    return currentBots;
}

std::list<uint32> RandomPlayerbotMgr::GetBgBots(uint32 bracket)
{
    //if (!currentBgBots.empty()) return currentBgBots;

    auto results = CharacterDatabase.PQuery(
        "SELECT bot FROM ai_playerbot_random_bots WHERE event = 'bg' AND value = '%d'", bracket);
    std::list<uint32> BgBots;
    if (results)
    {
        do
        {
            Field* fields = results->Fetch();
            uint32 bot = fields[0].GetUInt32();
            BgBots.push_back(bot);
        } while (results->NextRow());
    }

    return BgBots;
}

uint32 RandomPlayerbotMgr::GetEventValue(uint32 bot, std::string event)
{
    DetailedWork::Scope eventWork(DetailedWork::BotEventRead, bot);
    std::unique_lock<std::mutex> guard(eventCacheMutex);
    if (!loadedEventBots.count(bot))
    {
        uint64 const generation = eventCacheGeneration;
        guard.unlock();
        std::map<std::string, CachedEvent> loaded;
        // Database waits do not hold up cached reads on other map workers.
        auto results = CharacterDatabase.PQuery("SELECT `event`, `value`, `time`, validIn, `data` FROM ai_playerbot_random_bots WHERE owner = 0 AND bot = '%u'", bot);
        if (results)
        {
            do
            {
                Field* fields = results->Fetch();
                // defensive null-handling.
                // Penqle's Field::GetString() returns the bare pointer without null-check;
                // constructing std::string from nullptr is UB and segfaults. The bot's
                // ai_playerbot_random_bots table has `data` column nullable, and most rows
                // store NULL there. Guard against null so the cache load doesn't crash.
                const char* nameStr = fields[0].GetString();
                const char* dataStr = fields[4].GetString();
                std::string eventName = nameStr ? nameStr : "";
                if (eventName.empty())
                    continue; // skip malformed rows entirely
                CachedEvent e;
                e.value = fields[1].GetUInt32();
                e.lastChangeTime = fields[2].GetUInt32();
                e.validIn = fields[3].GetUInt32();
                e.data = dataStr ? std::string(dataStr) : std::string();
                loaded.emplace(eventName, std::move(e));
            } while (results->NextRow());
        }
        guard.lock();
        // A reset/removal or another reader may have completed while SQL ran.
        // Preserve cache writes/tombstones that are newer than this snapshot.
        if (generation == eventCacheGeneration && loadedEventBots.insert(bot).second)
            for (auto& entry : loaded)
                eventCache[bot].emplace(entry.first, std::move(entry.second));
    }
    auto owner = eventCache.find(bot);
    if (owner == eventCache.end()) return 0;
    auto found = owner->second.find(event);
    if (found == owner->second.end()) return 0;
    CachedEvent const& e = found->second;

    if ((time(0) - e.lastChangeTime) >= e.validIn && event != "specNo" && event != "specLink" && event != "init" && event != "current_time" && event != "always" && event != "selfbot")
        return 0;

    return e.value;
}

void RandomPlayerbotMgr::PruneEventCacheSlice()
{
    // Arch 3 event reclamation, sliced instead of a full-population sweep.
    WorkSlice slice(TurtleDiagnostics::Micros(), 64, 1000);
    std::unique_lock<std::mutex> guard(eventCacheMutex, std::try_to_lock);
    if (!guard.owns_lock()) return;
    auto it = eventCache.upper_bound(eventPruneCursor);
    if (it == eventCache.end()) it = eventCache.begin();
    size_t remaining = eventCache.size();
    time_t const now = time(nullptr);
    while (it != eventCache.end() && remaining-- && slice.Take(TurtleDiagnostics::Micros()))
    {
        eventPruneCursor = it->first;
        // Unloaded entries include write tombstones; retain them until DB merge.
        if (loadedEventBots.count(it->first))
            for (auto event = it->second.begin(); event != it->second.end();)
            {
                auto const& key = event->first;
                auto const& value = event->second;
                bool const persistent = key == "specNo" || key == "specLink" || key == "init" ||
                    key == "current_time" || key == "always" || key == "selfbot";
                if (!persistent && now >= value.lastChangeTime &&
                    uint64(now - value.lastChangeTime) >= value.validIn)
                {
                    event = it->second.erase(event);
                    ++expiredEventsReleased;
                }
                else ++event;
            }
        if (it->second.empty()) it = eventCache.erase(it);
        else ++it;
    }
}

int32 RandomPlayerbotMgr::GetValueValidTime(uint32 bot, std::string event)
{
    std::lock_guard<std::mutex> guard(eventCacheMutex);
    if (eventCache.find(bot) == eventCache.end())
        return 0;

    if (eventCache[bot].find(event) == eventCache[bot].end())
        return 0;

    CachedEvent e = eventCache[bot][event];

    return e.validIn-(time(0) - e.lastChangeTime);
}

std::string RandomPlayerbotMgr::GetEventData(uint32 bot, std::string event)
{
    std::string data = "";
    if (GetEventValue(bot, event))
    {
        std::lock_guard<std::mutex> guard(eventCacheMutex);
        auto owner = eventCache.find(bot);
        if (owner != eventCache.end())
        {
            auto found = owner->second.find(event);
            if (found != owner->second.end()) data = found->second.data;
        }
    }
    return data;
}

uint32 RandomPlayerbotMgr::SetEventValue(uint32 bot, std::string event, uint32 value, uint32 validIn, std::string data)
{
    // Serialize cache publication with enqueueing its corresponding SQL write.
    std::lock_guard<std::mutex> guard(eventCacheMutex);
    if (value)
    {
        uint32 const now = (uint32)time(0);
        if (data != "")
        {
            std::string safeData = data;
            CharacterDatabase.escape_string(safeData);
            CharacterDatabase.PExecute(
                "INSERT INTO ai_playerbot_random_bots (owner, bot, `time`, validIn, event, `value`, `data`) "
                "VALUES ('%u', '%u', '%u', '%u', '%s', '%u', '%s') "
                "ON DUPLICATE KEY UPDATE `time`=VALUES(`time`), validIn=VALUES(validIn), `value`=VALUES(`value`), `data`=VALUES(`data`)",
                0, bot, now, validIn, event.c_str(), value, safeData.c_str());
        }
        else
        {
            CharacterDatabase.PExecute(
                "INSERT INTO ai_playerbot_random_bots (owner, bot, `time`, validIn, event, `value`, `data`) "
                "VALUES ('%u', '%u', '%u', '%u', '%s', '%u', NULL) "
                "ON DUPLICATE KEY UPDATE `time`=VALUES(`time`), validIn=VALUES(validIn), `value`=VALUES(`value`), `data`=NULL",
                0, bot, now, validIn, event.c_str(), value);
        }
    }
    else
    {
        CharacterDatabase.PExecute("DELETE FROM ai_playerbot_random_bots WHERE owner = 0 AND bot = '%u' AND event = '%s'",
            bot, event.c_str());
    }

    CachedEvent e(value, (uint32)time(0), validIn, data);
    eventCache[bot][event] = e;
    return value;
}

uint32 RandomPlayerbotMgr::GetValue(uint32 bot, std::string type)
{
    return GetEventValue(bot, type);
}

uint32 RandomPlayerbotMgr::GetValue(Player* bot, std::string type)
{
    return GetValue(bot->GetObjectGuid().GetCounter(), type);
}

std::string RandomPlayerbotMgr::GetData(uint32 bot, std::string type)
{
    return GetEventData(bot, type);
}

void RandomPlayerbotMgr::SetValue(uint32 bot, std::string type, uint32 value, std::string data, int32 validIn)
{
    SetEventValue(bot, type, value, validIn == -1 ? 15*24*3600 : validIn, data);
}

void RandomPlayerbotMgr::SetValue(Player* bot, std::string type, uint32 value, std::string data, int32 validIn)
{
    SetValue(bot->GetObjectGuid().GetCounter(), type, value, data, validIn);
}

bool RandomPlayerbotMgr::HandlePurgeTestbots(ChatHandler* handler, bool isRA, std::string const& cmd)
{
    if (isRA)
    {
        if (handler)
            handler->SendSysMessage("purge-testbots is available from the local mangosd console only.");
        return true;
    }

    std::string value;
    std::string const name = "purge-testbots";
    if (cmd.size() > name.size())
    {
        value = cmd.substr(name.size());
        while (!value.empty() && value.front() == ' ')
            value.erase(value.begin());
    }

    bool confirm = false;
    if (value.empty() || value == "dry-run")
        confirm = false;
    else if (value == "confirm")
        confirm = true;
    else
    {
        sLog.outError("Usage: rndbot purge-testbots [dry-run|confirm]");
        return true;
    }

    BotPopulationPolicy const& population = sPlayerbotAIConfig.population;
    if (BotPopulationPolicy::EqualPrefix(population.legacyPrefix, "TESTBOT"))
    {
        sLog.outError("TESTBOT PURGE ABORTED: RandomBotAccountPrefix is TESTBOT. No account or character was deleted.");
        return true;
    }

    std::string accountSql =
        "SELECT id, username FROM account "
        "WHERE LOWER(username) LIKE 'testbot%' OR LOWER(username) LIKE 'rndbot%'";
    if (BotPopulationPolicy::IsSafePrefix(population.legacyPrefix) &&
        !BotPopulationPolicy::EqualPrefix(population.legacyPrefix, "RNDBOT"))
    {
        std::string lower = population.legacyPrefix;
        for (char& c : lower)
        {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        accountSql += " OR LOWER(username) LIKE '";
        accountSql += lower;
        accountSql += "%'";
    }

    std::map<uint32, std::string> testbotAccounts;
    std::set<uint32> rndbotAccounts;
    {
        std::unique_ptr<QueryResult> accounts(LoginDatabase.Query(accountSql.c_str()));
        if (accounts)
        {
            do
            {
                Field* fields = accounts->Fetch();
                uint32 const id = fields[0].GetUInt32();
                std::string const username = fields[1].GetCppString();
                bool const testbot = BotPopulationPolicy::MatchesNumberedAccount(username, "TESTBOT");
                bool const rndbot =
                    BotPopulationPolicy::MatchesAccountPrefix(username, "RNDBOT") ||
                    (BotPopulationPolicy::IsSafePrefix(population.legacyPrefix) &&
                     BotPopulationPolicy::MatchesAccountPrefix(username, population.legacyPrefix));
                if (testbot && rndbot)
                {
                    sLog.outError("TESTBOT PURGE SAFETY: account %u name=%s matches TESTBOT and RNDBOT. It will not be deleted.",
                        id, username.c_str());
                    continue;
                }
                if (testbot)
                    testbotAccounts[id] = username;
                else if (rndbot)
                    rndbotAccounts.insert(id);
            }
            while (accounts->NextRow());
        }
    }

    struct Candidate
    {
        uint32 guid;
        uint32 account;
        uint32 level;
        std::string name;
        std::string username;
    };

    std::vector<Candidate> candidates;
    uint32 skipped = 0;
    uint32 rndbotCharacters = 0;
    uint32 otherCharacters = 0;
    uint32 levelOne = 0;
    {
        std::unique_ptr<QueryResult> characters(CharacterDatabase.Query(
            "SELECT guid, account, name, level FROM characters"));
        if (characters)
        {
            do
            {
                Field* fields = characters->Fetch();
                uint32 const guid = fields[0].GetUInt32();
                uint32 const account = fields[1].GetUInt32();
                std::string const characterName = fields[2].GetCppString();
                uint32 const level = fields[3].GetUInt32();

                auto const testbot = testbotAccounts.find(account);
                if (testbot == testbotAccounts.end())
                {
                    if (rndbotAccounts.find(account) != rndbotAccounts.end())
                        ++rndbotCharacters;
                    else
                        ++otherCharacters;
                    continue;
                }

                // ProtectedBotGuids live on the config, not on the policy set.
                // DeleteBot refuses them as well; keep them out of the census.
                if (!population.MayPurgeTestbotCharacter(testbot->second, guid) ||
                    sPlayerbotAIConfig.IsProtectedBot(guid))
                {
                    ++skipped;
                    sLog.outError("TESTBOT PURGE SAFETY: refusing guid=%u name=%s account=%s",
                        guid, characterName.c_str(), testbot->second.c_str());
                    continue;
                }

                if (level == 1)
                    ++levelOne;
                candidates.push_back({guid, account, level, characterName, testbot->second});
            }
            while (characters->NextRow());
        }
    }

    bool reservationsReady = false;
    uint32 reservations = 0;
    {
        std::unique_ptr<QueryResult> table(CharacterDatabase.Query(
            "SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'ai_playerbot_testbot_names'"));
        reservationsReady = table != nullptr;
        if (reservationsReady)
        {
            std::unique_ptr<QueryResult> count(CharacterDatabase.Query(
                "SELECT COUNT(*) FROM ai_playerbot_testbot_names"));
            if (count)
                reservations = count->Fetch()[0].GetUInt32();
        }
    }

    sLog.outString(
        "TESTBOT PURGE %s: accounts=%u characters=%u level1=%u protected_skipped=%u",
        confirm ? "confirm" : "dry-run",
        uint32(testbotAccounts.size()), uint32(candidates.size()), levelOne, skipped);
    sLog.outString(
        "TESTBOT PURGE untouched: rndbot_accounts=%u rndbot_characters=%u other_characters=%u name_reservations=%u",
        uint32(rndbotAccounts.size()), rndbotCharacters, otherCharacters, reservations);
    sLog.outString("TESTBOT PURGE: TESTBOT accounts and name reservations are kept. Ravanne (970) and Malurith (2190) are not targets.");

    if (!confirm)
    {
        sLog.outString("TESTBOT PURGE dry-run finished. Nothing was deleted. To delete these characters: rndbot purge-testbots confirm");
        return true;
    }

    if (!reservationsReady)
    {
        sLog.outError("TESTBOT PURGE ABORTED: ai_playerbot_testbot_names is missing. Apply sql/characters/20261017_ai_playerbot_testbot_names.sql. Nothing was deleted.");
        return true;
    }

    if (candidates.empty())
    {
        sLog.outString("TESTBOT PURGE: no characters to delete.");
        return true;
    }

    RetainAccountsGuard retain(*this);
    uint32 deleted = 0;
    uint32 abandonFailed = 0;
    uint32 deleteFailed = 0;

    for (auto const& candidate : candidates)
    {
        if (!population.MayPurgeTestbotCharacter(candidate.username, candidate.guid) ||
            sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
        {
            sLog.outError("TESTBOT PURGE SAFETY: refusing guid=%u name=%s account=%s",
                candidate.guid, candidate.name.c_str(), candidate.username.c_str());
            continue;
        }

        // Reserve the name before the character row disappears. A name in
        // ai_playerbot_testbot_names is never offered again.
        if (!RandomPlayerbotFactory::AbandonTestbotName(candidate.name, candidate.account, candidate.guid))
        {
            ++abandonFailed;
            sLog.outError("TESTBOT PURGE: kept guid=%u name=%s because its name could not be reserved.",
                candidate.guid, candidate.name.c_str());
            continue;
        }

        sLog.outString("TESTBOT PURGE: deleting guid=%u name=%s level=%u account=%u (%s)",
            candidate.guid, candidate.name.c_str(), candidate.level, candidate.account, candidate.username.c_str());

        ObjectGuid guid(HIGHGUID_PLAYER, candidate.guid);
        if (!DeleteBot(guid, true))
        {
            ++deleteFailed;
            sLog.outError("TESTBOT PURGE: DeleteBot refused guid=%u name=%s. The name stays reserved.",
                candidate.guid, candidate.name.c_str());
            continue;
        }

        CharacterDatabase.PExecute(
            "DELETE FROM ai_playerbot_random_bots WHERE bot = %u",
            candidate.guid);
        {
            std::lock_guard<std::mutex> guard(eventCacheMutex);
            eventCache.erase(candidate.guid);
        }
        currentBots.remove(candidate.guid);
        ++deleted;

        if (deleted % 100 == 0)
            sLog.outString("TESTBOT PURGE progress deleted=%u of %u", deleted, uint32(candidates.size()));
    }

    uint32 reservationsAfter = reservations;
    {
        std::unique_ptr<QueryResult> count(CharacterDatabase.Query(
            "SELECT COUNT(*) FROM ai_playerbot_testbot_names"));
        if (count)
            reservationsAfter = count->Fetch()[0].GetUInt32();
    }

    sLog.outString(
        "TESTBOT PURGE done deleted=%u abandon_failed=%u delete_failed=%u accounts_kept=%u name_reservations=%u",
        deleted, abandonFailed, deleteFailed, uint32(testbotAccounts.size()), reservationsAfter);
    sLog.outString("TESTBOT PURGE: no TESTBOT account was deleted. Restart after setting TestbotCharacterCount to create the new level-1 population.");
    return true;
}

static bool PopulationPurgeRefused(ChatHandler* handler, bool isRA)
{
    // purge-testbots does not call this. It is the only purge that may run
    // while isolation is enabled, and only against numbered TESTBOT accounts.
    if (sPlayerbotAIConfig.ExplicitPopulationPurgeAllowed())
        return false;

    sLog.outError("PLAYERBOT_POPULATION: purge refused while population isolation is enabled. No account or character was deleted.");
    if (isRA && handler)
        handler->SendSysMessage("purge refused while population isolation is enabled. No account or character was deleted.");
    return true;
}

bool RandomPlayerbotMgr::HandlePlayerbotConsoleCommand(ChatHandler* handler, char const* args)
{
    if (!sPlayerbotAIConfig.enabled)
    {
        sLog.outError("Playerbot system is currently disabled!");
        return false;
    }

    bool isRA = false;
    
    if (handler->GetSession()) //Client command
        isRA = true;
    else if (static_cast<CliHandler*>(handler) && static_cast<CliHandler*>(handler)->GetAccountId()) //RA call with account.
        isRA = true;

    if (!args || !*args)
    {
        sLog.outError("Usage: rndbot help/stats/update/reset/init/refresh/add/remove/more..");
        if (isRA)
            handler->SendSysMessage("Usage: rndbot help/stats/update/reset/init/refresh/add/remove/more..");

        std::list<std::string> messages = sRandomPlayerbotMgr.HandleHelp("");

        for (auto& msg : messages)
        {
            sLog.outString("%s", msg.c_str());
            if (isRA)
                handler->SendSysMessage(msg.c_str());
        }

        return true;
    }

    std::string cmd = args;

    // Local console only. Does not use PopulationPurgeRefused: this is the
    // one purge allowed while population isolation is on. It deletes
    // characters on accounts named exactly TESTBOT plus digits, through
    // DeleteBot / Player::DeleteFromDB. Accounts and name reservations stay.
    if (cmd == "purge-testbots" || cmd.find("purge-testbots ") == 0)
        return sRandomPlayerbotMgr.HandlePurgeTestbots(handler, isRA, cmd);

    // ---------------------------------------------------------------------
    // Temporary local-console-only cleanup for the accidentally over-created
    // Goblin (race 9) / High Elf (race 10) random-bot population.
    //
    // Usage:
    //   rndbot purge-green [count]
    //
    // Default batch size: 25
    // Maximum batch size: 100
    //
    // This intentionally works by GUID, not character name: duplicate bot
    // names exist in this database and are therefore unsafe for bulk delete.
    // Characters listed in AiPlayerbot.ProtectedBotGuids are never
    // candidates, here or in the other purge commands below, and
    // PlayerbotHolder::DeleteBot refuses them as well.
    // ---------------------------------------------------------------------
    // Temporary local-console cleanup for RNDBOT accounts that were
    // overfilled by the old RandomPlayerbotFactory non-fixed creation loop.
    //
    // Usage:
    //   rndbot purge-overfull [count]
    //
    // Deletes the highest-GUID characters from accounts with >9 characters,
    // until every account is back to the intended 9-character capacity.
    // Temporary local-console cleanup that trims the existing RNDBOT
    // population down to the configured class/race probability targets.
    //
    // Usage:
    //   rndbot purge-to-target [count]
    //
    // The configured probabilities are scaled to the full random-bot
    // character capacity, using largest-remainder allocation so all target
    // slots add up exactly to the pool capacity.
    if (cmd == "purge-to-target" || cmd.find("purge-to-target ") == 0)
    {
        if (isRA)
        {
            handler->SendSysMessage("purge-to-target is available from the local mangosd console only.");
            return true;
        }

        if (PopulationPurgeRefused(handler, isRA))
            return true;

        uint32 batchLimit = 100;

        if (cmd.size() > std::string("purge-to-target").size())
        {
            std::string value = cmd.substr(std::string("purge-to-target").size());

            while (!value.empty() && value.front() == ' ')
                value.erase(value.begin());

            if (!value.empty())
            {
                char* end = nullptr;
                unsigned long parsed = std::strtoul(value.c_str(), &end, 10);

                if (!end || *end != '\0' || parsed < 1 || parsed > 100)
                {
                    sLog.outError("Usage: rndbot purge-to-target [1..100]");
                    return true;
                }

                batchLimit = uint32(parsed);
            }
        }

#ifdef MANGOSBOT_TWO
        uint32 const charsPerAccount = 10;
#else
        uint32 const charsPerAccount = 9;
#endif

        uint32 const targetPool =
            sPlayerbotAIConfig.randomBotAccountCount * charsPerAccount;

        uint64 const totalWeight =
            sPlayerbotAIConfig.classRaceProbabilityTotal;

        if (!totalWeight)
        {
            sLog.outError("TARGET PURGE ABORTED: class/race probability total is zero.");
            return true;
        }

        struct TargetShare
        {
            uint8 cls;
            uint8 race;
            uint32 target;
            uint64 remainder;
        };

        std::vector<TargetShare> shares;
        uint32 allocated = 0;

        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            for (uint32 race = 1; race < MAX_RACES; ++race)
            {
                uint32 weight =
                    sPlayerbotAIConfig.classRaceProbability[cls][race];

                if (!weight)
                    continue;

                uint64 scaled = uint64(weight) * uint64(targetPool);

                TargetShare share;
                share.cls = uint8(cls);
                share.race = uint8(race);
                share.target = uint32(scaled / totalWeight);
                share.remainder = scaled % totalWeight;

                allocated += share.target;
                shares.push_back(share);
            }
        }

        // Largest-remainder apportionment: targets add up exactly to
        // randomBotAccountCount * charsPerAccount.
        std::sort(
            shares.begin(),
            shares.end(),
            [](TargetShare const& a, TargetShare const& b)
            {
                if (a.remainder != b.remainder)
                    return a.remainder > b.remainder;

                if (a.race != b.race)
                    return a.race < b.race;

                return a.cls < b.cls;
            });

        uint32 leftover = targetPool - allocated;

        for (uint32 i = 0; i < leftover && i < shares.size(); ++i)
            ++shares[i].target;

        std::map<std::pair<uint8, uint8>, uint32> targets;

        for (auto const& share : shares)
            targets[{share.cls, share.race}] = share.target;

        // Only characters on actual random-bot accounts may ever be touched.
        std::set<uint32> randomAccounts;

        auto accountResult = LoginDatabase.PQuery(
            "SELECT id FROM account "
            "WHERE LOWER(username) LIKE LOWER('%s%%')",
            sPlayerbotAIConfig.randomBotAccountPrefix.c_str());

        if (accountResult)
        {
            do
            {
                randomAccounts.insert(
                    accountResult->Fetch()[0].GetUInt32());
            }
            while (accountResult->NextRow());
        }

        struct TargetPurgeCandidate
        {
            uint32 guid;
            uint32 account;
            uint8 race;
            uint8 cls;
            std::string name;
        };

        typedef std::pair<uint8, uint8> ClassRace;

        std::map<ClassRace, std::vector<TargetPurgeCandidate>> botsByPair;

        auto result = CharacterDatabase.Query(
            "SELECT guid, account, race, class, name "
            "FROM characters "
            "ORDER BY race, class, guid DESC");

        uint32 totalCurrent = 0;

        if (result)
        {
            do
            {
                Field* fields = result->Fetch();

                TargetPurgeCandidate candidate;
                candidate.guid = fields[0].GetUInt32();
                candidate.account = fields[1].GetUInt32();
                candidate.race = fields[2].GetUInt8();
                candidate.cls = fields[3].GetUInt8();
                candidate.name = fields[4].GetString();

                if (randomAccounts.find(candidate.account) ==
                    randomAccounts.end())
                    continue;

                ++totalCurrent;

                botsByPair[{candidate.cls, candidate.race}]
                    .push_back(candidate);
            }
            while (result->NextRow());
        }

        std::vector<TargetPurgeCandidate> candidates;
        uint32 totalExcess = 0;

        for (auto const& entry : botsByPair)
        {
            ClassRace const key = entry.first;
            auto const& bots = entry.second;

            uint32 target = 0;

            auto targetIt = targets.find(key);
            if (targetIt != targets.end())
                target = targetIt->second;

            if (bots.size() <= target)
                continue;

            uint32 excess = uint32(bots.size()) - target;
            totalExcess += excess;

            uint32 selected = 0;

            // Query ordering makes these highest GUID first: remove the
            // newest characters from an overrepresented combination.
            for (auto const& candidate : bots)
            {
                if (selected >= excess)
                    break;

                // Absolute safety belt.
                if (sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
                    continue;

                candidates.push_back(candidate);
                ++selected;
            }

            if (selected != excess)
            {
                sLog.outError(
                    "TARGET PURGE SAFETY: class=%u race=%u needs %u deletes "
                    "but only %u unprotected candidates are available",
                    uint32(key.first),
                    uint32(key.second),
                    excess,
                    selected);
            }
        }

        sLog.outString(
            "TARGET PURGE: pool=%u current=%u excess=%u candidates=%u batch=%u",
            targetPool,
            totalCurrent,
            totalExcess,
            uint32(candidates.size()),
            batchLimit);

        uint32 attempted = 0;

        for (auto const& candidate : candidates)
        {
            if (attempted >= batchLimit)
                break;

            if (sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
                continue;

            sLog.outString(
                "TARGET PURGE: deleting guid=%u name=%s race=%u class=%u account=%u",
                candidate.guid,
                candidate.name.c_str(),
                uint32(candidate.race),
                uint32(candidate.cls),
                candidate.account);

            ObjectGuid guid(HIGHGUID_PLAYER, candidate.guid);

            if (!sRandomPlayerbotMgr.DeleteBot(guid, true))
                continue;

            CharacterDatabase.PExecute(
                "DELETE FROM ai_playerbot_random_bots WHERE bot = %u",
                candidate.guid);

            ++attempted;
        }

        sLog.outString(
            "TARGET PURGE: batch finished, delete attempts=%u",
            attempted);

        return true;
    }

    if (cmd == "purge-overfull" || cmd.find("purge-overfull ") == 0)
    {
        if (isRA)
        {
            handler->SendSysMessage("purge-overfull is available from the local mangosd console only.");
            return true;
        }

        if (PopulationPurgeRefused(handler, isRA))
            return true;

        uint32 batchLimit = 100;

        if (cmd.size() > std::string("purge-overfull").size())
        {
            std::string value = cmd.substr(std::string("purge-overfull").size());
            while (!value.empty() && value.front() == ' ')
                value.erase(value.begin());

            if (!value.empty())
            {
                char* end = nullptr;
                unsigned long parsed = std::strtoul(value.c_str(), &end, 10);

                if (!end || *end != '\0' || parsed < 1 || parsed > 100)
                {
                    sLog.outError("Usage: rndbot purge-overfull [1..100]");
                    return true;
                }

                batchLimit = uint32(parsed);
            }
        }

        std::set<uint32> randomAccounts;

        auto accountResult = LoginDatabase.PQuery(
            "SELECT id FROM account "
            "WHERE LOWER(username) LIKE LOWER('%s%%')",
            sPlayerbotAIConfig.randomBotAccountPrefix.c_str());

        if (accountResult)
        {
            do
            {
                randomAccounts.insert(accountResult->Fetch()[0].GetUInt32());
            }
            while (accountResult->NextRow());
        }

        struct OverfullCandidate
        {
            uint32 guid;
            uint32 account;
            uint8 race;
            uint8 cls;
            std::string name;
        };

        std::vector<OverfullCandidate> candidates;
        std::map<uint32, uint32> selectedPerAccount;
        std::set<uint32> overfullAccounts;

        auto result = CharacterDatabase.Query(
            "SELECT c.guid, c.account, c.race, c.class, c.name, x.cnt "
            "FROM characters c "
            "JOIN ("
            "  SELECT account, COUNT(*) AS cnt "
            "  FROM characters "
            "  WHERE account <> 0 "
            "  GROUP BY account "
            "  HAVING COUNT(*) > 9"
            ") x ON x.account = c.account "
            "ORDER BY c.account, c.guid DESC");

        if (result)
        {
            do
            {
                Field* fields = result->Fetch();

                uint32 guid = fields[0].GetUInt32();
                uint32 account = fields[1].GetUInt32();
                uint8 race = fields[2].GetUInt8();
                uint8 cls = fields[3].GetUInt8();
                std::string name = fields[4].GetString();
                uint32 count = fields[5].GetUInt32();

                if (randomAccounts.find(account) == randomAccounts.end())
                    continue;

                overfullAccounts.insert(account);

                uint32 excess = count - 9;
                uint32& selected = selectedPerAccount[account];

                if (selected >= excess)
                    continue;

                // Absolute safety belt.
                if (sPlayerbotAIConfig.IsProtectedBot(guid))
                    continue;

                candidates.push_back({guid, account, race, cls, name});
                ++selected;
            }
            while (result->NextRow());
        }

        sLog.outString(
            "OVERFULL PURGE: accounts=%u excess=%u batch=%u",
            uint32(overfullAccounts.size()),
            uint32(candidates.size()),
            batchLimit);

        uint32 attempted = 0;

        for (auto const& candidate : candidates)
        {
            if (attempted >= batchLimit)
                break;

            if (sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
                continue;

            sLog.outString(
                "OVERFULL PURGE: deleting guid=%u name=%s race=%u class=%u account=%u",
                candidate.guid,
                candidate.name.c_str(),
                uint32(candidate.race),
                uint32(candidate.cls),
                candidate.account);

            ObjectGuid guid(HIGHGUID_PLAYER, candidate.guid);
            if (!sRandomPlayerbotMgr.DeleteBot(guid, true))
                continue;

            CharacterDatabase.PExecute(
                "DELETE FROM ai_playerbot_random_bots WHERE bot = %u",
                candidate.guid);

            ++attempted;
        }

        sLog.outString(
            "OVERFULL PURGE: batch finished, delete attempts=%u",
            attempted);

        return true;
    }

    if (cmd == "purge-green" || cmd.find("purge-green ") == 0)
    {
        // Never expose this destructive maintenance command to an ingame
        // client or RA connection. Local mangosd console only.
        if (isRA)
        {
            handler->SendSysMessage("purge-green is available from the local mangosd console only.");
            return true;
        }

        if (PopulationPurgeRefused(handler, isRA))
            return true;

        uint32 batchLimit = 25;

        if (cmd.size() > std::string("purge-green").size())
        {
            std::string value = cmd.substr(std::string("purge-green").size());
            while (!value.empty() && value.front() == ' ')
                value.erase(value.begin());

            if (!value.empty())
            {
                char* end = nullptr;
                unsigned long parsed = std::strtoul(value.c_str(), &end, 10);

                if (!end || *end != '\0' || parsed < 1 || parsed > 100)
                {
                    sLog.outError("Usage: rndbot purge-green [1..100]");
                    return true;
                }

                batchLimit = uint32(parsed);
            }
        }

        // Build the allowed random-account set from the actual configured
        // random-bot account prefix in the login database.
        std::set<uint32> randomAccounts;

        auto accountResult = LoginDatabase.PQuery(
            "SELECT id FROM account "
            "WHERE LOWER(username) LIKE LOWER('%s%%')",
            sPlayerbotAIConfig.randomBotAccountPrefix.c_str());

        if (accountResult)
        {
            do
            {
                randomAccounts.insert(accountResult->Fetch()[0].GetUInt32());
            }
            while (accountResult->NextRow());
        }

        if (randomAccounts.empty())
        {
            sLog.outError(
                "GREEN PURGE ABORTED: no accounts found with prefix '%s'",
                sPlayerbotAIConfig.randomBotAccountPrefix.c_str());
            return true;
        }

        struct GreenPurgeCandidate
        {
            uint32 guid;
            uint32 account;
            uint8 race;
            std::string name;
        };

        std::vector<GreenPurgeCandidate> candidates;

        auto result = CharacterDatabase.Query(
            "SELECT guid, account, race, name "
            "FROM characters "
            "WHERE race IN (9,10) "
            "ORDER BY race, guid");

        if (result)
        {
            do
            {
                Field* fields = result->Fetch();

                GreenPurgeCandidate candidate;
                candidate.guid = fields[0].GetUInt32();
                candidate.account = fields[1].GetUInt32();
                candidate.race = fields[2].GetUInt8();
                candidate.name = fields[3].GetString();

                if (randomAccounts.find(candidate.account) == randomAccounts.end())
                    continue;

                if (sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
                    continue;

                candidates.push_back(candidate);
            }
            while (result->NextRow());
        }

        uint32 goblins = 0;
        uint32 highElves = 0;

        for (auto const& candidate : candidates)
        {
            if (candidate.race == 9)
                ++goblins;
            else if (candidate.race == 10)
                ++highElves;
        }

        sLog.outString(
            "GREEN PURGE: candidates=%u goblin=%u high-elf=%u batch=%u",
            uint32(candidates.size()), goblins, highElves, batchLimit);

        uint32 attempted = 0;

        for (auto const& candidate : candidates)
        {
            if (attempted >= batchLimit)
                break;

            // Hard safety guards immediately before deletion.
            if (sPlayerbotAIConfig.IsProtectedBot(candidate.guid))
            {
                sLog.outError(
                    "GREEN PURGE SAFETY: refusing protected guid=%u name=%s",
                    candidate.guid, candidate.name.c_str());
                continue;
            }

            if (candidate.race != 9 && candidate.race != 10)
                continue;

            if (randomAccounts.find(candidate.account) == randomAccounts.end())
                continue;

            ObjectGuid guid(HIGHGUID_PLAYER, candidate.guid);

            sLog.outString(
                "GREEN PURGE: deleting guid=%u name=%s race=%u account=%u",
                candidate.guid,
                candidate.name.c_str(),
                uint32(candidate.race),
                candidate.account);

            if (!sRandomPlayerbotMgr.DeleteBot(guid, true))
                continue;

            // Delete this bot's random-bot scheduler state explicitly.
            // Character deletion may complete asynchronously, so a generic
            // "bot NOT IN characters" cleanup here can run too early.
            CharacterDatabase.PExecute(
                "DELETE FROM ai_playerbot_random_bots WHERE bot = %u",
                candidate.guid);

            ++attempted;
        }

        sLog.outString(
            "GREEN PURGE: batch finished, delete attempts=%u. "
            "Wait for DB/monitor update before running the next batch.",
            attempted);

        return true;
    }

    std::map<std::string, ConsoleCommandHandler> handlers;
    handlers["help"] = &RandomPlayerbotMgr::HandleHelp;
    handlers["reset"] = &RandomPlayerbotMgr::HandleConsoleReset;
    handlers["stats"] = &RandomPlayerbotMgr::HandleConsoleStats;
    handlers["update"] = &RandomPlayerbotMgr::HandleConsoleUpdate;
    handlers["pid "] = &RandomPlayerbotMgr::HandleConsolePid;
    handlers["diff"] = &RandomPlayerbotMgr::HandleConsoleDiff;
    handlers["diff "] = &RandomPlayerbotMgr::HandleConsoleDiff;
    handlers["clean map"] = &RandomPlayerbotMgr::HandleConsoleCleanMap;
    handlers["login debug"] = &RandomPlayerbotMgr::HandleConsoleLoginDebug;

    for (auto& [prefix, consoleHandler] : handlers)
    {
        if (cmd.find(prefix) != 0)
            continue;

        size_t prefixLen = prefix.size();
        std::string param = cmd.size() > prefixLen + 1 ? cmd.substr(prefixLen + 1) : "";

        if (prefix == "stats")
            param = handler->GetSession() ? std::to_string(handler->GetSession()->GetPlayer()->GetObjectGuid()) : "";

        std::list<std::string> messages = (sRandomPlayerbotMgr.*consoleHandler)(param);
        for (auto& msg : messages)
        {
            sLog.outString("%s", msg.c_str());
            if(isRA)
                handler->SendSysMessage(msg.c_str());      
        }

        if (!messages.empty() && (prefix != "help" || param != "commands"))
            return true;
    }

    std::map<std::string, ConsolePlayerCommandHandler> playerHandlers;
    playerHandlers["init"] = &RandomPlayerbotMgr::HandleRandomizeFirst;
    playerHandlers["upgrade"] = &RandomPlayerbotMgr::HandleUpdateGearSpells;
    playerHandlers["refresh"] = &RandomPlayerbotMgr::HandleRefresh;
    playerHandlers["teleport"] = &RandomPlayerbotMgr::HandleRandomTeleportForLevel;
    playerHandlers["rpg"] = &RandomPlayerbotMgr::HandleRandomTeleportForRpg;
    playerHandlers["revive"] = &RandomPlayerbotMgr::HandleRevive;
    playerHandlers["grind"] = &RandomPlayerbotMgr::HandleRandomTeleport;
    playerHandlers["change_strategy"] = &RandomPlayerbotMgr::HandleChangeStrategy;
    playerHandlers["remove"] = &RandomPlayerbotMgr::HandleRemove;

    for (auto& [prefix, playerHandler] : playerHandlers)
    {
        if (cmd.find(prefix) != 0)
            continue;

        size_t prefixLen = prefix.size();
        std::string nameAndParams = cmd.size() > prefixLen + 1 ? cmd.substr(prefixLen + 1) : "";

        std::string name = "%";
        std::string params = "";

        if (!nameAndParams.empty())
        {
            size_t spacePos = nameAndParams.find(' ');
            if (spacePos != std::string::npos)
            {
                name = nameAndParams.substr(0, spacePos);
                params = nameAndParams.substr(spacePos + 1);
            }
            else
            {
                name = nameAndParams;
            }
        }

        sRandomPlayerbotMgr.consoleCmdParams = params;

        bool hasRandomBotCommand = false;

        ConsolePlayerCommandHandler handler_copy = playerHandler;

        sRandomPlayerbotMgr.ForEachPlayerbot([&](Player* bot) {
            std::string botName = bot->GetName();
            if (botName.find(name) == 0)
            {

                std::list<std::string> messages = (sRandomPlayerbotMgr.*handler_copy)(bot);
                for (auto& msg : messages)
                {
                    sLog.outString("%s", msg.c_str());
                    if (isRA)
                        handler->SendSysMessage(msg.c_str());
                    hasRandomBotCommand = true;
                }
            }
        });

        if (hasRandomBotCommand)
            return true;
    }

    std::list<std::string> messages = sRandomPlayerbotMgr.HandlePlayerbotCommand(args, handler->GetSession() ? handler->GetSession()->GetPlayer():nullptr, static_cast<CliHandler*>(handler) ? static_cast<CliHandler*>(handler)->GetAccessLevel() : SEC_PLAYER);
    for (std::list<std::string>::iterator i = messages.begin(); i != messages.end(); ++i)
    {
        sLog.outString("%s", i->c_str());
        if (isRA)
            handler->SendSysMessage(i->c_str());
    }

    if (!messages.empty())
        return true;

    if (isRA)
        handler->SendSysMessage("usage: help/list/reload/more.. or add/init/remove/more.. PLAYERNAME");

    return true;
}

void RandomPlayerbotMgr::HandleCommand(uint32 type, const std::string& text, Player& fromPlayer, std::string channelName, Team team, uint32 lang, const std::string& to)
{
    ForEachPlayerbot([&](Player* bot)
    {
        if (type == CHAT_MSG_WHISPER && !to.empty() && bot->GetName() != to)
            return;

        if (type == CHAT_MSG_SAY)
        {
            if (bot->GetMapId() != fromPlayer.GetMapId() || sServerFacade.GetDistance2d(bot, &fromPlayer) > 25)
            {
                return;
            }
        }

        if (type == CHAT_MSG_YELL)
        {
            if (bot->GetMapId() != fromPlayer.GetMapId() || sServerFacade.GetDistance2d(bot, &fromPlayer) > 300)
            {
                return;
            }
        }

        if (type == CHAT_MSG_PARTY || type == CHAT_MSG_RAID)
        {
            if (!fromPlayer.IsInGroup(bot, true))
            {
                return;
            }
        }

        if (team != TEAM_BOTH_ALLOWED && bot->GetTeam() != team)
        {
            return;
        }

        if (type == CHAT_MSG_GUILD && bot->GetGuildId() != fromPlayer.GetGuildId())
        {
            return;
        }

        if (!channelName.empty())
        {
            if (ChannelMgr* cMgr = channelMgr(bot->GetTeam()))
            {
                Channel* chn = cMgr->GetChannel(channelName, bot);
                if (!chn)
                {
                    return;
                }
            }
        }

        GetBotAI(bot)->HandleCommand(type, text, fromPlayer, lang);
    });
}

void RandomPlayerbotMgr::OnPlayerLogout(Player* player)
{
    bool hadPlayerBot = GetPlayerBot(player->GetGUIDLow());

    DisablePlayerBot(player->GetGUIDLow());

    if (!hadPlayerBot && GetBotAI(player) && GetBotAI(player)->IsRealPlayer() && player->GetGroup() && sPlayerbotAIConfig.IsFreeAltBot(player))
        player->GetSession()->SetOffline(); //Prevent groupkick

    ForEachPlayerbot([&](Player* bot) {
        PlayerbotAI* ai = GetBotAI(bot);
        if (player == ai->GetMaster())
        {
            ai->SetMaster(NULL);
            if (!bot->InBattleGround())
            {
                ai->ResetStrategies();
            }
        }
    });

    players.erase(player->GetGUIDLow());
}

void RandomPlayerbotMgr::OnBotLoginInternal(Player * const bot)
{
    // A GUID can log out and back in while an old plan waits in the queue.
    // Never apply work from the previous Player lifetime to its replacement.
    if (pendingTeleportGuids.erase(bot->GetGUIDLow()))
        for (auto& plan : teleportPlans)
            if (plan.guid == bot->GetGUIDLow()) plan.guid = 0;
    sLog.outDetail("%u/%d Bot %s logged in", GetPlayerbotsAmount(), sRandomPlayerbotMgr.GetMaxAllowedBotCount(), bot->GetName());
	//if (loginProgressBar && playerBots.size() < sRandomPlayerbotMgr.GetMaxAllowedBotCount()) { loginProgressBar->step(); }
	//if (loginProgressBar && playerBots.size() >= sRandomPlayerbotMgr.GetMaxAllowedBotCount() - 1) {
    //if (loginProgressBar && playerBots.size() + 1 >= sRandomPlayerbotMgr.GetMaxAllowedBotCount()) {
	//	sLog.outString("All bots logged in");
    //    delete loginProgressBar;
	//}
}

void RandomPlayerbotMgr::OnPlayerLogin(Player* player)
{
    if (!sPlayerbotAIConfig.enabled)
        return;

    ForEachPlayerbot([&](Player* bot)
    {
        if (player == bot)
            return;

        Group* group = bot->GetGroup();
        if (!group)
            return;

        for (GroupReference *gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* member = gref->getSource();
            PlayerbotAI* ai = GetBotAI(bot);
            if (member == player && (!ai->GetMaster() || GetBotAI(ai->GetMaster())))
            {
                if (!bot->InBattleGround())
                {
                    ai->SetMaster(player);
                    ai->ResetStrategies();
                    if (!ai->IsLlmChatCapable())
                        ai->TellPlayer(ai->GetMaster(), BOT_TEXT("hello"));
                }
                break;
            }
        }
    });

    if (IsFreeBot(player))
    {
        uint32 guid = player->GetGUIDLow();
        if (!sPlayerbotAIConfig.IsFreeAltBot(player))
           SetEventValue(guid, "login", 0, 0);
    }
    else
    {
        players[player->GetGUIDLow()] = player;
        sLog.outDebug("Including non-random bot player %s into random bot update", player->GetName());
    }
}

void RandomPlayerbotMgr::OnPlayerLoginError(uint32 bot)
{
    SetEventValue(bot, "add", 0, 0);
    SetEventValue(bot, "login", 0, 0);
    currentBots.remove(bot);
}

Player* RandomPlayerbotMgr::GetRandomPlayer()
{
    if (players.empty())
        return NULL;

    uint32 index = urand(0, players.size() - 1);
    return players[index];
}

Player* RandomPlayerbotMgr::GetPlayer(uint32 playerGuid)
{
    PlayerBotMap::const_iterator it = players.find(playerGuid);
    return (it == players.end()) ? nullptr : it->second ? it->second : nullptr;
}

void RandomPlayerbotMgr::PrintStats(uint32 requesterGuid)
{
    Player* requester = GetPlayer(requesterGuid);
    std::stringstream ss; ss << GetPlayerbotsAmount() << " Random Bots online";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    std::map<uint32, int> alliance, horde;
    for (uint32 i = 0; i < 10; ++i)
    {
        alliance[i] = 0;
        horde[i] = 0;
    }

    std::map<uint8, int> perRace, perClass;
    for (uint8 race = RACE_HUMAN; race < MAX_RACES; ++race)
    {
        perRace[race] = 0;
    }
    for (uint8 cls = CLASS_WARRIOR; cls < MAX_CLASSES; ++cls)
    {
        perClass[cls] = 0;
    }

    uint32 dps = 0, heal = 0, tank = 0, active = 0, update = 0, randomize = 0, teleport = 0, changeStrategy = 0, dead = 0, combat = 0, revive = 0, taxi = 0, moving = 0, mounted = 0, afk = 0;
    int stateCount[(uint8)TravelState::MAX_TRAVEL_STATE + 1] = { 0 };
    std::vector<std::pair<Quest const*, int32>> questCount;

    ForEachPlayerbot([this, &dps, &heal, &tank, &active, &update, &randomize, &teleport, &changeStrategy, &dead, &combat, &revive, &taxi, &moving, &mounted, &afk, &alliance, &horde, &perRace, &perClass, &stateCount, &questCount](Player* bot)
    {
        if (IsAlliance(bot->getRace()))
            alliance[bot->GetLevel() / 10]++;
        else
            horde[bot->GetLevel() / 10]++;

        perRace[bot->getRace()]++;
        perClass[bot->getClass()]++;

        if (GetBotAI(bot)->AllowActivity())
            active++;

        if (GetBotAI(bot)->GetAiObjectContext()->GetValue<bool>("random bot update")->Get())
            update++;

        uint32 botId = bot->GetGUIDLow();
        if (!GetEventValue(botId, "randomize"))
            randomize++;

        if (!GetEventValue(botId, "teleport"))
            teleport++;

        if (!GetEventValue(botId, "change_strategy"))
            changeStrategy++;

        if (bot->IsTaxiFlying())
            taxi++;

        if (bot->IsMoving() && !bot->IsTaxiFlying() && !bot->IsFlying())
            moving++;

        if (bot->IsMounted() && !bot->IsTaxiFlying())
            mounted++;

        if (bot->IsInCombat())
            combat++;

        if (bot->isAFK())
            afk++;

        if (sServerFacade.UnitIsDead(bot))
        {
            dead++;
            //if (!GetEventValue(botId, "dead"))
            //    revive++;
        }

        int spec = AiFactory::GetPlayerSpecTab(bot);
        switch (bot->getClass())
        {
        case CLASS_DRUID:
            if (spec == 2)
                heal++;
            else
                dps++;
            break;
        case CLASS_PALADIN:
            if (spec == 1)
                tank++;
            else if (spec == 0)
                heal++;
            else
                dps++;
            break;
        case CLASS_PRIEST:
            if (spec != 2)
                heal++;
            else
                dps++;
            break;
        case CLASS_SHAMAN:
            if (spec == 2)
                heal++;
            else
                dps++;
            break;
        case CLASS_WARRIOR:
            if (spec == 2)
                tank++;
            else
                dps++;
            break;
#ifdef MANGOSBOT_TWO
        case CLASS_DEATH_KNIGHT:
            if (spec == 0)
                tank++;
            else
                dps++;
            break;
#endif
        default:
            dps++;
            break;
        }

        TravelTarget* target = GetBotAI(bot)->GetAiObjectContext()->GetValue<TravelTarget*>("travel target")->Get();
        if (target)
        {
            TravelState state = target->GetTravelState();
            stateCount[(uint8)state]++;            
        }
    });

    ss.str(""); ss << "Bots level:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

	uint32 maxLevel = sWorld.getConfig(CONFIG_UINT32_MAX_PLAYER_LEVEL);
	for (uint32 i = 0; i < 10; ++i)
    {
        if (!alliance[i] && !horde[i])
            continue;

        uint32 from = i*10;
        uint32 to = std::min(from + 9, maxLevel);
        if (!from) from = 1;

        ss.str(""); ss << "    " << from << ".." << to << ": " << alliance[i] << " alliance, " << horde[i] << " horde";
        sLog.outString("%s", ss.str().c_str());
        if (requester) { requester->SendMessageToPlayer(ss.str()); }
    }

    ss.str(""); ss << "Bots race:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    for (uint8 race = RACE_HUMAN; race < MAX_RACES; ++race)
    {
        if (perRace[race])
        {
            ss.str(""); ss << "    " << ChatHelper::formatRace(race) << ": " << perRace[race];
            sLog.outString("%s", ss.str().c_str());
            if (requester) { requester->SendMessageToPlayer(ss.str()); }
        }
    }

    ss.str(""); ss << "Bots class:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    for (uint8 cls = CLASS_WARRIOR; cls < MAX_CLASSES; ++cls)
    {
        if (perClass[cls])
        {
            ss.str(""); ss << "    " << ChatHelper::formatClass(cls) << ": " << perClass[cls];
            sLog.outString("%s", ss.str().c_str());
            if (requester) { requester->SendMessageToPlayer(ss.str()); }
        }
    }

    ss.str(""); ss << "Bots role:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    tank: " << tank << ", heal: " << heal << ", dps: " << dps;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "Bots status:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Active: " << active;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Moving: " << moving;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    //sLog.outString("Bots to:");
    //sLog.outString("    update: %d", update);
    //sLog.outString("    randomize: %d", randomize);
    //sLog.outString("    teleport: %d", teleport);
    //sLog.outString("    change_strategy: %d", changeStrategy);
    //sLog.outString("    revive: %d", revive);

    ss.str(""); ss << "    On taxi: " << taxi;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    On mount: " << mounted;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    In combat: " << combat;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Dead: " << dead;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    AFK: " << afk;
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "Bots questing:";
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Picking quests: " << stateCount[(uint8)TravelState::TRAVEL_STATE_TRAVEL_PICK_UP_QUEST] + stateCount[(uint8)TravelState::TRAVEL_STATE_WORK_PICK_UP_QUEST];
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Doing quests: " << stateCount[(uint8)TravelState::TRAVEL_STATE_TRAVEL_DO_QUEST] + stateCount[(uint8)TravelState::TRAVEL_STATE_WORK_DO_QUEST];
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Completing quests: " << stateCount[(uint8)TravelState::TRAVEL_STATE_TRAVEL_HAND_IN_QUEST] + stateCount[(uint8)TravelState::TRAVEL_STATE_WORK_HAND_IN_QUEST];
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }

    ss.str(""); ss << "    Idling: " << stateCount[(uint8)TravelState::TRAVEL_STATE_IDLE];
    sLog.outString("%s", ss.str().c_str());
    if (requester) { requester->SendMessageToPlayer(ss.str()); }
}

double RandomPlayerbotMgr::GetBuyMultiplier(Player* bot)
{
    uint32 id = bot->GetGUIDLow();
    uint32 value = GetEventValue(id, "buymultiplier");
    if (!value)
    {
        value = urand(50, 120);
        uint32 validIn = urand(sPlayerbotAIConfig.minRandomBotsPriceChangeInterval, sPlayerbotAIConfig.maxRandomBotsPriceChangeInterval);
        SetEventValue(id, "buymultiplier", value, validIn);
    }

    return (double)value / 100.0;
}

double RandomPlayerbotMgr::GetSellMultiplier(Player* bot)
{
    uint32 id = bot->GetGUIDLow();
    uint32 value = GetEventValue(id, "sellmultiplier");
    if (!value)
    {
        value = urand(80, 250);
        uint32 validIn = urand(sPlayerbotAIConfig.minRandomBotsPriceChangeInterval, sPlayerbotAIConfig.maxRandomBotsPriceChangeInterval);
        SetEventValue(id, "sellmultiplier", value, validIn);
    }

    return (double)value / 100.0;
}

void RandomPlayerbotMgr::AddTradeDiscount(Player* bot, Player* master, int32 value)
{
    if (!master) return;
    uint32 discount = GetTradeDiscount(bot, master);
    int32 result = (int32)discount + value;
    discount = (result < 0 ? 0 : result);

    SetTradeDiscount(bot, master, discount);
}

void RandomPlayerbotMgr::SetTradeDiscount(Player* bot, Player* master, uint32 value)
{
    if (!master) return;
    uint32 botId =  bot->GetGUIDLow();
    uint32 masterId =  master->GetGUIDLow();
    std::ostringstream name; name << "trade_discount_" << masterId;
    SetEventValue(botId, name.str(), value, sPlayerbotAIConfig.maxRandomBotInWorldTime);
}

uint32 RandomPlayerbotMgr::GetTradeDiscount(Player* bot, Player* master)
{
    if (!master) return 0;
    uint32 botId =  bot->GetGUIDLow();
    uint32 masterId = master->GetGUIDLow();
    std::ostringstream name; name << "trade_discount_" << masterId;
    return GetEventValue(botId, name.str());
}

std::string RandomPlayerbotMgr::HandleRemoteCommand(std::string request)
{
    std::string::iterator pos = find(request.begin(), request.end(), ',');
    if (pos == request.end())
    {
        std::ostringstream out; out << "invalid request: " << request;
        return out.str();
    }

    std::string command = std::string(request.begin(), pos);
    uint32 guid = std::atoi(std::string(pos + 1, request.end()).c_str());
    Player* bot = GetPlayerBot(guid);
    if (!bot)
        return "invalid guid";

    PlayerbotAI *ai = GetBotAI(bot);
    if (!ai)
        return "invalid guid";

    return ai->HandleRemoteCommand(command);
}

void RandomPlayerbotMgr::ChangeStrategy(Player* player)
{
    DetailedWork::Scope strategyWork(DetailedWork::BotStrategy, player->GetGUIDLow());
    uint32 bot = player->GetGUIDLow();

    if (urand(0, 100) > 100 * sPlayerbotAIConfig.randomBotRpgChance) // select grind / pvp
    {
        sLog.outDetail("Bot #%d %s:%d <%s>: sent to grind spot", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
        // teleport in different places only if players are online
        RandomTeleportForLevel(player, players.size(), "change_strategy_grind");
        ScheduleTeleport(bot);
    }
    else
    {
        sLog.outDetail("Bot #%d %s:%d <%s>: sent to inn", bot, player->GetTeam() == ALLIANCE ? "A" : "H", player->GetLevel(), player->GetName());
        RandomTeleportForRpg(player, players.size(), "change_strategy_rpg");
        ScheduleTeleport(bot);
    }
}

void RandomPlayerbotMgr::RandomTeleportForRpg(Player* bot, bool activeOnly, char const* reason)
{
    // Same invariant as the other random relocation paths:
    // a dead bot belongs to the dead-state AI.
    if (!bot || sServerFacade.UnitIsDead(bot))
        return;

    uint32 race = bot->getRace();
    uint32 level = bot->GetLevel();

    // Some races (e.g. custom playable races) have no dedicated ai_playerbot_rpg_races
    // rows, or their low-level rows reference creature templates that were never
    // actually placed anywhere - leaving rpgLocsCacheLevel[race][level] empty and the
    // bot permanently stuck with no RPG/hearth destination. Fall back to the
    // race-neutral RPG cache, then to the general grind-spot cache, rather than failing.
    std::vector<WorldLocation>* locs = &rpgLocsCacheLevel[race][level];
    if (locs->empty())
        locs = &rpgLocsCacheLevel[0][level];
    if (locs->empty())
        locs = &locsPerLevelCache[level];

    sLog.outDetail("Random teleporting bot %s for RPG (%zu locations available)", bot->GetName(), locs->size());
    RandomTeleport(bot, *locs, true, activeOnly, reason);
    Refresh(bot);

    //Travel cooldown for 10 minutes.
    if (GetBotAI(bot))
    {
        AiObjectContext* context = GetBotAI(bot)->GetAiObjectContext();
        TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");

        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "random_bot_mgr", "teleport_cooldown"); // TRAVEL_STEP_DIAG_20261015
        sTravelMgr.SetNullTravelTarget(travelTarget);
        travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
        travelTarget->SetExpireIn(10 * MINUTE * IN_MILLISECONDS);
    }
}

void RandomPlayerbotMgr::Remove(Player* bot)
{
    SC_LOG("RandomPlayerbotMgr::Remove entry bot=%s",
           bot ? bot->GetName() : "(null)");
    uint32 owner = bot->GetGUIDLow();
    SC_LOG("RandomPlayerbotMgr::Remove guid=%u — deleting random_bots row", owner);
    {
        std::lock_guard<std::mutex> guard(eventCacheMutex);
        CharacterDatabase.PExecute("DELETE FROM ai_playerbot_random_bots WHERE owner = 0 AND bot = '%d'", owner);
        eventCache[owner].clear();
        loadedEventBots.insert(owner); // do not reload rows while the async DELETE is pending
    }
    SC_LOG("RandomPlayerbotMgr::Remove guid=%u — calling LogoutPlayerBot", owner);

    LogoutPlayerBot(owner);
    SC_LOG("RandomPlayerbotMgr::Remove guid=%u — DONE", owner);
}

const CreatureDataPair* RandomPlayerbotMgr::GetCreatureDataByEntry(uint32 entry)
{
    if (entry != 0 && sObjectMgr.GetCreatureTemplate(entry))
    {
        FindCreatureData worker(entry, NULL);
        sObjectMgr.DoCreatureData(worker);
        CreatureDataPair const* dataPair = worker.GetResult();
        return dataPair;
    }
    return NULL;
}

uint32 RandomPlayerbotMgr::GetCreatureGuidByEntry(uint32 entry)
{
    uint32 guid = 0;

    CreatureDataPair const* dataPair = sRandomPlayerbotMgr.GetCreatureDataByEntry(entry);
    guid = dataPair->first;

    return guid;
}

uint32 RandomPlayerbotMgr::GetBattleMasterEntry(Player* bot, BattleGroundTypeId bgTypeId, bool fake)
{
    Team team = bot->GetTeam();
    uint32 entry = 0;
    std::vector<uint32> Bms;

    for (auto i = begin(BattleMastersCache[team][bgTypeId]); i != end(BattleMastersCache[team][bgTypeId]); ++i)
    {
        Bms.insert(Bms.end(), *i);
    }

    for (auto i = begin(BattleMastersCache[TEAM_BOTH_ALLOWED][bgTypeId]); i != end(BattleMastersCache[TEAM_BOTH_ALLOWED][bgTypeId]); ++i)
    {
        Bms.insert(Bms.end(), *i);
    }

    if (Bms.empty())
        return entry;

    float dist1 = FLT_MAX;

    for (auto i = begin(Bms); i != end(Bms); ++i)
    {
        CreatureDataPair const* dataPair = sRandomPlayerbotMgr.GetCreatureDataByEntry(*i);
        if (!dataPair)
            continue;

        CreatureData const* data = &dataPair->second;

        Unit* Bm = sMapMgr.FindMap((uint32)data->position.mapid)->GetUnit(ObjectGuid(HIGHGUID_UNIT, *i, dataPair->first));
        if (!Bm)
            continue;

        if (bot->GetMapId() != Bm->GetMapId())
            continue;

        // return first available guid on map if queue from anywhere
        if (fake)
        {
            entry = *i;
            break;
        }

        AreaTableEntry const* area = GetAreaEntryByAreaID(sServerFacade.GetAreaId(Bm));
        if (!area)
            continue;

        if (area->team == 4 && bot->GetTeam() == ALLIANCE)
            continue;
        if (area->team == 2 && bot->GetTeam() == HORDE)
            continue;

        if (Bm->GetDeathState() == DEAD)
            continue;

        float dist2 = sServerFacade.GetDistance2d(bot, data->position.coord_x, data->position.coord_y);
        if (dist2 < dist1)
        {
            dist1 = dist2;
            entry = *i;
        }
    }

    return entry;
}

void RandomPlayerbotMgr::Hotfix(Player* bot, uint32 version)
{
    PlayerbotFactory factory(bot, bot->GetLevel());
    uint32 exp = bot->GetUInt32Value(PLAYER_XP);
    uint32 level = bot->GetLevel();
    uint32 id = bot->GetGUIDLow();

    for (int fix = version; fix <= MANGOSBOT_VERSION; fix++)
    {
        int count = 0;
        switch (fix)
        {
            case 1: // Apply class quests to previously made random bots

                if (level < 10)
                {
                    break;
                }

                for (std::list<uint32>::iterator i = factory.classQuestIds.begin(); i != factory.classQuestIds.end(); ++i)
                {
                    uint32 questId = *i;
                    Quest const *quest = sObjectMgr.GetQuestTemplate(questId);

                    if (!bot->SatisfyQuestClass(quest, false) ||
                        quest->GetMinLevel() > bot->GetLevel() ||
                        !bot->SatisfyQuestRace(quest, false) || bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE)
                        continue;

                    bot->SetQuestStatus(questId, QUEST_STATUS_COMPLETE);
                    bot->RewardQuest(quest, 0, bot, false);
                    bot->SetLevel(level);
                    bot->SetUInt32Value(PLAYER_XP, exp);
                    sLog.outDetail("Bot %d rewarded quest %d",
                        bot->GetGUIDLow(), questId);
                    count++;
                }

                if (count > 0)
                {
                    sLog.outDetail("Bot %d hotfix (Class Quests), %d quests rewarded",
                        bot->GetGUIDLow(), count);
                    count = 0;
                }
                break;
            case 2: // Init Riding skill fix

                if (level < 20)
                {
                    break;
                }
                factory.InitSkills();
                sLog.outDetail("Bot %d hotfix (Riding Skill) applied",
                    bot->GetGUIDLow());
                break;

            default:
                break;
        }
    }
    SetValue(bot, "version", MANGOSBOT_VERSION);
    sLog.outDetail("Bot %d hotfix v%d applied",
        bot->GetGUIDLow(), MANGOSBOT_VERSION);
}

void RandomPlayerbotMgr::MirrorAh()
{
    std::unique_lock<std::mutex> mirrorGuard(sRandomPlayerbotMgr.m_ahActionMutex);

    ahMirror.clear();

    // Iterate all DBC auction house entries, deduplicating by object pointer
    // (cross-faction mode collapses all entries to one object).
    std::vector<AuctionHouseObject*> visited;
    for (uint32 i = 0; i < sAuctionHouseStore.GetNumRows(); ++i)
    {
        AuctionHouseEntry const* houseEntry = sAuctionHouseStore.LookupEntry(i);
        if (!houseEntry)
            continue;

        AuctionHouseObject* auctionHouse = sAuctionMgr.GetAuctionsMap(houseEntry);
        if (!auctionHouse)
            continue;
        if (std::find(visited.begin(), visited.end(), auctionHouse) != visited.end())
            continue;
        visited.push_back(auctionHouse);

        // Pure copy loop, no DB and no mail, so simply hold the auction lock
        // across it rather than snapshotting - otherwise the ahbot thread can
        // delete entries while we are copying them.
        AuctionHouseObject::Guard ahGuard(auctionHouse->GetLock());
        AuctionHouseObject::AuctionEntryMapBounds bounds = auctionHouse->GetAuctionsBounds_locked();

        for (auto itr = bounds.first; itr != bounds.second; ++itr)
        {
            if (!itr->second)
                continue;

            AuctionEntry auctionEntry = *itr->second;

            if (!auctionEntry.buyout)
                continue;

            if (!auctionEntry.itemCount)
                continue;

            ahMirror[auctionEntry.itemTemplate].push_back(auctionEntry);
        }
    }
}

typedef std::unordered_map <uint32, std::list<float>> botPerformanceMetric;
std::unordered_map<std::string, botPerformanceMetric> botPerformanceMetrics;

void RandomPlayerbotMgr::PushMetric(botPerformanceMetric& metric, const uint32 bot, const float value, uint32 maxNum) const
{
    metric[bot].push_back(value);

    if (metric[bot].size() > maxNum)
        metric[bot].pop_front();
}

float RandomPlayerbotMgr::GetMetricDelta(botPerformanceMetric& metric) const
{
    float deltaMetric = 0;
    for (auto& botMetric : metric)
    {
        std::list<float> values = botMetric.second;
        if (values.size() > 1)
            deltaMetric += (values.back() - values.front()) / values.size();
    }

    if (metric.empty())
        return 0;

    return deltaMetric / metric.size();
}

std::string RandomPlayerbotMgr::GetCommandTexts(const std::string& command)
{
    auto texts = GetCommandTexts();
    auto it = texts.find(command);
    if (it != texts.end())
        return it->second;
    return "";
}

std::unordered_map<std::string, std::string> RandomPlayerbotMgr::GetCommandTexts()
{
    return std::unordered_map<std::string, std::string>
    {
        {"init", "Randomize the first available bot.\nUsage: init"},
        {"upgrade", "Update gear and spells for all random bots.\nUsage: upgrade"},
        {"refresh", "Log out and log in all random bots to refresh their status.\nUsage: refresh"},
        {"teleport", "Teleport all random bots to a location suitable for their level.\nUsage: teleport"},
        {"rpg", "Teleport all random bots to a location for RPG activities.\nUsage: rpg"},
        {"revive", "Revive all dead random bots.\nUsage: revive"},
        {"grind", "Teleport all random bots to a grinding location.\nUsage: grind"},
        {"change_strategy", "Change the AI strategy for random bots.\nUsage: change_strategy <botname> <strategy>"},
        {"remove", "Remove a random bot from the server.\nUsage: remove <botname>"},
        {"reset", "Reset all random bots and clear event cache.\nUsage: reset"},
        {"diff", "Show server performance metrics.\nUsage: diff [player_diff] [empty_diff]"},
        {"stats", "Print bot statistics.\nUsage: stats"},
        {"update", "Trigger immediate bot AI update.\nUsage: update"},
        {"pid", "Adjust PID controller values.\nUsage: pid p i d"},
        {"clean map", "Unload and reload map files.\nUsage: clean map"},
        {"login debug", "Toggle login debug mode.\nUsage: login debug"},
        {"cmd", "Send command to a bot.\nUsage: cmd <botname> <command>"},
        {"help", "Show help for commands.\nUsage: help [command]"},
        {"purge-testbots", "Delete characters on accounts named TESTBOT plus digits. Dry-run unless confirm is given.\nUsage: purge-testbots [dry-run|confirm]\nKeeps those accounts and ai_playerbot_testbot_names. Does not touch RNDBOT, player characters, Ravanne or Malurith."}
    };
}

std::list<std::string> RandomPlayerbotMgr::HandleHelp(std::string param)
{
    std::list<std::string> messages;
        
    if (param.empty())
    {
        messages.push_back("Type 'help commands for all available commands.");
        messages.push_back("Type 'help <command>' for more information on a specific command.");
        return messages;
    }

    if (param == "commands")
    {
        std::string commands = "Commands: ";
        for (auto& [command, help] : GetCommandTexts())
        {
            commands += command + ", ";
        }

        commands = commands.substr(0, commands.size() - 2);
        messages.push_back(commands);
        return messages;
    }
    
    
    std::string helpText = GetCommandTexts(param);
    if (!helpText.empty())
    {
        messages.push_back(helpText);
    }  
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRandomizeFirst(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    RandomizeFirst(bot);
    messages.push_back("init applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleUpdateGearSpells(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    if (bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
    {
        messages.push_back(std::string(bot->GetName()) + " is an organic bot; upgrade not applied");
        return messages;
    }
    UpdateGearSpells(bot);
    messages.push_back("upgrade applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRefresh(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    Refresh(bot);
    messages.push_back("refresh applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRandomTeleportForLevel(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    RandomTeleportForLevel(bot);
    messages.push_back("teleport applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRandomTeleportForRpg(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    RandomTeleportForRpg(bot);
    messages.push_back("rpg applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRevive(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    Revive(bot);
    messages.push_back("revive applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRandomTeleport(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    RandomTeleport(bot);
    messages.push_back("grind applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleChangeStrategy(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    ChangeStrategy(bot);
    messages.push_back("change_strategy applied to " + std::string(bot->GetName()));
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleRemove(Player* bot)
{
    std::list<std::string> messages;
    if (!bot)
    {
        messages.push_back("Bot not found");
        return messages;
    }
    std::string const name = bot->GetName();
    // ProtectedBotGuids: not removed from the random bot pool by maintenance.
    if (sPlayerbotAIConfig.IsProtectedBot(bot->GetGUIDLow()))
    {
        messages.push_back(name + " is in ProtectedBotGuids, not removed");
        return messages;
    }
    Remove(bot);
    messages.push_back("remove applied to " + name);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleReset(std::string param)
{
    std::list<std::string> messages;
    {
        std::lock_guard<std::mutex> guard(sRandomPlayerbotMgr.eventCacheMutex);

        // ProtectedBotGuids keep their scheduler rows and cached events.
        std::string keep;
        for (uint32 guid : sPlayerbotAIConfig.protectedBotGuids)
            keep += (keep.empty() ? "" : ",") + std::to_string(guid);

        if (keep.empty())
            CharacterDatabase.PExecute("delete from ai_playerbot_random_bots where event not in ('temporary')");
        else
            CharacterDatabase.PExecute("delete from ai_playerbot_random_bots where event not in ('temporary') and bot not in (%s)", keep.c_str());

        for (auto it = sRandomPlayerbotMgr.eventCache.begin(); it != sRandomPlayerbotMgr.eventCache.end();)
        {
            if (sPlayerbotAIConfig.IsProtectedBot(it->first))
                ++it;
            else
                it = sRandomPlayerbotMgr.eventCache.erase(it);
        }
        for (auto it = sRandomPlayerbotMgr.loadedEventBots.begin(); it != sRandomPlayerbotMgr.loadedEventBots.end();)
        {
            if (sPlayerbotAIConfig.IsProtectedBot(*it))
                ++it;
            else
                it = sRandomPlayerbotMgr.loadedEventBots.erase(it);
        }
        ++sRandomPlayerbotMgr.eventCacheGeneration;
    }
    std::string msg = "Random bots were reset for all players. Please restart the Server.";
    messages.push_back(msg);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleStats(std::string param)
{
    if (!Qualified::isValidNumberString(param))
    {
        return {"Stats: Error parsing " + param};
    }

    std::list<std::string> messages;
    std::string msg = "Stats requested.";
    messages.push_back(msg);

    ObjectGuid guid = ObjectGuid(uint64(std::stoull(param)));
    activatePrintStatsThread(guid);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleReload(std::string param)
{
    std::list<std::string> messages;
    sPlayerbotAIConfig.Initialize();
    std::string msg = "Playerbot config reloaded.";
    messages.push_back(msg);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleUpdate(std::string param)
{
    std::list<std::string> messages;
    sRandomPlayerbotMgr.UpdateAIInternal(0);
    std::string msg = "Playerbot update triggered.";
    messages.push_back(msg);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsolePid(std::string param)
{
    std::list<std::string> messages;
    std::string pids = param.substr(4);
    std::vector<std::string> pid = Qualified::getMultiQualifiers(pids, " ");

    if (pid.size() == 0)
        pid.push_back("0");
    if (pid.size() == 1)
        pid.push_back("0");
    if (pid.size() == 2)
        pid.push_back("0");
    sRandomPlayerbotMgr.pid.adjust(stof(pid[0]), stof(pid[1]), stof(pid[2]));

    std::string msg = "Pid set to p:" + std::to_string(stof(pid[0])) + " i:" + std::to_string(stof(pid[1])) + " d:" + std::to_string(stof(pid[2]));
    messages.push_back(msg);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleDiff(std::string param)
{
    std::list<std::string> messages;
    if (param.empty())
    {
        std::stringstream ss;
        ss << "Avg diff: " << sWorld.GetAverageDiff() << "\n";
        ss << "Max diff: " << sWorld.GetMaxDiff() << "\n";
        ss << "char db ping: " << sRandomPlayerbotMgr.GetDatabaseDelay("CharacterDatabase") << "\n";
        ss << "Sessions online: " << sWorld.GetActiveSessionCount() << "\n";
        ss << "Bots online: " << sRandomPlayerbotMgr.botCount << " (active: " << sRandomPlayerbotMgr.activeBots << ")";

        messages.push_back(ss.str());
        return messages;
    }
    else if (param.find(" ") != std::string::npos)
    {
        std::vector<std::string> diff = Qualified::getMultiQualifiers(param, " ");
        if (diff.size() == 0)
            diff.push_back("100");
        if (diff.size() == 1)
            diff.push_back(diff[0]);
        sPlayerbotAIConfig.diffWithPlayer = stoi(diff[0]);
        sPlayerbotAIConfig.diffEmpty = stoi(diff[1]);

        std::string msg = "Diff set to " + std::to_string(stoi(diff[0])) + " (player), " + std::to_string(stoi(diff[1])) + " (empty)";
        messages.push_back(msg);
        return messages;
    }
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleCleanMap(std::string param)
{
    std::list<std::string> messages;
    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;
        boost::thread t([mapId]() {WorldPosition::unloadMapAndVMaps(mapId); });
        t.detach();
    }

    std::string msg = "Map cleaning initiated.";
    messages.push_back(msg);
    return messages;
}

std::list<std::string> RandomPlayerbotMgr::HandleConsoleLoginDebug(std::string param)
{
    std::list<std::string> messages;
    sPlayerBotLoginMgr.ToggleDebug();
    std::string msg = "Login debug toggled.";
    messages.push_back(msg);
    return messages;
}

uint32 RandomPlayerbotMgr::GetOrCreateAccount(Player* master, std::string& error)
{
    uint32 maxCharsPerAccount = 9;
#ifdef MANGOSBOT_TWO
    maxCharsPerAccount = 10;
#endif

    const std::string accountPrefix = sPlayerbotAIConfig.BotCreateAccountPrefix();
    if (sPlayerbotAIConfig.population.IsPreservedPrefix(accountPrefix))
    {
        error = "Refusing to create or reuse preserved bot accounts (" + accountPrefix + ").";
        return 0;
    }
    // PopulationMode: TESTBOT accounts hold only factory characters (level 1,
    // reserved names, capped at TestbotCharacterCount). A manual bot would
    // bypass all three, and RNDBOT is never a create target.
    if (sPlayerbotAIConfig.population.ModeConfigured())
    {
        error = "Manual random-bot creation is disabled while AiPlayerbot.PopulationMode is set.";
        return 0;
    }

    auto accountNrQr = LoginDatabase.PQuery("SELECT max(replace(lower(username), lower('%s'), '') + 1 - 1) maxAccountNr FROM account WHERE replace(lower(username), lower('%s'), '') != 0", accountPrefix.c_str(), accountPrefix.c_str());

    if (!accountNrQr)
    {
        error = "Failed to find last " + accountPrefix + " account nr.";
        return 0;
    }

    Field* fields = accountNrQr->Fetch();
    // Solo-project fix: start at 0 (not randomBotAccountCount) so the lazy
    // creator reuses the same RNDBOT0..N pool that the startup loader
    // populates into randomBotAccounts. Upstream cmangos starts at
    // randomBotAccountCount, which puts manually-created bots at 200+
    // (outside the trusted-account list) and breaks `.rndbot add` for
    // non-admin users. The loop already skips occupied account numbers
    // (via `accountNumber++` at the bottom on full accounts), so starting
    // at 0 just walks forward to the first slot with room.
    uint32 accountNumber = 0;
    uint32 maxAccountNum = fields[0].GetUInt32();

    for (uint32 i = 0; i < 10000; i++)
    {
        std::ostringstream accountNameStr;
        accountNameStr << accountPrefix << accountNumber;
        std::string accountName = accountNameStr.str();

        uint32 accountId = sAccountMgr.GetId(accountName);

        if (!accountId)
        {
            std::string password;
            if (sPlayerbotAIConfig.randomBotRandomPassword)
            {
                for (int i = 0; i < 10; i++)
                    password += (char)urand('!', 'z');
            }
            else
                password = accountName;

            LoginDatabase.BeginTransaction();
#ifndef MANGOSBOT_ZERO
            uint8 max_expansion = MAX_EXPANSION;
            AccountOpResult result = sAccountMgr.CreateAccount(accountName, password, max_expansion);
#else
            AccountOpResult result = sAccountMgr.CreateAccount(accountName, password);
#endif
            LoginDatabase.CommitTransactionDirect();

            if (result == AOR_OK)
            {
                uint32 accountId = sAccountMgr.GetId(accountName);
                if (accountId)
                {
                    sPlayerbotAIConfig.AddRandomBotAccount(accountId);
                    sPlayerbotAIConfig.NoteBotAccount(accountId, accountName);
                    return accountId;
                }
            }

            error = "Failed to create account";
            return 0;        
        }

        uint32 charCount = sAccountMgr.GetCharactersCount(accountId);

        if (charCount < maxCharsPerAccount)
        {
            if (!sPlayerbotAIConfig.IsInRandomAccountList(accountId))
            {
                sPlayerbotAIConfig.AddRandomBotAccount(accountId);
                sPlayerbotAIConfig.NoteBotAccount(accountId, accountName);
            }
            return accountId;
        }

        accountNumber++;
    }

    error = "Failed to find a suitable account.";
    return 0;
}

void RandomPlayerbotMgr::OnBotDeleted(uint32 botGuid, uint32 accountId)
{
    if (m_retainAccountsOnCharacterDelete)
        return;

    if (accountId > 0 && sPlayerbotAIConfig.IsInRandomAccountList(accountId))
    {
        uint32 maxCharsPerAccount = 9;
    #ifdef MANGOSBOT_TWO
        maxCharsPerAccount = 10;
    #endif
    
        if (sAccountMgr.GetCharactersCount(accountId) == 0)
        {
            std::ostringstream prefix;
            prefix << sPlayerbotAIConfig.BotCreateAccountPrefix();
            size_t prefixLen = prefix.str().length();
            
            auto result = LoginDatabase.PQuery("SELECT username FROM account WHERE id = '%u'", accountId);
            if (result)
            {
                std::string username = result->Fetch()[0].GetString();
                if (username.substr(0, prefixLen) == prefix.str())
                {
                    uint32 accountNum = std::stoul(username.substr(prefixLen));
                    // PopulationMode sizes randomBotAccountCount to the
                    // current character limit; the configured TESTBOT range
                    // is the one that must stay.
                    uint32 const keepBelow = sPlayerbotAIConfig.population.ModeConfigured() ?
                        std::max(sPlayerbotAIConfig.randomBotAccountCount, sPlayerbotAIConfig.population.testbotAccountCount) :
                        sPlayerbotAIConfig.randomBotAccountCount;
                    if (accountNum >= keepBelow)
                    {
                        if (sPlayerbotAIConfig.population.IsPreservedAccount(username) ||
                            sPlayerbotAIConfig.population.IsPreservedPrefix(prefix.str()))
                            return;
                        sAccountMgr.DeleteAccount(accountId);
                        sLog.outString("Deleted empty random bot account: %s (id: %u)", username.c_str(), accountId);
                    }
                }
            }
        }
    }
}

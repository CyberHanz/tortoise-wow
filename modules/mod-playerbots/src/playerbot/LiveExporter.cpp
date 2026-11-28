#include "playerbot/playerbot.h"
#include "playerbot/LiveExporter.h"
#include "playerbot/PlayerbotAI.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/BotSlots.h"
#include "playerbot/strategy/AiObjectContext.h"
#include "playerbot/strategy/Engine.h"
#include "Objects/Player.h"
#include "Maps/Map.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "World.h"
#include "Log.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifndef _WIN32
#include <unistd.h>
#endif

using namespace ai;

namespace
{
    // Longest last_action / destination text kept per bot. Keeps the copy cost
    // in the world thread and the JSON size bounded (7,000 bots).
    constexpr std::size_t kMaxTextLength = 160;

    char const* TravelStatusName(std::uint8_t status)
    {
        switch (status)
        {
            case 0: return "none";
            case 1: return "prepare";
            case 2: return "ready";
            case 3: return "travel";
            case 4: return "work";
            case 5: return "cooldown";
            case 6: return "expired";
            default: return "unknown";
        }
    }

    // Engine::LogAction (Engine.cpp) keeps a '|'-separated rolling buffer of
    // at most ~512 characters. Engine::DoNextAction writes "A:<name> - OK"
    // only after the action's Execute() returned true; "- PREREQ", "- USELESS",
    // "- IMPOSSIBLE", "- UNKNOWN" and "- FAILED" entries are actions that were
    // evaluated but not successfully executed. So the most recent "- OK" entry
    // is the last successfully executed action still in the buffer. Returns an
    // empty string when none is left in the buffer. The buffer has no
    // timestamps: this is "last action", never "current action".
    std::string ExtractLastAction(std::string const& buffer)
    {
        static char const kSuffix[] = " - OK";
        std::size_t const suffixLen = sizeof(kSuffix) - 1;
        std::size_t end = buffer.size();
        while (end > 0)
        {
            std::size_t const sep = buffer.rfind('|', end - 1);
            std::size_t const begin = sep == std::string::npos ? 0 : sep + 1;
            std::size_t const len = end - begin;
            if (len > 2 + suffixLen && buffer.compare(begin, 2, "A:") == 0 &&
                buffer.compare(end - suffixLen, suffixLen, kSuffix) == 0)
            {
                std::string out = buffer.substr(begin + 2, len - 2 - suffixLen);
                if (out.size() > kMaxTextLength)
                    out.resize(kMaxTextLength);
                return out;
            }
            if (sep == std::string::npos)
                break;
            end = sep;
        }
        return std::string();
    }

    // TravelTarget statuses whose destination is the bot's present goal.
    // NONE/PREPARE/EXPIRED have no live goal (TravelTarget::IsActive() also
    // treats them as inactive); COOLDOWN keeps the previous, finished
    // destination. READY/TRAVEL/WORK are the only statuses exported as active.
    bool IsLiveTravelStatus(std::uint8_t status)
    {
        return status == std::uint8_t(TravelStatus::TRAVEL_STATUS_READY) ||
               status == std::uint8_t(TravelStatus::TRAVEL_STATUS_TRAVEL) ||
               status == std::uint8_t(TravelStatus::TRAVEL_STATUS_WORK);
    }

    // Player::GetMapSchedClass() values (Map::RefreshRealPlayerActivity).
    char const* SchedClassName(std::uint8_t schedClass)
    {
        switch (schedClass)
        {
            case 1: return "responsive";
            case 2: return "autonomous_active";
            case 3: return "active_bg";
            case 4: return "hibernated";
            default: return "unknown";
        }
    }

    void Truncate(std::string& text)
    {
        if (text.size() > kMaxTextLength)
            text.resize(kMaxTextLength);
    }

    // Appends `text` as a JSON string literal. Escapes quote, backslash and all
    // control characters; replaces invalid UTF-8 sequences with '?', so the
    // output always decodes with PHP json_decode.
    void AppendJsonString(std::string& out, std::string const& text)
    {
        out.push_back('"');
        std::size_t const n = text.size();
        std::size_t i = 0;
        while (i < n)
        {
            unsigned char const c = static_cast<unsigned char>(text[i]);
            if (c < 0x80)
            {
                switch (c)
                {
                    case '"':  out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\b': out += "\\b"; break;
                    case '\f': out += "\\f"; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    default:
                        if (c < 0x20 || c == 0x7F)
                        {
                            char buf[8];
                            std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                            out += buf;
                        }
                        else
                            out.push_back(char(c));
                        break;
                }
                ++i;
                continue;
            }

            // Multi-byte UTF-8: validate lead byte, length and continuation bytes.
            std::size_t len = 0;
            std::uint32_t cp = 0;
            if (c >= 0xC2 && c <= 0xDF) { len = 2; cp = c & 0x1F; }
            else if (c >= 0xE0 && c <= 0xEF) { len = 3; cp = c & 0x0F; }
            else if (c >= 0xF0 && c <= 0xF4) { len = 4; cp = c & 0x07; }

            bool valid = len != 0 && i + len <= n;
            for (std::size_t k = 1; valid && k < len; ++k)
            {
                unsigned char const cc = static_cast<unsigned char>(text[i + k]);
                if ((cc & 0xC0) != 0x80)
                    valid = false;
                else
                    cp = (cp << 6) | (cc & 0x3F);
            }
            if (valid)
            {
                // Reject overlong 3/4-byte forms, surrogates and > U+10FFFF.
                if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                    (cp >= 0xD800 && cp <= 0xDFFF))
                    valid = false;
            }
            if (valid)
            {
                out.append(text, i, len);
                i += len;
            }
            else
            {
                out.push_back('?');
                ++i;
            }
        }
        out.push_back('"');
    }

    void AppendFloat(std::string& out, float value)
    {
        if (!std::isfinite(value))
            value = 0.0f;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", double(value));
        out += buf;
    }

    void AppendUInt(std::string& out, unsigned long long value)
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%llu", value);
        out += buf;
    }

    void AppendInt(std::string& out, long long value)
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%lld", value);
        out += buf;
    }

    void AppendBool(std::string& out, bool value)
    {
        out += value ? "true" : "false";
    }

    void Serialize(LiveExporter::Snapshot const& s, std::string& out)
    {
        out.clear();
        out.reserve(512 + s.bots.size() * 420);
        out += "{\"format\":1,\"generated_at\":"; AppendInt(out, (long long)s.generatedAt);
        out += ",\"seq\":"; AppendUInt(out, s.seq);
        out += ",\"server_start\":"; AppendInt(out, (long long)s.serverStart);
        out += ",\"interval_ms\":"; AppendUInt(out, s.intervalMs);
        out += ",\"collect_started_at\":"; AppendInt(out, (long long)s.collectStartedAt);
        out += ",\"slices\":"; AppendUInt(out, LiveExporter::kSlices);
        out += ",\"collect_us_total\":"; AppendUInt(out, s.collectUsTotal);
        out += ",\"collect_us_max_slice\":"; AppendUInt(out, s.collectUsMaxSlice);
        out += ",\"previous_write_us\":"; AppendUInt(out, s.previousWriteUs);
        out += ",\"dropped_snapshots\":"; AppendUInt(out, s.droppedSnapshots);
        out += ",\"write_failures\":"; AppendUInt(out, s.writeFailures);
        if (s.schedulerInfo)
        {
            out += ",\"scheduler_info\":1,\"world_ms_start\":"; AppendUInt(out, s.worldMsStart);
            out += ",\"world_ms_end\":"; AppendUInt(out, s.worldMsEnd);
        }
        out += ",\"bot_count\":"; AppendUInt(out, s.bots.size());
        out += ",\"bots\":[";
        bool first = true;
        for (LiveExporter::BotRow const& r : s.bots)
        {
            if (!first)
                out.push_back(',');
            first = false;
            out += "\n{\"guid\":"; AppendUInt(out, r.guid);
            out += ",\"name\":"; AppendJsonString(out, r.name);
            out += ",\"race\":"; AppendUInt(out, r.race);
            out += ",\"class\":"; AppendUInt(out, r.cls);
            out += ",\"level\":"; AppendUInt(out, r.level);
            out += ",\"xp\":"; AppendUInt(out, r.xp);
            out += ",\"map\":"; AppendUInt(out, r.map);
            out += ",\"zone\":"; AppendUInt(out, r.zone);
            out += ",\"x\":"; AppendFloat(out, r.x);
            out += ",\"y\":"; AppendFloat(out, r.y);
            out += ",\"z\":"; AppendFloat(out, r.z);
            out += ",\"in_world\":"; AppendBool(out, r.inWorld);
            out += ",\"alive\":"; AppendBool(out, r.alive);
            out += ",\"dead\":"; AppendBool(out, r.dead);
            out += ",\"death_state\":"; AppendUInt(out, r.deathState);
            out += ",\"combat\":"; AppendBool(out, r.combat);
            out += ",\"taxi\":"; AppendBool(out, r.taxi);
            out += ",\"pinned\":"; AppendBool(out, r.pinned);
            out += ",\"has_ai\":"; AppendBool(out, r.hasAi);
            out += ",\"travel_status\":";
            if (r.hasTravel) AppendJsonString(out, TravelStatusName(r.travelStatus)); else out += "null";
            out += ",\"travel_status_id\":";
            if (r.hasTravel) AppendUInt(out, r.travelStatus); else out += "null";
            // Destination, entry, target position and quest are only filled
            // when travel_active is true (READY/TRAVEL/WORK with a real
            // destination); otherwise they are null, never stale data.
            out += ",\"travel_active\":"; AppendBool(out, r.travelActive);
            out += ",\"travel_destination\":";
            if (r.hasDestination) AppendJsonString(out, r.travelDestination); else out += "null";
            out += ",\"travel_entry\":";
            if (r.hasDestination) AppendInt(out, r.travelEntry); else out += "null";
            out += ",\"travel_target\":";
            if (r.hasTravelPos)
            {
                out += "{\"map\":"; AppendUInt(out, r.travelMap);
                out += ",\"x\":"; AppendFloat(out, r.travelX);
                out += ",\"y\":"; AppendFloat(out, r.travelY);
                out += ",\"z\":"; AppendFloat(out, r.travelZ);
                out += "}";
            }
            else
                out += "null";
            out += ",\"quest_id\":";
            if (r.questId) AppendUInt(out, r.questId); else out += "null";
            out += ",\"last_action\":";
            if (!r.lastAction.empty()) AppendJsonString(out, r.lastAction); else out += "null";
            if (s.schedulerInfo)
            {
                out += ",\"ai_exec_count\":"; AppendUInt(out, r.aiExecCount);
                out += ",\"last_ai_exec_ms\":";
                if (r.aiExecCount) AppendUInt(out, r.lastAiExecMs); else out += "null";
                out += ",\"ai_exec_age_ms\":";
                if (r.aiExecCount) AppendUInt(out, r.aiExecAgeMs); else out += "null";
                out += ",\"sched_class\":"; AppendJsonString(out, SchedClassName(r.schedClass));
                out += ",\"allow_activity\":";
                if (r.hasAllowActivity) AppendBool(out, r.allowActivity); else out += "null";
                out += ",\"allow_activity_age_s\":";
                if (r.hasAllowActivity) AppendUInt(out, r.allowActivityAgeS); else out += "null";
                out += ",\"moving\":"; AppendBool(out, r.moving);
                out += ",\"grid_loaded\":";
                if (r.hasGrid) AppendBool(out, r.gridLoaded); else out += "null";
            }
            out += "}";
        }
        out += "\n]}\n";
    }
}

LiveExporter& LiveExporter::Instance()
{
    // Deliberately leaked: never destroyed, so a joinable std::thread is never
    // destroyed during static destruction (same reasoning as the leaked probe
    // map in QuestLevelingDiag.cpp). Shutdown() joins the thread explicitly.
    static LiveExporter* instance = new LiveExporter();
    return *instance;
}

bool LiveExporter::BeginTick(std::uint32_t nowMs, std::uint32_t intervalMs, std::string const& path, std::uint32_t& slice)
{
    if (m_shutdown.load(std::memory_order_acquire) || !intervalMs || path.empty())
    {
        // Disabled or shutting down: abandon a half-built snapshot.
        m_collecting = false;
        m_building.reset();
        return false;
    }

    if (!m_collecting)
    {
        if (m_everStarted && WorldTimer::getMSTimeDiff(m_lastStartMs, nowMs) < intervalMs)
            return false;

        m_everStarted = true;
        m_lastStartMs = nowMs;
        m_collecting = true;
        m_slice = 0;
        m_building.reset(new Snapshot());
        m_building->collectStartedAt = std::time(nullptr);
        m_building->intervalMs = intervalMs;
        m_building->path = path;
        m_building->schedulerInfo = sPlayerbotAIConfig.liveExportSchedulerActive;
        m_building->worldMsStart = nowMs;
        // Capacity of the previous population; avoids repeated reallocation.
        m_building->bots.reserve(m_lastBotCount + 64);
    }

    slice = m_slice;
    m_sliceStart = std::chrono::steady_clock::now();
    m_sliceNowMs = nowMs;
    m_sliceNowTime = std::time(nullptr);
    return true;
}

void LiveExporter::Capture(Player* bot, bool pinned)
{
    if (!bot || !m_collecting || !m_building)
        return;

    BotRow row;
    row.guid = bot->GetGUIDLow();
    if (char const* name = bot->GetName())
        row.name = name;
    row.race = bot->GetRace();
    row.cls = bot->GetClass();
    row.level = bot->GetLevel();
    row.xp = bot->GetUInt32Value(PLAYER_XP);
    row.map = bot->GetMapId();
    // Cached value maintained by the core; no terrain/grid lookup here.
    row.zone = bot->GetCachedZoneId();
    row.x = bot->GetPositionX();
    row.y = bot->GetPositionY();
    row.z = bot->GetPositionZ();
    row.inWorld = bot->IsInWorld();
    row.alive = bot->IsAlive();
    row.dead = bot->IsDead();
    row.deathState = std::uint8_t(bot->GetDeathState());
    row.combat = bot->IsInCombat();
    row.taxi = bot->IsTaxiFlying();
    row.pinned = pinned;

    if (m_building->schedulerInfo)
    {
        row.schedClass = bot->GetMapSchedClass();
        row.moving = !bot->IsStopped();
        // Map::IsLoaded only reads the grid table (never loads); a valid position
        // keeps the grid index inside Map's bounds asserts.
        if (Map const* map = bot->FindMap())
            if (bot->IsInWorld() && bot->IsPositionValid())
            {
                row.hasGrid = true;
                row.gridLoaded = map->IsLoaded(bot->GetPositionX(), bot->GetPositionY());
            }
    }

    if (PlayerbotAI* botAi = GetBotAI(bot))
    {
        row.hasAi = true;
        if (AiObjectContext* context = botAi->GetAiObjectContext())
        {
            // AiObjectContext::GetValue -> NamedObjectContext::GetObject CREATES
            // the value when it does not exist yet. HasValue() (IsCreated) only
            // looks it up, so the exporter never creates AI state: a bot whose
            // "travel target" value was never created simply has no travel data.
            Value<TravelTarget*>* value = context->HasValue("travel target")
                ? context->GetValue<TravelTarget*>("travel target") : nullptr;
            if (TravelTarget* target = value ? value->Get() : nullptr)
            {
                row.hasTravel = true;
                row.travelStatus = std::uint8_t(target->GetStatus());
                TravelDestination* destination = target->GetDestination();
                if (destination && dynamic_cast<NullTravelDestination*>(destination))
                    destination = nullptr;
                if (destination && IsLiveTravelStatus(row.travelStatus))
                {
                    row.travelActive = true;
                    row.hasDestination = true;
                    row.travelDestination = destination->GetTitle();
                    Truncate(row.travelDestination);
                    row.travelEntry = destination->GetEntry();
                    if (QuestTravelDestination* questDestination = dynamic_cast<QuestTravelDestination*>(destination))
                        row.questId = questDestination->GetQuestId();
                    if (WorldPosition* position = target->GetPosition())
                    {
                        row.hasTravelPos = true;
                        row.travelMap = position->getMapId();
                        row.travelX = position->getX();
                        row.travelY = position->getY();
                        row.travelZ = position->getZ();
                    }
                }
            }
        }

        if (Engine* engine = botAi->GetCurrentEngine())
            row.lastAction = ExtractLastAction(engine->GetLastAction());

        if (m_building->schedulerInfo)
        {
            row.aiExecCount = botAi->GetAIExecCount();
            row.lastAiExecMs = botAi->GetLastAIExecMs();
            if (row.aiExecCount)
                row.aiExecAgeMs = WorldTimer::getMSTimeDiff(row.lastAiExecMs, m_sliceNowMs);
            std::time_t checkedAt = 0;
            row.allowActivity = botAi->GetCachedAllowActivity(ALL_ACTIVITY, checkedAt);
            if (checkedAt)
            {
                row.hasAllowActivity = true;
                row.allowActivityAgeS = m_sliceNowTime > checkedAt ? std::uint32_t(m_sliceNowTime - checkedAt) : 0;
            }
        }
    }

    m_building->bots.push_back(std::move(row));
}

void LiveExporter::EndTick()
{
    if (!m_collecting || !m_building)
        return;

    std::uint64_t const sliceUs = std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - m_sliceStart).count());
    m_building->collectUsTotal += sliceUs;
    if (sliceUs > m_building->collectUsMaxSlice)
        m_building->collectUsMaxSlice = sliceUs;

    if (++m_slice < kSlices)
        return;

    // Snapshot complete.
    m_collecting = false;
    std::unique_ptr<Snapshot> snapshot = std::move(m_building);
    snapshot->seq = ++m_seq;
    m_lastBotCount = snapshot->bots.size();
    snapshot->generatedAt = std::time(nullptr);
    snapshot->serverStart = sWorld.GetStartTime();
    snapshot->worldMsEnd = WorldTimer::getMSTime();
    snapshot->previousWriteUs = m_lastWriteUs.load(std::memory_order_relaxed);
    snapshot->droppedSnapshots = m_dropped.load(std::memory_order_relaxed);
    std::uint64_t const failures = m_writeFailures.load(std::memory_order_relaxed);
    snapshot->writeFailures = failures;

    // Light timing diagnostics, from the world thread only (sLog is not
    // called from the writer thread). First snapshot, every 10th, any slow
    // slice (>= 20 ms) and any new write failure.
    if (snapshot->seq == 1 || snapshot->seq % 10 == 0 || snapshot->collectUsMaxSlice >= 20000 ||
        failures != m_lastReportedFailures)
    {
        sLog.outString("PLAYERBOT_LIVE_EXPORT seq=%llu bots=%u collect_us_total=%llu collect_us_max_slice=%llu last_write_us=%llu last_bytes=%llu dropped=%llu write_failures=%llu last_errno=%d",
            (unsigned long long)snapshot->seq, (unsigned)snapshot->bots.size(),
            (unsigned long long)snapshot->collectUsTotal, (unsigned long long)snapshot->collectUsMaxSlice,
            (unsigned long long)snapshot->previousWriteUs, (unsigned long long)m_lastBytes.load(std::memory_order_relaxed),
            (unsigned long long)snapshot->droppedSnapshots, (unsigned long long)failures,
            m_lastErrno.load(std::memory_order_relaxed));
        m_lastReportedFailures = failures;
    }

    Submit(std::move(snapshot));
}

void LiveExporter::Submit(std::unique_ptr<Snapshot> snapshot)
{
    std::unique_ptr<Snapshot> replaced;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop)
            return;
        if (!m_threadStarted)
        {
            // std::thread's constructor throws std::system_error when no thread
            // can be created. Never let that escape into the world update:
            // disable the exporter instead.
            try
            {
                m_thread = std::thread(&LiveExporter::WriterLoop, this);
            }
            catch (...)
            {
                m_stop = true;
                m_shutdown.store(true, std::memory_order_release);
                m_writeFailures.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            m_threadStarted = true;
        }
        if (m_pending)
            m_dropped.fetch_add(1, std::memory_order_relaxed);
        replaced = std::move(m_pending);
        m_pending = std::move(snapshot);
    }
    m_cv.notify_one();
    // `replaced` (an unwritten older snapshot) is freed here, outside the lock.
}

void LiveExporter::Shutdown()
{
    m_shutdown.store(true, std::memory_order_release);
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
        if (m_threadStarted && m_thread.joinable())
            worker = std::move(m_thread);
    }
    m_cv.notify_all();
    if (worker.joinable())
        worker.join();
}

void LiveExporter::WriterLoop()
{
    std::string json;
    for (;;)
    {
        std::unique_ptr<Snapshot> snapshot;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stop || m_pending != nullptr; });
            // On stop, a still-pending snapshot is written once more so the
            // last state is published; then the loop exits.
            snapshot = std::move(m_pending);
            if (!snapshot && m_stop)
                return;
        }

        auto const start = std::chrono::steady_clock::now();
        // An exception escaping a std::thread function calls std::terminate.
        // Serialize() can throw std::bad_alloc; count it as a failed write
        // and keep the thread alive for the next snapshot.
        bool written = false;
        try
        {
            Serialize(*snapshot, json);
            written = WriteSnapshot(snapshot->path, json);
        }
        catch (...)
        {
            written = false;
            std::string().swap(json);
        }
        if (written)
            m_lastBytes.store(json.size(), std::memory_order_relaxed);
        else
            m_writeFailures.fetch_add(1, std::memory_order_relaxed);
        m_lastWriteUs.store(std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
        snapshot.reset();

        // Keep memory bounded: release a very large buffer between snapshots.
        if (json.capacity() > (8u << 20))
            std::string().swap(json);

        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop && !m_pending)
            return;
    }
}

bool LiveExporter::WriteSnapshot(std::string const& path, std::string const& json)
{
    if (path.empty())
        return false;

    // Write to a temporary file in the same directory, flush it to disk, then
    // rename() over the final name. rename() within one filesystem is atomic on
    // POSIX: a reader sees either the previous complete file or the new one.
    std::string const tmp = path + ".tmp";
    std::FILE* file = std::fopen(tmp.c_str(), "wb");
    if (!file)
    {
        m_lastErrno.store(errno, std::memory_order_relaxed);
        return false;
    }

    bool ok = std::fwrite(json.data(), 1, json.size(), file) == json.size();
    ok = (std::fflush(file) == 0) && ok;
#ifndef _WIN32
    ok = (::fsync(::fileno(file)) == 0) && ok;
#endif
    if (!ok)
        m_lastErrno.store(errno, std::memory_order_relaxed);
    if (std::fclose(file) != 0 && ok)
    {
        m_lastErrno.store(errno, std::memory_order_relaxed);
        ok = false;
    }
    if (!ok)
    {
        std::remove(tmp.c_str());
        return false;
    }

#ifdef _WIN32
    // Not atomic on Windows; the exporter targets the Linux server.
    std::remove(path.c_str());
#endif
    if (std::rename(tmp.c_str(), path.c_str()) != 0)
    {
        m_lastErrno.store(errno, std::memory_order_relaxed);
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

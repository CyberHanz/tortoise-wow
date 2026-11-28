#pragma once

// Live TESTBOT snapshot exporter.
//
// Purpose: give an external monitor (PHP) a fresh per-bot view of the online
// TESTBOT population without depending on the character database, so that
// PlayerSave.Interval can be raised without making the monitor stale.
//
// Threading contract:
// - BeginTick / Capture / EndTick are called ONLY from
//   RandomPlayerbotMgr::UpdateAIInternal, i.e. from the World::Update thread via
//   the WORLDHOOK_ON_UPDATE WorldScript hook. That hook runs after
//   MapManager::Update has joined all map workers, so Player and PlayerbotAI
//   state is not being mutated concurrently while it is read.
// - Capture() only reads and copies plain values into a BotRow. No pointer to a
//   Player, PlayerbotAI, TravelTarget or TravelDestination is retained.
// - Capture() never creates AI state: "travel target" is read only when the
//   value already exists (AiObjectContext::HasValue).
// - Scheduler info (AiPlayerbot.LiveExportSchedulerInfo) is copied the same way:
//   the AI execution counter/time are relaxed atomics written by the bot's AI
//   owner thread; the map join orders them before this read. Only cached
//   values are read (no AllowActivity() call, no grid load).
// - Login/logout during a snapshot: slices are taken over ~kSlices AI manager
//   calls. A bot is captured at most once (its guid maps to exactly one slice);
//   a bot that logs in after its slice was taken is absent until the next
//   snapshot, and a bot that logs out after its slice was taken still appears
//   in this snapshot. bot_count is the number of rows, not an exact online count.
// - All JSON serialisation and file I/O happens on a dedicated writer thread.
//   The hand-off queue holds at most one snapshot: a newer snapshot replaces an
//   unwritten older one (counted as dropped).
// - Shutdown() is called from PlayerbotWorldScript::OnShutdown and joins the
//   writer thread. The singleton is deliberately leaked so no std::thread is
//   destroyed during static destruction.
//
// Disabled by default: AiPlayerbot.LiveExportInterval = 0 or an empty
// AiPlayerbot.LiveExportPath turns the whole feature off.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Player;

namespace ai
{
    class LiveExporter
    {
    public:
        // Number of consecutive UpdateAIInternal calls one snapshot is spread
        // over. Each call captures only bots with guid % kSlices == slice.
        static constexpr std::uint32_t kSlices = 8;

        struct BotRow
        {
            std::uint32_t guid = 0;
            std::string name;
            std::uint8_t race = 0;
            std::uint8_t cls = 0;
            std::uint32_t level = 0;
            std::uint32_t xp = 0;
            std::uint32_t map = 0;
            std::uint32_t zone = 0;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            bool inWorld = false;
            bool alive = false;
            bool dead = false;
            std::uint8_t deathState = 0;
            bool combat = false;
            bool taxi = false;
            bool pinned = false;
            bool hasAi = false;
            bool hasTravel = false;
            std::uint8_t travelStatus = 0;
            bool travelActive = false;
            bool hasDestination = false;
            std::string travelDestination;
            std::int32_t travelEntry = 0;
            bool hasTravelPos = false;
            std::uint32_t travelMap = 0;
            float travelX = 0.0f, travelY = 0.0f, travelZ = 0.0f;
            std::uint32_t questId = 0;
            std::string lastAction;
            // Scheduler / AI execution info (Snapshot::schedulerInfo only).
            std::uint64_t aiExecCount = 0;
            std::uint32_t lastAiExecMs = 0;
            std::uint32_t aiExecAgeMs = 0;
            std::uint8_t schedClass = 0;
            bool hasAllowActivity = false;
            bool allowActivity = false;
            std::uint32_t allowActivityAgeS = 0;
            bool moving = false;
            bool hasGrid = false;
            bool gridLoaded = false;
        };

        struct Snapshot
        {
            std::uint64_t seq = 0;
            std::time_t generatedAt = 0;
            std::time_t collectStartedAt = 0;
            std::time_t serverStart = 0;
            std::uint32_t intervalMs = 0;
            std::uint64_t collectUsTotal = 0;
            std::uint64_t collectUsMaxSlice = 0;
            std::uint64_t previousWriteUs = 0;
            std::uint64_t droppedSnapshots = 0;
            std::uint64_t writeFailures = 0;
            // AiPlayerbot.LiveExportSchedulerInfo, fixed for the whole snapshot.
            // World ms = WorldTimer::getMSTime(): ms since mangosd start, wraps
            // after ~49.7 days; same clock as last_ai_exec_ms.
            bool schedulerInfo = false;
            std::uint32_t worldMsStart = 0;
            std::uint32_t worldMsEnd = 0;
            std::string path;
            std::vector<BotRow> bots;
        };

        static LiveExporter& Instance();

        // World thread. Returns true when this call must capture a slice;
        // `slice` is then the guid residue to capture (guid % kSlices).
        bool BeginTick(std::uint32_t nowMs, std::uint32_t intervalMs, std::string const& path, std::uint32_t& slice);
        // World thread, between BeginTick (returned true) and EndTick.
        void Capture(Player* bot, bool pinned);
        // World thread. Closes the slice; submits the snapshot after the last slice.
        void EndTick();

        // Any thread (called from WorldScript::OnShutdown). Idempotent.
        void Shutdown();

    private:
        LiveExporter() = default;
        LiveExporter(LiveExporter const&) = delete;
        LiveExporter& operator=(LiveExporter const&) = delete;

        void Submit(std::unique_ptr<Snapshot> snapshot);
        void WriterLoop();
        bool WriteSnapshot(std::string const& path, std::string const& json);

        // ---- world thread only ----
        bool m_collecting = false;
        bool m_everStarted = false;
        std::uint32_t m_slice = 0;
        std::uint32_t m_lastStartMs = 0;
        std::uint64_t m_seq = 0;
        std::uint64_t m_lastReportedFailures = 0;
        std::size_t m_lastBotCount = 0;
        std::unique_ptr<Snapshot> m_building;
        std::chrono::steady_clock::time_point m_sliceStart;
        std::uint32_t m_sliceNowMs = 0;      // WorldTimer ms of this slice (after the map join)
        std::time_t m_sliceNowTime = 0;

        // ---- shared with the writer thread ----
        std::mutex m_mutex;
        std::condition_variable m_cv;
        std::unique_ptr<Snapshot> m_pending; // bounded queue: at most one
        bool m_stop = false;
        bool m_threadStarted = false;
        std::thread m_thread;

        std::atomic<bool> m_shutdown{ false };
        std::atomic<std::uint64_t> m_lastWriteUs{ 0 };
        std::atomic<std::uint64_t> m_lastBytes{ 0 };
        std::atomic<std::uint64_t> m_writeFailures{ 0 };
        std::atomic<std::uint64_t> m_dropped{ 0 };
        std::atomic<int> m_lastErrno{ 0 };
    };
}

#pragma once

// Opt-in observability for the playerbots subsystem.
//
//   SC_LOG(fmt, ...)         -> sLog.outDetail("[BOT] ..."). Grep "\[BOT\]"
//                               in info.log to see all bot debug output.
//   SC_PHASE(tag, botName)   -> stamps a TLS marker that mangosd's unhandled-
//                               exception filter reads to identify which
//                               subsystem the crashing thread was in.
//
// Both gated at runtime on AiPlayerbot.EnableActionLog (default off). When
// off, each call is one branch on a global bool and the compiler typically
// folds it away.
//
// The SC_ prefix is a holdover from the project's internal name for the bot
// diagnostic harness ("SoloCommander"); kept as-is to avoid a churn rename
// across ~80 call sites. Read SC_ as "bot diag".

#include "Log.h"
class PlayerbotAI;
namespace ai { class Action; }

namespace ai { namespace botdiag {
    bool IsActionLogEnabled();
    void TraceBehavior(PlayerbotAI* ai, const char* reason, const char* detail, uint32 taxiPath = 0);
    extern thread_local const char* gLastPhaseTag;
    extern thread_local const char* gLastPhaseBotName;

    // Opt-in party-stall trace. Cross-thread readers only consume the atomic
    // snapshot; they never keep a PlayerbotAI, Action, or Reaction pointer.
    enum class PartyStallGate : uint8
    {
        None = 0,
        NoUpdate,
        Lock,
        Transition,
        Reaction,
        Delay,
        Cast,
        Internal
    };

    struct PartyStallView
    {
        uint8 state = 0;
        uint32 delayMs = 0;
        uint8 waiting = 0;
        uint8 allowCached = 0;
        uint8 foregroundLikely = 0;
        uint8 realMaster = 0;
        uint8 unitCombat = 0;
        uint8 casting = 0;
        uint8 waitForAttack = 0;
        uint8 engaging = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        uint32 attackTimer = 0;
        uint32 masterLow = 0;
        uint32 leaderLow = 0;
        uint32 motion = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 reactLeftMs = 0;
        char react[48] = {};
    };

    void PartyStallPublish(PlayerbotAI* ai, PartyStallGate gate);
    void PartyStallNoteAction(PlayerbotAI* ai, Action* action, bool executed);
    void PartyStallNoteTick(PlayerbotAI* ai, bool ran);
    void PartyStallNoteLock(uint32 guidLow);
    void PartyStallRelease(uint32 guidLow);

    // Construct only after updateExecutionMutex is held. The destructor then
    // runs before that lock is released. Both sides are no-ops while the flag is off.
    struct PartyStallFrame
    {
        explicit PartyStallFrame(PlayerbotAI* ai);
        ~PartyStallFrame();
        PartyStallFrame(PartyStallFrame const&) = delete;
        PartyStallFrame& operator=(PartyStallFrame const&) = delete;
    private:
        PlayerbotAI* ai = nullptr;
        bool armed = false;
    };
}}

#define SC_LOG(fmt, ...) do { \
    if (ai::botdiag::IsActionLogEnabled()) \
        sLog.outDetail("[BOT] " fmt, ##__VA_ARGS__); \
} while (0)

#define SC_PHASE(tag, botName) do { \
    if (ai::botdiag::IsActionLogEnabled()) { \
        ai::botdiag::gLastPhaseTag     = (tag); \
        ai::botdiag::gLastPhaseBotName = (botName); \
    } \
} while (0)

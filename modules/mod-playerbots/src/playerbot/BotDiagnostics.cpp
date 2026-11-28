#include "BotDiagnostics.h"
#include "PlayerbotAIConfig.h"
#include "playerbot.h"
#include "PlayerbotAI.h"
#include "TravelMgr.h"
#include "strategy/values/LastMovementValue.h"
#include "BoundedBotTrace.h"
#include "MoveSpline.h"
#include "Group.h"
#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"
#include "Maps/Map.h"
#include "Movement/MotionMaster.h"
#include "strategy/actions/AttackAction.h"
#include "strategy/actions/FollowActions.h"
#include "strategy/actions/GenericSpellActions.h"
#include "strategy/actions/ReachTargetActions.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>

namespace ai { namespace botdiag {
    thread_local const char* gLastPhaseTag     = nullptr;
    thread_local const char* gLastPhaseBotName = nullptr;

    bool IsActionLogEnabled()
    {
        return sPlayerbotAIConfig.enableActionLog;
    }

    // Diagnostic discovery deliberately includes unavailable/dead NPCs. The
    // native predicate below supplies the rejection reason; this search must
    // never supply a replacement NPC to gameplay or relax its eligibility.
    class DiagnosticFlightMasterCheck
    {
    public:
        explicit DiagnosticFlightMasterCheck(Player const* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(Creature const* candidate)
        {
            if (!candidate->HasFlag(UNIT_NPC_FLAGS, UNIT_NPC_FLAG_FLIGHTMASTER) ||
                !bot->IsWithinDistInMap(candidate, range))
                return false;
            range = bot->GetDistance(candidate);
            return true;
        }
    private:
        Player const* bot;
        float range = 4 * INTERACTION_DISTANCE;
    };

    static std::string DescribeTaxiInteraction(Player* bot, uint32 path, bool probe)
    {
        std::ostringstream out;
        TaxiPathEntry const* route = sTaxiPathStore.LookupEntry(path);
        out << " taxi_path=" << path << " taxi_from=" << (route ? route->from : 0)
            << " taxi_to=" << (route ? route->to : 0) << " taxi_probe=" << probe;
        if (!probe || !route)
            return out.str();

        Creature* npc = nullptr;
        DiagnosticFlightMasterCheck check(bot);
        MaNGOS::CreatureLastSearcher<DiagnosticFlightMasterCheck> searcher(npc, check);
        Cell::VisitAllObjects(bot, searcher, 4 * INTERACTION_DISTANCE);
        char const* failure = nullptr;
        bool const interactable = bot->CanInteractWithNPC(npc, UNIT_NPC_FLAG_FLIGHTMASTER, &failure);
        uint32 const node = npc ? sObjectMgr.GetNearestTaxiNode(npc->GetPositionX(),
            npc->GetPositionY(), npc->GetPositionZ(), npc->GetMapId(), bot->GetTeam()) : 0;
        out << " npc_guid=" << (npc ? npc->GetGUIDLow() : 0)
            << " npc_entry=" << (npc ? npc->GetEntry() : 0)
            << " npc_node=" << node << " npc_source_match=" << (node == route->from)
            << " npc_distance=" << (npc ? bot->GetDistance(npc) : -1.0f)
            << " npc_alive=" << (npc && npc->IsAlive())
            << " npc_combat=" << (npc && npc->IsInCombat())
            << " npc_flags=" << (npc ? npc->GetUInt32Value(UNIT_NPC_FLAGS) : 0)
            << " npc_interactable=" << interactable
            << " npc_reject=" << (failure ? failure : "unspecified");
        return out.str();
    }

    void TraceBehavior(PlayerbotAI* ai, const char* reason, const char* detail, uint32 taxiPath)
    {
        // Never enable the global per-action/spell logging to collect this sample.
        static std::atomic<bool> finished{false};
        if (!sPlayerbotAIConfig.behaviorTrace || finished.load(std::memory_order_relaxed) || !ai)
            return;
        Player* bot = ai->GetBot();
        if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
            return;
        float dx = bot->GetPositionX() - sPlayerbotAIConfig.behaviorTraceX;
        float dy = bot->GetPositionY() - sPlayerbotAIConfig.behaviorTraceY;
        bool const inArea = bot->GetMapId() == sPlayerbotAIConfig.behaviorTraceMap &&
            bot->GetInstanceId() == 0 && dx * dx + dy * dy <=
            sPlayerbotAIConfig.behaviorTraceRadius * sPlayerbotAIConfig.behaviorTraceRadius;
        bool const periodic = std::strcmp(reason, "journey") == 0;

        static std::mutex mutex;
        static BoundedBotTrace sample;
        uint32 sequence; uint64 dropped;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!sample.Take(WorldTimer::getMSTime(), bot->GetGUIDLow(), inArea, periodic, std::strcmp(reason, "action") == 0))
            {
                if (sample.Finished() && !finished.exchange(true))
                    Log::Instance().out(LOG_PERFORMANCE, "TW_BOT_BEHAVIOR_END emitted=%u suppressed=%llu", sample.Emitted(), (unsigned long long)sample.Suppressed());
                return;
            }
            sequence = sample.Emitted(); dropped = sample.Suppressed();
        }
        // Read manual values on the existing AI owner only; never evaluate an
        // action, run a trigger, change its master, or retain object pointers.
        AiObjectContext* context = ai->GetAiObjectContext();
        GuidPosition rpg = context->GetValue<GuidPosition>("rpg target")->Get();
        TravelTarget* travel = context->GetValue<TravelTarget*>("travel target")->Get();
        LastMovement& movement = context->GetValue<LastMovement&>("last movement")->Get();
        WorldPosition destination = movement.lastMoveShort;
        WorldPosition next = destination;
        if (!movement.lastPath.empty())
        {
            destination = movement.lastPath.getBack();
            next = movement.lastPath.getPath().front().point;
        }
        std::string nextAction = context->GetValue<std::string>("next rpg action")->Get();
        WorldPosition goal;
        if (travel && travel->GetPosition()) goal = *travel->GetPosition();
        auto* spline = bot->movespline;
        // Unit allocates MoveSpline before the first movement. Duration()
        // indexes its timing array and requires Initialized(), even though
        // the MoveSpline pointer itself is already non-null. Diagnostics
        // must also tolerate an absent or cleared trajectory.
        if (spline && !spline->Initialized())
            spline = nullptr;
        G3D::Vector3 splineEnd = spline ? spline->FinalDestination() : G3D::Vector3();
        // Admission above bounds scans/formatting as well as emitted lines.
        // Successful activations have already entered taxi state: do not
        // mistake their post-activation state for a failed NPC interaction.
        std::string taxiDetail = taxiPath ? DescribeTaxiInteraction(bot, taxiPath,
            std::strcmp(reason, "taxi_reject") == 0) : std::string();
        Log::Instance().out(LOG_PERFORMANCE,
            "TW_BOT_BEHAVIOR seq=%u suppressed=%llu bot=%s guid=%u reason=%s detail=%.160s "
            "pos=%.2f,%.2f,%.2f map=%u motion=%u moving=%u taxi=%u combat=%u afk=%u master=%u "
            "rpg=%llu entry=%d rpgpos=%.2f,%.2f,%.2f next_rpg=%.80s travel_status=%d travel_entry=%d "
            "path_size=%zu next=%.2f,%.2f,%.2f dest_map=%u dest=%.2f,%.2f,%.2f "
            "tick=%u instance=%u in_area=%u level=%u leader=%u purpose=%u goal_map=%u goal=%.2f,%.2f,%.2f "
            "leg_type=%d leg_entry=%u spline=%u spline_ms=%d/%d spline_done=%u spline_end=%.2f,%.2f,%.2f spline_initialized=%u "
            "retry_move=%u retry_target=%u travel_left_ms=%d%s",
            sequence, (unsigned long long)dropped, bot->GetName(), bot->GetGUIDLow(), reason, detail,
            bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetMapId(),
            uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()), uint32(bot->IsMoving()),
            uint32(bot->IsTaxiFlying()), uint32(bot->IsInCombat()), uint32(bot->isAFK()),
            ai->GetMaster() ? ai->GetMaster()->GetGUIDLow() : 0,
            (unsigned long long)rpg.GetRawValue(), int32(rpg.GetEntry()), rpg.getX(), rpg.getY(), rpg.getZ(), nextAction.c_str(),
            travel ? int32(travel->GetStatus()) : -1, travel ? travel->GetEntry() : 0,
            movement.lastPath.getPath().size(), next.getX(), next.getY(), next.getZ(),
            destination.getMapId(), destination.getX(), destination.getY(), destination.getZ(),
            WorldTimer::getMSTime(), bot->GetInstanceId(), uint32(inArea), uint32(bot->GetLevel()),
            bot->GetGroup() ? bot->GetGroup()->GetLeaderGuid().GetCounter() : 0,
            travel && travel->GetDestination() ? uint32(travel->GetDestination()->GetPurpose()) : 0,
            goal.getMapId(), goal.getX(), goal.getY(), goal.getZ(),
            movement.lastPath.empty() ? -1 : int32(movement.lastPath.getPath().front().type),
            movement.lastPath.empty() ? 0 : movement.lastPath.getPath().front().entry,
            spline ? spline->GetId() : 0, spline ? spline->timePassed() : 0,
            spline ? spline->Duration() : 0, uint32(!spline || spline->Finalized()), splineEnd.x, splineEnd.y, splineEnd.z,
            uint32(spline != nullptr),
            travel ? travel->GetRetryCount(true) : 0, travel ? travel->GetRetryCount(false) : 0,
            travel ? travel->GetTimeLeft() : 0, taxiDetail.c_str());
    }
}}

namespace ai { namespace botdiag {
namespace {

// Fixed table. owner 0 is free, 0xFFFFFFFF is a tombstone (not a character
// guid). ownerEpoch increments on every claim and every release.
//
// Exclusive writer: CAS writer 0 -> guid, then re-check owner and epoch,
// and only then set snapSeq odd and store fields. A release fence keeps
// those field stores after the odd sequence. EndWrite (even snapSeq,
// release) runs only while that same owner and epoch are still in place;
// the writer id is cleared after that. A failed ownership check drops the
// writer id and leaves snapSeq odd, so the abandoned fields are never
// published. The next BeginWrite steps an odd sequence forward by two.
// Release turns owner into the tombstone and bumps the epoch. The same
// thread, if it still holds writer, does not wait: its DropWriter frees
// the tombstone. Another thread waits until writer is no longer this guid,
// then frees the tombstone. Claim reuses the slot only after owner is 0.
// It clears every field and finishes an even snapSeq while owner is still
// the tombstone and the writer lease is held, then release-stores the guid.
// A release that observes that claim bumps the epoch first, so the publish
// is dropped or rolled back before DropWriter frees the tombstone.
//
// Readers accept a copy only when guid, epoch and an even snapSeq match
// before and after the copy. lastEmitMs is a separate acq_rel CAS.

constexpr uint32 kTomb = 0xFFFFFFFFu;
constexpr int kSlots = 64;
constexpr int kWatch = 256;
constexpr int kQualify = 256;
constexpr int kKind = 256;
constexpr int kProbe = 8;
constexpr int kWords = 6;
constexpr uint32 kStallMs = 3000;
constexpr uint32 kWaitAttackMs = 12000;
constexpr uint32 kEmitGapMs = 10000;
constexpr uint32 kGlobalPerSec = 4;
constexpr uint32 kWatchFreshMs = 10000;
constexpr uint32 kWatchStaleMs = 30000;
constexpr uint32 kQualifyMs = 5000;
constexpr uint32 kObserveGapMs = 1500;
constexpr uint32 kKindCacheMs = 30000;
constexpr float kFarYards = 20.f;

struct Slot
{
    std::atomic<uint32> owner;
    std::atomic<uint32> ownerEpoch;
    std::atomic<uint32> writer;
    std::atomic<uint32> snapSeq;
    std::atomic<uint32> heartbeatMs;
    std::atomic<uint32> gateSinceMs;
    std::atomic<uint32> delayMs;
    std::atomic<uint32> delayAtGate;
    std::atomic<uint32> reactLeftMs;
    std::atomic<uint32> masterGuid;
    std::atomic<uint32> leaderGuid;
    std::atomic<uint32> motion;
    std::atomic<uint32> mapId;
    std::atomic<uint32> instanceId;
    std::atomic<uint32> combatMs;
    std::atomic<uint32> healMs;
    std::atomic<uint32> moveMs;
    std::atomic<uint32> anyMs;
    std::atomic<uint32> attemptMs;
    std::atomic<uint32> lastEmitMs;
    std::atomic<uint8> gate;
    std::atomic<uint8> state;
    std::atomic<uint8> unitCombat;
    std::atomic<uint8> waiting;
    std::atomic<uint8> allowCached;
    std::atomic<uint8> foregroundLikely;
    std::atomic<uint8> realMaster;
    std::atomic<uint8> tickOk;
    std::atomic<uint8> waitForAttack;
    std::atomic<uint8> casting;
    std::atomic<uint8> engaging;
    std::atomic<uint8> hasPos;
    std::atomic<uint8> hasTimer;
    std::atomic<uint8> motionStuck;
    std::atomic<int32> posX;
    std::atomic<int32> posY;
    std::atomic<int32> posZ;
    std::atomic<uint32> attackTimer;
    std::atomic<uint32> movedCm;
    std::atomic<uint64> reactWords[kWords];
    std::atomic<uint64> combatWords[kWords];
    std::atomic<uint64> healWords[kWords];
    std::atomic<uint64> moveWords[kWords];
    std::atomic<uint64> anyWords[kWords];
    std::atomic<uint64> attemptWords[kWords];
};

struct Watch
{
    std::atomic<uint32> guid;
    std::atomic<uint32> seenMs;
};

struct Qual
{
    std::atomic<uint32> guid;
    std::atomic<uint32> lastMs;
    std::atomic<uint8> watched;
};

struct Kind
{
    std::atomic<uint32> guid;
    std::atomic<uint32> checkedMs;
    std::atomic<uint8> realPlayer;
};

struct ObsMark
{
    std::atomic<uint32> guid;
    std::atomic<uint32> ms;
};

struct Snap
{
    uint32 guid = 0;
    uint32 epoch = 0;
    uint32 heartbeatMs = 0;
    uint32 gateSinceMs = 0;
    uint32 delayMs = 0;
    uint32 delayAtGate = 0;
    uint32 reactLeftMs = 0;
    uint32 masterGuid = 0;
    uint32 leaderGuid = 0;
    uint32 motion = 0;
    uint32 mapId = 0;
    uint32 instanceId = 0;
    uint32 combatMs = 0;
    uint32 healMs = 0;
    uint32 moveMs = 0;
    uint32 anyMs = 0;
    uint32 attemptMs = 0;
    uint8 gate = 0;
    uint8 state = 0;
    uint8 unitCombat = 0;
    uint8 waiting = 0;
    uint8 allowCached = 0;
    uint8 foregroundLikely = 0;
    uint8 realMaster = 0;
    uint8 tickOk = 0;
    uint8 waitForAttack = 0;
    uint8 casting = 0;
    uint8 engaging = 0;
    uint8 motionStuck = 0;
    uint32 movedCm = 0;
    char react[48] = {};
    char combat[48] = {};
    char heal[48] = {};
    char moveName[48] = {};
    char any[48] = {};
    char attempt[48] = {};
};

Slot gSlots[kSlots];
Watch gWatch[kWatch];
Qual gQual[kQualify];
Kind gKind[kKind];
ObsMark gObs[32];
std::atomic<uint8> gArmed{0};
thread_local int gWriting = 0;

// Same-thread UpdateAI reentry (the non-recursive try_lock) must not nest a
// second seqlock write inside CopyPartyStallView or Action::getName.
struct WriteSession
{
    bool mine;
    WriteSession() : mine(false)
    {
        if (gWriting)
            return;
        ++gWriting;
        mine = true;
    }
    ~WriteSession()
    {
        if (mine)
            --gWriting;
    }
    bool active() const { return mine; }
};
std::atomic<uint64> gLogBudget{0};

template <typename T>
T Ld(std::atomic<T> const& a)
{
    return a.load(std::memory_order_relaxed);
}

template <typename T>
void St(std::atomic<T>& a, T v)
{
    a.store(v, std::memory_order_relaxed);
}

void BeginWrite(Slot& slot)
{
    uint32 seq = slot.snapSeq.load(std::memory_order_relaxed);
    uint32 odd = (seq & 1u) ? (seq + 2u) : (seq + 1u);
    slot.snapSeq.store(odd, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
}

void EndWrite(Slot& slot)
{
    std::atomic_thread_fence(std::memory_order_release);
    uint32 seq = slot.snapSeq.load(std::memory_order_relaxed);
    slot.snapSeq.store(seq + 1u, std::memory_order_release);
}

void StoreWords(std::atomic<uint64>* dst, char const* text)
{
    char buf[48];
    std::memset(buf, 0, sizeof buf);
    if (text)
    {
        size_t n = 0;
        for (; text[n] && n < 47; ++n)
        {
            char c = text[n];
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '=')
                c = '_';
            buf[n] = c;
        }
    }
    uint64 tmp[kWords];
    std::memcpy(tmp, buf, sizeof tmp);
    for (int i = 0; i < kWords; ++i)
        dst[i].store(tmp[i], std::memory_order_relaxed);
}

void LoadWords(std::atomic<uint64> const* src, char* dst)
{
    uint64 tmp[kWords];
    for (int i = 0; i < kWords; ++i)
        tmp[i] = src[i].load(std::memory_order_relaxed);
    std::memcpy(dst, tmp, 48);
    dst[47] = '\0';
    if (!dst[0])
    {
        dst[0] = '-';
        dst[1] = '\0';
    }
}

void ZeroWords(std::atomic<uint64>* dst)
{
    for (int i = 0; i < kWords; ++i)
        dst[i].store(0, std::memory_order_relaxed);
}

uint32 AgeOf(uint32 then, uint32 now)
{
    if (!then)
        return 0xFFFFFFFFu;
    return WorldTimer::getMSTimeDiff(then, now);
}

bool CachedReal(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->GetSession())
        return false;
    uint32 guid = bot->GetGUIDLow();
    if (!guid)
        return false;
    uint32 now = WorldTimer::getMSTime();
    int start = int(guid % kKind);
    Kind* found = nullptr;
    int freeIx = -1;
    for (int p = 0; p < 4; ++p)
    {
        Kind& k = gKind[(start + p) % kKind];
        uint32 g = k.guid.load(std::memory_order_acquire);
        uint32 checked = k.checkedMs.load(std::memory_order_acquire);
        if (g == guid && checked && WorldTimer::getMSTimeDiff(checked, now) < kKindCacheMs &&
            k.guid.load(std::memory_order_acquire) == guid)
            return k.realPlayer.load(std::memory_order_acquire) != 0;
        if (g == guid)
            found = &k;
        else if (!g && freeIx < 0)
            freeIx = (start + p) % kKind;
    }
    bool real = ai->IsRealPlayer();
    Kind& dest = found ? *found : gKind[freeIx >= 0 ? freeIx : start];
    dest.realPlayer.store(real ? 1 : 0, std::memory_order_relaxed);
    dest.checkedMs.store(now, std::memory_order_relaxed);
    dest.guid.store(guid, std::memory_order_release);
    return real;
}

bool WatchFresh(uint32 guid, uint32 now)
{
    int start = int(guid % kWatch);
    for (int p = 0; p < kProbe; ++p)
    {
        Watch& w = gWatch[(start + p) % kWatch];
        uint32 g1 = w.guid.load(std::memory_order_acquire);
        if (g1 != guid)
            continue;
        uint32 seen = w.seenMs.load(std::memory_order_acquire);
        uint32 g2 = w.guid.load(std::memory_order_acquire);
        if (g2 == guid && seen && WorldTimer::getMSTimeDiff(seen, now) <= kWatchFreshMs)
            return true;
    }
    return false;
}

void TouchWatch(uint32 guid, uint32 now)
{
    if (!guid || guid == kTomb)
        return;
    int start = int(guid % kWatch);
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        int staleIx = -1;
        uint32 staleGuid = 0;
        for (int p = 0; p < kProbe; ++p)
        {
            int ix = (start + p) % kWatch;
            Watch& w = gWatch[ix];
            uint32 g = w.guid.load(std::memory_order_acquire);
            if (g == guid)
            {
                w.seenMs.store(now, std::memory_order_release);
                return;
            }
            if (g == kTomb)
            {
                uint32 seen = w.seenMs.load(std::memory_order_acquire);
                if (staleIx < 0 && (!seen || WorldTimer::getMSTimeDiff(seen, now) > kWatchStaleMs))
                {
                    staleIx = ix;
                    staleGuid = kTomb;
                }
                continue;
            }
            if (!g && staleIx < 0)
            {
                staleIx = ix;
                staleGuid = 0;
                continue;
            }
            if (g && staleIx < 0)
            {
                uint32 seen = w.seenMs.load(std::memory_order_acquire);
                if (w.guid.load(std::memory_order_acquire) == g && seen &&
                    WorldTimer::getMSTimeDiff(seen, now) > kWatchStaleMs)
                {
                    staleIx = ix;
                    staleGuid = g;
                }
            }
        }
        if (staleIx < 0)
            return;
        Watch& w = gWatch[staleIx];
        if (staleGuid)
        {
            uint32 seen = w.seenMs.load(std::memory_order_acquire);
            uint32 g = w.guid.load(std::memory_order_acquire);
            if (g != staleGuid || (seen && WorldTimer::getMSTimeDiff(seen, now) <= kWatchStaleMs))
                continue;
        }
        uint32 expected = staleGuid;
        if (!w.guid.compare_exchange_strong(expected, kTomb, std::memory_order_acq_rel, std::memory_order_acquire))
            continue;
        w.seenMs.store(now, std::memory_order_relaxed);
        w.guid.store(guid, std::memory_order_release);
        return;
    }
}

uint32 CopyPartyLows(Player* player, uint32* lows, uint32 cap)
{
    if (!player || !cap)
        return 0;
    Group* group = player->GetGroup();
    if (!group)
        return 0;
    uint32 self = player->GetGUIDLow();
    uint32 n = 0;
    for (Group::MemberSlot const& member : group->GetMemberSlots())
    {
        uint32 low = member.guid.GetCounter();
        if (!low || low == self)
            continue;
        if (n >= cap)
            break;
        lows[n++] = low;
    }
    return n;
}

bool Listed(uint32 guid, uint32 const* lows, uint32 n)
{
    for (uint32 i = 0; i < n; ++i)
        if (lows[i] == guid)
            return true;
    return false;
}

void RegisterWatches(PlayerbotAI* ai)
{
    if (!CachedReal(ai))
        return;
    Player* human = ai->GetBot();
    uint32 lows[64];
    uint32 n = CopyPartyLows(human, lows, 64);
    uint32 now = WorldTimer::getMSTime();
    for (uint32 i = 0; i < n; ++i)
        TouchWatch(lows[i], now);
}

bool IsWatched(PlayerbotAI* ai, uint32 guid, uint32 now)
{
    int start = int(guid % kQualify);
    Qual* existing = nullptr;
    int freeIx = -1;
    for (int p = 0; p < kProbe; ++p)
    {
        Qual& q = gQual[(start + p) % kQualify];
        uint32 g = q.guid.load(std::memory_order_acquire);
        if (g == guid)
        {
            uint32 last = q.lastMs.load(std::memory_order_acquire);
            if (last && WorldTimer::getMSTimeDiff(last, now) < kQualifyMs &&
                q.guid.load(std::memory_order_acquire) == guid)
                return q.watched.load(std::memory_order_acquire) != 0;
            existing = &q;
            break;
        }
        if (!g && freeIx < 0)
            freeIx = (start + p) % kQualify;
    }
    bool watched = false;
    if (ai->GetBot()->GetGroup())
        watched = WatchFresh(guid, now);
    Qual* dest = existing ? existing : (freeIx >= 0 ? &gQual[freeIx] : nullptr);
    if (dest)
    {
        dest->watched.store(watched ? 1 : 0, std::memory_order_relaxed);
        dest->lastMs.store(now, std::memory_order_relaxed);
        dest->guid.store(guid, std::memory_order_release);
    }
    return watched;
}

Slot* FindOwned(uint32 guid, uint32& epochOut)
{
    for (int i = 0; i < kSlots; ++i)
    {
        uint32 g1 = gSlots[i].owner.load(std::memory_order_acquire);
        if (g1 != guid)
            continue;
        uint32 epoch = gSlots[i].ownerEpoch.load(std::memory_order_acquire);
        if (gSlots[i].owner.load(std::memory_order_acquire) == guid)
        {
            epochOut = epoch;
            return &gSlots[i];
        }
    }
    return nullptr;
}

void ClearSlotFields(Slot& slot, uint32 now)
{
    BeginWrite(slot);
    St(slot.heartbeatMs, 0u);
    St(slot.gateSinceMs, now);
    St(slot.delayMs, 0u);
    St(slot.delayAtGate, 0u);
    St(slot.reactLeftMs, 0u);
    St(slot.masterGuid, 0u);
    St(slot.leaderGuid, 0u);
    St(slot.motion, 0u);
    St(slot.mapId, 0u);
    St(slot.instanceId, 0u);
    St(slot.combatMs, 0u);
    St(slot.healMs, 0u);
    St(slot.moveMs, 0u);
    St(slot.anyMs, 0u);
    St(slot.attemptMs, 0u);
    St(slot.lastEmitMs, 0u);
    St(slot.gate, static_cast<uint8>(0));
    St(slot.state, static_cast<uint8>(0));
    St(slot.unitCombat, static_cast<uint8>(0));
    St(slot.waiting, static_cast<uint8>(0));
    St(slot.allowCached, static_cast<uint8>(0));
    St(slot.foregroundLikely, static_cast<uint8>(0));
    St(slot.realMaster, static_cast<uint8>(0));
    St(slot.tickOk, static_cast<uint8>(0));
    St(slot.waitForAttack, static_cast<uint8>(0));
    St(slot.casting, static_cast<uint8>(0));
    St(slot.engaging, static_cast<uint8>(0));
    St(slot.hasPos, static_cast<uint8>(0));
    St(slot.hasTimer, static_cast<uint8>(0));
    St(slot.motionStuck, static_cast<uint8>(0));
    St(slot.posX, static_cast<int32>(0));
    St(slot.posY, static_cast<int32>(0));
    St(slot.posZ, static_cast<int32>(0));
    St(slot.attackTimer, 0u);
    St(slot.movedCm, 0u);
    ZeroWords(slot.reactWords);
    ZeroWords(slot.combatWords);
    ZeroWords(slot.healWords);
    ZeroWords(slot.moveWords);
    ZeroWords(slot.anyWords);
    ZeroWords(slot.attemptWords);
    EndWrite(slot);
}

void FinishFree(Slot& slot);
void DropWriter(Slot& slot);
bool StillOwner(Slot& slot, uint32 guid, uint32 epoch);

Slot* Claim(uint32 guid, uint32& epochOut)
{
    if (!guid || guid == kTomb)
        return nullptr;
    for (int i = 0; i < kSlots; ++i)
    {
        uint32 expected = 0;
        if (!gSlots[i].owner.compare_exchange_strong(expected, kTomb,
            std::memory_order_acq_rel, std::memory_order_acquire))
            continue;
        uint32 epoch = gSlots[i].ownerEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (!epoch)
            epoch = gSlots[i].ownerEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        uint32 expectedWriter = 0;
        if (!gSlots[i].writer.compare_exchange_strong(expectedWriter, guid,
            std::memory_order_acq_rel, std::memory_order_acquire))
        {
            gSlots[i].owner.store(0, std::memory_order_release);
            continue;
        }
        // Readers reject the tombstone, so the cleared even snapshot cannot
        // be paired with this guid until the release store below.
        ClearSlotFields(gSlots[i], WorldTimer::getMSTime());
        if (gSlots[i].ownerEpoch.load(std::memory_order_acquire) != epoch ||
            gSlots[i].owner.load(std::memory_order_acquire) != kTomb)
        {
            DropWriter(gSlots[i]);
            return nullptr;
        }
        uint32 tomb = kTomb;
        if (!gSlots[i].owner.compare_exchange_strong(tomb, guid,
            std::memory_order_release, std::memory_order_acquire))
        {
            DropWriter(gSlots[i]);
            return nullptr;
        }
        if (!StillOwner(gSlots[i], guid, epoch))
        {
            uint32 seen = guid;
            if (gSlots[i].owner.compare_exchange_strong(seen, kTomb,
                std::memory_order_acq_rel, std::memory_order_acquire))
                FinishFree(gSlots[i]);
            DropWriter(gSlots[i]);
            return nullptr;
        }
        DropWriter(gSlots[i]);
        if (!StillOwner(gSlots[i], guid, epoch))
            return nullptr;
        gArmed.store(1, std::memory_order_release);
        epochOut = epoch;
        return &gSlots[i];
    }
    return nullptr;
}

Slot* FindOrClaim(uint32 guid, uint32& epochOut)
{
    if (Slot* owned = FindOwned(guid, epochOut))
        return owned;
    return Claim(guid, epochOut);
}

bool StillOwner(Slot& slot, uint32 guid, uint32 epoch)
{
    return slot.owner.load(std::memory_order_acquire) == guid &&
        slot.ownerEpoch.load(std::memory_order_acquire) == epoch;
}

void FinishFree(Slot& slot)
{
    slot.heartbeatMs.store(0, std::memory_order_relaxed);
    slot.lastEmitMs.store(0, std::memory_order_relaxed);
    uint32 expected = kTomb;
    slot.owner.compare_exchange_strong(expected, 0,
        std::memory_order_release, std::memory_order_relaxed);
}

void DropWriter(Slot& slot)
{
    slot.writer.store(0, std::memory_order_release);
    if (slot.owner.load(std::memory_order_acquire) == kTomb)
        FinishFree(slot);
}

void CpuPause()
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause");
#endif
}

struct SlotWrite
{
    Slot* slot = nullptr;
    uint32 guid = 0;
    uint32 epoch = 0;
    bool held = false;

    SlotWrite() = default;
    SlotWrite(SlotWrite const&) = delete;
    SlotWrite& operator=(SlotWrite const&) = delete;
    SlotWrite(SlotWrite&& other) noexcept
        : slot(other.slot), guid(other.guid), epoch(other.epoch), held(other.held)
    {
        other.slot = nullptr;
        other.held = false;
    }
    SlotWrite& operator=(SlotWrite&&) = delete;

    static SlotWrite Acquire(Slot& candidate, uint32 wantGuid, uint32 wantEpoch)
    {
        SlotWrite write;
        if (!wantGuid || wantGuid == kTomb || !StillOwner(candidate, wantGuid, wantEpoch))
            return write;
        uint32 expected = 0;
        if (!candidate.writer.compare_exchange_strong(expected, wantGuid,
            std::memory_order_acq_rel, std::memory_order_acquire))
            return write;
        if (!StillOwner(candidate, wantGuid, wantEpoch))
        {
            DropWriter(candidate);
            return write;
        }
        BeginWrite(candidate);
        write.slot = &candidate;
        write.guid = wantGuid;
        write.epoch = wantEpoch;
        write.held = true;
        return write;
    }

    bool commit()
    {
        if (!held)
            return false;
        bool const publish = StillOwner(*slot, guid, epoch);
        if (publish)
            EndWrite(*slot);
        DropWriter(*slot);
        held = false;
        return publish;
    }

    ~SlotWrite()
    {
        if (!held)
            return;
        DropWriter(*slot);
        held = false;
    }
};

int64 Abs64(int64 value)
{
    return value < 0 ? -value : value;
}

void RefreshNamedClock(std::atomic<uint64>* words, std::atomic<uint32>& when, char const* name, uint32 now)
{
    uint32 prev = Ld(when);
    if (!prev || WorldTimer::getMSTimeDiff(prev, now) >= 1000)
        StoreWords(words, name);
    St(when, now);
}

void NoteProgress(Slot& slot, PartyStallView const& view, uint32 now)
{
    int32 const nx = static_cast<int32>(view.x * 100.f);
    int32 const ny = static_cast<int32>(view.y * 100.f);
    int32 const nz = static_cast<int32>(view.z * 100.f);
    bool const hadPos = Ld(slot.hasPos) != 0;
    bool moved = false;
    uint32 movedCm = 0;
    int64 dx = 0;
    int64 dy = 0;
    int64 dz = 0;
    if (hadPos)
    {
        dx = static_cast<int64>(nx) - static_cast<int64>(Ld(slot.posX));
        dy = static_cast<int64>(ny) - static_cast<int64>(Ld(slot.posY));
        dz = static_cast<int64>(nz) - static_cast<int64>(Ld(slot.posZ));
        int64 const dist2 = dx * dx + dy * dy + dz * dz;
        if (dist2 >= 10000)
        {
            moved = true;
            int64 span = Abs64(dx);
            int64 const ady = Abs64(dy);
            int64 const adz = Abs64(dz);
            if (ady > span)
                span = ady;
            if (adz > span)
                span = adz;
            movedCm = span > 999999 ? 999999u : static_cast<uint32>(span);
        }
    }
    if (!hadPos || moved)
    {
        St(slot.posX, nx);
        St(slot.posY, ny);
        St(slot.posZ, nz);
        St(slot.hasPos, static_cast<uint8>(1));
    }
    St(slot.movedCm, movedCm);

    bool const follow = view.motion == FOLLOW_MOTION_TYPE;
    bool const chase = view.motion == CHASE_MOTION_TYPE;
    St(slot.motionStuck, static_cast<uint8>(hadPos && (follow || chase) && !moved ? 1 : 0));
    St(slot.engaging, view.engaging);

    if (moved && follow)
        RefreshNamedClock(slot.moveWords, slot.moveMs, "follow_progress", now);
    else if (moved && chase)
        RefreshNamedClock(slot.combatWords, slot.combatMs, "chase_progress", now);
    else if (moved && view.motion != IDLE_MOTION_TYPE)
        RefreshNamedClock(slot.moveWords, slot.moveMs, "motion_progress", now);

    uint32 const prevTimer = Ld(slot.attackTimer);
    bool const hadTimer = Ld(slot.hasTimer) != 0;
    bool const swung = view.engaging && hadTimer && view.attackTimer != prevTimer;
    St(slot.attackTimer, view.attackTimer);
    St(slot.hasTimer, static_cast<uint8>(1));
    if (swung)
        RefreshNamedClock(slot.combatWords, slot.combatMs, "swing", now);
}

enum class HelpKind : uint8 { None = 0, Combat, Heal, Move };

HelpKind Classify(Action* action)
{
    if (!action)
        return HelpKind::None;
    if (dynamic_cast<CastHealingSpellAction*>(action))
        return HelpKind::Heal;
    if (dynamic_cast<CastBuffSpellAction*>(action))
        return HelpKind::Heal;
    if (dynamic_cast<CastCureSpellAction*>(action))
        return HelpKind::Heal;
    if (dynamic_cast<CurePartyMemberAction*>(action))
        return HelpKind::Heal;
    if (dynamic_cast<ResurrectPartyMemberAction*>(action))
        return HelpKind::Heal;
    if (dynamic_cast<AttackAction*>(action))
        return HelpKind::Combat;
    if (dynamic_cast<CastShootAction*>(action))
        return HelpKind::Combat;
    if (dynamic_cast<FollowAction*>(action))
        return HelpKind::Move;
    if (dynamic_cast<ReachPartyMemberToHealAction*>(action))
        return HelpKind::Move;
    if (CastSpellAction* spell = dynamic_cast<CastSpellAction*>(action))
    {
        if (spell->getThreatType() != ActionThreatType::ACTION_THREAT_NONE)
            return HelpKind::Combat;
    }
    return HelpKind::None;
}

Slot* Prepare(PlayerbotAI* ai, uint32& guidOut, uint32& epochOut)
{
    if (!sPlayerbotAIConfig.partyStallTrace || !ai)
        return nullptr;
    Player* bot = ai->GetBot();
    if (!bot)
        return nullptr;
    if (CachedReal(ai))
        return nullptr;
    guidOut = bot->GetGUIDLow();
    if (!guidOut || guidOut == kTomb)
        return nullptr;
    uint32 now = WorldTimer::getMSTime();
    if (!IsWatched(ai, guidOut, now))
        return nullptr;
    return FindOrClaim(guidOut, epochOut);
}

bool ReadSnap(Slot& slot, Snap& out)
{
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        uint32 guid = slot.owner.load(std::memory_order_acquire);
        if (!guid || guid == kTomb)
            return false;
        uint32 epoch = slot.ownerEpoch.load(std::memory_order_acquire);
        uint32 seq1 = slot.snapSeq.load(std::memory_order_acquire);
        if (seq1 & 1u)
            continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        out.heartbeatMs = Ld(slot.heartbeatMs);
        out.gateSinceMs = Ld(slot.gateSinceMs);
        out.delayMs = Ld(slot.delayMs);
        out.delayAtGate = Ld(slot.delayAtGate);
        out.reactLeftMs = Ld(slot.reactLeftMs);
        out.masterGuid = Ld(slot.masterGuid);
        out.leaderGuid = Ld(slot.leaderGuid);
        out.motion = Ld(slot.motion);
        out.mapId = Ld(slot.mapId);
        out.instanceId = Ld(slot.instanceId);
        out.combatMs = Ld(slot.combatMs);
        out.healMs = Ld(slot.healMs);
        out.moveMs = Ld(slot.moveMs);
        out.anyMs = Ld(slot.anyMs);
        out.attemptMs = Ld(slot.attemptMs);
        out.gate = Ld(slot.gate);
        out.state = Ld(slot.state);
        out.unitCombat = Ld(slot.unitCombat);
        out.waiting = Ld(slot.waiting);
        out.allowCached = Ld(slot.allowCached);
        out.foregroundLikely = Ld(slot.foregroundLikely);
        out.realMaster = Ld(slot.realMaster);
        out.tickOk = Ld(slot.tickOk);
        out.waitForAttack = Ld(slot.waitForAttack);
        out.casting = Ld(slot.casting);
        out.engaging = Ld(slot.engaging);
        out.motionStuck = Ld(slot.motionStuck);
        out.movedCm = Ld(slot.movedCm);
        LoadWords(slot.reactWords, out.react);
        LoadWords(slot.combatWords, out.combat);
        LoadWords(slot.healWords, out.heal);
        LoadWords(slot.moveWords, out.moveName);
        LoadWords(slot.anyWords, out.any);
        LoadWords(slot.attemptWords, out.attempt);
        std::atomic_thread_fence(std::memory_order_acquire);
        uint32 seq2 = slot.snapSeq.load(std::memory_order_acquire);
        uint32 guid2 = slot.owner.load(std::memory_order_acquire);
        uint32 epoch2 = slot.ownerEpoch.load(std::memory_order_acquire);
        if (seq1 == seq2 && guid2 == guid && epoch2 == epoch)
        {
            out.guid = guid;
            out.epoch = epoch;
            return true;
        }
    }
    return false;
}

struct LogToken
{
    bool ok = false;
    uint32 window = 0;
};

LogToken TakeLogToken(uint32 now)
{
    uint64 cur = gLogBudget.load(std::memory_order_acquire);
    for (;;)
    {
        uint32 const window = static_cast<uint32>(cur >> 32);
        uint32 const count = static_cast<uint32>(cur);
        uint32 const forward = window ? WorldTimer::getMSTimeDiff(window, now) : 0;
        // A now that is behind the published window wraps to a huge diff.
        // Only a forward gap of at least 1s, and under half the clock range,
        // opens the next window.
        bool const expired = !window || (forward >= 1000 && forward < 0x80000000u);
        if (!expired && count >= kGlobalPerSec)
        {
            uint64 const again = gLogBudget.load(std::memory_order_acquire);
            if (again == cur)
                return LogToken();
            cur = again;
            continue;
        }
        uint32 const useWindow = expired ? (now ? now : 1u) : window;
        uint32 const useCount = expired ? 1u : count + 1u;
        uint64 const next = (static_cast<uint64>(useWindow) << 32) | useCount;
        if (gLogBudget.compare_exchange_weak(cur, next, std::memory_order_acq_rel, std::memory_order_acquire))
        {
            LogToken token;
            token.ok = true;
            token.window = useWindow;
            return token;
        }
    }
}

void GiveLogToken(uint32 window)
{
    if (!window)
        return;
    uint64 cur = gLogBudget.load(std::memory_order_acquire);
    for (;;)
    {
        if (static_cast<uint32>(cur >> 32) != window)
            return;
        uint32 const count = static_cast<uint32>(cur);
        if (!count)
            return;
        uint64 const next = (static_cast<uint64>(window) << 32) | (count - 1u);
        if (gLogBudget.compare_exchange_weak(cur, next, std::memory_order_acq_rel, std::memory_order_acquire))
            return;
    }
}

bool TryEmit(Slot& slot, uint32 guid, uint32 epoch, uint32 now)
{
    uint32 prev = slot.lastEmitMs.load(std::memory_order_acquire);
    if (prev && WorldTimer::getMSTimeDiff(prev, now) < kEmitGapMs)
        return false;
    if (!slot.lastEmitMs.compare_exchange_strong(prev, now, std::memory_order_acq_rel, std::memory_order_acquire))
        return false;
    if (!StillOwner(slot, guid, epoch))
    {
        uint32 rolled = now;
        slot.lastEmitMs.compare_exchange_strong(rolled, prev, std::memory_order_acq_rel, std::memory_order_relaxed);
        return false;
    }
    return true;
}

char const* GateName(uint8 gate)
{
    switch (static_cast<PartyStallGate>(gate))
    {
        case PartyStallGate::None: return "none";
        case PartyStallGate::NoUpdate: return "no_update";
        case PartyStallGate::Lock: return "lock";
        case PartyStallGate::Transition: return "transition";
        case PartyStallGate::Reaction: return "reaction";
        case PartyStallGate::Delay: return "delay";
        case PartyStallGate::Cast: return "cast";
        case PartyStallGate::Internal: return "internal";
    }
    return "none";
}

char const* StateName(uint8 state)
{
    switch (static_cast<BotState>(state))
    {
        case BotState::BOT_STATE_COMBAT: return "combat";
        case BotState::BOT_STATE_NON_COMBAT: return "noncombat";
        case BotState::BOT_STATE_DEAD: return "dead";
        case BotState::BOT_STATE_REACTION: return "reaction";
        case BotState::BOT_STATE_ALL: break;
    }
    return "unknown";
}

void FormatAge(char* buf, size_t n, uint32 age)
{
    if (age == 0xFFFFFFFFu)
        std::snprintf(buf, n, "never");
    else
        std::snprintf(buf, n, "%u", age);
}

void LogSnap(Snap const& snap, uint32 now, uint8 gate, uint32 distYd)
{
    uint32 hbAge = AgeOf(snap.heartbeatMs, now);
    uint32 gateAge = gate == static_cast<uint8>(PartyStallGate::NoUpdate)
        ? hbAge : AgeOf(snap.gateSinceMs, now);
    char hb[16], gateA[16], attemptA[16], combatA[16], healA[16], moveA[16], anyA[16];
    FormatAge(hb, sizeof hb, hbAge);
    FormatAge(gateA, sizeof gateA, gateAge);
    FormatAge(attemptA, sizeof attemptA, AgeOf(snap.attemptMs, now));
    FormatAge(combatA, sizeof combatA, AgeOf(snap.combatMs, now));
    FormatAge(healA, sizeof healA, AgeOf(snap.healMs, now));
    FormatAge(moveA, sizeof moveA, AgeOf(snap.moveMs, now));
    FormatAge(anyA, sizeof anyA, AgeOf(snap.anyMs, now));
    char line[1400];
    std::snprintf(line, sizeof line,
        "TW_PARTY_STALL bot=%u gate=%s age_ms=%s gate_age_ms=%s state=%s unit_combat=%u "
        "delay_ms=%u waiting=%u allow=%u react=%s react_left_ms=%u master=%u leader=%u "
        "motion=%u map=%u inst=%u tick_ok=%u attempt=%s attempt_age_ms=%s combat=%s "
        "combat_age_ms=%s heal=%s heal_age_ms=%s move=%s move_age_ms=%s any=%s any_age_ms=%s "
        "real_master=%u fg=%u casting=%u engaging=%u motion_stuck=%u moved_cm=%u dist_yd=%u suppressed=0",
        snap.guid, GateName(gate), hb, gateA, StateName(snap.state), snap.unitCombat,
        snap.delayMs, snap.waiting, snap.allowCached, snap.react, snap.reactLeftMs,
        snap.masterGuid, snap.leaderGuid, snap.motion, snap.mapId, snap.instanceId, snap.tickOk,
        snap.attempt, attemptA, snap.combat, combatA, snap.heal, healA, snap.moveName, moveA,
        snap.any, anyA, snap.realMaster, snap.foregroundLikely, snap.casting, snap.engaging,
        snap.motionStuck, snap.movedCm, distYd);
    sLog.outString("%s", line);
}

bool GapOk(uint32 humanGuid, uint32 now)
{
    int start = int(humanGuid % 32);
    ObsMark* dest = nullptr;
    int freeIx = -1;
    bool ok = false;
    for (int p = 0; p < kProbe && p < 32; ++p)
    {
        ObsMark& mark = gObs[(start + p) % 32];
        uint32 g = mark.guid.load(std::memory_order_acquire);
        if (g == humanGuid)
        {
            uint32 prev = mark.ms.load(std::memory_order_acquire);
            if (mark.guid.load(std::memory_order_acquire) == humanGuid && prev)
                ok = WorldTimer::getMSTimeDiff(prev, now) <= kObserveGapMs;
            dest = &mark;
            break;
        }
        if (!g && freeIx < 0)
            freeIx = (start + p) % 32;
    }
    if (!dest)
        dest = &gObs[freeIx >= 0 ? freeIx : start];
    dest->ms.store(now, std::memory_order_relaxed);
    dest->guid.store(humanGuid, std::memory_order_release);
    return ok;
}

void Consider(Slot& slot, Snap const& snap, uint32 now, bool gapOk, bool eligible, bool shouldAct, uint32 distYd)
{
    if (!snap.heartbeatMs)
        return;
    if (snap.state == static_cast<uint8>(BotState::BOT_STATE_DEAD))
        return;
    uint32 hbAge = AgeOf(snap.heartbeatMs, now);
    uint8 gate = snap.gate;
    bool alert = false;
    if (hbAge >= kStallMs)
    {
        if (eligible && gapOk)
        {
            gate = static_cast<uint8>(PartyStallGate::NoUpdate);
            alert = true;
        }
    }
    else if (snap.waiting)
        alert = false;
    else if (gate == static_cast<uint8>(PartyStallGate::Lock))
        alert = AgeOf(snap.gateSinceMs, now) >= kStallMs;
    else if (gate == static_cast<uint8>(PartyStallGate::Cast) || snap.casting)
        alert = false;
    else if (gate == static_cast<uint8>(PartyStallGate::Transition))
        alert = snap.motion == IDLE_MOTION_TYPE && AgeOf(snap.gateSinceMs, now) >= kStallMs;
    else if (gate == static_cast<uint8>(PartyStallGate::Delay))
    {
        bool countingDown = snap.delayAtGate > snap.delayMs + 500;
        alert = snap.allowCached && !countingDown && AgeOf(snap.gateSinceMs, now) >= kStallMs;
    }
    else if (gate == static_cast<uint8>(PartyStallGate::Reaction))
        alert = AgeOf(snap.gateSinceMs, now) >= kStallMs;
    else if (gate == static_cast<uint8>(PartyStallGate::Internal))
    {
        uint32 need = snap.waitForAttack ? kWaitAttackMs : kStallMs;
        bool stale = AgeOf(snap.combatMs, now) >= need &&
            AgeOf(snap.healMs, now) >= need &&
            AgeOf(snap.moveMs, now) >= need;
        alert = snap.allowCached && shouldAct && stale;
    }
    if (!alert)
        return;
    LogToken const token = TakeLogToken(now);
    if (!token.ok)
        return;
    if (!TryEmit(slot, snap.guid, snap.epoch, now))
    {
        GiveLogToken(token.window);
        return;
    }
    LogSnap(snap, now, gate, distYd);
}

void Observe(PlayerbotAI* ai)
{
    if (!sPlayerbotAIConfig.partyStallTrace || !ai || !CachedReal(ai))
        return;
    Player* human = ai->GetBot();
    if (!human || !human->IsInWorld() || human->IsBeingTeleported() || !human->IsInCombat())
        return;
    Map* map = human->GetMap();
    if (!map)
        return;
    uint32 party[64];
    uint32 partyN = CopyPartyLows(human, party, 64);
    if (!partyN)
        return;
    uint32 now = WorldTimer::getMSTime();
    bool gapOk = GapOk(human->GetGUIDLow(), now);
    uint32 mapId = map->GetId();
    uint32 instanceId = map->GetInstanceId();
    bool continent = map->IsContinent();
    for (int i = 0; i < kSlots; ++i)
    {
        Snap snap;
        if (!ReadSnap(gSlots[i], snap))
            continue;
        if (!Listed(snap.guid, party, partyN))
            continue;
        if (!snap.heartbeatMs)
            continue;
        if (snap.mapId != mapId || snap.instanceId != instanceId)
            continue;
        Player* member = map->GetPlayer(ObjectGuid(HIGHGUID_PLAYER, snap.guid));
        if (!member || member == human || member->FindMap() != map)
            continue;
        if (!member->IsInWorld() || member->IsBeingTeleported() || !member->IsAlive() || member->IsTaxiFlying())
            continue;
        bool unitCombat = member->IsInCombat();
        bool transport = member->GetTransport() != nullptr;
        bool eligible = !continent || snap.realMaster || unitCombat ||
            member->InBattleGround() || member->InBattleGroundQueue() || transport;
        float dist = human->GetDistance(member);
        bool far = dist > kFarYards;
        bool shouldAct = unitCombat || far || snap.state == static_cast<uint8>(BotState::BOT_STATE_COMBAT);
        uint32 distYd = dist > 99999.f ? 99999u : static_cast<uint32>(dist);
        Consider(gSlots[i], snap, now, gapOk, eligible, shouldAct, distYd);
    }
}

} // namespace

void PartyStallNoteLock(uint32 guidLow)
{
    if (!sPlayerbotAIConfig.partyStallTrace || !guidLow || guidLow == kTomb)
        return;
    WriteSession session;
    if (!session.active())
        return;
    uint32 epoch = 0;
    Slot* slot = FindOwned(guidLow, epoch);
    if (!slot)
        return;
    SlotWrite write = SlotWrite::Acquire(*slot, guidLow, epoch);
    if (!write.held)
        return;
    uint32 const now = WorldTimer::getMSTime();
    uint8 const nextGate = static_cast<uint8>(PartyStallGate::Lock);
    if (Ld(slot->gate) != nextGate)
        St(slot->gateSinceMs, now);
    St(slot->gate, nextGate);
    St(slot->heartbeatMs, now);
    write.commit();
}

void PartyStallPublish(PlayerbotAI* ai, PartyStallGate gate)
{
    WriteSession session;
    if (!session.active() || gate == PartyStallGate::Lock)
        return;
    uint32 guid = 0;
    uint32 epoch = 0;
    Slot* slot = Prepare(ai, guid, epoch);
    if (!slot)
        return;
    PartyStallView view;
    ai->CopyPartyStallView(view);
    if ((gate == PartyStallGate::Delay || gate == PartyStallGate::Internal) && view.casting)
        gate = PartyStallGate::Cast;
    uint32 const now = WorldTimer::getMSTime();
    SlotWrite write = SlotWrite::Acquire(*slot, guid, epoch);
    if (!write.held)
        return;
    uint8 const nextGate = static_cast<uint8>(gate);
    if (Ld(slot->gate) != nextGate)
    {
        St(slot->gateSinceMs, now);
        if (gate == PartyStallGate::Delay)
            St(slot->delayAtGate, view.delayMs);
    }
    St(slot->gate, nextGate);
    St(slot->heartbeatMs, now);
    St(slot->delayMs, view.delayMs);
    St(slot->reactLeftMs, view.reactLeftMs);
    St(slot->masterGuid, view.masterLow);
    St(slot->leaderGuid, view.leaderLow);
    St(slot->motion, view.motion);
    St(slot->mapId, view.mapId);
    St(slot->instanceId, view.instanceId);
    St(slot->state, view.state);
    St(slot->unitCombat, view.unitCombat);
    St(slot->waiting, view.waiting);
    St(slot->allowCached, view.allowCached);
    St(slot->foregroundLikely, view.foregroundLikely);
    St(slot->realMaster, view.realMaster);
    St(slot->waitForAttack, view.waitForAttack);
    St(slot->casting, view.casting);
    StoreWords(slot->reactWords, view.react);
    NoteProgress(*slot, view, now);
    if (gate != PartyStallGate::Internal)
        St(slot->tickOk, static_cast<uint8>(0));
    write.commit();
}

void PartyStallNoteAction(PlayerbotAI* ai, Action* action, bool executed)
{
    WriteSession session;
    if (!session.active())
        return;
    uint32 guid = 0;
    uint32 epoch = 0;
    Slot* slot = Prepare(ai, guid, epoch);
    if (!slot || !action)
        return;
    HelpKind const kind = Classify(action);
    std::string const name = action->getName();
    uint32 const now = WorldTimer::getMSTime();
    SlotWrite write = SlotWrite::Acquire(*slot, guid, epoch);
    if (!write.held)
        return;
    StoreWords(slot->attemptWords, name.c_str());
    St(slot->attemptMs, now);
    if (executed)
    {
        StoreWords(slot->anyWords, name.c_str());
        St(slot->anyMs, now);
        if (kind == HelpKind::Combat)
        {
            StoreWords(slot->combatWords, name.c_str());
            St(slot->combatMs, now);
        }
        else if (kind == HelpKind::Heal)
        {
            StoreWords(slot->healWords, name.c_str());
            St(slot->healMs, now);
        }
    }
    write.commit();
}

void PartyStallNoteTick(PlayerbotAI* ai, bool ran)
{
    WriteSession session;
    if (!session.active())
        return;
    uint32 guid = 0;
    uint32 epoch = 0;
    Slot* slot = Prepare(ai, guid, epoch);
    if (!slot)
        return;
    SlotWrite write = SlotWrite::Acquire(*slot, guid, epoch);
    if (!write.held)
        return;
    St(slot->tickOk, static_cast<uint8>(ran ? 1 : 0));
    write.commit();
}

void PartyStallRelease(uint32 guidLow)
{
    if (!guidLow || guidLow == kTomb || !gArmed.load(std::memory_order_acquire))
        return;
    for (int i = 0; i < kSlots; ++i)
    {
        uint32 ownerNow = gSlots[i].owner.load(std::memory_order_acquire);
        uint32 writerNow = gSlots[i].writer.load(std::memory_order_acquire);
        if (ownerNow == kTomb && writerNow == guidLow)
        {
            // Claim is clearing this slot under the tombstone. Cancel the
            // guid publish. Wait only when this thread does not hold writer.
            gSlots[i].ownerEpoch.fetch_add(1, std::memory_order_acq_rel);
            if (!gWriting)
            {
                for (int spin = 0; spin < 100000; ++spin)
                {
                    if (gSlots[i].writer.load(std::memory_order_acquire) != guidLow)
                        break;
                    CpuPause();
                }
            }
        }
        uint32 expected = guidLow;
        if (!gSlots[i].owner.compare_exchange_strong(expected, kTomb,
            std::memory_order_acq_rel, std::memory_order_acquire))
            continue;
        gSlots[i].ownerEpoch.fetch_add(1, std::memory_order_acq_rel);
        if (gWriting && gSlots[i].writer.load(std::memory_order_acquire) == guidLow)
            return;
        for (int spin = 0; spin < 100000; ++spin)
        {
            if (gSlots[i].writer.load(std::memory_order_acquire) != guidLow)
                break;
            CpuPause();
        }
        if (gSlots[i].writer.load(std::memory_order_acquire) == guidLow)
            return;
        FinishFree(gSlots[i]);
        return;
    }
}

PartyStallFrame::PartyStallFrame(PlayerbotAI* aiIn) : ai(aiIn), armed(false)
{
    if (!sPlayerbotAIConfig.partyStallTrace || !ai)
        return;
    armed = true;
    RegisterWatches(ai);
}

PartyStallFrame::~PartyStallFrame()
{
    if (armed)
        Observe(ai);
}

}}

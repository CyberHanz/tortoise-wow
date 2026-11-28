// Production clock, curve evaluation, packet builders, observer replay and
// UpdateData delivery, with deterministic storage/network stand-ins.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <list>
#include <limits>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

using uint8 = uint8_t;
using uint32 = uint32_t;
using int32 = int32_t;
using uint64 = uint64_t;
#define MANGOS_ASSERT assert
static void CheckAt(bool condition, char const* file, int line)
{
    if (!condition) { std::cerr << file << ':' << line << ": regression assertion failed\n"; std::abort(); }
}
#define Check(condition) CheckAt(bool(condition), __FILE__, __LINE__)
static bool Near(float a, float b) { return std::fabs(a - b) < 0.001f; }
struct TestLog { template<class... T> void outError(T...) {} } sLog;
struct WorldTimer { inline static uint32 now = 0; static uint32 getMSTime() { return now; } };
constexpr int CONFIG_UINT32_MAX_POINTS_PER_MVT_PACKET = 0;
struct TestWorld
{
    uint32 maxPoints = 80;
    float timeRate = 1.f;
    uint32 getConfig(int) const { return maxPoints; }
    float GetTimeRate() const { return timeRate; }
} sWorld;

class ByteBuffer
{
public:
    std::vector<uint8> bytes;
    size_t readPosition = 0;
    template<class T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
    ByteBuffer& operator<<(T value) { append<T>(&value, 1); return *this; }
    template<class T> ByteBuffer& operator>>(T& value)
    {
        value = Read<T>(readPosition);
        readPosition += sizeof(T);
        return *this;
    }
    template<class T> void append(T const* values, size_t count)
    {
        auto const* first = reinterpret_cast<uint8 const*>(values);
        bytes.insert(bytes.end(), first, first + sizeof(T) * count);
    }
    template<class T> void put(size_t offset, T value)
    {
        Check(offset + sizeof(T) <= bytes.size());
        std::memcpy(bytes.data() + offset, &value, sizeof(T));
    }
    template<class T> T Read(size_t offset) const
    {
        Check(offset + sizeof(T) <= bytes.size());
        T value;
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
        return value;
    }
    void appendPackXYZ(float x, float y, float z)
    {
        uint32 packed = (int(x / 0.25f) & 0x7FF) |
            ((int(y / 0.25f) & 0x7FF) << 11) | ((int(z / 0.25f) & 0x3FF) << 22);
        *this << packed;
    }
    size_t wpos() const { return bytes.size(); }
    void clear() { bytes.clear(); readPosition = 0; }
};
class WorldPacket : public ByteBuffer
{
public:
    int opcode = 0;
    WorldPacket() = default;
    explicit WorldPacket(int code, size_t = 0) : opcode(code) {}
};
constexpr int SMSG_MONSTER_MOVE = 1, SMSG_MONSTER_MOVE_TRANSPORT = 2;
constexpr int SMSG_SPLINE_SET_RUN_SPEED = 3, MOVE_RUN = 0;

namespace G3D
{
struct Vector3
{
    float x = 0, y = 0, z = 0;
    Vector3() = default;
    Vector3(float a, float b, float c) : x(a), y(b), z(c) {}
    Vector3 operator+(Vector3 v) const { return {x + v.x, y + v.y, z + v.z}; }
    Vector3 operator-(Vector3 v) const { return {x - v.x, y - v.y, z - v.z}; }
    Vector3 operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
    static Vector3 zero() { return {}; }
};
}

#include "NativeMoveSplineFlag.inc"
#include "packet_builder.h"
namespace Movement
{
using Vector3 = G3D::Vector3;
struct Location : Vector3 { float orientation = 0; };
union FacingInfo
{
    struct { float x, y, z; } f;
    uint64 target;
    float angle;
    FacingInfo() : target(0) {}
};
struct MoveSplineInitArgs
{
    std::vector<Vector3> path;
    FacingInfo facing;
    MoveSplineFlag flags;
    uint32 splineId = 42, transportGuid = 0;
    int32 path_Idx_offset = 0;
    float velocity = 10.f;
    bool uninterruptible = false;
};
template<class T> struct Spline
{
    std::vector<Vector3> points;
    std::vector<T> timestamps;
    int32 end = 0;
    bool cyclic = false;
    void Set(MoveSplineInitArgs const& args)
    {
        cyclic = args.flags.cyclic;
        end = int32(args.path.size()) + int32(cyclic);
        points.resize(args.path.size() + 2 + int(cyclic));
        std::copy(args.path.begin(), args.path.end(), points.begin() + 1);
        points[0] = cyclic ? args.path.back() : args.path[0] * 2.f - args.path[1];
        points[args.path.size() + 1] = cyclic ? args.path.front() : args.path.back();
        if (cyclic) points.back() = args.path[1];
        timestamps.assign(end + 1, 0);
        for (int32 i = 2; i <= end; ++i) timestamps[i] = 1 + (i - 1) * 1000;
    }
    bool empty() const { return points.empty(); }
    bool isCyclic() const { return cyclic; }
    int32 first() const { return 1; }
    int32 last() const { return end; }
    size_t getPointCount() const { return points.size(); }
    Vector3 const& getPoint(size_t i) const { return points.at(i); }
    T length() const { return timestamps.at(end); }
    T length(int32 i) const { return timestamps.at(i); }
    T length(int32 a, int32 b) const { return length(b) - length(a); }
    void evaluate_percent(int32 i, float u, Location& point) const
    {
        static_cast<Vector3&>(point) = points.at(i) + (points.at(i + 1) - points.at(i)) * u;
    }
    void evaluate_derivative(int32 i, float, Vector3& tangent) const
    {
        tangent = points.at(i + 1) - points.at(i);
    }
};
class MoveSpline
{
public:
    MoveSpline() { splineflags.done = true; }
    enum UpdateResult { Result_None, Result_Arrived, Result_NextSegment };
    Spline<int32> spline;
    MoveSplineFlag splineflags;
    FacingInfo facing;
    uint32 m_Id = 0, transportGuid = 0, m_lastUpdateMs = 0;
    int32 point_Idx_offset = 0, point_Idx = 1, last_point_sent_Idx = -1, time_passed = 0;
    float m_velocity = 0;
    bool m_uninterruptible = false;
    void init_spline(MoveSplineInitArgs const& args) { spline.Set(args); point_Idx = 1; }
    void Initialize(MoveSplineInitArgs const&);
    int32 UpdateFromTime(uint32, float);
    void _Interrupt() { splineflags.done = true; }
    bool IsUninterruptible() const { return m_uninterruptible; }
    int32 getLastPointSent() const { return last_point_sent_Idx; }
    void setLastPointSent(int32 value) { last_point_sent_Idx = value; }
    int32 currentPathIdx() const { return point_Idx_offset + point_Idx - spline.first() + int(Finalized()); }
    void _Finalize();
    UpdateResult _updateState(int32&);
    Location ComputePosition() const;
    void computeFallElevation(float&) const {}
    bool Initialized() const { return !spline.empty(); }
    bool Finalized() const { return splineflags.done; }
    bool isCyclic() const { return splineflags.cyclic; }
    uint32 GetId() const { return m_Id; }
    uint32 GetTransportGuid() const { return transportGuid; }
    float GetVelocity() const { return m_velocity; }
    MoveSplineFlag GetFlags() const { return splineflags; }
    int32 Duration() const { return spline.length(); }
    int32 timeElapsed() const { return Duration() - time_passed; }
    int32 timePassed() const { return time_passed; }
    int32 next_timestamp() const { return spline.length(point_Idx + 1); }
    int32 segment_time_elapsed() const { return next_timestamp() - time_passed; }
    std::vector<Vector3> const& getPath() const { return spline.points; }
    Vector3 FinalDestination() const { return spline.getPoint(spline.last()); }
#include "NativeSplineAdvance.inc"
};
#include "NativeSplineInitialize.inc"
#include "NativeSplineClock.inc"
#include "NativeSplinePosition.inc"
#include "NativeSplineUpdate.inc"
#include "NativeSplineFinalize.inc"
}
#include "NativeMovementPacketBuilder.inc"

class WorldSession
{
public:
    bool socket = true;
    std::vector<WorldPacket> sent;
    void* GetSocket() { return socket ? this : nullptr; }
    void SendPacket(WorldPacket const* packet) { sent.push_back(*packet); }
};
struct UpdatePacket { int id; };
class UpdateData
{
public:
    std::list<UpdatePacket> m_datas;
    std::set<uint64> m_outOfRangeGUIDs;
    std::vector<WorldPacket> m_postCreatePackets;
    bool failBuild = false;
    void AddPostCreatePacket(WorldPacket packet) { m_postCreatePackets.push_back(std::move(packet)); }
    bool BuildPacket(WorldPacket* packet, UpdatePacket const* update, bool)
    {
        if (failBuild) return false;
        packet->opcode = update ? update->id : 99;
        return true;
    }
    void Send(WorldSession*, bool = false);
    void Clear();
};
#include "NativeMovementUpdateSend.inc"

#include "NativeMotionStates.inc"
class MotionMaster;
class Player;
class Creature;
struct TestMap;
struct Transport
{
    uint32 id = 123;
    uint32 GetGUIDLow() const { return id; }
    uint64 GetPackGUID() const { return id; }
    void CalculatePassengerPosition(float&, float&, float&, float* = nullptr) const {}
};
constexpr uint32 MOVEFLAG_SPLINE_ENABLED = 1, MOVEFLAG_FORWARD = 2, MOVEFLAG_MASK_MOVING = 3;
struct TestMovementInfo
{
    struct TransportPosition : Movement::Location { float o = 0; } transportPos;
    uint32 flags = 0;
    TransportPosition& GetTransportPos() { return transportPos; }
    void RemoveMovementFlag(uint32 mask) { flags &= ~mask; }
};
class Unit
{
public:
    explicit Unit(Movement::MoveSpline* spline = nullptr) : movespline(spline) {}
    Movement::MoveSpline* movespline;
    Transport* transport = nullptr;
    float runSpeed = 7.f;
    bool creature = true;
    uint32 m_stateFlags = 0;
    bool alive = true, inWorld = true, casting = false;
    bool flying = false, randomPointOK = true, rejectLaunch = false;
    uint32 launches = 0;
    Movement::Location position;
    TestMovementInfo m_movementInfo;
    MotionMaster* motion = nullptr;
    uint32 m_motionRealDiff = 0;
    int32 m_splineArrivalIdleMs = -1;
    bool m_hasMotionRealDiff = false;
    std::mutex asyncMovesplineLock;
    Transport* GetTransport() const { return transport; }
    uint64 GetPackGUID() const { return 456; }
    float GetSpeed(int) const { return runSpeed; }
    bool IsCreature() const { return creature; }
    bool IsPlayer() const { return !creature; }
    bool IsInWorld() const { return inWorld; }
    bool IsAlive() const { return alive; }
    bool IsInCombat() const { return false; }
    bool IsMovedByPlayer() const { return !creature; }
    bool IsNoMovementSpellCasted() const { return casting; }
    bool HasUnitState(uint32 mask) const { return (m_stateFlags & mask) != 0; }
    void AddUnitState(uint32 mask) { m_stateFlags |= mask; }
#include "NativeMotionClearState.inc"
    bool IsStopped() const { return !HasUnitState(UNIT_STAT_MOVING); }
    void SetWalk(bool, bool = false) {}
    void RemoveUnitMovementFlag(uint32 mask) { m_movementInfo.RemoveMovementFlag(mask); }
    Player* ToPlayer();
    TestMap* GetMap();
    MotionMaster* GetMotionMaster() { return motion; }
    uint32 GetMotionRealDiff() const { return m_motionRealDiff; }
    int32 GetSplineArrivalIdleMs() const { return m_splineArrivalIdleMs; }
    bool HasMotionRealDiff() const { return m_hasMotionRealDiff; }
    void ClearSplineArrivalIdle() { m_splineArrivalIdleMs = -1; }
    void BeginMotionUpdate(uint32, uint32);
    void EndMotionUpdate();
    void InvalidateMotionTime();
    void UpdateSplineMovement();
    void StopMoving(bool force = false);
    void DisableSpline();
    void SendMovementMessageToSet(WorldPacket, bool) {}
    void BuildSplineMovementUpdate(UpdateData*) const;
};
#include "NativeObserverSplineUpdate.inc"
#include "CreatureRandomMovementCases.inc"

int main()
{
    using namespace Movement;
    TestRandomMovementPauseClock();
    MoveSplineInitArgs args;
    args.path = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}};
    MoveSpline spline;
    Unit fresh{&spline};
    UpdateData empty;
    fresh.BuildSplineMovementUpdate(&empty);
    Check(empty.m_postCreatePackets.empty());
    WorldTimer::now = 1000;
    spline.Initialize(args);
    spline.UpdateFromTime(1400, 1.f); // deferred background update
    spline.UpdateFromTime(1440, 1.f); // foreground logical diff would only be 40
    Check(spline.timePassed() == 440);
    spline.UpdateFromTime(5000, 1.f); // finish without replaying AI ticks
    Check(spline.Finalized() && spline.timePassed() == spline.Duration());
    WorldTimer::now = 5000;
    spline.Initialize(args);
    spline.UpdateFromTime(5000, 1.f); // launched during this Unit update
    Check(spline.timePassed() == 0);
    spline.UpdateFromTime(5100, 0.5f);
    Check(spline.timePassed() == 50);
    WorldTimer::now = UINT32_MAX - 100;
    spline.Initialize(args);
    spline.UpdateFromTime(49, 1.f);
    Check(spline.timePassed() == 150);

    args.flags.cyclic = true;
    WorldTimer::now = 1000;
    spline.Initialize(args);
    spline.UpdateFromTime(1000 + 1000 * spline.Duration() + 250, 1.f);
    Check(!spline.Finalized() && spline.timePassed() == 250);
    args.flags.cyclic = false;

    WorldTimer::now = 1000;
    spline.Initialize(args);
    Unit unit{&spline};
    WorldTimer::now = 1250; // visibility runs before the creature update
    UpdateData data;
    unit.BuildSplineMovementUpdate(&data);
    Check(spline.timePassed() == 0 && spline.last_point_sent_Idx == -1);
    Check(data.m_postCreatePackets.size() == 1);
    auto const& packet = data.m_postCreatePackets.front();
    Check(packet.opcode == SMSG_MONSTER_MOVE);
    Check(Near(packet.Read<float>(8), 10.f * 250.f / 1001.f));
    Check(packet.Read<uint32>(8 + 21) == 1751);
    Check(packet.Read<uint32>(8 + 25) == 2);
    Check(Near(packet.Read<float>(8 + 29), 10.f));
    Check(Near(packet.Read<float>(8 + 33), 10.f));

    data.m_datas = {{101}, {102}};
    WorldSession session;
    data.Send(&session);
    Check(session.sent.size() == 3 && session.sent[0].opcode == 101 &&
        session.sent[1].opcode == 102 && session.sent[2].opcode == SMSG_MONSTER_MOVE);
    data.Send(&session); // repeated native create delivery retains its replay
    Check(session.sent.size() == 6);
    data.failBuild = true;
    data.Send(&session);
    Check(session.sent.size() == 6); // failed create never releases replay
    session.socket = false;
    data.Send(&session);
    Check(data.m_datas.empty() && data.m_postCreatePackets.empty());

    WorldTimer::now = 4000;
    data.Clear();
    unit.BuildSplineMovementUpdate(&data);
    Check(data.m_postCreatePackets.size() == 1);
    Check(data.m_postCreatePackets[0].Read<uint8>(8 + 16) == 1); // elapsed trajectory stops at endpoint
    Check(spline.timePassed() == 0);

    WorldTimer::now = 1000;
    args.velocity = 100.f;
    args.transportGuid = 123;
    spline.Initialize(args);
    Transport transport;
    unit.transport = &transport;
    WorldTimer::now = 1250;
    data.Clear();
    unit.BuildSplineMovementUpdate(&data);
    Check(data.m_postCreatePackets.size() == 3);
    Check(data.m_postCreatePackets[0].opcode == SMSG_SPLINE_SET_RUN_SPEED);
    Check(Near(data.m_postCreatePackets[0].Read<float>(8), 100.f));
    Check(data.m_postCreatePackets[1].opcode == SMSG_MONSTER_MOVE_TRANSPORT);
    Check(data.m_postCreatePackets[1].Read<uint64>(8) == 123);
    Check(Near(data.m_postCreatePackets[2].Read<float>(8), unit.runSpeed));
    unit.transport = nullptr;
    data.Clear();
    unit.BuildSplineMovementUpdate(&data);
    Check(data.m_postCreatePackets.empty());

    for (uint32 flags : {uint32(MoveSplineFlag::Flying), uint32(MoveSplineFlag::Cyclic), uint32(MoveSplineFlag::Falling)})
    {
        args.flags = MoveSplineFlag(flags);
        args.transportGuid = 0;
        spline.Initialize(args);
        data.Clear();
        unit.BuildSplineMovementUpdate(&data);
        Check(data.m_postCreatePackets.empty());
    }

    args.flags = MoveSplineFlag();
    args.path.clear();
    for (int i = 0; i < 14; ++i) args.path.emplace_back(float(i), float(i % 2), 0);
    args.path_Idx_offset = 50;
    WorldTimer::now = 1000;
    spline.Initialize(args);
    spline.UpdateFromTime(6200, 1.f);
    sWorld.maxPoints = 5;
    WorldPacket suffix(SMSG_MONSTER_MOVE);
    int32 const lastSent = PacketBuilder::WriteMonsterMove(spline, suffix);
    Check(lastSent == 60); // virtual-point index converted to native path index
    Check(suffix.Read<uint32>(21) == 4801);
    Check(suffix.Read<uint32>(25) == 5);
    Check(Near(suffix.Read<float>(29), 10.f));
    spline.UpdateFromTime(20000, 1.f);
    WorldPacket stop;
    Check(PacketBuilder::WriteMonsterMove(spline, stop) == -1);
    Check(stop.Read<uint8>(16) == 1 && Near(stop.Read<float>(0), 13.f));
    std::cout << "PASS: native spline clock, foreground transition, wrap, replay order, transport, speed and linear continuation\n";
}

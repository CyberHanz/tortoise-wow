#ifndef GAME_GO_LOOT_LOCK_DIAG_H
#define GAME_GO_LOOT_LOCK_DIAG_H

#include "Config/Config.h"
#include "Log.h"
#include "ObjectGuid.h"
#include "Opcodes.h"
#include "WorldPacket.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>

// GO_LOOT_LOCK_DIAG_20261115: temporary observation only.
namespace GoLootLockDiag
{
    inline unsigned long long Guid(ObjectGuid guid) { return guid.GetRawValue(); }

    inline uint32 Entry()
    {
        static uint32 const entry = sConfig.GetBoolDefault("GoLootLockDiag.Enable", false)
            ? std::max(0, sConfig.GetIntDefault("GoLootLockDiag.Entry", 3290)) : 0;
        return entry;
    }

    inline bool Matches(ObjectGuid guid)
    {
        uint32 const entry = Entry();
        return entry && guid.IsGameObject() && guid.GetEntry() == entry;
    }

    enum class Budget { History, BotRefusal, PlayerRefusal };

    inline bool Reserve(Budget category = Budget::History)
    {
        using Clock = std::chrono::steady_clock;
        static auto const start = Clock::now();
        static auto const duration = std::chrono::seconds(
            std::clamp(sConfig.GetIntDefault("GoLootLockDiag.Seconds", 600), 1, 3600));
        static uint32 const limit = std::clamp(sConfig.GetIntDefault("GoLootLockDiag.MaxLines", 500), 10, 20000);
        static std::atomic<uint32> history{0};
        static std::atomic<uint32> botRefusals{0};
        static std::atomic<uint32> playerRefusals{0};
        // Bot activity cannot exhaust the reserved real-player refusal snapshots.
        uint32 const budget = category == Budget::History ? limit - 2 * (limit / 10) : limit / 10;
        auto& count = category == Budget::History ? history :
            category == Budget::BotRefusal ? botRefusals : playerRefusals;
        if (count.load(std::memory_order_relaxed) >= budget || Clock::now() - start >= duration)
            return false;
        return count.fetch_add(1, std::memory_order_relaxed) < budget;
    }

    inline std::mutex& OutputMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    template<class... Args>
    void Emit(char const* phase, ObjectGuid go, ObjectGuid actor, uint32 version, char const* format, Args... args)
    {
        using namespace std::chrono;
        auto const timestamp = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
        auto const detail = string_format_depr(format, args...);
        // The shared logger writes its timestamp and body separately.
        std::lock_guard<std::mutex> guard(OutputMutex());
        ::Log::Instance().out(LOG_GO_LOOT_LOCK_DIAG,
            "[GO_LOOT_LOCK_DIAG_20261115] unix_ms=%lld phase=%s entry=%u go=%llu spawn=%u actor=%llu version=%u %s",
            static_cast<long long>(timestamp), phase, go.GetEntry(), Guid(go), go.GetCounter(), Guid(actor), version,
            detail.c_str());
    }

    template<class... Args>
    void Write(char const* phase, ObjectGuid go, ObjectGuid actor, uint32 version, char const* format, Args... args)
    {
        if (Matches(go) && Reserve())
            Emit(phase, go, actor, version, format, args...);
    }

    inline ObjectGuid PacketTarget(WorldPacket const& packet)
    {
        if (!Entry() || packet.GetOpcode() != SMSG_LOOT_RESPONSE || packet.size() < 9)
            return ObjectGuid();
        ObjectGuid const go(packet.read<uint64>(0));
        return Matches(go) ? go : ObjectGuid();
    }

    inline void Packet(char const* phase, ObjectGuid actor, WorldPacket const& packet, int registered = -1)
    {
        ObjectGuid const go = PacketTarget(packet);
        if (!go || !Reserve())
            return;
        int const slots = packet.size() >= 14 ? packet.read<uint8>(13) : -1;
        int const error = packet.size() == 10 && packet.read<uint8>(8) == 0 ? packet.read<uint8>(9) : -1;
        Emit(phase, go, actor, packet.GetLootContextVersion(), "bytes=%zu slots=%d error=%d registered=%d",
            packet.size(), slots, error, registered);
    }
}

#endif

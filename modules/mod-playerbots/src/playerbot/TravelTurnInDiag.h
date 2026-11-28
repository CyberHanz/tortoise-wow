#pragma once

#include <cstdint>
#include <string>

namespace ai
{
    // Diagnostics only. These functions do not decide whether a bot moves.
    inline constexpr uint32 TRAVEL_TURNIN_DIAG_INTERVAL_MS = 10000;

    // Names every group strategy that already makes MoveToTravelTargetAction
    // refuse a non-forced target. Order is follow, stay, wander, guard.
    inline std::string TravelGroupBlockReason(bool follow, bool stay, bool wander, bool guard)
    {
        std::string reason;
        if (follow)
            reason += "follow";
        if (stay)
        {
            if (!reason.empty())
                reason += "+";
            reason += "stay";
        }
        if (wander)
        {
            if (!reason.empty())
                reason += "+";
            reason += "wander";
        }
        if (guard)
        {
            if (!reason.empty())
                reason += "+";
            reason += "guard";
        }
        return reason;
    }

    // Separate throttle slots so one refusal does not hide a different one.
    // active selects the default slot; a known reason replaces it.
    inline uint32 TravelApplyChannel(bool active, std::string const& reason)
    {
        uint32 channel = active ? 5u : 8u;
        if (reason == "empty")
            channel = 6;
        else if (reason == "moved")
            channel = 7;
        else if (reason == "enemy_zone")
            channel = 9;
        else if (reason == "area_level")
            channel = 18;
        else if (reason == "none")
            channel = 19;
        else if (reason == "not_taker")
            channel = 20;
        return channel;
    }

    inline uint32 TravelMoveChannel(std::string const& reason)
    {
        if (reason.rfind("stay", 0) == 0)
            return 11;
        if (reason.rfind("wander", 0) == 0)
            return 12;
        if (reason.rfind("guard", 0) == 0)
            return 13;
        if (reason == "loot")
            return 14;
        if (reason == "loot_pending")
            return 15;
        if (reason == "free_move")
            return 16;
        if (reason == "empty_path")
            return 17;
        return 10;
    }
}

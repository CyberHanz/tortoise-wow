#pragma once
#include "playerbot/strategy/Value.h"
#include <cstdint>
#include <vector>

namespace ai
{
    // GROUP_READY_MANA_WAIT_20261127
    // The group waits for a member to drink/regenerate mana, but not forever:
    // only while that member's mana keeps rising, and at most kMaxWaitMs per
    // episode. A member that stays low (no water, keeps casting, cannot
    // regenerate) blocked the whole group's movement for hours before. Pure
    // rules; the caller keeps one record per low-mana member.
    namespace group_ready_wait
    {
        constexpr float kMinGainPct = 2.0f;           // mana % gain that counts as recovering
        constexpr std::uint32_t kStallMs = 30000;     // no gain for this long: stop waiting
        constexpr std::uint32_t kMaxWaitMs = 120000;  // one low-mana episode never holds the group longer

        struct Wait
        {
            std::uint64_t guid = 0;
            float bestPct = 0.f;
            std::uint32_t startMs = 0;
            std::uint32_t lastGainMs = 0;
            std::uint32_t seenMs = 0;
        };

        // A new low-mana episode for the member.
        inline Wait Start(std::uint64_t guid, float manaPct, std::uint32_t nowMs)
        {
            Wait w;
            w.guid = guid;
            w.bestPct = manaPct;
            w.startMs = nowMs;
            w.lastGainMs = nowMs;
            w.seenMs = nowMs;
            return w;
        }

        // Updates the record with the member's current mana; true while the
        // group should still wait for it.
        inline bool StillWaiting(Wait& w, float manaPct, std::uint32_t nowMs)
        {
            w.seenMs = nowMs;
            if (manaPct >= w.bestPct + kMinGainPct)
            {
                w.bestPct = manaPct;
                w.lastGainMs = nowMs;
            }
            if (std::uint32_t(nowMs - w.startMs) >= kMaxWaitMs)
                return false;
            return std::uint32_t(nowMs - w.lastGainMs) < kStallMs;
        }
    }

    class GroupMembersValue : public ObjectGuidListCalculatedValue
    {
    public:
        GroupMembersValue(PlayerbotAI* ai) : ObjectGuidListCalculatedValue(ai, "group members",2) {}
        virtual std::list<ObjectGuid> Calculate() override;
    };

    class IsFollowingPartyValue : public BoolCalculatedValue
    {
    public:
        IsFollowingPartyValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "following party") {}
        virtual bool Calculate() override;
    };

    class IsNearLeaderValue : public BoolCalculatedValue
    {
    public:
        IsNearLeaderValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "near leader") {}
        virtual bool Calculate() override;
    };

    class GroupBoolCountValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        GroupBoolCountValue(PlayerbotAI* ai) : Uint32CalculatedValue(ai, "group count"), Qualified() {}
        virtual uint32 Calculate() override;
    };
    
    class GroupBoolANDValue : public BoolCalculatedValue, public Qualified
    {
    public:
        GroupBoolANDValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "group bool and"), Qualified() {}
        virtual bool Calculate() override;
    };

    class GroupBoolORValue : public BoolCalculatedValue, public Qualified
    {
    public:
        GroupBoolORValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "group bool or"), Qualified() {}
        virtual bool Calculate() override;
    };

    class GroupReadyValue : public BoolCalculatedValue, public Qualified
    {
    public:
        GroupReadyValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "group ready", 2), Qualified() {}
        virtual bool Calculate() override;

    private:
        // GROUP_READY_MANA_WAIT_20261127: one record per member currently
        // below medium mana. Owned by this bot's value (own update only).
        std::vector<group_ready_wait::Wait> manaWaits;
    };
}

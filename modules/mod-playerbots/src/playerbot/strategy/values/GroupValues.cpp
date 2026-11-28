
#include "playerbot/playerbot.h"
#include "GroupValues.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/TravelMgr.h"
#include <algorithm>

using namespace ai;

std::list<ObjectGuid> GroupMembersValue::Calculate()
{
    std::list<ObjectGuid> members;

    Group* group = bot->GetGroup();
    if (group)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            members.push_back(ref->getSource()->GetObjectGuid());
        }
    }
    else
        members.push_back(bot->GetObjectGuid());

    return members;
}


bool IsFollowingPartyValue::Calculate()
{
    if (ai->GetGroupMaster() == bot)
        return true;

    if (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
        ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT))
        return true;

    return false;
}

bool IsNearLeaderValue::Calculate()
{
    Player* groupMaster = ai->GetGroupMaster();

    if (!groupMaster)
        return false;

    if (groupMaster == bot)
        return true;

    return sServerFacade.GetDistance2d(bot, ai->GetGroupMaster()) < sPlayerbotAIConfig.reactDistance;
}

uint32 GroupBoolCountValue::Calculate()
{
    uint32 count = 0;

    for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
    {
        Player* player = sObjectMgr.GetPlayer(guid);

        if (!player)
            continue;

        if (!ai->IsSafe(player))
            continue;

        if (!GetBotAI(player))
            continue;

        if (PAI_VALUE2(bool, "and", getQualifier()))
            return count++;
    }

    return count;
};

bool GroupBoolANDValue::Calculate()
{
    for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
    {
        Player* player = sObjectMgr.GetPlayer(guid);

        if (!player)
            continue;

        if (!ai->IsSafe(player))
            continue;

        if (!GetBotAI(player))
            continue;

        if (!PAI_VALUE2(bool,"and", getQualifier()))
            return false;
    }

    return true;
};

bool GroupBoolORValue::Calculate()
{
    for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
    {
        Player* player = sObjectMgr.GetPlayer(guid);

        if (!player)
            continue;

        if (!ai->IsSafe(player))
            continue;

        if (!GetBotAI(player))
            continue;

        if (PAI_VALUE2(bool, "and", getQualifier()))
            return true;
    }

    return false;
};

bool GroupReadyValue::Calculate()
{
    bool inDungeon = bot->GetMap()->Instanceable();
    uint32 const nowMs = WorldTimer::getMSTime();
    bool ready = true;

    for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
    {
        Player* member = sObjectMgr.GetPlayer(guid);

        if (!member)
            continue;

        if (inDungeon) // In dungeons all following members need to be alive before continuing.
        {
            PlayerbotAI* memberAi = GetBotAI(member);

            bool isFollowing = memberAi
                ? (memberAi->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
                    memberAi->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT))
                : true;

            if (!member->IsAlive() && isFollowing)
                return false;
        }
        // MAP_AWARE_DISTANCE_20261127: only members on this bot's own map
        // instance are waited for (a 2D distance to a member elsewhere mixes
        // two maps' coordinates, and nobody here can follow it anyway).
        if (member->GetMapId() != bot->GetMapId() || member->GetInstanceId() != bot->GetInstanceId())
            continue;

        //We only wait for members that are in range otherwise we might be waiting for bots stuck in dead loops forever.
        // MAP_AWARE_DISTANCE_20261127: measured from the master when it is on
        // this map instance, else from this bot (the old 2D distance to a
        // master on another map was meaningless).
        Player* const groupMaster = ai->GetGroupMaster();
        Player* const rangeCenter = groupMaster && groupMaster->GetMapId() == member->GetMapId() &&
            groupMaster->GetInstanceId() == member->GetInstanceId() ? groupMaster : bot;
        if (groupMaster && sServerFacade.GetDistance2d(member, rangeCenter) > sPlayerbotAIConfig.sightDistance)
            continue;        

        bool hasAttackers = AI_VALUE_LAZY(bool, "has attackers") || AI_VALUE_LAZY(bool, "has enemy player targets") || AI_VALUE_LAZY(Unit*, "dps target");

        //Wait for members to recover health/mana.
        if (hasAttackers && member->GetHealthPercent() < sPlayerbotAIConfig.almostFullHealth && !member->IsInCombat())
            return false;

        if (!member->GetPower(POWER_MANA) || !member->GetMaxPower(POWER_MANA))
            continue;

        float mana = (static_cast<float> (member->GetPower(POWER_MANA)) / member->GetMaxPower(POWER_MANA)) * 100;

        if (mana < sPlayerbotAIConfig.mediumMana && !member->IsInCombat())
        {
            // GROUP_READY_MANA_WAIT_20261127: wait while it recovers, bounded.
            uint64 const raw = guid.GetRawValue();
            auto wait = std::find_if(manaWaits.begin(), manaWaits.end(),
                [raw](group_ready_wait::Wait const& w) { return w.guid == raw; });
            if (wait == manaWaits.end())
            {
                manaWaits.push_back(group_ready_wait::Start(raw, mana, nowMs));
                ready = false;
            }
            else if (group_ready_wait::StillWaiting(*wait, mana, nowMs))
                ready = false;
        }
        else
        {
            // Recovered (or in combat): the next low-mana episode starts fresh.
            uint64 const raw = guid.GetRawValue();
            manaWaits.erase(std::remove_if(manaWaits.begin(), manaWaits.end(),
                [raw](group_ready_wait::Wait const& w) { return w.guid == raw; }), manaWaits.end());
        }
    }

    // Records of members no longer seen low (left the group, other map,
    // out of range) are dropped after a while, so the list stays small.
    manaWaits.erase(std::remove_if(manaWaits.begin(), manaWaits.end(),
        [nowMs](group_ready_wait::Wait const& w) { return uint32(nowMs - w.seenMs) > group_ready_wait::kMaxWaitMs; }), manaWaits.end());

    return ready;
};
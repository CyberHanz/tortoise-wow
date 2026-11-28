#ifndef MANGOS_GROUP_OBJECTIVE_PROGRESS_WIRING_H
#define MANGOS_GROUP_OBJECTIVE_PROGRESS_WIRING_H

// GROUP_OBJECTIVE_PROGRESS_20261121: server side of GroupObjectiveProgress.h.
// Read-only on quest status; called from the bot's own AI update on its map
// thread.

#include "playerbot/GroupObjectiveProgress.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "Objects/Player.h"
#include "Group/Group.h"
#include "Maps/Map.h"

namespace ai
{
namespace group_objective_progress
{
    // The bot, then its group members on the bot's map within reactDistance.
    // Map::GetPlayer returns only in-world players of this map, so no member
    // on another map (or logging out there) is read.
    template <class Fn>
    inline void ForEachNearMember(Player* bot, Fn&& fn)
    {
        if (!bot)
            return;
        fn(bot);

        Group* const group = bot->GetGroup();
        Map* const map = bot->IsInWorld() ? bot->GetMap() : nullptr;
        if (!group || !map)
            return;

        float const range = sPlayerbotAIConfig.reactDistance;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
        {
            if (slot.guid == bot->GetObjectGuid())
                continue;
            Player* const member = map->GetPlayer(slot.guid);
            if (member && bot->IsWithinDistInMap(member, range))
                fn(member);
        }
    }

    inline Snapshot TakeSnapshot(Player* bot, uint32 questId, uint8 index)
    {
        Snapshot snapshot;
        if (index >= QUEST_OBJECTIVES_COUNT)
            return snapshot;

        ForEachNearMember(bot, [&](Player* member)
        {
            auto const it = member->getQuestStatusMap().find(questId);
            if (it == member->getQuestStatusMap().end() || it->second.m_rewarded)
                return;
            snapshot.push_back({ member->GetObjectGuid().GetRawValue(),
                MemberObjectiveCount(it->second.m_itemcount[index], it->second.m_creatureOrGOcount[index]) });
        });
        return snapshot;
    }

    // started: only a member whose counter of this objective is above zero.
    inline bool AnyNearMemberShort(Player* bot, Quest const* quest, uint8 index, bool started)
    {
        if (!quest || index >= QUEST_OBJECTIVES_COUNT)
            return false;

        bool found = false;
        ForEachNearMember(bot, [&](Player* member)
        {
            if (found)
                return;
            auto const it = member->getQuestStatusMap().find(quest->GetQuestId());
            if (it == member->getQuestStatusMap().end() || it->second.m_rewarded)
                return;
            bool const incomplete = it->second.m_status == QUEST_STATUS_INCOMPLETE;
            uint32 const haveItems = it->second.m_itemcount[index];
            uint32 const haveCredits = it->second.m_creatureOrGOcount[index];
            found = started ?
                MemberStartedShort(incomplete, haveItems, quest->ReqItemCount[index], haveCredits, quest->ReqCreatureOrGOCount[index]) :
                MemberShort(incomplete, haveItems, quest->ReqItemCount[index], haveCredits, quest->ReqCreatureOrGOCount[index]);
        });
        return found;
    }
}
}

#endif

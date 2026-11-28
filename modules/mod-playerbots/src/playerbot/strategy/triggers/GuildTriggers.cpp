
#include "playerbot/playerbot.h"
#include "GuildTriggers.h"
#include "Guild/GuildMgr.h"

using namespace ai;

bool LeaveLargeGuildTrigger::IsActive()
{
    uint32 guildId = bot->GetGuildId();
    if (!guildId)
        return false;

    if (ai->HasActivePlayerMaster())
        return false;

    if (ai->IsAlt())
        return false;

    uint32 members = 0;
    ObjectGuid leaderGuid;

    // Do not keep a raw Guild* on this map-worker thread. GuildMgr keeps
    // the guild alive until this small snapshot has been copied.
    if (!sGuildMgr.GetGuildTriggerSnapshot(guildId, members, leaderGuid))
        return false;

    if (members >= 1000) // Try to prevent guild overflow.
        return true;

    if (!sPlayerbotAIConfig.randomBotGuildNearby)
        return false;

    if (ai->IsInRealGuild())
        return false;

    // The guild snapshot only gives us a GUID. Resolve the leader while
    // holding the global Player holder read-lock for the complete
    // lookup + PlayerbotAI inspection, so logout/delete cannot destroy
    // the Player underneath this worker thread.
    {
        HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());

        auto& players = HashMapHolder<Player>::GetContainer();
        auto itr = players.find(leaderGuid);
        if (itr == players.end())
            return false;

        Player* leader = itr->second;
        if (!leader || !leader->IsInWorld())
            return false;

        PlayerbotAI* leaderAi = GetBotAI(leader);

        // Only leave the guild if we know the leader is a bot.
        if (!leaderAi || leaderAi->IsRealPlayer())
            return false;
    }

    uint32 maxMembers = ai->GetMaxPreferedGuildSize();
    return members > maxMembers;
}


#pragma once
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include <Maps/MoveMap.h>

#include "playerbot/BotSlots.h"
namespace ai
{
    template< typename... Args >
    std::string string_sprintf(const char* format, Args... args) {
        int length = std::snprintf(nullptr, 0, format, args...);
        assert(length >= 0);

        char* buf = new char[length + 1];
        std::snprintf(buf, length + 1, format, args...);

        std::string str(buf);
        delete[] buf;
        return str;
    }

    // Waiting is not being stuck: riding or waiting for a transport, flying a
    // taxi, fishing or another channel, and sitting to eat, drink or rest.
    // Only state the bot already carries is read (the transport leg recorded
    // at boarding and the transport node at the head of its current path), so
    // this costs nothing extra per check.
    inline bool IsWaitingNotStuck(PlayerbotAI* ai, Player* bot)
    {
        if (bot->GetTransport() || bot->IsTaxiFlying())
            return true;

        if (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            return true;

        if (bot->IsAlive() && !bot->IsStandState())
            return true;

        AiObjectContext* context = ai->GetAiObjectContext();
        LastMovement& lastMove = context->GetValue<LastMovement&>("last movement")->Get();
        if (lastMove.lastTransportEntry)
            return true;

        if (!lastMove.lastPath.empty())
        {
            WorldPosition const botPos(bot);
            uint8 checked = 0;
            for (PathNodePoint const& node : lastMove.lastPath.getPath())
            {
                if (++checked > 3)
                    break;
                if (node.type == PathNodeType::NODE_TRANSPORT && node.point.getMapId() == botPos.getMapId() &&
                    node.point.fDist(botPos) < 50.0f)
                    return true;
            }
        }

        return false;
    }

    class MoveStuckTrigger : public Trigger
    {
    public:
        MoveStuckTrigger(PlayerbotAI* ai) : Trigger(ai, "move stuck", 5) {}

        virtual bool IsActive() override
        {
            if (ai->HasActivePlayerMaster())
                return false;

            if (ai->GetGroupMaster() && !GetBotAI(ai->GetGroupMaster()))
                return false;

            if (!ai->AllowActivity(ALL_ACTIVITY))
            {
                RESET_AI_VALUE(WorldPosition, "current position");
                return false;
            }

            // Restart the clock like an inactive bot: the wait is over when
            // the bot moves again, and only time after that can count.
            if (IsWaitingNotStuck(ai, bot))
            {
                RESET_AI_VALUE(WorldPosition, "current position");
                return false;
            }

            WorldPosition botPos(bot);

            uint32 timeSinceLastMove = AI_VALUE2(uint32, "time since last change", "current position");

            if(timeSinceLastMove > 5 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Position did not change for " + std::to_string(timeSinceLastMove) + " seconds.", "debug stuck");

                return true;
            }

            uint32 distanceMoved = AI_VALUE2(uint32, "distance moved since", 10 * MINUTE);

            if (distanceMoved > 0 && distanceMoved < 50.0f)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Only moved " + std::to_string(distanceMoved) + " yards in the last 10 minutes.", "debug stuck");

                return true;
            }

            return false;
        }
    };

    class MoveLongStuckTrigger : public Trigger
    {
    public:
        MoveLongStuckTrigger(PlayerbotAI* ai) : Trigger(ai, "move long stuck", 5) {}

        virtual bool IsActive() override
        {
            if (ai->HasActivePlayerMaster())
                return false;

            if (ai->GetGroupMaster() && !GetBotAI(ai->GetGroupMaster()))
                return false;

            if (!ai->AllowActivity(ALL_ACTIVITY))
            {
                RESET_AI_VALUE(WorldPosition, "current position");
                RESET_AI_VALUE(uint32, "experience");
                return false;
            }

            // Same as MoveStuckTrigger. The invalid/unloaded grid checks below
            // are skipped while waiting too: a bot riding a transport is
            // carried by it, not stuck in an unloaded grid.
            if (IsWaitingNotStuck(ai, bot))
            {
                RESET_AI_VALUE(WorldPosition, "current position");
                RESET_AI_VALUE(uint32, "experience");
                return false;
            }

            WorldPosition botPos(bot);

            // Penqle has no GetCurrentCell; use the bot's WorldPosition instead.
            Cell cell{}; (void)cell;

            GridPair grid = botPos.getGridPair();

            if (grid.x_coord < 0 || grid.x_coord >= MAX_NUMBER_OF_GRIDS)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In invalid grid" + std::to_string(grid.x_coord) + "," + std::to_string(grid.y_coord), "debug stuck");

                return true;
            }

            if (grid.y_coord < 0 || grid.y_coord >= MAX_NUMBER_OF_GRIDS)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In invalid grid" + std::to_string(grid.x_coord) + "," + std::to_string(grid.y_coord), "debug stuck");

                return true;
            }

#ifdef MANGOSBOT_TWO
            if (cell.GridX() > 0 && cell.GridY() > 0 && !MMAP::MMapFactory::createOrGetMMapManager()->IsMMapTileLoaded(botPos.getMapId(), 0, cell.GridX(), cell.GridY()) && !MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), botPos.getMapId(), 0, cell.GridX(), cell.GridY(), 0))
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In unloaded grid" + std::to_string(grid.x_coord) + "," + std::to_string(grid.y_coord), "debug stuck");

                return true;
            }
#else
            if (cell.GridX() > 0 && cell.GridY() > 0 && !MMAP::MMapFactory::createOrGetMMapManager()->IsMMapIsLoaded(botPos.getMapId(), cell.GridX(), cell.GridY()) 
                && !MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), botPos.getMapId(), cell.GridX(), cell.GridY()))
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In unloaded grid" + std::to_string(grid.x_coord) + "," + std::to_string(grid.y_coord), "debug stuck");

                return true;
            }
#endif

            uint32 timeSinceLastMove = AI_VALUE2(uint32, "time since last change", "current position");

            if (timeSinceLastMove > 10 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Position did not change for " + std::to_string(timeSinceLastMove) + " seconds.", "debug stuck");

                return true;
            }

            uint32 timeSinceLastXp = AI_VALUE2(uint32, "time since last change", "experience");

            if (timeSinceLastXp < 15 * MINUTE)
                return false;

            uint32 distanceMoved = AI_VALUE2(uint32, "distance moved since", 15 * MINUTE);

            if (distanceMoved > 0 && distanceMoved < 50.0f)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Only moved " + std::to_string(distanceMoved) + " yards in the last 10 minutes.", "debug stuck");

                return true;
            }

            return false;
        }
    };

    class CombatStuckTrigger : public Trigger
    {
    public:
        CombatStuckTrigger(PlayerbotAI* ai) : Trigger(ai, "combat stuck", 5) {}

        virtual bool IsActive() override
        {
            if (ai->GetState() != BotState::BOT_STATE_COMBAT)
                return false;

            if (ai->HasActivePlayerMaster())
                return false;

            if (ai->GetGroupMaster() && !GetBotAI(ai->GetGroupMaster()))
                return false;

            if (!ai->AllowActivity(ALL_ACTIVITY))
                return false;

            WorldPosition botPos(bot);

            uint32 timeSinceCombatChange = AI_VALUE2(uint32, "time since last change", "combat::self target");
           
            if (timeSinceCombatChange > 5 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Combat did not change for " + std::to_string(timeSinceCombatChange) + " seconds.", "debug stuck");

                return true;
            }

            // startTime is when the duel started (0 while it is only requested).
            // This used to read startTime - time(0), which is never positive.
            if (bot->m_duel && bot->m_duel->startTime != 0 && time(0) - bot->m_duel->startTime > 15 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In Duel for " + std::to_string(time(0) - bot->m_duel->startTime) + " seconds.", "debug stuck");

                return true;
            }

            return false;
        }
    };

    class CombatLongStuckTrigger : public Trigger
    {
    public:
        CombatLongStuckTrigger(PlayerbotAI* ai) : Trigger(ai, "combat long stuck", 5) {}

        virtual bool IsActive() override
        {
            if (ai->GetState() != BotState::BOT_STATE_COMBAT)
                return false;

            if (ai->HasActivePlayerMaster())
                return false;

            if (ai->GetGroupMaster() && !GetBotAI(ai->GetGroupMaster()))
                return false;

            if (!ai->AllowActivity(ALL_ACTIVITY))
                return false;

            WorldPosition botPos(bot);

            uint32 timeSinceCombatChange = AI_VALUE2(uint32, "time since last change", "combat::self target");

            if (timeSinceCombatChange > 15 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: Combat did not change for " + std::to_string(timeSinceCombatChange) + " seconds.", "debug stuck");

                return true;
            }

            // startTime is when the duel started (0 while it is only requested).
            // This used to read startTime - time(0), which is never positive.
            if (bot->m_duel && bot->m_duel->startTime != 0 && time(0) - bot->m_duel->startTime > 15 * MINUTE)
            {
                ai->TellDebug(ai->GetMaster(), "Stuck: In Duel for " + std::to_string(time(0) - bot->m_duel->startTime) + " seconds.", "debug stuck");

                return true;
            }

            return false;
        }
    };

    class LeaderIsAfkTrigger : public Trigger
    {
    public:
        LeaderIsAfkTrigger(PlayerbotAI* ai) : Trigger(ai, "leader is afk", 10) {}

        virtual bool IsActive() override
        {
            if (ai->HasRealPlayerMaster())
                return false;

            if (Group* group = bot->GetGroup())
            {
                Player* leader = sObjectMgr.GetPlayer(group->GetLeaderGuid(), true);
                if (!leader)
                    return false;

                return leader->isAFK();
            }

            return false;
        }
    };
}


#include "playerbot/playerbot.h"
#include "MoveToTravelTargetAction.h"
#include "playerbot/strategy/values/MaintenanceValues.h" // GROUP_TRAVEL_SHARE_20261127: UnitOnOtherMap
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/TravelTurnInDiag.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/LootObjectStack.h"
#include "Maps/PathFinder.h"
#include "playerbot/NpcLosFix.h" // NPC_LOS_FIX_20261101
#include "playerbot/TravelMgr.h"
#include "playerbot/ResurrectionSickness.h" // RESURRECTION_SICKNESS_WAIT_20261121
#include "playerbot/strategy/values/DeadValues.h"
#include "playerbot/TravelMovePolicy.h" // TRAVEL_COOLDOWN_STUCK_FIX_20261121
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "StableTargetPosition.h"
#include "playerbot/QuestGoTravel.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "EnvHazardEndpoint.h" // ENV_HAZARD_ENDPOINT_20261020
#include "playerbot/DeeprunTransitionDiag.h" // TEMP DRT-DIAG
#include "playerbot/QuestProbeDiag.h"
#include "playerbot/strategy/actions/UseItemAction.h"
#include "playerbot/GuidPosition.h"
#include "playerbot/ExplorationQuestTravel.h" // EXPLORATION_AT_GENERIC_20261106
#include <iomanip>
#include <cstdio> // QUEST_ITEM_CAST_STOP_20261122

using namespace ai;

namespace
{
    // TRAVEL_STEP_DIAG_20261015: records why isUseful() refused (focus bots
    // only) and returns false, so every refusal keeps its native result.
    bool MttUseless(Player* bot, bool diag, char const* reason)
    {
        if (diag)
            QuestLevelingDiag::NoteMttUseless(bot, reason);

        // TEMP DRT-DIAG: why the travel move action does not run (log only).
        if (drtdiag::Active(bot))
        {
            uint32 code = 2166136261u; // FNV-1a over the reason literal
            for (char const* c = reason; *c; ++c)
                code = (code ^ uint32(uint8(*c))) * 16777619u;
            if (drtdiag::Allow(bot, drtdiag::EV_TRAVEL_USELESS, drtdiag::STEADY_INTERVAL_MS, code))
                drtdiag::Out(bot, "travel_useless", "TRAVEL_ACTION_NOT_RUN", "reason=%s", reason);
        }
        return false;
    }
}

bool MoveToTravelTargetAction::Execute(Event& event)
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    bool const diag = QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()); // TRAVEL_STEP_DIAG_20261015

    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_READY)
    {
        ai->TellDebug(ai->GetMaster(), "The target is ready to travel start now.", "debug travel");
        QuestLevelingDiag::TravelStatusReason why(diag, "move_to_travel_target", "start_travel");
        target->SetStatus(TravelStatus::TRAVEL_STATUS_TRAVEL);
    }

    target->CheckStatus("move_to_travel_target");

    if (target->GetStatus() != TravelStatus::TRAVEL_STATUS_TRAVEL)
    {
        // Native result kept: the action reports success without moving.
        if (diag)
            QuestLevelingDiag::NoteTravelMove(bot, "no_move_status_not_travel",
                target->GetPosition() ? target->Distance(bot) : -1.f, target->GetRetryCount(true));
        return true;
    }

    WorldPosition botLocation(bot);
    WorldPosition location = *target->GetPosition();

    // EXPLORATION_AT_GENERIC_20261106: near an areatrigger destination the
    // move point is the nearest walkable navmesh point inside the trigger
    // volume (the centre may be under ground or off the mesh). Far away the
    // route still aims at the trigger point itself; the lookup needs the
    // nearby tile and is cached per point.
    bool const areaTriggerDest = target->GetDestination() &&
        exploration_quest_travel::IsAreaTriggerQuestEntry(target->GetDestination()->GetEntry());
    if (areaTriggerDest && botLocation.getMapId() == location.getMapId() && botLocation.sqDistance2d(location) < 10000.0f)
        location = target->ExplorationApproachPoint();

    Group* group = bot->GetGroup();
    if (ai->IsGroupLeader() && !urand(0, 1) && !bot->IsInCombat())
    {        
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot)
                continue;

            if (!member->IsAlive())
                continue;

            if (!member->IsMoving())
                continue;

            if (GetBotAI(member) &&
                !(GetBotAI(member)->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || GetBotAI(member)->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)))
                continue;

            WorldPosition memberPos(member);
            WorldPosition targetPos = *target->GetPosition();

            float memberDistance = std::min(botLocation.distance(memberPos), location.distance(memberPos));

            if (memberDistance < 50.0f)
                continue;
            if (memberDistance > sPlayerbotAIConfig.reactDistance * 20)
                continue;

           // float memberAngle = botLocation.getAngleBetween(targetPos, memberPos);

           // if (botLocation.getMapId() == targetPos.getMapId() && botLocation.getMapId() == memberPos.getMapId() && memberAngle < M_PI_F / 2) //We are heading that direction anyway.
           //     continue;

            if (!urand(0, 5))
            {
                std::ostringstream out;
                if ((ai->GetMaster() && !bot->GetGroup()->IsMember(ai->GetMaster()->GetObjectGuid())) || !ai->HasActivePlayerMaster())
                    out << "Waiting a bit for ";
                else
                    out << "Please hurry up ";

                out << member->GetName();

                if (GetBotAI(bot) && !ai->HasActivePlayerMaster())
                {
                    out << " who is " << round(memberDistance) << "y away";
                    if (!memberPos.getAreaName().empty())
                        out << " in " << memberPos.getAreaName();
                }

                ai->TellPlayerNoFacing(GetMaster(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            }

            // Introduce a random delay between 80% and 120% of maxWaitForMove to make waiting more natural
            uint32 randomDelay = sPlayerbotAIConfig.maxWaitForMove * (urand(80, 120) / 100.0f);
            target->SetExpireIn(target->GetTimeLeft() + randomDelay);

            SetDuration(randomDelay);

            if (diag)
            {
                QuestLevelingDiag::NoteTravelMove(bot, "wait_group_member", location.distance(botLocation), target->GetRetryCount(true));
                // JARVEN_DIAG_20261102
                QuestLevelingDiag::LogTravelMoveResult(bot, target, true, "wait_group_member",
                    std::string("member=") + member->GetName() + " member_dist=" + std::to_string(int32(memberDistance)) +
                    " delay_ms=" + std::to_string(randomDelay),
                    location.getX(), location.getY(), location.getZ(), false, false);
            }

            // Occasionally face the member and perform an emote
            if (urand(0, 3) == 0) { // 25% chance to emote
                bot->SetFacingToObject(member);
                uint32 emoteChoice = urand(0, 2);
                switch (emoteChoice) {
                    case 0:
                        bot->HandleEmoteCommand(EMOTE_ONESHOT_POINT);
                        break;
                    case 1:
                        bot->HandleEmoteCommand(EMOTE_ONESHOT_TALK);
                        break;
                    case 2:
                        bot->HandleEmoteCommand(EMOTE_ONESHOT_EXCLAMATION);
                        break;
                }
            }

            return true;
        }
    }

    float x = location.getX();
    float y = location.getY();
    float z = location.getZ();
    float mapId = location.getMapId();
    // NPC_LOS_FIX_20261101: approach point chosen with line of sight.
    bool npcLosChosen = false;
    bool npcLosAtNpc = false;
    float npcLosAngle = 0.0f;

    if (botLocation.getMapId() == location.getMapId() && botLocation.sqDistance2d(location) < 10000.0f)
    {
        float const travelRadius = target->GetDestination()->GetRadiusMin();
        float const useRange = QuestUseRange(bot, target->GetEntry());
        // Inside both the arrival radius and the spell range. scale < 1
        // keeps the point nearer than the distance that starts work.
        float const maxDistance = quest_go_travel::ApproachDistance(travelRadius, useRange, 0.6f);

        // Re-entering this action must keep the same approach point. The old
        // random roll on every evaluation made bots visibly shuttle back and
        // forth around busy destinations instead of ever arriving.
        StableTargetOffset const offset = GetStableTargetOffset(
            bot->GetGUIDLow(), static_cast<uint32>(target->GetEntry()),
            location.getX(), location.getY());
        float const angle = offset.angle;
        float const mod = offset.scale;

        // EXPLORATION_AT_GENERIC_20261106: the areatrigger approach point is
        // already inside the volume; a ring offset could leave it.
        if (!areaTriggerDest)
        {
            x += cos(angle) * maxDistance * mod;
            y += sin(angle) * maxDistance * mod;
        }

        // NPC_LOS_FIX_20261101: the approach point must see the NPC and walk
        // to it directly (not from behind a wall); else another angle, else
        // the NPC position. Quest item use (useRange) is unchanged.
        if (useRange <= 0.0f && npc_los_fix::IsNpcInteractionDestination(target->GetDestination()) &&
            npc_los_fix::Applies(ai, bot))
        {
            float lx, ly, lz, la;
            bool atNpc = false;
            npc_los_fix::ChooseApproach(bot, m_npcLosCache, static_cast<uint32>(target->GetEntry()),
                location.getX(), location.getY(), location.getZ(), angle, maxDistance * mod,
                lx, ly, lz, la, atNpc);
            x = lx; y = ly; z = lz;
            npcLosAngle = la;
            npcLosAtNpc = atNpc;
            npcLosChosen = true;
        }

        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "Moving to ";
            out << target->GetDestination()->GetTitle();
            if (!(*target->GetPosition() == WorldPosition()))
            {
                out << " at " << uint32(target->GetPosition()->distance(bot)) << "y";
            }
            if (target->GetStatus() != TravelStatus::TRAVEL_STATUS_EXPIRED)
                out << " for " << (target->GetTimeLeft() / 1000) << "s";
            if (target->GetRetryCount(true))
                out << " (move retry: " << target->GetRetryCount(true) << ")";
            else if (target->GetRetryCount(false))
                out << " (retry: " << target->GetRetryCount(false) << ")";
            ai->TellPlayerNoFacing(GetMaster(), out);
        }
    }

    // ENV_HAZARD_ENDPOINT_20261020: the final end point, for both branches
    // above (stable offset inside 100 yd, exact destination point beyond),
    // stays out of harmful traps and the bot's hazard memory, within the
    // destination radius. Off / nothing near / already safe: unchanged.
    // NPC_LOS_FIX_20261101: the NPC position fallback stays as is.
    if (env_hazard::Enabled() && botLocation.getMapId() == location.getMapId() && !npcLosAtNpc)
    {
        float const ringRadius = quest_go_travel::ApproachDistance(
            target->GetDestination()->GetRadiusMin(), QuestUseRange(bot, target->GetEntry()), 0.6f);
        StableTargetOffset const hzOffset = GetStableTargetOffset(
            bot->GetGUIDLow(), static_cast<uint32>(target->GetEntry()),
            location.getX(), location.getY());
        env_hazard::Point const hzCenter = { location.getX(), location.getY(), location.getZ() };
        env_hazard::Point const hzNative = { x, y, z };
        uint64 const hzKey = (uint64(uint32(target->GetEntry())) << 2) | 1u;
        float hx, hy, hz;
        // NPC_LOS_FIX_20261101: ring search starts at the line-of-sight angle.
        float const hzAngle = npcLosChosen ? npcLosAngle : hzOffset.angle;
        if (env_hazard::AdjustEndPoint(bot, AI_VALUE(std::list<HazardPosition>, "hazards"), m_envHazardCache,
            hzKey, hzCenter, hzNative, hzAngle, ringRadius * hzOffset.scale, ringRadius, hx, hy, hz))
        {
            x = hx; y = hy; z = hz;
        }
    }

    if (diag)
        QuestLevelingDiag::NoteMoveTo2(bot, nullptr); // JARVEN_DIAG_20261102: clear
    playerDirectedMovement = target->IsPlayerTravelOrder();
    bool canMove = MoveTo(mapId, x, y, z, false, false);

    if (!canMove)
    {
        float const attemptDistance = target->GetPosition() ? target->Distance(bot) : -1.f;
        if (!target->NoteMoveProgress(attemptDistance))
            target->IncRetry(true);

        if (target->IsMaxRetry(true))
        {
            // TRAVEL_COOLDOWN_STUCK_FIX_20261121: expire only when memory
            // recorded the failure. Otherwise keep COOLDOWN as the throttle
            // (forced / group-copy / real-master / unrecorded non-quest).
            QuestLevelingDiag::TravelStatusReason why(diag, "move_to_travel_target", "move_retry_max",
                diag ? "move_retry=" + std::to_string(target->GetRetryCount(true)) : std::string());
            // QUEST_TRAVEL_RECOVERY_20261016: repeated MoveTo failures on this
            // destination are a real route failure (a successful MoveTo resets
            // the count, see below). Counted before forced is cleared, so a
            // forced trip is never remembered against the bot.
            bool const remembered = target->NoteQuestTravelFailure(
                quest_travel_recovery::Failure::Unreachable, "unreachable");
            if (RouteFailureShouldExpire(true, remembered))
            {
                ai->TellDebug(ai->GetMaster(), "The target expired because we failed to move to it a few times in a row.", "debug travel");
                target->SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
            }
            else
            {
                ai->TellDebug(ai->GetMaster(), "The target is cooling down because we failed to move to it a few times in a row.", "debug travel");
                target->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
            }
            target->SetForced(false);
            if (auto* questDest = dynamic_cast<QuestTravelDestination*>(target->GetDestination()))
                quest_probe::Note(bot, questDest->GetQuestId(), quest_probe::MoveStop,
                    target->GetPosition() ? target->Distance(bot) : -1.f, questDest->GetEntry(),
                    "MoveToTravelTarget");
        }
    }
    else
        // A successful movement command proves the route is making progress;
        // do not carry failures from an older route leg into this one.
        target->SetRetry(true);

    // TEMP DRT-DIAG: move result and retry counter after the (unchanged)
    // bookkeeping above. COOLDOWN here means the retry limit was just hit.
    if (drtdiag::Active(bot))
    {
        uint32 const retry = target->GetRetryCount(true);
        uint32 const status = uint32(target->GetStatus());
        bool const cooldown = target->GetStatus() == TravelStatus::TRAVEL_STATUS_COOLDOWN;
        uint32 const code = canMove ? 1000u + status : retry * 16u + status;
        if (drtdiag::Allow(bot, drtdiag::EV_TRAVEL, drtdiag::STEADY_INTERVAL_MS, code))
            drtdiag::Out(bot, "travel_move", canMove ? "MOVE_OK" : (cooldown ? "TRAVEL_COOLDOWN" : "MOVE_FAILED"),
                "can_move=%u move_retry=%u max_retry=%u status=%u forced=%u target=%u:%.2f,%.2f,%.2f",
                unsigned(canMove), retry, unsigned(target->IsMaxRetry(true)), status,
                unsigned(target->IsForced()), uint32(mapId), x, y, z);
    }

    // TRAVEL_STEP_DIAG_20261015: dist is to the approach point given to MoveTo.
    if (diag)
    {
        QuestLevelingDiag::NoteTravelMove(bot, canMove ? "move_ok" : "move_failed",
            botLocation.distance(WorldPosition(uint32(mapId), x, y, z)), target->GetRetryCount(true));
        // JARVEN_DIAG_20261102: MoveTo2 return point, approach point, LOS, path probe.
        QuestLevelingDiag::LogTravelMoveResult(bot, target, canMove, nullptr, std::string(),
            x, y, z, npcLosChosen, npcLosAtNpc);
    }

    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        WorldPosition* pos = target->GetPosition();
        GuidPosition* guidP = dynamic_cast<GuidPosition*>(pos);

        std::string name = (guidP && guidP->GetWorldObject(bot->GetInstanceId())) ? chat->formatWorldobject(guidP->GetWorldObject(bot->GetInstanceId())) : "travel target";

        if (mapId == bot->GetMapId())
        {
            ai->Poi(x, y, name);
        }
        else
        {
            LastMovement& lastMove = *context->GetValue<LastMovement&>("last movement");
            if (!lastMove.lastPath.empty() && lastMove.lastPath.getBack().distance(location) < 20.0f)
            {
                for (auto& p : lastMove.lastPath.getPointPath())
                {
                    if (p.getMapId() == bot->GetMapId())
                        ai->Poi(p.getX(), p.getY(), name);
                }
            }
        }
    }
     
    return canMove;
}

bool MoveToTravelTargetAction::isUseful()
{
    bool const diag = QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()); // TRAVEL_STEP_DIAG_20261015

    // SICKNESS_GRAVEYARD_HOLD_20261121: every purpose, including one that was
    // already TRAVEL or WORK. A refusal does not cancel a spline by itself.
    if (ResurrectionSicknessBlocksActivity(bot))
    {
        if (resurrection_sickness::VoluntaryMoveSuppressed(true, bot->IsInCombat(),
                !AI_VALUE(std::list<ObjectGuid>, "attackers targeting me").empty()))
        {
            MotionMaster* motion = bot->GetMotionMaster();
            if (motion && motion->GetCurrentMovementGeneratorType() != IDLE_MOTION_TYPE)
                ai->StopMoving();
        }
        return MttUseless(bot, diag, "resurrection_sickness");
    }

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return MttUseless(bot, diag, "activity_not_allowed");

    bool const classTrainerTravel = AI_VALUE(bool, "class trainer travel");
    TravelTarget* ownTravelTarget = AI_VALUE(TravelTarget*, "travel target");

    // At the NPC the rpg trainer action has to run. Follow stays suppressed
    // because the value remains true through WORK.
    if (classTrainerTravel && ownTravelTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
        return MttUseless(bot, diag, "class_trainer_working");

    if (!classTrainerTravel && !AI_VALUE(bool, "travel target traveling") && ownTravelTarget->GetStatus() != TravelStatus::TRAVEL_STATUS_READY)
        return MttUseless(bot, diag, "not_traveling_or_ready");

    if (bot->IsTaxiFlying())
        return MttUseless(bot, diag, "taxi_flying");

    // Grind movement would otherwise keep this false until the travel clock
    // expires. The class-trainer path replaces that movement.
    if (!classTrainerTravel && MEM_AI_VALUE(WorldPosition, "current position")->LastChangeDelay() < 10)
#ifndef MANGOSBOT_ZERO
        if (bot->IsMovingIgnoreFlying())
            return MttUseless(bot, diag, "moving");
#else
        if (bot->IsMoving())
            return MttUseless(bot, diag, "moving");
#endif

    if (!AI_VALUE(bool, "can move around"))
        return MttUseless(bot, diag, "cannot_move_around");

    TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");

    // GROUP_TRAVEL_SHARE_20261127: a follower whose leader is on another map
    // cannot follow it there; it walks its group copy of the leader's trip
    // itself (the follow / free-move leash below is about the leader's spot,
    // which is unreachable by following). Back on the leader's map the leash
    // applies again and the follower follows as before.
    // Only for a following/wandering bot without a real player master; stay
    // and guard keep the bot where it was told to be.
    bool const crossMapGroupCopy = travelTarget->IsGroupCopy() && bot->GetGroup() &&
        !bot->GetGroup()->IsLeader(bot->GetObjectGuid()) && !ai->HasRealPlayerMaster() &&
        (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)) &&
        !ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) && !ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT) &&
        UnitOnOtherMap(bot, ai->GetGroupMaster());

    if (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT))
    {
        auto conditions = travelTarget->GetConditions();
        for (auto& cond : conditions)
        {
            if (cond == "should travel named::guild order")
                return MttUseless(bot, diag, "guild_order_follow");
        }
    }

    if (!classTrainerTravel && !crossMapGroupCopy && bot->GetGroup() && !bot->GetGroup()->IsLeader(bot->GetObjectGuid()))
        if (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
            ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT) ||
            ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) ||
            ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT))
            if (!travelTarget->IsForced())
            {
                std::string const reason = TravelGroupBlockReason(
                    ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT));
                float const dist = travelTarget->GetPosition() ? travelTarget->Distance(bot) : -1.f;
                QuestLevelingDiag::LogTravelMoveTarget(bot, reason.c_str(), dist);
                return MttUseless(bot, diag, "group_member");
            }

    WorldPosition travelPos(*travelTarget->GetPosition());

    if (travelPos.isDungeon() && bot->GetGroup() && bot->GetGroup()->IsLeader(bot->GetObjectGuid()) && sTravelMgr.MapTransDistance(bot, travelPos, true) < sPlayerbotAIConfig.sightDistance && !AI_VALUE2(bool, "group and", "near leader"))
        return MttUseless(bot, diag, "dungeon_wait_group");
     
    // LOOT_PENDING_MOVEMENT_GUARD_20261002
    // Pending attempts are deliberately hidden from "has available loot".
    // Keep voluntary movement stopped until the attempt is resolved/released.
    if (AI_VALUE(LootObjectStack*, "available loot")->IsPendingActive())
    {
        float const dist = travelTarget->GetPosition() ? travelTarget->Distance(bot) : -1.f;
        QuestLevelingDiag::LogTravelMoveTarget(bot, "loot_pending", dist);
        return MttUseless(bot, diag, "loot_pending");
    }

    if (AI_VALUE(bool, "has available loot"))
    {
        LootObject lootObject = AI_VALUE(LootObjectStack*, "available loot")->GetLoot(sPlayerbotAIConfig.lootDistance);
        if (lootObject.IsLootPossible(bot))
        {
            float const dist = travelTarget->GetPosition() ? travelTarget->Distance(bot) : -1.f;
            QuestLevelingDiag::LogTravelMoveTarget(bot, "loot", dist);
            return MttUseless(bot, diag, "loot");
        }
    }

    if (!classTrainerTravel && !crossMapGroupCopy && !travelTarget->IsForced())
        if (!CanFreeMoveValue::CanFreeMoveTo(ai, *travelTarget->GetPosition()))
        {
            float const dist = travelTarget->GetPosition() ? travelTarget->Distance(bot) : -1.f;
            QuestLevelingDiag::LogTravelMoveTarget(bot, "free_move", dist);
            return MttUseless(bot, diag, "free_move");
        }

    return true;
}

bool UseQuestItemAction::Execute(Event& event)
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target || !target->GetPosition())
        return false;

    auto* dest = dynamic_cast<QuestObjectiveTravelDestination*>(target->GetDestination());
    if (!dest)
        return false;

    float const useRange = QuestUseRange(bot, dest->GetEntry());
    if (!(useRange > 0.f))
        return false;

    // QUEST_ITEM_USE_20261122: WORK as before. A group follower (bot leader)
    // may use its item while READY/TRAVEL only inside the use range, and never
    // moves for it: the follow logic keeps the leash. Failed item uses are
    // checked per item below, so another item or kill route remains possible.
    uint32 const questId = dest->GetQuestId();
    uint8 const objective = dest->GetObjective();
    // QUEST_ITEM_KILL_HANDOFF_20261122: the trigger may be cached or this
    // action may be requested directly. Recheck authoritative counters.
    if (!QuestItemUseObjectiveOpen(bot, questId, objective))
        return false;
    bool const work = target->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK;
    float const pointDistance = target->Distance(bot);
    if (!quest_item_use::ItemUseStatusAllowed(work, QuestItemUseGroupFollower(ai), ai->HasRealPlayerMaster(), pointDistance, useRange))
        return false;
    // QUEST_ITEM_CAST_STOP_20261122: combat and a cast in progress (the
    // item's own cast time) are no attempt. A move toward the point still
    // runs; at the use point a moving bot stops first and casts on a later
    // tick (below).
    if (bot->IsInCombat() || bot->IsNonMeleeSpellCasted(false))
        return false;
    bool const moving = quest_item_use::MustStopBeforeCast(sServerFacade.isMoving(bot), !bot->movespline->Finalized());

    WorldPosition const point(*target->GetPosition());
    if (pointDistance > useRange)
    {
        if (!moving && quest_item_use::MayMoveForUse(work))
            MoveTo(point.getMapId(), point.getX(), point.getY(), point.getZ(), false, false);
        return false;
    }

    float const search = useRange + INTERACTION_DISTANCE;
    Unit* unit = nullptr;
    GameObject* go = nullptr;
    int32 const entry = dest->GetEntry();
    // QUEST_ITEM_USE_20261122: only uses that are the whole job at this point
    // are remembered: a gameobject, or a corpse (spell_script_target DEAD).
    // A living creature objective stays a normal kill when no item applies,
    // so its failures never cool the kill down.
    bool const wantsCorpse = entry > 0 && QuestScriptUseWantsCorpse(bot, entry);
    bool const remember = quest_item_use::RememberFailures(entry, wantsCorpse);

    // QUEST_ITEM_CAST_STOP_20261122: the kill objective of this slot is alive
    // and free here (the item summoned it): kill it, no new cast. The trigger
    // is off in this state; this covers a direct call.
    if (QuestItemUseKillFirst(bot, questId, objective, entry, search + quest_item_use::kKillFirstExtraYards))
    {
        if (remember)
            QuestItemUseRecord(bot, questId, objective, 0, quest_item_use::UseReason::SummonAlive, 0, work ? "work" : "follower");
        return false;
    }

    if (entry > 0)
    {
        // A spell_script_target of type DEAD is used on the corpse; living
        // spawns of the entry are killed first.
        if (wantsCorpse)
            unit = bot->FindNearestCreature(uint32(entry), search, false);
        if (!unit)
            unit = bot->FindNearestCreature(uint32(entry), search, true);
    }
    else if (entry < 0)
        go = bot->FindNearestGameObject(quest_go_travel::GameObjectEntryFromSigned(entry), search);

    WorldObject* object = unit ? static_cast<WorldObject*>(unit) : static_cast<WorldObject*>(go);
    if (!object || point.distance(WorldPosition(object)) > search)
    {
        // A bot still walking in may see the target on a later tick.
        if (moving)
            return false;
        // No cast was attempted. Existing destination availability / WORK
        // recovery handles this empty spot; it is not a failure of every
        // item and every other use point belonging to the objective.
        return false;
    }

    if (bot->GetDistance(object) > useRange)
    {
        if (!moving && quest_item_use::MayMoveForUse(work))
            MoveTo(object->GetMapId(), object->GetPositionX(), object->GetPositionY(), object->GetPositionZ(), false, false);
        return false;
    }

    // QUEST_ITEM_CAST_STOP_20261122: in range but still moving (own walk,
    // follow, a spline): stop now, cast on a later tick. Waiting, no strike.
    if (moving)
    {
        ai->StopMoving();
        if (remember)
            QuestItemUseRecord(bot, questId, objective, 0, quest_item_use::UseReason::Moving, 0, work ? "work" : "follower");
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return false;
    }

    UseAction* use = dynamic_cast<UseAction*>(ai->GetAiObjectContext()->GetAction("use"));
    if (!use)
        return false;

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::list<Item*> questItems = AI_VALUE2(std::list<Item*>, "inventory items", "quest");
    GuidPosition objectGuid(object);
    quest_probe::Note(bot, questId, quest_probe::ItemAttempt, bot->GetDistance(object), entry, "use quest item");

    bool used = false;
    uint32 usedItem = 0;
    uint32 triedItem = 0;
    UseAction::ItemUseOutcome outcome;
    quest_item_use::UseReason reason = quest_item_use::UseReason::NoItem;
    // QUEST_ITEM_CAST_STOP_20261122: an item of this quest that the target
    // check refused while it is on its item cooldown is waiting, not missing.
    Quest const* const quest = sObjectMgr.GetQuestTemplate(questId);
    auto questListsItem = [quest](uint32 itemId)
    {
        if (!quest)
            return false;
        if (quest->GetSrcItemId() == itemId)
            return true;
        for (uint32 i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
            if (quest->ReqItemId[i] == itemId)
                return true;
        for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
            if (quest->ReqSourceId[i] == itemId)
                return true;
        return false;
    };
    uint32 coolingItem = 0;
    for (Item* item : questItems)
    {
        if (!item || !item->GetProto())
            continue;
        uint32 const itemId = item->GetProto()->ItemId;
        if (QuestItemUseCoolingDown(bot, questId, objective, itemId))
        {
            if (!coolingItem && questListsItem(itemId))
                coolingItem = itemId;
            continue;
        }
        std::string const qualifier = Qualified::MultiQualify(
            { std::to_string(itemId), objectGuid.to_string() }, ",");
        if (!AI_VALUE2(bool, "can use item on", qualifier))
        {
            if (!coolingItem && questListsItem(itemId) && use->ItemOnCooldown(itemId))
                coolingItem = itemId;
            continue;
        }
        triedItem = itemId;
        used = use->UseCarriedItem(requester, itemId, unit, go);
        outcome = use->LastItemUseOutcome();
        if (used)
        {
            usedItem = itemId;
            reason = quest_item_use::UseReason::Cast;
            break;
        }
        reason = QuestItemUseReasonFor(outcome.itemCooldown, outcome.castResult);
    }

    // Every real item attempt is remembered. No eligible item is not a
    // failed cast; existing WORK recovery handles the unproductive visit.
    // QUEST_ITEM_CAST_STOP_20261122: classified. Cooldown, moving, a running
    // cast and not-ready are waiting; an unfinished earlier cast counts once
    // per kInterruptsPerStrike; only real refusals strike.
    if (!triedItem && coolingItem)
        reason = quest_item_use::UseReason::ItemCooldown;
    uint32 const recordItem = used ? usedItem : (triedItem ? triedItem : coolingItem);
    if (remember && recordItem)
    {
        char extra[48];
        snprintf(extra, sizeof(extra), "spell_result=%d cast_ms=%u", outcome.castResult, outcome.castMs);
        QuestItemUseRecord(bot, questId, objective, recordItem, reason, QuestItemCooldownSeconds(recordItem),
            triedItem ? (work ? "work" : "follower") : "no_usable_item", extra);
    }

    quest_probe::Note(bot, questId, used ? quest_probe::ItemSuccess : quest_probe::ItemFail,
        bot->GetDistance(object), entry, "use quest item");
    // GO_DRY_VISIT_G1_20261024: an item cast on the quest gameobject started;
    // its credit may land after the cast. No-op unless organic own GO work.
    if (used)
        target->NoteQuestGoInteraction();
    if (used)
    {
        // QUEST_ITEM_CAST_STOP_20261122: MoveTo2 leaves this cast running,
        // and the action lasts the whole cast time (was always the global
        // cooldown, so the next move broke a 5 s cast).
        QuestItemCastStarted(bot, outcome.spellId);
        SetDuration(quest_item_use::KeepCastDuration(outcome.castMs, sPlayerbotAIConfig.globalCoolDown));
    }
    else
        SetDuration(sPlayerbotAIConfig.globalCoolDown);
    return used;
}


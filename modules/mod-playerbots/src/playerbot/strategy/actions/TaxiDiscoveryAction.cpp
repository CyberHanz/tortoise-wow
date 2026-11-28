
#include "playerbot/playerbot.h"
#include "TaxiDiscoveryAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/BotDiagnostics.h"

#include <algorithm>

using namespace ai;

namespace
{
    // How long a flight master that could not be reached or learned is left
    // alone after the first failure. Per bot and per taxi node, in the bot's
    // own "manual int" values. Every further failure on the same node doubles
    // it, up to TAXI_DISCOVER_MAX_BACKOFF_SHIFT doublings (10 min .. 160 min),
    // so a bot that stays near an unreachable flight master does not retry
    // it every ten minutes for as long as it quests there.
    constexpr int32 TAXI_DISCOVER_RETRY_SECONDS = 10 * 60;
    constexpr int32 TAXI_DISCOVER_MAX_BACKOFF_SHIFT = 4;
    // Longest detour walk before giving up on one flight master.
    constexpr int32 TAXI_DISCOVER_MAX_WALK_SECONDS = 60;
    // A walk not continued for this long (combat, eating, another action) was
    // interrupted, not slow: its one-minute window starts again.
    constexpr int32 TAXI_DISCOVER_RESUME_GAP_SECONDS = 15;

    std::string FailKey(uint32 node)
    {
        return "taxi discover fail::" + std::to_string(node);
    }

    std::string FailCountKey(uint32 node)
    {
        return "taxi discover fails::" + std::to_string(node);
    }

    int32 RetryAfter(int32 failures)
    {
        int32 const shift = std::min(std::max(failures - 1, 0), TAXI_DISCOVER_MAX_BACKOFF_SHIFT);
        return TAXI_DISCOVER_RETRY_SECONDS << shift;
    }
}

Creature* ai::FindUndiscoveredFlightMaster(PlayerbotAI* ai, uint32* nodeOut)
{
    if (sPlayerbotAIConfig.randomBotTaxiDiscoverDistance <= 0.0f)
        return nullptr;

    Player* bot = ai->GetBot();

    // RandomBotNativeTaxi for every random bot, or TestbotNativeTaxi /
    // organic progression for the TESTBOT population only. The taxi cheat
    // check below stays the authority on whether a bot flies for free.
    if (!sPlayerbotAIConfig.randomBotNativeTaxi &&
        !(bot->GetSession() && sPlayerbotAIConfig.UsesNativeTaxi(bot->GetSession()->GetAccountId())))
        return nullptr;

    if (bot->isTaxiCheater() || !sRandomPlayerbotMgr.IsRandomBot(bot) || ai->HasRealPlayerMaster())
        return nullptr;

    if (!bot->IsAlive() || bot->IsInCombat() || bot->IsTaxiFlying() || bot->GetTransport() || bot->InBattleGround())
        return nullptr;

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return nullptr;

    AiObjectContext* context = ai->GetAiObjectContext();
    float const maxDistance = sPlayerbotAIConfig.randomBotTaxiDiscoverDistance;
    int32 const now = int32(time(nullptr));

    // Cheap pre-check on static DBC data, the same loop the core runs in
    // ObjectMgr::GetNearestTaxiNode: is there a taxi node of this faction on
    // this map, not known yet, near the bot? Almost always no, and then the
    // npc list (a grid search with line-of-sight checks) is never touched.
    // The flight master stands a few yards from its node's coordinates,
    // hence the margin.
    float const nodeRange = maxDistance + 25.0f;
    uint32 const mountIndex = bot->GetTeam() == ALLIANCE ? 1 : 0;
    bool unknownNodeNear = false;

    for (uint32 i = 1; i < sObjectMgr.GetMaxTaxiNodeId() && !unknownNodeNear; ++i)
    {
        // The taximask holds TaxiMaskSize * 32 nodes; one beyond can never be
        // learned (see PlayerbotFactory::Init).
        if (i > TaxiMaskSize * 32)
            break;

        TaxiNodesEntry const* taxiNode = sObjectMgr.GetTaxiNodeEntry(i);
        if (!taxiNode || taxiNode->map_id != bot->GetMapId() || !taxiNode->MountCreatureID[mountIndex])
            continue;

        float const dx = taxiNode->x - bot->GetPositionX();
        float const dy = taxiNode->y - bot->GetPositionY();
        if (dx * dx + dy * dy > nodeRange * nodeRange || std::fabs(taxiNode->z - bot->GetPositionZ()) > 30.0f)
            continue;

        if (!bot->m_taxi.IsTaximaskNodeKnown(i))
            unknownNodeNear = true;
    }

    if (!unknownNodeNear)
        return nullptr;

    Creature* best = nullptr;
    uint32 bestNode = 0;
    float bestDistance = maxDistance;

    for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "nearest npcs"))
    {
        Creature* creature = ai->GetCreature(guid);
        if (!creature || !creature->IsAlive() || !creature->HasFlag(UNIT_NPC_FLAGS, UNIT_NPC_FLAG_FLIGHTMASTER))
            continue;

        if (sServerFacade.IsHostileTo(creature, bot))
            continue;

        float const distance = bot->GetDistance2d(creature);
        if (distance > bestDistance || std::fabs(creature->GetPositionZ() - bot->GetPositionZ()) > 15.0f)
            continue;

        // The node this flight master serves for the bot's faction. 0 when
        // there is none for this faction (the core uses the same lookup).
        uint32 const node = sObjectMgr.GetNearestTaxiNode(creature->GetPositionX(), creature->GetPositionY(),
            creature->GetPositionZ(), creature->GetMapId(), bot->GetTeam());
        if (!node || bot->m_taxi.IsTaximaskNodeKnown(node))
            continue;

        int32 const failedAt = AI_VALUE2(int, "manual int", FailKey(node));
        if (failedAt && now - failedAt < RetryAfter(AI_VALUE2(int, "manual int", FailCountKey(node))))
            continue;

        best = creature;
        bestNode = node;
        bestDistance = distance;
    }

    if (nodeOut)
        *nodeOut = bestNode;

    return best;
}

bool DiscoverFlightMasterAction::Execute(Event& event)
{
    uint32 node = 0;
    Creature* flightMaster = FindUndiscoveredFlightMaster(ai, &node);
    if (!flightMaster)
        return false;

    int32 const now = int32(time(nullptr));
    std::string const startKey = "taxi discover start::" + std::to_string(node);
    std::string const seenKey = "taxi discover seen::" + std::to_string(node);

    // One failure: remember when, count it, and forget the walk window.
    auto fail = [&](char const* result)
    {
        int32 const failures = AI_VALUE2(int, "manual int", FailCountKey(node)) + 1;
        Log::Instance().out(LOG_BOT_DIAG, "[TaxiDiscover] bot=%s guid=%u level=%u node=%u npc=%u result=%s failures=%d retry_in=%d",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), node, flightMaster->GetEntry(), result,
            failures, RetryAfter(failures));
        SET_AI_VALUE2(int, "manual int", FailKey(node), now);
        SET_AI_VALUE2(int, "manual int", FailCountKey(node), failures);
        SET_AI_VALUE2(int, "manual int", startKey, 0);
    };

    // Close enough to talk to: the core decides, as it does for a player.
    if (Creature* npc = bot->GetNPCIfCanInteractWith(flightMaster->GetObjectGuid(), UNIT_NPC_FLAG_FLIGHTMASTER))
    {
        ai->StopMoving();
        bool const learned = bot->GetSession()->SendLearnNewTaxiNode(npc) && bot->m_taxi.IsTaximaskNodeKnown(node);

        if (!learned)
        {
            fail("failed");
            return false;
        }

        Log::Instance().out(LOG_BOT_DIAG, "[TaxiDiscover] bot=%s guid=%u level=%u node=%u npc=%u result=learned",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), node, npc->GetEntry());
        SET_AI_VALUE2(int, "manual int", startKey, 0);
        SET_AI_VALUE2(int, "manual int", FailCountKey(node), 0);
        return true;
    }

    // Give the detour one minute of actual walking. A bot that keeps
    // "moving" without ever reaching the flight master (stuck, a ledge, a
    // closed building) leaves it alone (RetryAfter) and travels on. A walk
    // interrupted by combat or another action starts a fresh window instead
    // of counting the interruption as walking time.
    int32 const startedAt = AI_VALUE2(int, "manual int", startKey);
    int32 const lastSeen = AI_VALUE2(int, "manual int", seenKey);
    SET_AI_VALUE2(int, "manual int", seenKey, now);

    if (!startedAt || now - lastSeen > TAXI_DISCOVER_RESUME_GAP_SECONDS)
        SET_AI_VALUE2(int, "manual int", startKey, now);
    else if (now - startedAt > TAXI_DISCOVER_MAX_WALK_SECONDS)
    {
        fail("timeout");
        return false;
    }

    bool const moved = MoveTo(flightMaster->GetMapId(), flightMaster->GetPositionX(), flightMaster->GetPositionY(),
        flightMaster->GetPositionZ(), false, false);

    if (!moved)
        fail("unreachable");

    return moved;
}

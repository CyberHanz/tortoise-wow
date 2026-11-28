#pragma once

#include <cstdint>

// GOBLIN_GOSSIP_TAXI_20261022: flights that a player starts through an npc's
// gossip menu instead of a flight master.
//
// Blackstone Island (Goblin start) has no flight master. The way off is
// "Gazzik's Flying Machine" (creature 50597, npc_flags 1 = gossip only,
// script npc_flying_machine in src/scripts/miscellaneous/random_scripts_1.cpp):
// its gossip option "Fly to Sparkwater Port." calls ActivateTaxiPathTo(311).
// The way back is "Blackstone Flying Machine" (50598, path 322). Quest 41169
// "Bearer Of Bad News" and its follow-up 41170 use these flights.
//
// The bot uses exactly the player interaction: the core's gossip hello and
// gossip select handlers (WorldSession::HandleGossipHelloOpcode /
// HandleGossipSelectOptionOpcode), so the script itself starts the flight.
// No teleport, no taxi node learned or granted.
//
// All synthetic bots use the native gossip menu for these routes.
//
// Value-only on purpose (no MaNGOS types), see tests/GoblinGossipTaxiTest.js.
namespace ai::gossip_taxi
{
    struct Route
    {
        std::uint32_t taxiPathId;   // TaxiPath.dbc id the script activates
        std::uint32_t npcEntry;     // creature whose gossip starts it, standing at the source taxi node
        char const* name;
        std::uint32_t actionOffset; // Native script's GOSSIP_ACTION_INFO_DEF offset.
    };

    constexpr Route ROUTES[] =
    {
        { 311, 50597, "Gazzik's Flying Machine (Blackstone Island -> Sparkwater Port)", 1 },
        { 322, 50598, "Blackstone Flying Machine (Sparkwater Port -> Blackstone Island)", 2 },
    };

    inline Route const* Find(std::uint32_t taxiPathId)
    {
        for (Route const& route : ROUTES)
            if (route.taxiPathId == taxiPathId)
                return &route;
        return nullptr;
    }

    // The gossip icon of the option to pick (GossipDef.h GOSSIP_ICON_TAXI).
    constexpr std::uint8_t TAXI_ICON = 2;

    // The npc must stand within this distance of the bot for the core's
    // interaction check; the bot walks to the source node first.
    constexpr float NPC_SEARCH_RANGE = 10.0f;

    // Graph nodes are created at the taxi node positions; generateTaxiPaths
    // links two nodes that lie within this range of the path's taxi nodes.
    constexpr float NODE_MATCH_RANGE = 15.0f;

    // ISLAND_EXIT_TAXI_N3_20261025: a gossip flight node that is created at
    // runtime (no travel node within NODE_MATCH_RANGE) sits at the DBC taxi
    // node position. That can hang in the air (Sparkwater Port: DBC z 19.9,
    // ground/navmesh z 5.9), where buildPath's slope check rejects every walk
    // path and the bot lands far below the node. At load the node is put on
    // the surface under it, only when that surface lies clearly below (more
    // than SNAP_MIN_DROP) and the node still matches its taxi node afterwards
    // (drop at most SNAP_MAX_DROP < NODE_MATCH_RANGE), so generateTaxiPaths
    // and the lookups above keep finding it. Water: the surface is the water
    // level when that is above the ground.
    constexpr float SNAP_MIN_DROP = 2.0f;
    constexpr float SNAP_MAX_DROP = NODE_MATCH_RANGE - 0.5f;
    constexpr float INVALID_SURFACE = -100000.0f; // GridMap.h INVALID_HEIGHT

    inline float SnapNodeZ(float nodeZ, float groundZ, float waterZ)
    {
        float surface = groundZ;
        if (waterZ > surface)
            surface = waterZ;
        if (!(surface > INVALID_SURFACE))
            return nodeZ;
        float const drop = nodeZ - surface;
        if (!(drop > SNAP_MIN_DROP && drop <= SNAP_MAX_DROP))
            return nodeZ;
        return surface;
    }

    // SPARKWATER_WALK_N3B_20261025: no walk links are built at load any more.
    // The ISLAND_EXIT_TAXI_N3 loop called buildPath without a unit, and this
    // core's PathFinder(mapId, instanceId) has no owner: every such request is
    // PATHFIND_NOPATH with no points, so it never produced a link (startup:
    // "0 outgoing walk link(s)"). A gossip flight endpoint is reachable on
    // foot only through a stored '(organic walk)' travel node with
    // precomputed walk paths (SQL), which the lookups above reuse. At load the
    // endpoints are only checked and the reason for a missing link is logged.
    //
    // Within this range the nearest ordinary travel node is named in the log
    // line of an endpoint without walk links (diagnostics only).
    constexpr float DIAG_NEAREST_RANGE = 250.0f;

    // Why a gossip flight endpoint cannot be walked to/from (nullptr: fine).
    // runtimeNode: no travel node within NODE_MATCH_RANGE of the taxi node.
    inline char const* EndpointWalkProblem(bool runtimeNode, std::uint32_t walkOut, std::uint32_t walkIn)
    {
        if (walkOut && walkIn)
            return nullptr;
        if (runtimeNode)
            return "no travel node within NODE_MATCH_RANGE of the taxi node; the runtime node has no walk links (add an '(organic walk)' node with stored paths)";
        if (!walkOut && !walkIn)
            return "travel node has no walk link in or out: dead end";
        if (!walkOut)
            return "travel node has no outgoing walk link: bots cannot leave it on foot";
        return "travel node has no incoming walk link: bots cannot walk to it";
    }

    // Why a gossip flight link is not ready after generateTaxiPaths (nullptr: ready).
    inline char const* FlightLinkProblem(bool haveStart, bool haveEnd, bool sameNode, bool hasLink, bool isFlight, bool rightPath)
    {
        if (!haveStart)
            return "no travel node within NODE_MATCH_RANGE of the source taxi node";
        if (!haveEnd)
            return "no travel node within NODE_MATCH_RANGE of the destination taxi node";
        if (sameNode)
            return "source and destination match the same travel node";
        if (!hasLink)
            return "no link between the nodes (missing or incomplete TaxiPathNode data)";
        if (!isFlight)
            return "the link between the nodes is not a flight path";
        if (!rightPath)
            return "the flight link carries another TaxiPath id";
        return nullptr;
    }
}

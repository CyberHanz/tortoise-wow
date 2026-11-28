/*
 * mod-flightpath-overrides
 *
 * Flight path overrides without DBC edits and without route ids in the core.
 *
 * 1. Route rewrite (module table `flightpath_route_override`): the client's
 *    multi-hop chain (CMSG_ACTIVATETAXIEXPRESS) is matched exactly and replaced
 *    through the generic PlayerScript hook OnBeforeActivateTaxiExpress, before
 *    Player::ActivateTaxiPathTo() validates known nodes, DBC paths and cost.
 * 2. Leg splice (core table `taxi_path_transitions`, rows tagged
 *    "mod-flightpath-overrides:"): the core joins consecutive DBC legs at the
 *    given nodes. It is loaded and validated by the core after the DBC stores.
 * 3. Join waypoints (module table `flightpath_join_waypoint`): extra spline
 *    points flown between leaving in_path at in_node and joining out_path at
 *    out_node, handed to the core through the generic PlayerScript hook
 *    OnTaxiPathJoin. Matched on the exact (in_path, in_node, out_path,
 *    out_node) the core is about to fly, so they only apply to that splice.
 *
 * A chain with no matching rule is flown exactly as the client sent it, and a
 * join with no waypoint set stays one straight segment.
 */

#include "ScriptObjects.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "DBCStores.h"
#include "GridDefines.h"
#include "Database/DatabaseEnv.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <tuple>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    char const* const ModuleTag = "mod-flightpath-overrides";

    typedef std::vector<uint32> NodeChain;

    // Filled once at startup (OnLoadCustomDatabaseTable), read-only afterwards.
    std::map<NodeChain, NodeChain> s_routeOverrides;

    // Join waypoints. Flights keep raw pointers to these entries
    // (PlayerTaxi::m_taxiPath), so the storage is filled once at startup and
    // never cleared or reallocated: std::deque::push_back keeps references valid.
    struct JoinKey
    {
        uint32 inPath;
        uint32 inNode;
        uint32 outPath;
        uint32 outNode;

        bool operator<(JoinKey const& other) const
        {
            return std::tie(inPath, inNode, outPath, outNode) < std::tie(other.inPath, other.inNode, other.outPath, other.outNode);
        }
    };

    std::deque<TaxiPathNodeEntry> s_joinWaypointStorage;
    std::map<JoinKey, std::vector<TaxiPathNodeEntry const*>> s_joinWaypoints;
    bool s_joinWaypointsLoaded = false;

    // Sanity limits for waypoint data. A set that breaks a hard limit is
    // rejected as a whole; a long segment only warns.
    uint32 const MaxJoinWaypoints = 64;
    float const MinSegmentLength = 1.0f;       // yd; zero-length spline segments
    float const LongSegmentWarning = 1000.0f;  // yd

    bool ParseChain(std::string const& text, NodeChain& out)
    {
        out.clear();
        std::stringstream ss(text);
        std::string item;
        while (std::getline(ss, item, ','))
        {
            item.erase(0, item.find_first_not_of(" \t"));
            item.erase(item.find_last_not_of(" \t") + 1);
            if (item.empty() || item.size() > 9 || item.find_first_not_of("0123456789") != std::string::npos)
                return false;
            out.push_back(uint32(std::stoul(item)));
        }
        return out.size() >= 2;
    }

    std::string FormatChain(NodeChain const& chain)
    {
        std::string text;
        for (uint32 node : chain)
        {
            if (!text.empty())
                text += ',';
            text += std::to_string(node);
        }
        return text;
    }

    // Why a rule is unusable, or nullptr when it is fine.
    char const* RejectReason(NodeChain const& client, NodeChain const& server)
    {
        if (client == server)
            return "client and server route are identical";
        if (client.front() != server.front() || client.back() != server.back())
            return "start or end node differs";
        for (uint32 node : server)
            if (std::find(client.begin(), client.end(), node) == client.end())
                return "server route uses a node that is not in the client route";
        for (size_t i = 1; i < server.size(); ++i)
        {
            uint32 path = 0;
            uint32 cost = 0;
            sObjectMgr.GetTaxiPath(server[i - 1], server[i], path, cost);
            if (!path)
                return "a server route leg has no DBC taxi path";
        }
        return nullptr;
    }

    void LoadRouteOverrides()
    {
        s_routeOverrides.clear();

        std::unique_ptr<QueryResult> result(WorldDatabase.Query(
            "SELECT `client_route`, `server_route` FROM `flightpath_route_override`"));
        if (!result)
        {
            sLog.outString("[%s] no route overrides loaded.", ModuleTag);
            return;
        }

        uint32 total = 0;
        do
        {
            Field* fields = result->Fetch();
            std::string const clientText = fields[0].GetCppString();
            std::string const serverText = fields[1].GetCppString();
            ++total;

            NodeChain client;
            NodeChain server;
            if (!ParseChain(clientText, client) || !ParseChain(serverText, server))
            {
                sLog.outErrorDb("[%s] route override '%s' -> '%s': not a comma separated node list; skipped.",
                    ModuleTag, clientText.c_str(), serverText.c_str());
                continue;
            }

            if (char const* reason = RejectReason(client, server))
            {
                sLog.outErrorDb("[%s] route override %s -> %s: %s; skipped.",
                    ModuleTag, FormatChain(client).c_str(), FormatChain(server).c_str(), reason);
                continue;
            }

            s_routeOverrides[client] = server;
            sLog.outString("[%s] route override %s -> %s", ModuleTag, FormatChain(client).c_str(), FormatChain(server).c_str());
        } while (result->NextRow());

        sLog.outString("[%s] %u of %u route overrides loaded.", ModuleTag, uint32(s_routeOverrides.size()), total);
    }

    float Distance(float ax, float ay, float az, float bx, float by, float bz)
    {
        float const dx = bx - ax;
        float const dy = by - ay;
        float const dz = bz - az;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    struct JoinWaypointRow
    {
        uint32 seq;
        float x;
        float y;
        float z;
    };

    // Why a waypoint set is unusable, or nullptr when it is fine. On success
    // flownLength/longestSegment describe the joined route in0 -> wp.. -> out.
    char const* RejectJoinWaypoints(JoinKey const& key, std::vector<JoinWaypointRow> const& rows,
        float& flownLength, float& longestSegment, uint32& longSegments)
    {
        TaxiPathEntry const* in = sTaxiPathStore.LookupEntry(key.inPath);
        TaxiPathEntry const* out = sTaxiPathStore.LookupEntry(key.outPath);
        if (!in || !out || key.inPath >= sTaxiPathNodesByPath.size() || key.outPath >= sTaxiPathNodesByPath.size())
            return "in_path or out_path is not a DBC taxi path";
        if (key.inNode >= sTaxiPathNodesByPath[key.inPath].size() || key.outNode >= sTaxiPathNodesByPath[key.outPath].size())
            return "in_node or out_node does not exist in its DBC path";
        if (in->to != out->from)
            return "in_path does not end where out_path starts, so the paths are never joined";
        if (rows.empty())
            return "no waypoints";
        if (rows.size() > MaxJoinWaypoints)
            return "too many waypoints";

        TaxiPathNodeEntry const& from = sTaxiPathNodesByPath[key.inPath][key.inNode];
        TaxiPathNodeEntry const& to = sTaxiPathNodesByPath[key.outPath][key.outNode];
        if (from.mapid != to.mapid)
            return "the two join nodes are on different maps";

        flownLength = 0.0f;
        longestSegment = 0.0f;
        longSegments = 0;
        float px = from.x, py = from.y, pz = from.z;
        for (size_t i = 0; i <= rows.size(); ++i)
        {
            float x = to.x, y = to.y, z = to.z;
            if (i < rows.size())
            {
                if (i > 0 && rows[i].seq == rows[i - 1].seq)
                    return "duplicate seq";
                x = rows[i].x;
                y = rows[i].y;
                z = rows[i].z;
                if (!MaNGOS::IsValidMapCoord(x, y, z))
                    return "a waypoint has an invalid coordinate";
            }

            float const segment = Distance(px, py, pz, x, y, z);
            if (segment < MinSegmentLength)
                return "two consecutive points (join nodes included) are closer than 1 yd";
            if (segment > LongSegmentWarning)
                ++longSegments;
            longestSegment = std::max(longestSegment, segment);
            flownLength += segment;
            px = x;
            py = y;
            pz = z;
        }
        return nullptr;
    }

    // Transition nodes the core will actually use for inPath -> outPath:
    // the taxi_path_transitions row, or the DBC default (count-2, 1).
    void GetEffectiveTransition(uint32 inPath, uint32 outPath, uint32& inNode, uint32& outNode)
    {
        inNode = 0;
        outNode = 0;
        TaxiPathTransitionsMapBounds bounds = sObjectMgr.GetTaxiPathTransitionsMapBounds(inPath);
        for (auto it = bounds.first; it != bounds.second; ++it)
            if (it->second.outPath == outPath)
            {
                inNode = it->second.inNode;
                outNode = it->second.outNode;
                break;
            }
        if (!inNode && inPath < sTaxiPathNodesByPath.size() && sTaxiPathNodesByPath[inPath].size() >= 2)
            inNode = uint32(sTaxiPathNodesByPath[inPath].size() - 2);
        if (!outNode)
            outNode = 1;
    }

    void LoadJoinWaypoints()
    {
        if (s_joinWaypointsLoaded)
        {
            // Flights in the air hold pointers into the storage; never rebuild it.
            sLog.outErrorDb("[%s] join waypoints are only loaded at startup; reload ignored.", ModuleTag);
            return;
        }
        s_joinWaypointsLoaded = true;

        std::unique_ptr<QueryResult> result(WorldDatabase.Query(
            "SELECT `in_path`, `in_node`, `out_path`, `out_node`, `seq`, `x`, `y`, `z` FROM `flightpath_join_waypoint` "
            "ORDER BY `in_path`, `in_node`, `out_path`, `out_node`, `seq`"));
        if (!result)
        {
            sLog.outString("[%s] no join waypoints loaded.", ModuleTag);
            return;
        }

        std::map<JoinKey, std::vector<JoinWaypointRow>> sets;
        do
        {
            Field* fields = result->Fetch();
            JoinKey key;
            key.inPath = fields[0].GetUInt32();
            key.inNode = fields[1].GetUInt32();
            key.outPath = fields[2].GetUInt32();
            key.outNode = fields[3].GetUInt32();

            JoinWaypointRow row;
            row.seq = fields[4].GetUInt32();
            row.x = fields[5].GetFloat();
            row.y = fields[6].GetFloat();
            row.z = fields[7].GetFloat();
            sets[key].push_back(row);
        } while (result->NextRow());

        uint32 loaded = 0;
        for (auto const& set : sets)
        {
            JoinKey const& key = set.first;
            std::vector<JoinWaypointRow> const& rows = set.second;

            float flown = 0.0f;
            float longest = 0.0f;
            uint32 longSegments = 0;
            if (char const* reason = RejectJoinWaypoints(key, rows, flown, longest, longSegments))
            {
                sLog.outErrorDb("[%s] join waypoints path %u node %u -> path %u node %u (%u rows): %s; whole set skipped.",
                    ModuleTag, key.inPath, key.inNode, key.outPath, key.outNode, uint32(rows.size()), reason);
                continue;
            }

            TaxiPathNodeEntry const& from = sTaxiPathNodesByPath[key.inPath][key.inNode];
            TaxiPathNodeEntry const& to = sTaxiPathNodesByPath[key.outPath][key.outNode];

            std::vector<TaxiPathNodeEntry const*>& pointers = s_joinWaypoints[key];
            for (JoinWaypointRow const& row : rows)
            {
                // path = in_path: FlightPathMovementGenerator advances to the next
                // destination where node.path changes, i.e. after the last waypoint.
                TaxiPathNodeEntry entry;
                entry.path = key.inPath;
                entry.index = key.inNode;
                entry.mapid = from.mapid;
                entry.x = row.x;
                entry.y = row.y;
                entry.z = row.z;
                entry.actionFlag = 0;
                entry.delay = 0;
                s_joinWaypointStorage.push_back(entry);
                pointers.push_back(&s_joinWaypointStorage.back());
            }
            ++loaded;

            sLog.outString("[%s] join waypoints path %u node %u -> path %u node %u: %u points, flown %.0f yd instead of straight %.0f yd, longest segment %.0f yd",
                ModuleTag, key.inPath, key.inNode, key.outPath, key.outNode, uint32(rows.size()), flown,
                Distance(from.x, from.y, from.z, to.x, to.y, to.z), longest);
            if (longSegments)
                sLog.outErrorDb("[%s] join waypoints path %u node %u -> path %u node %u: %u segment(s) longer than %.0f yd; check them for terrain clipping.",
                    ModuleTag, key.inPath, key.inNode, key.outPath, key.outNode, longSegments, LongSegmentWarning);

            uint32 effectiveIn = 0;
            uint32 effectiveOut = 0;
            GetEffectiveTransition(key.inPath, key.outPath, effectiveIn, effectiveOut);
            if (effectiveIn != key.inNode || effectiveOut != key.outNode)
                sLog.outErrorDb("[%s] join waypoints path %u node %u -> path %u node %u are loaded but unused: the core joins these paths at nodes %u/%u.",
                    ModuleTag, key.inPath, key.inNode, key.outPath, key.outNode, effectiveIn, effectiveOut);
        }

        sLog.outString("[%s] %u of %u join waypoint sets loaded.", ModuleTag, loaded, uint32(sets.size()));
    }

    bool IsTransitionLoaded(uint32 inPath, uint32 outPath, uint32 inNode, uint32 outNode)
    {
        TaxiPathTransitionsMapBounds bounds = sObjectMgr.GetTaxiPathTransitionsMapBounds(inPath);
        for (auto it = bounds.first; it != bounds.second; ++it)
            if (it->second.outPath == outPath)
                return it->second.inNode == inNode && it->second.outNode == outNode;
        return false;
    }

    void AuditTransitions()
    {
        std::unique_ptr<QueryResult> result(WorldDatabase.Query(
            "SELECT `in_path`, `out_path`, `in_node`, `out_node` FROM `taxi_path_transitions` "
            "WHERE `comment` LIKE 'mod-flightpath-overrides:%'"));

        if (!result)
        {
            sLog.outString("[%s] no override rows in taxi_path_transitions.", ModuleTag);
            return;
        }

        uint32 total = 0;
        uint32 active = 0;
        do
        {
            Field* fields = result->Fetch();
            uint32 const inPath = fields[0].GetUInt32();
            uint32 const outPath = fields[1].GetUInt32();
            uint32 const inNode = fields[2].GetUInt32();
            uint32 const outNode = fields[3].GetUInt32();
            ++total;

            TaxiPathEntry const* in = sTaxiPathStore.LookupEntry(inPath);
            TaxiPathEntry const* out = sTaxiPathStore.LookupEntry(outPath);
            if (!in || !out || inPath >= sTaxiPathNodesByPath.size() || outPath >= sTaxiPathNodesByPath.size()
                || inNode >= sTaxiPathNodesByPath[inPath].size() || outNode >= sTaxiPathNodesByPath[outPath].size())
            {
                sLog.outErrorDb("[%s] override %u->%u (nodes %u/%u) does not match the DBC paths; DBC default stays in use.",
                    ModuleTag, inPath, outPath, inNode, outNode);
                continue;
            }

            if (in->to != out->from)
            {
                sLog.outErrorDb("[%s] override %u->%u: path %u ends at node %u but path %u starts at node %u, so it can never apply.",
                    ModuleTag, inPath, outPath, inPath, in->to, outPath, out->from);
                continue;
            }

            if (!IsTransitionLoaded(inPath, outPath, inNode, outNode))
            {
                sLog.outErrorDb("[%s] override %u->%u (nodes %u/%u) is not in the loaded transition map; DBC default stays in use.",
                    ModuleTag, inPath, outPath, inNode, outNode);
                continue;
            }

            TaxiPathNodeEntry const& a = sTaxiPathNodesByPath[inPath][inNode];
            TaxiPathNodeEntry const& b = sTaxiPathNodesByPath[outPath][outNode];
            float const dx = b.x - a.x;
            float const dy = b.y - a.y;
            float const dz = b.z - a.z;
            ++active;
            sLog.outString("[%s] active: taxi %u -> %u -> %u, path %u nodes 0-%u then path %u nodes %u-%u; straight join %.0f yd (dz %.0f)%s",
                ModuleTag, in->from, in->to, out->to, inPath, inNode, outPath, outNode,
                uint32(sTaxiPathNodesByPath[outPath].size() - 1),
                std::sqrt(dx * dx + dy * dy + dz * dz), dz,
                a.mapid != b.mapid ? " [WARNING: joins across maps]" : "");
        } while (result->NextRow());

        sLog.outString("[%s] %u of %u override rows active.", ModuleTag, active, total);
    }

    class FlightpathOverridesWorldScript : public WorldScript
    {
    public:
        FlightpathOverridesWorldScript()
            : WorldScript("mod-flightpath-overrides_world", { WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE, WORLDHOOK_ON_STARTUP })
        {
        }

        // Runs after the DBC stores and taxi_path_transitions are loaded.
        void OnLoadCustomDatabaseTable() override
        {
            LoadRouteOverrides();
            LoadJoinWaypoints();
        }

        void OnStartup() override
        {
            AuditTransitions();
        }
    };

    class FlightpathOverridesPlayerScript : public PlayerScript
    {
    public:
        FlightpathOverridesPlayerScript()
            : PlayerScript("mod-flightpath-overrides_player", { PLAYERHOOK_ON_BEFORE_ACTIVATE_TAXI_EXPRESS, PLAYERHOOK_ON_TAXI_PATH_JOIN })
        {
        }

        void OnBeforeActivateTaxiExpress(Player* player, std::vector<uint32>& nodes) override
        {
            auto it = s_routeOverrides.find(nodes);
            if (it == s_routeOverrides.end())
                return;

            sLog.outString("[%s] TAXI_ROUTE_OVERRIDE player=%s guid=%u client=%s server=%s",
                ModuleTag, player ? player->GetName() : "?", player ? player->GetGUIDLow() : 0,
                FormatChain(nodes).c_str(), FormatChain(it->second).c_str());
            nodes = it->second;
        }

        void OnTaxiPathJoin(Player* player, uint32 inPath, uint32 inNode, uint32 outPath, uint32 outNode,
                            std::vector<TaxiPathNodeEntry const*>& waypoints) override
        {
            auto it = s_joinWaypoints.find(JoinKey{ inPath, inNode, outPath, outNode });
            if (it == s_joinWaypoints.end())
                return;

            waypoints.insert(waypoints.end(), it->second.begin(), it->second.end());
            sLog.outString("[%s] TAXI_JOIN_WAYPOINTS player=%s guid=%u path %u node %u -> path %u node %u points=%u",
                ModuleTag, player ? player->GetName() : "?", player ? player->GetGUIDLow() : 0,
                inPath, inNode, outPath, outNode, uint32(it->second.size()));
        }
    };
}

void Addmod_flightpath_overridesScripts()
{
    new FlightpathOverridesWorldScript();
    new FlightpathOverridesPlayerScript();
}

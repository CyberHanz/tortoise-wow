// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: wiring of the group floor for
// autonomous destinations and of the copied group target check. The rules
// themselves: tests/architecture/GroupFollowerTravelGuardTest.cpp.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const repo = path.resolve(__dirname, "../../..");
const read = (file) => fs.readFileSync(path.join(repo, file), "utf8").replaceAll("\r", "");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);
const M = "GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119";

function ordered(source, ...tokens) {
    let previous = -1;
    for (const token of tokens) {
        const offset = source.indexOf(token, previous + 1);
        assert.ok(offset > previous, token);
        previous = offset;
    }
}
function body(source, signature) {
    const start = source.indexOf(signature);
    assert.ok(start >= 0, signature);
    let depth = 0;
    for (let i = source.indexOf("{", start); i < source.length; ++i) {
        if (source[i] === "{") depth++;
        else if (source[i] === "}" && --depth === 0) return source.slice(start, i + 1);
    }
    throw new Error("unbalanced " + signature);
}

const header = bot("GroupTravelLevelGuard.h");
const mgrH = bot("TravelMgr.h");
const mgr = bot("TravelMgr.cpp");
const chooseH = bot("strategy/actions/ChooseTravelTargetAction.h");
const choose = bot("strategy/actions/ChooseTravelTargetAction.cpp");
const node = bot("TravelNode.cpp");
const movement = bot("strategy/actions/MovementActions.cpp");

// Rule header.
const P2 = M + "_P2";
ordered(header, M, P2, "namespace group_travel_guard",
    "inline bool GroupFloorLower(bool requested, uint32_t ownLevel, uint32_t groupGateLevel)",
    "inline uint32_t EffectiveLevel(uint32_t ownLevel, uint32_t groupGateLevel, bool useGroupGate)",
    "inline uint32_t AreaGateLevel(uint32_t ownLevel, bool contractActive, uint32_t contractLevel)",
    "inline bool AdoptionCheckApplies(bool forced, bool autonomous, bool groupCopy, uint32_t ownLevel, uint32_t groupGateLevel)",
    "inline bool EscapeSearch(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t centerMap, float centerX, float centerY)",
    "return ctx.escapeOnly && grid.StartsInDanger(centerMap, centerX, centerY, ctx, cfg);",
    "inline bool EscapeDestinationAllowed(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t centerMap, uint32_t map, float x, float y)",
    "return map == centerMap && !grid.StartsInDanger(map, x, y, ctx, cfg);",
    // P3: pre-P2 copy destination safety, shared level gate.
    "inline bool CopyDestinationSafe(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t map, float x, float y)",
    "return !ctx.active || !grid.StartsInDanger(map, x, y, ctx, cfg);",
    "inline bool UseGroupGate(bool escaping)",
    "inline bool DestinationAdoptable(bool escaping, LevelValid const& levelValid, bool escapeDestinationAllowed,",
    "bool groupCopy = false, bool copyDestinationSafe = true)",
    "if (!levelValid(UseGroupGate(escaping)))",
    "if (escaping)", "return escapeDestinationAllowed;",
    "return !groupCopy || copyDestinationSafe;");

// P2 contract: the RouteSafety snapshot, no roster walk of its own.
ordered(mgrH, '#include "GroupTravelLevelGuard.h" // ' + M,
    "uint32 GetAreaGateLevel() const { return group_travel_guard::AreaGateLevel(level, routeSafety.active, routeSafety.level); }",
    "bool IsAutonomousGroupTravel() const { return routeSafety.active; }",
    "static bool IsLocationLevelValid(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag = (uint32)TravelDestinationPurpose::None, bool useGroupGate = true);",
    "static bool IsEscapeSearch(const PlayerTravelInfo& info, const WorldPosition& center);",
    "static bool IsDestinationAdoptable(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, const WorldPosition& center, bool groupCopy = false);");
for (const gone of ["AutonomousGroupGateLevel", "areaGateLevel", "autonomousGroupTravel"])
    assert.ok(!mgrH.includes(gone) && !mgr.includes(gone), gone + " removed (no second roster walk)");
const info = body(mgr, "PlayerTravelInfo::PlayerTravelInfo(Player* player)");
assert.ok(!info.includes("group_travel_guard"), "travel info adds nothing beyond the RouteSafety snapshot");
// The contract itself (open world, alive, no BG, no real player master/leader).
ordered(body(node, "route_safety::Context TravelNodeMap::travelRouteSafetyContext(Unit* unit)"),
    "ai->IsRealPlayer() || !bot->IsAlive()", "bot->GetMap()->Instanceable() || bot->InBattleGround()",
    "ai->HasRealPlayerMaster()", "leaderAi->IsRealPlayer()", "ctx.level = std::min(ctx.level, uint32(member->GetLevel()));",
    "ctx.active = true;");

// Area gate at the group gate level; start zone lock and grind on own level.
const valid = body(mgr, "bool TravelMgr::IsLocationLevelValid(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, bool useGroupGate)");
ordered(valid,
    "group_travel_guard::GroupFloorLower(useGroupGate, info.GetLevel(), info.GetAreaGateLevel())",
    "position.HasAreaFlag(AREA_FLAG_CAPITAL) && !position.isEnemyHomeZoneFor(info.GetTeam())",
    "groupGate = false;",
    "group_travel_guard::EffectiveLevel(info.GetLevel(), info.GetAreaGateLevel(), groupGate)",
    "int32 botLevel = (int32)gateLevel;",
    "info.GetStartZoneLockRace()",
    "IsLocationClearlyTooHigh(position, gateLevel)",
    "questAreaLevel > (int32)gateLevel + questAreaLevelMargin",
    "IsNonQuestAreaLevelAllowed(areaLevel, botLevel, margin)",
    "int32 rawLevel = (int32)info.GetLevel();");
assert.ok(!valid.includes("IsLocationClearlyTooHigh(position, info.GetLevel())"), "old own-level guard replaced");

// P2-1: one escape decision and one escape destination rule for search and adoption.
ordered(body(mgr, "bool TravelMgr::IsEscapeSearch(const PlayerTravelInfo& info, const WorldPosition& center)"),
    "group_travel_guard::EscapeSearch(sTravelMgr.GetRouteDangerGrid(), info.GetRouteSafety(),",
    "sPlayerbotAIConfig.routeSafety, center.getMapId(), center.getX(), center.getY())");
ordered(body(mgr, "bool TravelMgr::IsDestinationAdoptable(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, const WorldPosition& center, bool groupCopy)"),
    "bool const escaping = IsEscapeSearch(info, center);",
    "escapeContext.escapeOnly = escaping;",
    // P3-2: group copy outside an escape: destination safety from the copier's snapshot.
    "bool const copyDestinationSafe = escaping || !groupCopy ||",
    "group_travel_guard::CopyDestinationSafe(sTravelMgr.GetRouteDangerGrid(), info.GetRouteSafety(),",
    "group_travel_guard::DestinationAdoptable(escaping,",
    "return IsLocationLevelValid(position, info, purposeFlag, useGroupGate);",
    "escaping && group_travel_guard::EscapeDestinationAllowed(sTravelMgr.GetRouteDangerGrid(), escapeContext,",
    "center.getMapId(), position.getMapId(), position.getX(), position.getY())");
const partitions = body(mgr, "PartitionedTravelList TravelMgr::GetPartitions(");
ordered(partitions, "route_safety::Context routeSafety = info.GetRouteSafety();",
    "bool const escaping = IsEscapeSearch(info, center);", "routeSafety.escapeOnly = escaping;",
    "if (escaping)", "group_travel_guard::EscapeDestinationAllowed(routeDangerGrid, routeSafety, sPlayerbotAIConfig.routeSafety,",
    "center.getMapId(), position.getMapId(), position.getX(), position.getY())",
    "if (!IsLocationLevelValid(*position, info, purposeFlag, !escaping))",
    "if (!safeDestination(*position))");
// Refresh and the next gather point use the same escape decision.
assert.ok(choose.includes("bool const refreshGroupGate = !TravelMgr::IsEscapeSearch(info, WorldPosition(requester ? requester : bot));"));
assert.equal((choose.match(/IsLocationLevelValid\(\*candidate, info, \(uint32\)oldDestination->GetPurpose\(\), refreshGroupGate\)/g) || []).length, 2);
assert.ok(mgr.includes("TravelMgr::IsLocationLevelValid(*candidate, info, purpose, !TravelMgr::IsEscapeSearch(info, botPos))"));

// P2-3: every adoption in SetBestTarget, resume included, uses one verdict.
assert.ok(chooseH.includes("QuestLevelingDiag::TravelApplyNote* note = nullptr, bool groupCopy = false);"));
const best = body(choose, "bool ChooseTravelTargetAction::SetBestTarget(");
ordered(best, P2, "WorldPosition const adoptionCenter(requester ? requester : bot);",
    "std::optional<PlayerTravelInfo> adoptionInfo;",
    "if (!destination || !position || target->IsForced())",
    "adoptionInfo.emplace(bot);",
    "group_travel_guard::AdoptionCheckApplies(false, adoptionInfo->IsAutonomousGroupTravel(), copied,",
    "TravelMgr::IsDestinationAdoptable(*position, *adoptionInfo, static_cast<uint32>(destination->GetPurpose()), adoptionCenter, copied)",
    // resume
    "GreyQuestTripRefused(ai, remembered, resumePoint->distance(WorldPosition(bot)), \"resume\"))",
    "else if (resumePoint && !destinationAdoptable(remembered, resumePoint, false))",
    "live->ClearRememberedObjective();",
    "target->SetTarget(remembered, resumePoint);",
    // async results and group copies
    "TravelMgr::IsLocationClearlyTooHigh(*position, bot->GetLevel())",
    "if (!destinationAdoptable(destination, position, groupCopy))",
    "return false;", "START_ZONE_LOCK_20261018 (StartZoneLock.h).");
assert.ok(!best.includes("AcceptCopiedTarget") && !best.includes("PlayerTravelInfo const copyInfo(bot);"), "P1 per-point snapshot removed");
const groupExec = body(choose, "bool ChooseGroupTravelTargetAction::Execute(");
ordered(groupExec, "SetBestTarget(requester, &newTarget, travelList, true, nullptr, true)",
    "newTarget.SetGroupCopy(GuidPosition(memberIt->second));");
assert.ok(choose.includes("if (!SetBestTarget(requester, &newTarget, destinationList, true, &applyNote))"));

// No group leaving, no teleport, no new logging in the patched code.
const guardBlock = best.slice(best.indexOf(P2), best.indexOf("TravelTarget* live = AI_VALUE")) +
    best.slice(best.indexOf("if (!destinationAdoptable(destination, position, groupCopy))"), best.indexOf("START_ZONE_LOCK_20261018 (StartZoneLock.h)."));
const adopt = body(mgr, "bool TravelMgr::IsDestinationAdoptable(");
for (const bad of [/RemoveMember|Disband|LeaveGroup|UninviteFromGroup/, /TeleportTo|NearTeleport/, /sLog\.|LogStartZone|BotDiagnostics/])
    assert.ok(!bad.test(guardBlock + adopt + header), String(bad));

// Transit, transports and LEGACY_RECOVERY untouched.
assert.ok(!node.includes("group_travel_guard") && !node.includes(M), "route/link checks untouched");
assert.ok(!movement.includes(M), "movement / LEGACY_RECOVERY untouched");

// Architecture test registered.
ordered(read("tests/architecture/CMakeLists.txt"),
    "add_executable(GroupFollowerTravelGuardTest GroupFollowerTravelGuardTest.cpp)",
    "add_test(NAME GroupFollowerTravelGuardTest COMMAND GroupFollowerTravelGuardTest)");

// P3-1: creature work points (resume and creatureRefresh) use the search's
// escape-aware level gate, not the default group gate.
const selectorP3 = choose.slice(choose.indexOf("static WorldPosition* SelectCreatureWorkPoint"), choose.indexOf("bool QuestObjectiveStarted"));
ordered(selectorP3, "TravelDestination* destination, PlayerTravelInfo const& info, bool useGroupGate)",
    "sTravelMgr.IsLocationLevelValid(*point, info, uint32(destination->GetPurpose()), useGroupGate)");
assert.ok(!/IsLocationLevelValid\(\*point, info, uint32\(destination->GetPurpose\(\)\)\)/.test(selectorP3), "no default group gate in work point selection");
ordered(best, "resumePoint = SelectCreatureWorkPoint(ai, bot, live, remembered, *adoptionInfo,",
    "group_travel_guard::UseGroupGate(TravelMgr::IsEscapeSearch(*adoptionInfo, adoptionCenter)));");
ordered(choose, "bool const refreshGroupGate = !TravelMgr::IsEscapeSearch(info, WorldPosition(requester ? requester : bot));",
    "newPosition = SelectCreatureWorkPoint(ai, bot, target, oldDestination, info, refreshGroupGate);");
assert.strictEqual((choose.match(/SelectCreatureWorkPoint\(/g) || []).length, 3, "definition + resume + refresh only");

console.log("GroupFollowerTravelGuardWiringTest OK");

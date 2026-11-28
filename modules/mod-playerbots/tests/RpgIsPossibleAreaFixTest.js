// Source regression test for RPG_ISPOSSIBLE_AREA_FIX_20261019.
// Run: node tests/RpgIsPossibleAreaFixTest.js
//
// RpgTravelDestination::IsPossible read the area level of
// GuidPosition(HIGHGUID_UNIT, GetEntry()). That object has no spawn position
// (the constructor defaults to WorldPosition(): map 0, 0,0,0), so the level was
// always that of area 278 (level 32) and every vendor/repair/trainer/mail/AH/
// generic rpg destination was refused below level 27. This test keeps that
// check out and checks that the per-point gates (IsLocationLevelValid,
// START_ZONE_LOCK, SetBestTarget level guard and death loop guard) and the
// quest/grind destinations are untouched.
const fs = require("fs");
const path = require("path");
const crypto = require("crypto");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8");

const mgr = read("TravelMgr.cpp");
const guidPosH = read("GuidPosition.h");
const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) {
        if (text[i] === "{") depth++;
        else if (text[i] === "}") depth--;
        i++;
    }
    return text.slice(start, i);
}
// Comments do not count: the fix explains the old check in a comment.
const code = (text) => text.replace(/\/\/.*$/gm, "").replace(/\/\*[\s\S]*?\*\//g, "");
const sha = (text) => crypto.createHash("sha256").update(text.replace(/\r\n/g, "\n")).digest("hex").slice(0, 16);

// --- 1. The faulty check is gone ---
const rpgPossible = body(mgr, "bool RpgTravelDestination::IsPossible(const PlayerTravelInfo& info) const");
expect(rpgPossible.length > 0, "RpgTravelDestination::IsPossible found");
expect(rpgPossible.includes("RPG_ISPOSSIBLE_AREA_FIX_20261019"), "fix marker present");
expect(!/getAreaLevel|getAreaFlag|GetArea\(/.test(code(rpgPossible)), "IsPossible reads no area level any more");
expect(!/GuidPosition\s*\(\s*HIGHGUID_UNIT/.test(code(rpgPossible)), "IsPossible builds no entry-only GuidPosition");
expect(!/GuidPosition\s*\(\s*HIGHGUID_\w+\s*,\s*GetEntry\(\)\s*\)\s*\.\s*(getAreaLevel|getAreaFlag|GetArea|getAreaName)\s*\(/.test(code(mgr)),
    "no area lookup on an entry-only GuidPosition anywhere in TravelMgr.cpp");
// Why such a lookup is wrong: the entry-only constructor has no position.
expect(/GuidPosition\(HighGuid hi, uint32 entry, uint32 counter = 1, WorldPosition pos = WorldPosition\(\)\)/.test(guidPosH),
    "entry-only GuidPosition still defaults to WorldPosition() (map 0, 0,0,0) - reason for the fix");

// --- 2. The rest of RpgTravelDestination is unchanged ---
expect(/if \(info\.GetLevel\(\) < 5\)\s*return false;/.test(rpgPossible), "level < 5 gate kept");
expect(/ClosestMapId\(info\.GetPosition\(\)\) == 450 && info\.GetTeam\(\) == ALLIANCE\)\s*return false;/.test(rpgPossible), "horde pvp barracks gate kept");
expect(/ClosestMapId\(info\.GetPosition\(\)\) == 449 && info\.GetTeam\(\) == HORDE\)\s*return false;/.test(rpgPossible), "alliance pvp barracks gate kept");
const rpgActive = body(mgr, "bool RpgTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const");
expect(/if \(!IsPossible\(info\)\)\s*return false;/.test(rpgActive), "IsActive still starts with IsPossible");
expect(rpgActive.includes('"ignore rpg target"') && rpgActive.includes("IsHostileTo(bot)") && rpgActive.includes("isTaxiCheater()"),
    "IsActive keeps ignore list, hostility and taxi-cheater checks");

// --- 3. Per-point gates of the real destination are untouched ---
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: signature gained useGroupGate.
const levelValid = body(mgr, "bool TravelMgr::IsLocationLevelValid(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, bool useGroupGate)");
expect(/if \(uint8 const startZoneRace = info\.GetStartZoneLockRace\(\)\)[\s\S]*?if \(!IsInStartArea\(startZoneRace, info\.GetStartZoneLockClass\(\), position, &areaId\)\)[\s\S]*?return false;/.test(levelValid),
    "IsLocationLevelValid: START_ZONE_LOCK for every purpose");
expect(levelValid.includes("if (!info.HasFocusQuest() && IsLocationClearlyTooHigh(position, gateLevel))"), "IsLocationLevelValid: level guard per point");
expect(levelValid.includes("uint32 areaLevel = position.getAreaLevel();"), "IsLocationLevelValid: area level of the real point");
expect(levelValid.includes("if (!IsNonQuestAreaLevelAllowed(areaLevel, botLevel, margin))"), "IsLocationLevelValid: non-quest area level gate (vendor/rpg/grind)");
expect(/if \(purposeFlag & \(uint32\)TravelDestinationPurpose::Grind\)[\s\S]*?grindMinLevel/.test(levelValid), "IsLocationLevelValid: grind floor kept");

const partitions = body(mgr, "PartitionedTravelList TravelMgr::GetPartitions(");
expect(partitions.includes("if (!IsLocationLevelValid(*position, info, purposeFlag, !escaping))"), "GetPartitions checks every point with IsLocationLevelValid");
const destinations = body(mgr, "DestinationList TravelMgr::GetDestinations(");
expect(destinations.includes("if (onlyPossible && !dest->IsPossible(info))"), "GetDestinations still filters on IsPossible");

const bestTarget = body(choose, "bool ChooseTravelTargetAction::SetBestTarget(");
expect(bestTarget.includes("destination->IsActive(bot, PlayerTravelInfo(bot))"), "SetBestTarget: IsActive per destination");
expect(bestTarget.includes("TravelMgr::IsLocationClearlyTooHigh(*position, bot->GetLevel())"), "SetBestTarget: level guard on the chosen point");
expect(bestTarget.includes("TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *position, &startZoneArea)"), "SetBestTarget: START_ZONE_LOCK on the chosen point");
expect(bestTarget.includes("GetDeathLoopRejectReason(ai, bot, destination, *position, deathLoopRouteChecks)"), "SetBestTarget: death loop guard");
expect(bestTarget.includes("position->isEnemyHomeZoneFor(bot->GetTeam())"), "SetBestTarget: enemy home zone");

// --- 4. Quest and grind destinations unchanged ---
// Snapshot of the function bodies as they were before this fix (2026-10-19).
// A deliberate change to one of them must update its hash here.
const unchanged = {
    // QUEST_ACCEPT_LEVEL_M3_20261025: deliberate change (organic objective level pickup gate). Was aac94f9c8d621965.
    // QUEST_SCRIPT_ITEM_SOURCE_20261108: deliberate change (no pick-up trip without a proven item source). Was 5b46418022980be6.
    "bool QuestRelationTravelDestination::IsPossible(const PlayerTravelInfo& info) const": "c66ba12c2e08ddfb",
    // FOLLOWER_TURNIN_V2_20261029: deliberate change (bounded member taker for a rewarded organic TESTBOT leader). Was 585d100ee4be01ff.
    "bool QuestRelationTravelDestination::IsActive(": "9f51c3a0394febbf",
    // QUEST_ACCEPT_LEVEL_M3_20261025: deliberate refactor to the shared level rule, same behaviour. Was e77b44571ed536a9.
    // QUEST_SCRIPT_ITEM_SOURCE_20261108: deliberate change (script item source npc: no creature level check, as a vendor). Was 6d6f9b3f82437a81.
    "bool QuestObjectiveTravelDestination::IsPossible(const PlayerTravelInfo& info) const": "dd98e12d7edade70",
    // QUEST_OBJECTIVE_WORK_20261024 / QUEST_DRY_VISIT_20261024: deliberate change (respawn grace, free-target note).
    // GO_REQ_ITEM_G2_20261024: deliberate change (organic key / quest spell item gate). Was 832983ccd2affd05.
    // QUEST_ITEM_CHAIN_M2_20261025: deliberate change (organic: no source looting once enough are carried). Was e254a96e3b088c10.
    "bool QuestObjectiveTravelDestination::IsActive(": "52bd6ef0220c56da",
    "bool GrindTravelDestination::IsPossible(const PlayerTravelInfo& info) const": "08fb8af1b0c2a00e",
    "bool GrindTravelDestination::IsActive(": "a2adb8d828570173",
    "bool BossTravelDestination::IsPossible(const PlayerTravelInfo& info) const": "9c56f88f263a3139",
};
for (const [signature, hash] of Object.entries(unchanged)) {
    const text = body(mgr, signature);
    expect(text.length > 0 && sha(text) === hash, "unchanged: " + signature.replace(/\(.*$/, "").replace(/^bool /, ""));
}

console.log(failed ? `\n${failed} FAILED` : "\nall passed");
process.exit(failed ? 1 : 0);

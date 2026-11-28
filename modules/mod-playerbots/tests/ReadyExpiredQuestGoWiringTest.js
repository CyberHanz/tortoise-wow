// Source wiring test for READY_EXPIRED_20261123 (tmp/IMPL_READY_EXPIRED_20261123.md).
// Run: node tests/ReadyExpiredQuestGoWiringTest.js   Pure rule: tests/ReadyExpiredQuestGoTest.cpp.
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) { console.log((condition ? "PASS " : "FAIL ") + name); if (!condition) failed++; }
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const go = pb("QuestGoTravel.h"), choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp"), mgr = pb("TravelMgr.cpp");
expect(go.includes("READY_EXPIRED_20261123") && choose.includes("READY_EXPIRED_20261123"), "markers");
expect(/inline bool AdoptSearchedPoint\(bool forced, bool liveReady\)\s*\{\s*return forced \|\| liveReady;\s*\}/.test(go), "AdoptSearchedPoint rule");

// adoption check inside SetBestTarget's eligible lambda, with the live map, after IsActive and before the level guard
const sbt = strip(choose.slice(choose.indexOf("bool ChooseTravelTargetAction::SetBestTarget("), choose.indexOf("bool movedTooFar = false;")));
const adopt = sbt.search(/quest_go_travel::AdoptSearchedPoint\(target->IsForced\(\),\s*sTravelMgr\.QuestGameObjectPointReady\(position, destination->GetEntry\(\), static_cast<uint32>\(destination->GetPurpose\(\)\), bot->FindMap\(\)\)\)/);
expect(adopt > 0, "eligible() checks the live map point");
expect(adopt > sbt.indexOf("destination->IsActive(bot, PlayerTravelInfo(bot))") && adopt < sbt.indexOf("IsLocationClearlyTooHigh"), "after IsActive, before level guard");
expect(/notePoint\(true, "quest_go_down", destination, distance\);\s*return false;/.test(sbt), "refused point skipped");

// CheckStatus rule it mirrors is unchanged
expect(/\(m_status == TravelStatus::TRAVEL_STATUS_READY \|\| m_status == TravelStatus::TRAVEL_STATUS_TRAVEL \|\| goWorkDownCheck\) &&\s*!sTravelMgr\.QuestGameObjectPointReady\(wPosition, tDestination->GetEntry\(\), static_cast<uint32>\(tDestination->GetPurpose\(\)\), bot->FindMap\(\)\)\)/.test(mgr), "CheckStatus quest_go_down check unchanged");
expect(/m_questGoDownUntil\[guid\.GetCounter\(\)\] = until;/.test(mgr), "observation still records the down window");

// no ids, timers or extra searches
const added = strip(choose.slice(choose.indexOf("READY_EXPIRED_20261123") - 200, choose.indexOf("READY_EXPIRED_20261123") + 1200));
expect(!/\b(51561|57367|106319|60030|2215)\b/.test(added + strip(go)), "no hardcoded ids");
expect(!/std::async|GetPartitions|SetExpire|statusTime/.test(added), "no new search or timer");

// earlier fixes still present
expect(pb("QuestRewardUnique.h").includes("STALL_UNIQUE_REWARD_20261123"), "unique reward kept");
expect(pb("TravelProgress.h").length > 0, "TravelProgress kept");
if (failed) { console.log(`${failed} FAILED`); process.exit(1); } else console.log("ALL PASS");

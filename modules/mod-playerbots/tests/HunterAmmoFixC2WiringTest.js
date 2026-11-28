// Source wiring test for HUNTER_AMMO_FIX_C2_20261018.
// Run: node tests/HunterAmmoFixC2WiringTest.js
// The decisions are covered by tests/architecture/AmmoRestockPolicyTest.cpp
// and TravelReportPurposeTest.cpp; this checks the call sites use them and
// that quest/travel priorities, START_ZONE_LOCK and the area filters were
// not touched.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8");

const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");
const chooseH = read("strategy", "actions", "ChooseTravelTargetAction.h");
const go = read("strategy", "actions", "GoAction.cpp");
const values = read("strategy", "values", "TravelValues.cpp");
const strategy = read("strategy", "generic", "TravelStrategy.cpp");
const mgr = read("TravelMgr.cpp");
const policy = read("AmmoRestockPolicy.h");
const reportH = read("TravelReportPurpose.h");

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
const count = (text, needle) => text.split(needle).length - 1;

// --- 1. Stale "future travel purpose" ---
const execute = body(choose, "bool ChooseTravelTargetAction::Execute(Event& event)");
expect(execute.includes("auto endSearchWithoutTarget = [&](bool searchRan)"), "Execute has one helper for a search that ends without a target");
expect(/endSearchWithoutTarget[\s\S]*SET_AI_VALUE2\(std::string, "manual string", "future travel purpose", std::string\(\)\);/.test(execute), "that helper clears the stored search purpose");
expect(count(execute, "endSearchWithoutTarget(false);") === 1, "no search result: purpose cleared, no back-off");
expect(count(execute, "endSearchWithoutTarget(true);") === 2, "thrown search and no usable target: purpose cleared, back-off for ammo");
const failBlock = execute.slice(execute.indexOf("if (!SetBestTarget(requester, &newTarget, destinationList, true, &applyNote))"), execute.indexOf("setNewTarget(requester, &newTarget, travelTarget);"));
expect(failBlock.indexOf('"no active travel destinations", futureTravelPurpose, true') < failBlock.indexOf("endSearchWithoutTarget(true);"), "the no-destinations block is still keyed by the consumed purpose (cleared afterwards)");
expect(execute.includes("setNewTarget(requester, &newTarget, travelTarget);"), "a fresh search still reports its own purpose");

expect(chooseH.includes("const std::string& reportPurpose = std::string()"), "report purpose is optional; empty keeps the old behaviour");
const report = body(choose, "void ChooseTravelTargetAction::ReportTravelTarget(");
expect(report.includes('out << "," << (reportPurpose.empty() ? futureTravelPurposeName : reportPurpose);'), "travel_map.csv uses the caller's purpose when given");
expect(body(choose, "void ChooseTravelTargetAction::setNewTarget(").includes("ReportTravelTarget(bot, requester, newTarget, oldTarget, reportPurpose);"), "setNewTarget passes the purpose through");

const refresh = body(choose, "bool RefreshTravelTargetAction::Execute(Event& event)");
expect(refresh.includes("ReportPurposeFor(travel_report_purpose::ReportSource::Refresh, oldDestination)"), "a refresh reports the purpose of its own destination");
const group = body(choose, "bool ChooseGroupTravelTargetAction::Execute(Event& event)");
expect(group.includes("ReportPurposeFor(travel_report_purpose::ReportSource::GroupCopy, newTarget.GetDestination())"), "a group copy reports the copied destination's purpose");
const reset = body(choose, "bool ResetTargetAction::Execute(Event& event)");
expect(reset.includes("ReportPurposeFor(travel_report_purpose::ReportSource::Reset, newTarget.GetDestination())"), "a reset reports the empty target");
expect(go.includes("ReportPurposeFor(travel_report_purpose::ReportSource::Command, travelTarget->GetDestination())"), "go reports the current destination's purpose");
expect(count(choose, "ReportTravelTarget(bot, requester") === 2, "only setNewTarget and refresh report from this file");
expect(choose.includes("static_assert(travel_report_purpose::QuestPurposeMask =="), "the pure quest mask is checked against the core enum");
expect(!/#include\s+"/.test(reportH) && !/AI_VALUE|Player\*/.test(reportH), "TravelReportPurpose.h stays pure (standard headers only)");

// --- 2. Ten-minute back-off ---
expect(/if \(searchRan && futureTravelPurpose == AmmoRestock::SearchPurpose\)\s*SET_AI_VALUE2\(int32, "manual int", AmmoRestock::SearchFailedAtValue, int32\(time\(nullptr\)\)\);/.test(execute), "a failed ammo vendor search records its time");
expect(/if \(futureTravelPurpose == AmmoRestock::SearchPurpose\)\s*SET_AI_VALUE2\(int32, "manual int", AmmoRestock::SearchFailedAtValue, 0\);/.test(execute), "a found ammo vendor ends the back-off");
const entries = body(values, "std::vector<int32> ai::HunterAmmoVendorEntries(PlayerbotAI* ai)");
expect(entries.includes('AI_VALUE2(int32, "manual int", AmmoRestock::SearchFailedAtValue)'), "the trigger reads the back-off");
expect(entries.includes("AmmoRestock::SearchBackoffActive("), "the trigger honours the back-off");
expect(count(entries, "AiObjectContext* context = ai->GetAiObjectContext();") === 1, "one context in HunterAmmoVendorEntries");
expect(policy.includes('constexpr char const* SearchPurpose = "ammo vendor";'), "policy purpose equals the named request qualifier");
expect(strategy.includes('{"val::should travel named::ammo vendor","request named travel target::ammo vendor", 6.957f}'), "the ammo trigger and its priority are unchanged");

// --- 3. No ammo trigger below level 5 ---
expect(entries.includes("if (!AmmoRestock::MayTravelForAmmo(bot->GetLevel()))"), "the trigger is off below the vendor travel level");
expect(entries.indexOf("MayTravelForAmmo") < entries.indexOf("GetInventoryItems"), "the level gate runs before the inventory scan");
expect(mgr.includes("if (info.GetLevel() < 5)") && policy.includes("constexpr uint32_t MinTravelLevel = 5;"), "policy level matches RpgTravelDestination::IsPossible");

// --- Untouched ---
expect(!/HUNTER_AMMO_FIX_C2/.test(mgr), "TravelMgr.cpp (START_ZONE_LOCK, area filters, IsPossible) untouched");
expect(!/HUNTER_AMMO_FIX_C2/.test(strategy), "TravelStrategy priorities untouched");
expect(!/HUNTER_AMMO_FIX_C2/.test(body(choose, "bool ChooseTravelTargetAction::SetBestTarget(")), "SetBestTarget untouched");
expect(!/HUNTER_AMMO_FIX_C2/.test(body(choose, "bool RequestQuestTravelTargetAction::Execute(Event& event)")), "quest search untouched");

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);

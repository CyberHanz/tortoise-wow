// Source wiring test for LOOT_SELECT_PRIORITY_20261108.
// Run: node tests/LootSelectPriorityWiringTest.js
// "loot available" -> "loot" uses the shared LootSelectRelevance (6.995):
// above every action of TravelStrategy (literal or named relevance), below
// "move to loot" (7.0) and "open loot" (8.0). The trigger, LootAction and the
// other loot triggers are unchanged; no combat or movement code is touched.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) { if (text[i] === "{") depth++; else if (text[i] === "}") depth--; i++; }
    return text.slice(start, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");
const marker = "LOOT_SELECT_PRIORITY_20261108";

const policy = pb("TravelMovePolicy.h");
const lootStrat = pb("strategy", "generic", "LootNonCombatStrategy.cpp");
const travelStrat = pb("strategy", "generic", "TravelStrategy.cpp");
const takerPrio = pb("QuestTakerPriority.h");
const triggers = pb("strategy", "triggers", "LootTriggers.cpp");
const lootAction = pb("strategy", "actions", "LootAction.cpp");

for (const [n, f] of [["TravelMovePolicy.h", policy], ["LootNonCombatStrategy.cpp", lootStrat], ["TravelStrategy.cpp", travelStrat]])
    expect(f.includes(marker), "marker in " + n);

// ---- the one shared constant
const m = /constexpr float LootSelectRelevance = ([0-9.]+)f;/.exec(policy);
const loot = m ? parseFloat(m[1]) : NaN;
expect(loot === 6.995, "LootSelectRelevance = 6.995");
expect(/static_assert\(LootSelectRelevance > 6\.99f/.test(policy) && /static_assert\(LootSelectRelevance < 7\.0f/.test(policy), "compile-time bounds");
expect((lootStrat.match(/LootSelectRelevance/g) || []).length >= 1 && !/"loot", 6\.5f/.test(lootStrat), "loot strategy uses the constant, no literal 6.5");
expect(/#include "playerbot\/TravelMovePolicy\.h"/.test(lootStrat), "header included");

// ---- loot strategy: only the "loot" relevance changed
const init = strip(body(lootStrat, "void LootNonCombatStrategy::InitNonCombatTriggers("));
expect(/"loot available",\s*NextAction::array\(0, new NextAction\("loot", LootSelectRelevance\), NULL\)/.test(init), "loot available -> loot at LootSelectRelevance");
expect(/"far from loot target",\s*NextAction::array\(0, new NextAction\("move to loot", 7\.0f\)/.test(init), "move to loot stays 7.0");
expect(/"can loot",\s*NextAction::array\(0, new NextAction\("open loot", 8\.0f\)/.test(init), "open loot stays 8.0");
expect(/"often",\s*NextAction::array\(0, new NextAction\("add all loot", 1\.0f\)/.test(init) && /"add quest object loot", 5\.8f/.test(init),
    "add all loot / quest object loot unchanged");
expect(loot < 7.0 && 7.0 < 8.0, "loot < move to loot < open loot");

// ---- every TravelStrategy relevance stays below it
const named = {};
for (const [, k, v] of (takerPrio + policy).matchAll(/constexpr float (\w+) = ([0-9.]+)f;/g)) named[k] = parseFloat(v);
const travelCode = strip(travelStrat);
const values = [];
for (const [, v] of travelCode.matchAll(/NextAction\("[^"]+",\s*([A-Za-z_][\w]*|[0-9.]+)f?\)/g)) values.push(v);
for (const [, v] of travelCode.matchAll(/TravelDestinationPurpose::\w+,\s*([0-9.]+)f\}/g)) values.push(v);
for (const [, v] of travelCode.matchAll(/"request[^"]*",\s*([A-Za-z_][\w]*|[0-9.]+)f?\}/g)) values.push(v);
const resolved = values.map((v) => (v in named ? named[v] : parseFloat(v)));
expect(values.length >= 30 && resolved.every((x) => !isNaN(x)), "all travel relevances resolved (" + values.length + ")");
const maxTravel = Math.max(...resolved);
expect(maxTravel === 6.99, "highest travel action is reset travel target 6.99");
expect(resolved.every((x) => x < loot), "every travel action below LootSelectRelevance");
expect(/"reset travel target", 6\.99f/.test(travelCode) && /"choose travel target", 6\.98f/.test(travelCode) &&
    /"request named travel target::trainer trade", 6\.51f/.test(travelCode), "travel relevances themselves unchanged");

// ---- trigger and actions unchanged
const trig = strip(body(triggers, "bool LootAvailableTrigger::IsActive("));
expect(/AI_VALUE\(bool, "has available loot"\)/.test(trig) && /!AI_VALUE2\(bool, "combat", "self target"\)/.test(trig) &&
    /!AI_VALUE2\(bool, "mounted", "self target"\)/.test(trig) && /INTERACTION_DISTANCE/.test(trig), "loot available trigger: combat/mount/distance gates unchanged");
expect(!lootAction.includes(marker), "LootAction.cpp untouched by this change");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

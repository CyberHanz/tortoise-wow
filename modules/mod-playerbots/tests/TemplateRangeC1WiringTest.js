// Source wiring test for TEMPLATE_RANGE_C1_20261025.
// Run: node tests/TemplateRangeC1WiringTest.js
// Pure rules: tests/TemplateRangeC1Test.cpp. This checks that no template scan
// keeps a fixed id range, that the old limits only survive as the legacy
// RNDBOT threshold, and that data above it reaches organic TESTBOTs only.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");
const shim = fs.readFileSync(path.join(root, "cmangos-compat-shim.h"), "utf8");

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
function walk(dir, out) {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) walk(p, out);
        else if (/\.(cpp|h)$/.test(e.name)) out.push(p);
    }
    return out;
}

const range = pb("TemplateRange.h");
const gate = pb("TemplateRangeGate.h");
const loot = pb("strategy", "values", "LootValues.cpp");
const lootH = pb("strategy", "values", "LootValues.h");
const vendor = pb("strategy", "values", "VendorValues.cpp");
const quest = pb("strategy", "values", "QuestValues.cpp");
const questH = pb("strategy", "values", "QuestValues.h");
const travelV = pb("strategy", "values", "TravelValues.cpp");
const shared = pb("strategy", "values", "SharedValueContext.h");
const mgr = pb("TravelMgr.cpp");
const mgrH = pb("TravelMgr.h");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const llm = pb("LlmBehaviorDirector.cpp");
const stack = pb("LootObjectStack.cpp");
const lootA = pb("strategy", "actions", "LootAction.cpp");
const addLoot = pb("strategy", "actions", "AddLootAction.cpp");

// Shim: real ranges, legacy threshold separate.
expect(/TEMPLATE_RANGE_C1_20261025/.test(shim), "shim carries the C1 marker");
expect(/GetLegacyMaxEntry\(\)/.test(shim) && /GetEntries\(\)/.test(shim), "shim exposes GetEntries and GetLegacyMaxEntry");
expect(/GetMaxGameObjectInfoEntry\(\)\s*\+\s*1/.test(shim), "GO GetMaxEntry follows the real maximum");
expect(!/return\s+(100000|200000)\s*;/.test(shim), "shim no longer returns a fixed id limit");
expect(/kLegacyRndbotCreatureBound = 100000/.test(range) && /kLegacyRndbotGameObjectBound = 200000/.test(range) && /kLegacyRndbotItemBound = 100000/.test(range),
    "old limits survive only as named legacy RNDBOT thresholds");
expect(/not a limit for organic/i.test(range), "thresholds documented as not an organic limit");

// No module scan of creature/GO/item templates uses the (now real) max without the legacy gate.
const files = walk(path.join(root, "src"), []);
const raw = files.filter(f => /s(Creature|Item|GO)Storage\.GetMaxEntry\(\)/.test(fs.readFileSync(f, "utf8")));
expect(raw.length === 0, "no sCreatureStorage/sItemStorage/sGOStorage.GetMaxEntry() left (" + raw.map(f => path.basename(f)).join(",") + ")");
const legacyUsers = files.filter(f => /GetLegacyMaxEntry\(\)/.test(fs.readFileSync(f, "utf8"))).map(f => path.basename(f));
for (const f of ["PlayerbotFactory.cpp", "RandomItemMgr.cpp", "MountValues.cpp", "GuildValues.cpp", "TrainerValues.cpp", "TravelNode.cpp",
    "LootValues.cpp", "VendorValues.cpp", "TravelValues.cpp"])
    expect(legacyUsers.includes(f), f + " keeps the legacy range for shared/RNDBOT data");

// Legacy values keep their names; extensions are separate values.
for (const n of ["drop map extension", "item drop list full", "entry loot list full", "vendor map extension", "item vendor list full",
    "entry quest relation full", "entry travel purpose extension"])
    expect(shared.includes('creators["' + n + '"]'), "registered: " + n);
for (const n of ["item drop list", "entry loot list", "item vendor list", "entry quest relation", "entry travel purpose"])
    expect(shared.includes('creators["' + n + '"]'), "legacy value still registered: " + n);
expect(/ExtensionEntries\(sCreatureStorage\.GetEntries\(\)/.test(loot) && /ExtensionEntries\(sGOStorage\.GetEntries\(\)/.test(loot),
    "drop map extension walks only existing templates");
expect(/ExtensionEntries\(sCreatureStorage\.GetEntries\(\)/.test(vendor), "vendor map extension walks only existing creatures");
expect(/fullTemplateRange \? "item drop list full" : "item drop list"/.test(quest) && /fullTemplateRange \? "item vendor list full" : "item vendor list"/.test(quest),
    "relation map: legacy lists unless full");
expect(/EntryQuestRelationMapValue\(PlayerbotAI\* ai, bool fullTemplateRange = false\)/.test(questH), "relation map default stays legacy");
expect(/template_range::ExtensionEntries\(sGOStorage\.GetEntries\(\), sGOStorage\.GetLegacyMaxEntry\(\)\)/.test(travelV), "purpose map extension mode");

// The gate: organic TESTBOTs only.
const sees = body(loot, "bool template_range::SeesTemplateExtension(Player* bot)");
expect(/IsOrganicCreateBotAccount/.test(sees) && /GetSession\(\)/.test(sees), "SeesTemplateExtension = organic TESTBOT account rule");
for (const fn of ["ItemDropSources", "EntryLootItems"]) {
    const b = body(loot, "template_range::" + fn + "(");
    expect(/if \(SeesTemplateExtension\(bot\)\)/.test(b), fn + " gated by SeesTemplateExtension");
}
expect(/if \(SeesTemplateExtension\(bot\)\)/.test(body(vendor, "template_range::ItemVendorSources(")), "ItemVendorSources gated");
expect(/SeesTemplateExtension\(bot\) \? "entry loot list full" : "entry loot list"/.test(loot), "loot usage / upgrade gated");

// TravelMgr: separate map, organic-only lookup.
expect(/PurposeDestinationMap organicOnlyDestinationMap;/.test(mgrH), "organicOnlyDestinationMap declared");
expect(/AddOrganicOnlyDestination/.test(mgrH) && !/organicOnlyDestinationMap/.test(body(mgrH, "T* AddDestination(")), "AddDestination untouched");
const load = body(mgr, "void TravelMgr::LoadQuestTravelTable()");
expect(/"entry quest relation full"/.test(load) && /template_range::ExtraFlags\(legacyFlag, fullFlag\)/.test(load), "extra quest flags from the full relation");
expect(/"entry travel purpose extension"/.test(load), "extension rpg/gather destinations");
const extraBlock = load.slice(load.indexOf("TEMPLATE_RANGE_C1_20261025"));
expect(!/\bAddDestination</.test(extraBlock.slice(0, extraBlock.indexOf("EarlyTestbotUnblock:"))), "extension never goes into the shared destinationMap");
const getD = body(mgr, "DestinationList TravelMgr::GetDestinations(");
expect(/scan\(destinationMap\);\s*\n\s*if \(template_range::DestinationVisible\(true, info\.IsOrganic\(\)\)\)\s*\n\s*scan\(organicOnlyDestinationMap\);/.test(getD),
    "GetDestinations: shared map first, organic map only for organic bots");
expect(/organicOnlyDestinationMap\.clear\(\)/.test(body(mgr, "void TravelMgr::Clear()")), "Clear frees the organic map");

// Consumers.
expect(/SeesTemplateExtension\(bot\) \? sTravelMgr\.GetOrganicOnlyQuestDestinations/.test(body(choose, "bool StartedObjectiveStillOpen(")), "StartedObjectiveStillOpen gated");
expect(/template_range::ItemDropSources\(bot, quest->ReqItemId\[objective\]\)/.test(choose) && /template_range::ItemVendorSources\(bot, quest->ReqItemId\[objective\]\)/.test(choose),
    "quest objective entries use gated sources");
expect(/seesExtension = template_range::SeesTemplateExtension\(bot\)/.test(llm) && /GetOrganicOnlyQuestDestinations/.test(llm), "LLM director gated");
expect(/template_range::EntryLootItems\(bot, -1\*int\(go->GetEntry\(\)\)\)/.test(stack), "LootObjectStack gated");
expect(/template_range::EntryLootItems\(bot, -1\*int32\(go->GetEntry\(\)\)\)/.test(lootA), "LootAction gated");
expect(/ItemComesFromGameObject\(Player\* bot, uint32 itemId\)/.test(addLoot) && /template_range::ItemDropSources\(bot, itemId\)/.test(addLoot), "AddLootAction gated");
expect(/template_range::ItemDropSources\(bot, itemId\)/.test(quest) && /template_range::ItemVendorSources\(bot, itemId\)/.test(quest), "CanGetItemSomewhere gated");

// No hardcoded quest ids came with this change.
const c1 = [range, gate].join("\n");
expect(!/quest(Id)?\s*==\s*\d+/.test(c1), "no quest id literals in the C1 helpers");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

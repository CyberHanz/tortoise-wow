// Source wiring test for QUEST_REQSOURCE_TRAVEL_FIX_20261107.
// Run: node tests/QuestReqSourceTravelWiringTest.js
// Pure rules and models: tests/QuestReqSourceTravelTest.cpp. This checks the
// two real hooks (relation map, QuestObjectiveTravelDestination::IsActive),
// that they reuse the ReqItemId drop list / qualify rule and the per-bot drop
// source helper, that ReqItemId and SrcItem handling is unchanged, that no bot
// population gate was added and that no ids were hardcoded.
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
const marker = "QUEST_REQSOURCE_TRAVEL_FIX_20261107";

const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const mgr = pb("TravelMgr.cpp");
const head = pb("QuestSourceItem.h");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");

for (const [n, f] of [["QuestValues.cpp", qv], ["QuestValues.h", qvH], ["TravelMgr.cpp", mgr], ["QuestSourceItem.h", head]])
    expect(f.includes(marker), "marker in " + n);

// ---- source item lookup
const forFn = strip(body(qv, "uint32 ai::QuestSourceItemFor("));
expect(/!quest->ReqSpell\[objective\] \|\| !quest->ReqCreatureOrGOId\[objective\]/.test(forFn), "only objectives with a target and a ReqSpellCast");
expect(/QUEST_SOURCE_ITEM_IDS_COUNT/.test(forFn) && /quest->ReqSourceId\[i\]/.test(forFn) && /quest->ReqSourceCount\[i\]/.test(forFn), "ReqSourceId1-4 with ReqSourceCount");
expect(/SourceItemServesObjective\(quest->ReqCreatureOrGOId\[objective\], quest->ReqSpell\[objective\],\s*sourceItem, quest->ReqSourceCount\[i\], spells, MAX_ITEM_PROTO_SPELLS\)/.test(forFn),
    "item spell must be the objective's ReqSpellCast");
expect(/uint32 QuestSourceItemFor\(Quest const\* quest, uint8 objective, uint32\* count = nullptr\);/.test(qvH), "declared in QuestValues.h");

// ---- relation map: same drop list and qualify rule as ReqItemId
const calc = strip(body(qv, "EntryQuestRelationMap EntryQuestRelationMapValue::Calculate("));
const iLoot = calc.indexOf("if (quest->ReqItemId[objective])");
const iVendor = calc.indexOf("vendorListName, quest->ReqItemId[objective]");
const iSource = calc.indexOf("QuestSourceItemFor(quest, uint8(objective))");
expect(iLoot >= 0 && iVendor > iLoot && iSource > iVendor, "new block after the ReqItemId loot and vendor blocks, inside the objective loop");
const srcBlock = calc.slice(iSource, iSource + 900);
expect(/GAI_VALUE2\(std::list<int32>, dropListName, sourceItem\)/.test(srcBlock), "reuses the same (legacy/full) drop list");
expect(/QuestItemDropQualifies\(entry, questClassItem, chance\)/.test(srcBlock) && /"loot chance"/.test(srcBlock), "reuses the drop qualify rule");
expect(/rMap\[entry\]\[questId\] \|= relationFlag;/.test(srcBlock), "same objective flag as the objective it serves");
expect(/rMap\[quest->ReqCreatureOrGOId\[objective\]\]\[questId\] \|= relationFlag;/.test(calc), "kill/GO objective unchanged");
expect(/std::list<int32> const drops = GAI_VALUE2\(std::list<int32>, dropListName, itemId\);/.test(calc) && /ItemUsageValue::ItemCreatedFrom\(itemId\)/.test(calc),
    "ReqItemId loot chain unchanged");
expect(/if \(quest->GetSrcItemId\(\)\)[\s\S]*GetItemRequiredTargetMapBounds\(quest->GetSrcItemId\(\)\)/.test(calc), "SrcItem target block unchanged");

// ---- shared per-bot rule (one implementation)
const read = strip(body(qv, "bool ReadSourceDrop("));
expect(/QuestSourceItemFor\(quest, objective, &count\)/.test(read), "shared rule starts from QuestSourceItemFor");
expect(/SourceDropActive\(true, bot->GetItemCount\(state\.item, false\), count\)/.test(read), "missing = bag below ReqSourceCount");
expect(/template_range::ItemDropSources\(bot, state\.item\)/.test(read), "per-bot drop sources (legacy RNDBOT / full organic, same as ReqItemId)");
const entriesFn = strip(body(qv, "std::vector<int32> ai::QuestSourceDropEntries("));
expect(/ReadSourceDrop\(bot, quest, objective, state\)/.test(entriesFn) && /!state\.needed/.test(entriesFn), "entries only while the item is missing");
expect(/IsSourceDropEntry\(entry, state\.target, true\)/.test(entriesFn), "objective target never a source entry");
const satisfied = strip(body(qv, "bool ai::QuestSourceDropSatisfied("));
expect(/ReadSourceDrop\(bot, quest, objective, state\)/.test(satisfied) && /&& !state\.needed/.test(satisfied), "satisfied once the item is in the bag");
expect(/entry == quest->ReqCreatureOrGOId\[objective\]\)\s*return false;/.test(satisfied), "objective target never gated");
expect(/std::vector<int32> QuestSourceDropEntries\(Player\* bot, Quest const\* quest, uint8 objective\);/.test(qvH) &&
    /bool QuestSourceDropSatisfied\(Player\* bot, Quest const\* quest, uint8 objective, int32 entry\);/.test(qvH), "declared in QuestValues.h");

// ---- IsActive uses the shared rule
expect(/return EvaluateActivity\(bot, info, false\);/.test(body(mgr, "bool QuestObjectiveTravelDestination::IsActive(")),
    "IsActive delegates to the shared objective checks");
const active = strip(body(mgr, "bool QuestObjectiveTravelDestination::EvaluateActivity("));
const iNeed = active.indexOf("need quest objective::");
const iGate = active.indexOf("QuestSourceDropSatisfied(bot, GetQuestTemplate(), GetObjective(), GetEntry())");
const iG2 = active.indexOf("if (GetEntry() < 0 && info.IsOrganic()");
expect(iNeed > 0 && iGate > iNeed && iG2 > iGate, "IsActive: shared gate after the open-objective check, before G2");
const gate = active.slice(iGate, iG2);
expect(/\)\)\s*return false;/.test(gate) && !/ItemDropSources|SourceDropActive|GetItemCount/.test(gate) &&
    (active.match(/QuestSourceDropSatisfied\(/g) || []).length === 1, "shared objective checks use the rule once");

// ---- focus quest path uses the same rule, no duplicates
const focusStart = choose.indexOf("std::vector<int32> objectiveEntries;");
const focus = strip(choose.slice(focusStart, choose.indexOf("future travel destinations", focusStart)));
expect(/"need quest objective"/.test(focus), "focus path: open objectives only (unchanged)");
expect(/for \(int32 const entry : QuestSourceDropEntries\(bot, quest, uint8\(objective\)\)\)\s*if \(std::find\(objectiveEntries\.begin\(\), objectiveEntries\.end\(\), entry\) == objectiveEntries\.end\(\)\)\s*objectiveEntries\.push_back\(entry\);/.test(focus),
    "focus path: shared source-drop entries, each once");
expect(!/ItemDropSources\(bot, (?!quest->ReqItemId)/.test(focus) && !/SourceDropActive|QuestSourceItemFor/.test(focus), "focus path: no second implementation");
expect(/objectiveEntries\.push_back\(quest->ReqCreatureOrGOId\[objective\]\);/.test(focus) &&
    /template_range::ItemDropSources\(bot, quest->ReqItemId\[objective\]\)/.test(focus) && /template_range::ItemVendorSources\(bot, quest->ReqItemId\[objective\]\)/.test(focus),
    "focus path: target and ReqItemId drop/vendor entries unchanged");
const iItem = focus.indexOf("ItemVendorSources(bot, quest->ReqItemId[objective])"), iSrc = focus.indexOf("QuestSourceDropEntries(");
expect(iItem > 0 && iSrc > iItem, "focus path: source entries added after the ReqItemId entries");

for (const [n, t] of [["QuestSourceItemFor", forFn], ["ReadSourceDrop", read], ["QuestSourceDropEntries", entriesFn], ["QuestSourceDropSatisfied", satisfied], ["relation block", srcBlock], ["focus path", focus.slice(iSrc - 10, iSrc + 300)]])
    expect(!/IsOrganic|TESTBOT|RNDBOT|IsRandomBot|GetAccountId/.test(t), n + ": no bot-population gate");

// ---- no ids
const added = strip(head) + forFn + srcBlock + read + entriesFn + satisfied + gate + focus.slice(iSrc - 10, iSrc + 300);
expect(!/\b(6395|16333|1919|178090|20364)\b/.test(added), "no hardcoded quest/item/creature/gameobject/spell ids");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

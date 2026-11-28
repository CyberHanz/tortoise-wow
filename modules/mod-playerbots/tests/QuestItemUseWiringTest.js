// QUEST_ITEM_USE_20261122 wiring. Pure rules: tests/QuestItemUseTest.cpp.
// Run: node modules/mod-playerbots/tests/QuestItemUseWiringTest.js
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

const mark = "QUEST_ITEM_USE_20261122";
const rules = pb("QuestItemUse.h");
const qv = pb("strategy", "values", "QuestValues.cpp");
const qvH = pb("strategy", "values", "QuestValues.h");
const usage = pb("strategy", "values", "ItemUsageValue.cpp");
const use = pb("strategy", "actions", "UseItemAction.cpp");
const mtt = pb("strategy", "actions", "MoveToTravelTargetAction.cpp");
const trig = pb("strategy", "triggers", "TravelTriggers.cpp");
const trigH = pb("strategy", "triggers", "TravelTriggers.h");
const ctx = pb("strategy", "triggers", "TriggerContext.h");
const travel = pb("strategy", "generic", "TravelStrategy.cpp");
const policy = pb("TravelMovePolicy.h");
const mgr = pb("TravelMgr.cpp");

for (const [n, f] of [["QuestItemUse.h", rules], ["QuestValues.cpp", qv], ["QuestValues.h", qvH], ["ItemUsageValue.cpp", usage],
    ["UseItemAction.cpp", use], ["MoveToTravelTargetAction.cpp", mtt], ["TravelTriggers.cpp", trig], ["TravelTriggers.h", trigH],
    ["TriggerContext.h", ctx], ["TravelStrategy.cpp", travel], ["TravelMovePolicy.h", policy], ["TravelMgr.cpp", mgr]])
    expect(f.includes(mark), "marker in " + n);

// No quest/item/spell ids in the new rules or the new registry.
const newCode = strip(rules) + strip(qv.slice(qv.indexOf("// ---- QUEST_ITEM_USE_20261122"), qv.indexOf("// ---- end QUEST_ITEM_USE_20261122")));
expect(!/\b(1471|1474|1504|1513|1689|1739|1795|1641|1642|1645|1646|1649|1783|1786|6775|6776|6916|6866|8593|7728|9221|9222|6172|6177|5676)\b/.test(newCode),
    "no warlock/paladin quest, item, spell or npc ids in the new code");

// 1. Start items: deterministic trigger in the travel strategy, between the
//    quest requests and the vendor band; all start items checked.
expect(/creators\["quest start item"\]\s*=.*QuestStartItemTrigger/.test(ctx), "trigger registered");
expect(/"quest start item"[\s\S]{0,120}"use random quest item", QuestStartItemRelevance/.test(travel), "travel strategy node");
expect(/QuestStartItemRelevance = 6\.92f/.test(policy), "start item relevance 6.92");
const startTrig = body(trig, "bool QuestStartItemTrigger::IsActive()");
expect(/HasUsableQuestStartItem\(bot\)/.test(startTrig) && /IsInCombat\(\)/.test(startTrig), "start trigger uses the shared check, not in combat");
const randomUse = strip(body(use, "bool UseRandomQuestItemAction::Execute"));
expect(!/urand\(/.test(randomUse), "no random draws for start items");
expect(/for \(Item\* questItem : questItems\)/.test(randomUse), "every carried start item is checked");
expect(/StartItemUsable\(/.test(randomUse) && /QuestItemUseCoolingDown\(/.test(randomUse), "start item rules + cooldown");
expect(/UseItem\(requester, startItemId/.test(randomUse) && !/item->GetEntry\(\)/.test(randomUse.slice(randomUse.indexOf("bool success"))),
    "item id read before the use (AddQuest may free the item)");
expect(/QuestItemUseForget\(/.test(randomUse) && /QuestItemUseRecord\(/.test(randomUse), "accept forgets, refusal is remembered");
const giver = strip(body(use, "bool UseAction::UseQuestGiverItem"));
expect(/bot->AddQuest\(quest, item\)/.test(giver), "quest start path itself unchanged (QUEST_START_ITEM_KEEP)");

// 2. Reservation.
const reserved = strip(body(usage, "bool ItemUsageValue::IsQuestItemReserved"));
expect(/ai::QuestUseItemReserved\(player, itemId\)/.test(reserved), "IsQuestItemReserved covers start/script items");
const qr = strip(body(qv, "bool ai::QuestUseItemReserved"));
expect(/StartItemReserved\(/.test(qr) && /SatisfyQuestClass/.test(qr) && /relatedQuests/.test(qr), "reservation rules");

// 3. Script-target links: built once, ritual / lock key left alone, travel filter.
const build = strip(body(qv, "ScriptUseRegistry BuildScriptUse()"));
expect(/GetSpellScriptTargetBounds\(spellId\)/.test(build), "spell_script_target read");
expect(/QuestRitualObjects\(questId, uint8\(objective\)\)/.test(build) && /QuestLockKeyFor\(questId, uint8\(objective\)\)/.test(build),
    "ritual and lock key objectives stay with their registries");
expect(/ReqSourceId\[i\]/.test(build), "ReqSource items included");
expect(/QuestScriptUseTargets\(questId, uint8\(objective\)\)/.test(qv), "relation map adds indirect targets");
const resolveCall = mgr.indexOf("QuestScriptUseResolve(");
expect(resolveCall > mgr.indexOf("QuestRitualChooseCircles();") && resolveCall < mgr.indexOf("Creating travel destinations."),
    "resolve runs after the spawn map, before destinations");
expect((mgr.match(/QuestScriptUseEntryInactive\(questId, entry\)/g) || []).length === 2, "both destination loops filter rejected pairs");
const range = strip(body(qv, "float ai::QuestUseRange("));
expect(/QuestRitualUsableAt\(/.test(range) && /QuestScriptUseUsableAt\(bot, 0, entry, &reach\)/.test(range), "use range keeps ritual and adds script links");
const canUse = strip(body(qv, "bool CanUseItemOn::Calculate()"));
expect(canUse.indexOf("QuestRitualUsableAt(") < canUse.indexOf("QuestScriptUseUsableAt(bot, itemId, -int32"), "ritual checked before script links on objects");
expect(/IsCorpse\(\)/.test(canUse) && /TargetStateOk\(corpseType, false, corpse\)/.test(canUse), "corpse links");
expect(/ReqSourceId\[i\] == itemId/.test(canUse), "ReqSource items count as carried for the quest");

// 4. Failure memory and travel.
const activity = strip(body(mgr, "bool QuestObjectiveTravelDestination::EvaluateActivity("));
expect(!/QuestItemUseObjectiveCoolingDown/.test(activity), "item failure does not suppress every objective destination");
// QUEST_ITEM_CAST_STOP_20261122: the bool form forwards to the classified one.
const record = strip(body(qv, "quest_item_use::Outcome ai::QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,\n    quest_item_use::UseReason"));
expect(/GetRequiredClasses\(\) != 0/.test(record) && /LOG_BOT_DIAG/.test(qv), "class quest flag + diagnostics");
expect(!/DropQuest|RemoveQuest|AbandonQuest/.test(newCode), "the new code never drops a quest");

// 5. Use action: WORK unchanged, followers in range only, no move for them, casting guard.
const action = strip(body(mtt, "bool UseQuestItemAction::Execute"));
expect(/ItemUseStatusAllowed\(work, QuestItemUseGroupFollower\(ai\), ai->HasRealPlayerMaster\(\)/.test(action), "status rule");
expect((action.match(/MayMoveForUse\(work\)/g) || []).length === 2, "follower never moves for the item");
expect(/IsNonMeleeSpellCasted\(false\)/.test(action), "no new attempt while casting");
expect(/QuestScriptUseWantsCorpse\(bot, entry\)/.test(action) && /FindNearestCreature\(uint32\(entry\), search, false\)/.test(action), "corpse search");
expect(/QuestItemUseRecord\(bot, questId, objective/.test(action), "attempts recorded");
// QUEST_ITEM_CAST_STOP_20261122 added the summon_alive and moving records: every record stays under remember.
expect(/RememberFailures\(entry, wantsCorpse\)/.test(action) &&
    (action.match(/if \(remember(?: && recordItem)?\)/g) || []).length === (action.match(/QuestItemUseRecord\(/g) || []).length &&
    /if \(remember && recordItem\)/.test(action),
    "only gameobject / corpse use points feed the failure memory (a living kill target never cools down)");
expect(/use->UseCarriedItem\(requester, itemId, unit, go\)/.test(action), "cast path unchanged (UseItemInternal)");
const itemTrig = strip(body(trig, "bool QuestItemUseTrigger::IsActive()"));
expect(!/QuestItemUseObjectiveCoolingDown/.test(itemTrig) && /ItemUseStatusAllowed\(false, follower,/.test(itemTrig),
    "trigger: per-item cooldown stays in the action, follower rule retained");
expect(itemTrig.indexOf("if (!work && !follower)") >= 0 && itemTrig.indexOf("if (!work && !follower)") < itemTrig.indexOf("QuestUseRange("),
    "non-followers outside WORK leave before the quest-log scan");
expect(/IsInCombat\(\)/.test(itemTrig), "trigger stays off in combat");

console.log(failed ? `QuestItemUseWiringTest: ${failed} FAILED` : "QuestItemUseWiringTest: all passed");
process.exit(failed ? 1 : 0);

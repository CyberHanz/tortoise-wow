// Source wiring test for LOOT_SOURCE_DIAG_20261108 (diagnostics only).
// Run: node tests/LootSourceDiagWiringTest.js
// Throttle: tests/LootSourceDiagTest.cpp. This checks that the log points sit
// in LootObject::Refresh, AddAllLootAction::AddLoot, LootAction::Execute,
// OpenLootAction::Execute and StoreLootAction::Execute, that every added
// block only logs (no return, no target/stack change, packet read from a
// copy), that the gate is the shared ReqSource drop rule for every bot and
// that no ids were hardcoded.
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
// The statement starting at the first match of re, up to its ';' at depth 0.
function statement(text, re) {
    const m = re.exec(text);
    if (!m) return "";
    let i = m.index, depth = 0;
    for (; i < text.length; i++) {
        if ("({".includes(text[i])) depth++;
        else if (")}".includes(text[i])) depth--;
        else if (text[i] === ";" && depth === 0) break;
    }
    return text.slice(m.index, i + 1);
}
const marker = "LOOT_SOURCE_DIAG_20261108";
const sideEffects = /\breturn\b|->Set\(|->Remove\(|->Add\(|RESET_AI_VALUE|SetPending|HandleLoot|this->guid\s*=|skillId\s*=/;

const stack = pb("LootObjectStack.cpp");
const head = pb("LootSourceDiag.h");
const addLoot = pb("strategy", "actions", "AddLootAction.cpp");
const lootAction = pb("strategy", "actions", "LootAction.cpp");
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");

for (const [n, f] of [["LootSourceDiag.h", head], ["LootObjectStack.cpp", stack], ["AddLootAction.cpp", addLoot],
    ["LootAction.cpp", lootAction], ["QuestValues.cpp", qv], ["QuestValues.h", qvH]])
    expect(f.includes(marker), "marker in " + n);

// ---- gate: shared rule, incomplete quests, all bots
const gate = strip(body(qv, "bool ai::QuestSourceDropFor("));
expect(/QuestSourceDropEntries\(bot, quest, objective\)/.test(gate), "gate reuses QuestSourceDropEntries (item still missing)");
expect(/QUEST_STATUS_INCOMPLETE/.test(gate) && /m_rewarded/.test(gate), "gate: incomplete, not rewarded quests only");
expect(/bool QuestSourceDropFor\(Player\* bot, int32 entry, uint32\* questId = nullptr, uint32\* itemId = nullptr\);/.test(qvH), "gate declared");
expect(!/IsOrganic|TESTBOT|RNDBOT|IsRandomBot|GetAccountId/.test(gate), "gate: no bot-population filter");

// ---- throttle and output
const impl = strip(stack.slice(stack.indexOf("thread_local ai::loot_source_diag::Throttle"), stack.indexOf("void QuestGatherDiag::CountChecked()")));
expect(/thread_local ai::loot_source_diag::Throttle tLootSourceDiag;/.test(stack), "per-thread throttle, no lock");
expect(/GateFresh\(entry, now\)[\s\S]*QuestSourceDropFor\(bot, int32\(creature->GetEntry\(\)\)/.test(impl), "gate cached per bot/corpse");
expect(/if \(!entry\.source\)\s*return false;/.test(impl) && /ShouldLog\(entry, stage, OutcomeHash\(result\), now\)/.test(impl),
    "only source corpses, throttled per bot/corpse/stage/outcome");
expect(/Key\(bot->GetGUIDLow\(\), creature->GetGUIDLow\(\)\)/.test(impl), "key is bot + corpse");
expect(/Log::Instance\(\)\.out\(LOG_BOT_DIAG,\s*"\[LootSourceDiag\]/.test(impl), "writes to botdiag.log");
for (const f of ["lootable=", "tapped=", "canloot=", "questloot=", "dist=", "maxloot=", "moving=", "motion=", "loot_questitems="])
    expect(impl.includes(f), "log line has " + f);
expect(!/->Set\(|->Remove\(|->Add\(|SetLootGuid|HandleLoot|is_looted\s*=/.test(impl), "implementation has no side effects on loot or targets");
expect(/LOG_INTERVAL_MS = 30000/.test(head) && /MAX_ENTRIES = 4096/.test(head), "30 s per outcome, bounded map");

// ---- 1. Refresh: after the lootable/tapped block, before the skin gate, log only
const refresh = strip(body(stack, "void LootObject::Refresh("));
const iTapped = refresh.indexOf("if (creature->IsTappedBy(bot))");
const iLog = refresh.indexOf("loot_source_diag::LogRefresh(bot, creature,");
const iSkin = refresh.indexOf("if (!this->guid.IsEmpty() || creature->HasFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE))");
expect(iTapped > 0 && iLog > iTapped && iSkin > iLog, "Refresh: log between the tap decision and the skin gate");
const refreshLog = statement(refresh, /loot_source_diag::LogRefresh\(/);
expect(/"accepted"/.test(refreshLog) && /"rejected_not_tapped"/.test(refreshLog) && /"rejected_not_lootable"/.test(refreshLog), "Refresh: result and reject reason");
expect(!sideEffects.test(refreshLog), "Refresh: log statement only");
expect(/if \(creature->IsTappedBy\(bot\)\)\s*\{[\s\S]*?this->guid = guid;/.test(refresh), "Refresh: tap rule unchanged");

// ---- 2. AddLoot: every reject and the add
const add = strip(body(addLoot, "bool AddAllLootAction::AddLoot("));
const lambda = add.slice(add.indexOf("auto reject"), add.indexOf("LootObject loot(bot, guid);"));
expect(/\[this, guid\]/.test(lambda) && /LogAddLoot\(bot, guid, LootSourceDiagReason\(reason\)\);\s*return false;/.test(lambda),
    "AddLoot: every reject logs its reason, still returns false");
expect(/QuestGatherDiag::CountReject\(reason\)/.test(lambda), "AddLoot: quest gather counter kept");
expect(/bool added = AI_VALUE\(LootObjectStack\*, "available loot"\)->Add\(guid\);\s*loot_source_diag::LogAddLoot\(bot, guid, added \? "added" : "rejected_duplicate"\);/.test(add),
    "AddLoot: added / duplicate after the real Add");
expect(/return added;\s*\}$/.test(add.trim()), "AddLoot: return value unchanged");
const reasons = strip(body(addLoot, "static char const* LootSourceDiagReason("));
for (const r of ["NoObject", "Empty", "Impossible", "Height", "Range", "Hostile", "Bags", "MasterLoot"])
    expect(new RegExp("QuestGatherDiag::" + r + ":").test(reasons), "reason text for " + r);

// ---- 3. LootAction / OpenLootAction / StoreLootAction
const select = strip(body(lootAction, "bool LootAction::Execute("));
expect(/LogSelect\(bot, candidate\.guid, "skipped_master_range"\);\s*continue;/.test(select), "select: skip logged, still continue");
expect(/LogSelect\(bot, lootObject\.guid, "selected"\);/.test(select) && select.indexOf('"selected"') > select.indexOf("if (lootObject.IsEmpty())"),
    "select: chosen target logged after the empty check");
const open = strip(body(lootAction, "bool OpenLootAction::Execute("));
const openLog = statement(open, /loot_source_diag::LogOpen\(/);
expect(open.indexOf("DoLoot(lootObject, pendingSpellId)") < open.indexOf("LogOpen(") &&
    open.indexOf("LogOpen(") < open.indexOf("if (result == LootOpenResult::NotStarted)"), "open: result logged right after DoLoot");
for (const r of ["not_started", "pending_loot_sent", "drop", "started_no_response"])
    expect(openLog.includes('"' + r + '"'), "open result " + r);
expect(!sideEffects.test(openLog), "open: log statement only");
const store = strip(body(lootAction, "bool StoreLootAction::StoreResponse("));
const errBlock = store.slice(store.indexOf("WorldPacket errorCopy"), store.indexOf("AI_VALUE(LootObjectStack*, \"available loot\")->Remove(guid);"));
expect(/WorldPacket errorCopy\(event\.getPacket\(\)\)/.test(errBlock) && /LogResponse\(bot, guid, errorText, 0, 0, -1\)/.test(errBlock) && !sideEffects.test(errBlock),
    "response: loot error logged from a copy");
const respStart = store.indexOf("if (uint32 const sourceItem = loot_source_diag::SourceItemOf(bot, guid))");
const respBlock = body(store.slice(respStart), "if (uint32 const sourceItem");
expect(respStart > store.indexOf("[BOT LOOT] %s: StoreLoot") && respStart < store.indexOf("Loot* loot = sLootMgr.GetLoot(bot, guid);"), "response: logged before the loot is taken");
expect(/WorldPacket copy\(event\.getPacket\(\)\);\s*copy\.rpos\(p\.rpos\(\)\);/.test(respBlock) && !/\bp >>|p\.rpos\(\d|p\.read_skip/.test(respBlock),
    "response: item list read from a copy, p untouched");
expect(!sideEffects.test(respBlock), "response: log only");

// ---- no ids
const added = strip(head) + gate + impl + refreshLog + lambda + reasons + openLog + errBlock + respBlock;
expect(!/\b(6395|16333|1919|178090|20364)\b/.test(added), "no hardcoded quest/item/creature/gameobject/spell ids");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

// Source wiring test for QUEST_GO_LOOT_CONFLICT_FIX_20261107.
// Run: node tests/QuestGoLootConflictWiringTest.js
// Pure rule and models: tests/QuestGoLootConflictTest.cpp. This checks the real
// hooks: LootObject::Refresh and IsQuestGatherTarget leave an object with an
// open key-item-spell objective out of the loot path, the quest-object scan no
// longer counts such objectives, the existing QuestLockKeyUse link map is the
// only source, normal loot/gather stays, the quest item use still finds the
// object and outranks grind/rpg, and no ids were hardcoded.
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
const marker = "QUEST_GO_LOOT_CONFLICT_FIX_20261107";

const loot = pb("LootObjectStack.cpp");
const addLoot = pb("strategy", "actions", "AddLootAction.cpp");
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const head = pb("QuestLockKeyUse.h");
const lootAction = pb("strategy", "actions", "LootAction.cpp");
const mtt = pb("strategy", "actions", "MoveToTravelTargetAction.cpp");
const lootStrat = pb("strategy", "generic", "LootNonCombatStrategy.cpp");
const travelStrat = pb("strategy", "generic", "TravelStrategy.cpp");
const policy = pb("TravelMovePolicy.h");
const grind = pb("strategy", "generic", "GrindingStrategy.cpp");
const rpg = pb("strategy", "generic", "RpgStrategy.cpp");

for (const [n, f] of [["LootObjectStack.cpp", loot], ["AddLootAction.cpp", addLoot], ["QuestValues.cpp", qv], ["QuestValues.h", qvH], ["QuestLockKeyUse.h", head]])
    expect(f.includes(marker), "marker in " + n);

// ---- 1. Refresh: skip first, then the old rules
const refresh = strip(body(loot, "void LootObject::Refresh("));
const goPart = refresh.slice(refresh.indexOf("GameObject* go = ai->GetGameObject(guid);"));
const iSkip = goPart.indexOf("QuestLockKeyObjectiveOpen(bot, go->GetEntry())");
expect(iSkip > 0 && iSkip < goPart.indexOf("bool isQuestItemOnly") && iSkip < goPart.indexOf("sLockStore.LookupEntry(lockId)"),
    "Refresh: skip before quest-item and lock rules");
expect(/if \(QuestLockKeyObjectiveOpen\(bot, go->GetEntry\(\)\)\)\s*\{[\s\S]*?return;\s*\}/.test(goPart), "Refresh: skip returns with an empty loot object");
expect(/case LOCK_KEY_ITEM:[\s\S]*reqItem = lockInfo->Index\[i\];/.test(goPart) && /case LOCK_KEY_SKILL:/.test(goPart) && /case LOCK_KEY_NONE:/.test(goPart),
    "Refresh: lock rules for other objects unchanged");
expect(/creature && sServerFacade\.GetDeathState\(creature\) == CORPSE/.test(refresh), "Refresh: creature loot unchanged");

// ---- 1. IsQuestGatherTarget: same rule, after the type/quest-object checks
const gather = strip(body(loot, "bool LootObject::IsQuestGatherTarget("));
const iType = gather.indexOf("GAMEOBJECT_TYPE_GOOBER"), iForQuests = gather.indexOf("IsGameObjectForQuests"),
    iKey = gather.indexOf("QuestLockKeyObjectiveOpen(bot, go->GetEntry())"), iActivate = gather.indexOf("return go->ActivateToQuest(bot);");
expect(iType >= 0 && iForQuests > iType && iKey > iForQuests && iActivate > iKey, "IsQuestGatherTarget: key objective excluded, other quest goobers still ActivateToQuest");

// ---- 6. no requeue / no per-tick scan for it
const pending = strip(body(addLoot, "bool AddQuestObjectLootAction::HasPendingGatherObjective("));
expect(/if \(quest->ReqCreatureOrGOId\[objective\] < 0 && !QuestLockKeyFor\(entry\.first, uint8\(objective\)\)\)/.test(pending),
    "quest-object scan: key-item-spell objectives are not gather objectives");
expect(/ItemComesFromGameObject\(bot, itemId\)/.test(pending), "quest-object scan: item gather objectives unchanged");
const addLootFn = strip(body(addLoot, "bool AddAllLootAction::AddLoot("));
expect(/WorldObject\* wo = loot\.GetWorldObject\(bot\);/.test(addLootFn) && /if \(loot\.IsEmpty\(\)\)/.test(addLootFn),
    "AddLoot rejects the empty loot object (never enters the stack)");
const scan = strip(body(addLoot, "bool AddQuestObjectLootAction::Execute("));
expect(/if \(!LootObject::IsQuestGatherTarget\(bot, go\)\)\s*continue;/.test(scan), "scan skips it before CountFound/AddLoot");
const order = strip(body(loot, "std::vector<LootObject> LootObjectStack::OrderByDistance("));
expect(/if \(!lootObject\.IsLootPossible\(bot\)\)\s*continue;/.test(order), "stack ordering drops a non-loot object");

// ---- 2. only the QuestLockKeyUse link map
const open = strip(body(qv, "bool ai::QuestLockKeyObjectiveOpen("));
expect(/QuestItemChains\(\)\.lockKeyByObject/.test(open) && /objects\.find\(goEntry\)/.test(open), "link map, one lookup by object");
expect(/QUEST_STATUS_INCOMPLETE/.test(open) && /!status->second\.m_rewarded/.test(open), "active, incomplete quest only");
expect(/ObjectiveNeedsKeyCast\(true, incomplete, have, quest->ReqCreatureOrGOCount\[link\.objective\]\)/.test(open), "objective still short (pure rule)");
expect(!/GetItemCount/.test(open), "carried key not required for the skip");
expect(/quest_lock_key::Link const\* QuestLockKeyFor\(uint32 questId, uint8 objective\);/.test(qvH) && /bool QuestLockKeyObjectiveOpen\(Player\* bot, uint32 goEntry\);/.test(qvH),
    "QuestLockKeyFor / QuestLockKeyObjectiveOpen declared");

// ---- 5. same for TESTBOTs and RNDBOTs
for (const [n, t] of [["QuestLockKeyObjectiveOpen", open], ["IsQuestGatherTarget", gather], ["HasPendingGatherObjective", pending]])
    expect(!/IsOrganic|TESTBOT|RNDBOT|IsRandomBot|GetAccountId/.test(t), n + ": no bot-population gate");

// ---- 3. the quest item use still finds the object and can win in range
const useAct = strip(body(mtt, "bool UseQuestItemAction::Execute("));
expect(/FindNearestGameObject\(/.test(useAct) && !/available loot|LootObject/.test(useAct), "UseQuestItemAction finds the object itself");
const usable = strip(body(qv, "bool ai::QuestLockKeyUsableAt("));
expect(/ShouldUseKey\(true, incomplete, bot->GetItemCount\(link\.sourceItem, false\)/.test(usable), "QuestLockKeyUsableAt unchanged");
expect(/QuestItemUseRelevance = 5\.2f/.test(policy) && /"use quest item", QuestItemUseRelevance/.test(travelStrat), "use quest item at 5.2");
expect(/"attack anything", 5\.0f/.test(grind) && /"choose rpg target", 5\.0f/.test(rpg) && /"move to rpg target", 5\.0f/.test(rpg), "grind/rpg stay below it (5.0)");
expect(/"add quest object loot", 5\.8f/.test(lootStrat) && /"loot", LootSelectRelevance/.test(lootStrat) && /"open loot", 8\.0f/.test(lootStrat),
    "loot relevances (loot = LootSelectRelevance, LOOT_SELECT_PRIORITY_20261108; never active for this object)");
expect(/"val::travel target ready"[\s\S]*?"move to travel target"/.test(travelStrat) && /"val::travel target traveling"[\s\S]*?"move to travel target"/.test(travelStrat),
    "travel move (5.5) only in READY/TRAVEL, not in WORK");
expect(/LootObject::IsQuestGatherTarget\(bot, go\)/.test(lootAction), "LootAction goober branch itself untouched");

// ---- no ids
const added = strip(head.slice(head.indexOf(marker)) + open + goPart.slice(iSkip, iSkip + 400) + gather + pending);
expect(!/\b(877|5068|5206|3737)\b/.test(added), "no hardcoded quest/item/spell/gameobject ids");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

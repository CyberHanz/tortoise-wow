// Source wiring test for QUEST_SCRIPT_ITEM_SOURCE_20261108.
// Run: node tests/QuestScriptItemSourceWiringTest.js
// Pure rules: tests/QuestScriptItemSourceTest.cpp. This checks the real hooks:
// config (data only), relation map, objective level exemption, the pick-up skip
// on all three pick-up paths, script gossip in the rpg trigger and gossip
// action with a defined option, no professions, no bot-population gate, no ids.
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
const marker = "QUEST_SCRIPT_ITEM_SOURCE_20261108";

const head = pb("QuestScriptItemSource.h");
const cfgH = pb("PlayerbotAIConfig.h"), cfg = pb("PlayerbotAIConfig.cpp");
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");
const accept = pb("strategy", "actions", "AcceptQuestAction.cpp");
const rpgT = pb("strategy", "triggers", "RpgTriggers.cpp");
const gossip = pb("strategy", "actions", "GossipHelloAction.cpp"), gossipH = pb("strategy", "actions", "GossipHelloAction.h");

for (const [n, f] of [["QuestScriptItemSource.h", head], ["PlayerbotAIConfig.h", cfgH], ["PlayerbotAIConfig.cpp", cfg], ["QuestValues.cpp", qv],
    ["QuestValues.h", qvH], ["TravelMgr.cpp", mgr], ["TravelMgr.h", mgrH], ["AcceptQuestAction.cpp", accept], ["RpgTriggers.cpp", rpgT], ["GossipHelloAction.cpp", gossip]])
    expect(f.includes(marker), "marker in " + n);

// ---- config: data only
expect(/questScriptItemSources = ai::quest_script_item::Parse\(config\.GetStringDefault\("AiPlayerbot\.QuestScriptItemSources", "80900:80865"\)\)/.test(cfg),
    "sources from config (default = this world's script data)");
expect(/skipQuestsWithoutItemSource = config\.GetBoolDefault\("AiPlayerbot\.SkipQuestsWithoutItemSource", true\)/.test(cfg), "skip switch, default on");
expect(/QuestScriptItemSourceFor\(uint32 npcEntry, uint32 itemId = 0\) const/.test(cfgH), "lookup helper");
expect(/disableProfessions = config\.GetBoolDefault\("AiPlayerbot\.DisableProfessions", false\)/.test(cfg), "DisableProfessions untouched");

// ---- relation map: script npc like a vendor, same flag
const calc = strip(body(qv, "EntryQuestRelationMap EntryQuestRelationMapValue::Calculate("));
const iVendor = calc.indexOf("vendorListName, quest->ReqItemId[objective]");
const iScript = calc.indexOf("sPlayerbotAIConfig.questScriptItemSources");
expect(iVendor > 0 && iScript > iVendor, "script sources after the vendor block");
expect(/if \(source\.itemId == quest->ReqItemId\[objective\]\)\s*rMap\[int32\(source\.npcEntry\)\]\[questId\] \|= relationFlag;/.test(calc), "npc added for the objective that needs the item");
const needed = strip(body(qv, "quest_script_item::Source const* ai::NeededScriptItemSource("));
expect(/ItemUsageValue::IsNeededForQuest\(bot, source\.itemId\)/.test(needed), "needed = open quest still short of the item");

// ---- objective level: talk, not fight
const objPossible = strip(body(mgr, "bool QuestObjectiveTravelDestination::IsPossible("));
expect(/QuestScriptItemSourceFor\(uint32\(GetEntry\(\)\), GetQuestTemplate\(\)->ReqItemId\[GetObjective\(\)\]\)\)\s*skipKillableCheck = true;/.test(objPossible),
    "script source skips the creature level check (as a vendor)");
const fold = strip(body(mgr, "void TravelMgr::BuildQuestObjectiveLevelTable("));
expect(/scriptSource = quest->ReqItemId\[objective\] &&\s*sPlayerbotAIConfig\.QuestScriptItemSourceFor/.test(fold) && /if \(!vendor && !scriptSource\)/.test(fold),
    "pick-up level table treats it like a vendor");

// ---- pick-up skip
const missing = strip(body(mgr, "bool TravelMgr::QuestItemSourceMissing("));
expect(/!sPlayerbotAIConfig\.skipQuestsWithoutItemSource/.test(missing) && /std::atomic_load\(&questObjectiveLevels\)/.test(missing), "switch and loaded guard");
expect(/GetQuestDestinations\(purpose, questId\) \|\|\s*\(organic && GetOrganicOnlyQuestDestinations\(purpose, questId\)\)/.test(missing), "destinations per bot kind (legacy / organic)");
expect(/TravelDestinationPurpose\(1u << \(objective \+ 1\)\)/.test(missing), "objective purpose = relation flag");
expect(/ObjectiveHasSource\(count, carried, itemId == quest->GetSrcItemId\(\), hasDestination\)/.test(missing), "carried / quest source item / destination");
expect(!/Craft|craft|Profession|Spell|spell/.test(missing), "crafting is never a source");
const forBot = strip(body(mgr, "bool TravelMgr::ItemSourceMissingForBot("));
expect(/HasRealPlayerMaster\(\)/.test(forBot) && /FindQuestSlot\(questId\) < MAX_QUEST_LOG_SIZE/.test(forBot) && /GetQuestRewardStatus\(questId\)/.test(forBot),
    "autonomous bots, pick-up only (quests in the log never dropped)");
expect(/IsOrganicCreateBotAccount/.test(forBot) && !/return false;\s*\/\/.*RNDBOT|IsRandomBot/.test(forBot), "organic decides only which destinations count; RNDBOTs included");
const giver = strip(body(mgr, "bool QuestRelationTravelDestination::IsPossible("));
expect(/if \(!forceThisQuest && sTravelMgr\.QuestItemSourceMissing\(quest, info\.IsOrganic\(\)\)\)\s*return false;/.test(giver), "no pick-up trip");
const proc = strip(body(accept, "bool AcceptAllQuestsAction::ProcessQuest("));
expect(/TravelMgr::ItemSourceMissingForBot\(bot, quest->GetQuestId\(\)\)/.test(proc) && proc.indexOf("ItemSourceMissingForBot") < proc.indexOf("AcceptQuest(requester"),
    "accept refused before AcceptQuest");
expect(/TravelMgr::ItemSourceMissingForBot\(bot, questId\)/.test(strip(body(rpgT, "bool PickupRefused("))), "rpg start quest uses the same rule");

// ---- script gossip
const trig = strip(body(rpgT, "bool RpgGossipTalkTrigger::IsActive("));
expect(/ScriptGossipAllowed\(dbMenu, sPlayerbotAIConfig\.QuestScriptItemSourceFor\(guidP\.GetEntry\(\)\) != nullptr, scriptSource != nullptr\)/.test(trig),
    "trigger: database menu, or a needed script source");
expect(trig.indexOf("ScriptGossipAllowed") < trig.indexOf("sScriptDevAIMgr.OnGossipHello"), "permission before the script runs");
expect(/if \(scriptSource\)\s*return quest_script_item::OptionToSelect\(scriptSource->option, menu\.MenuItemCount\(\)\) >= 0;/.test(trig), "trigger: only with a defined option");
const exec = strip(body(gossip, "bool GossipHelloAction::Execute("));
expect(/ScriptGossipAllowed\(dbMenu, sPlayerbotAIConfig\.QuestScriptItemSourceFor\(pCreature->GetEntry\(\)\) != nullptr, scriptSource != nullptr\)/.test(exec), "action: same permission");
expect(/int const option = quest_script_item::OptionToSelect\(scriptSource->option, [^;]*MenuItemCount\(\)\);\s*if \(option < 0\)\s*return false;\s*ProcessGossip\(requester, guid, option, false\);/.test(exec),
    "action: configured/only option, never random");
expect(/else\s*ProcessGossip\(requester, guid, -1\);/.test(exec), "database menus keep the old pick");
expect(/bool ProcessGossip\(Player\* requester, ObjectGuid creatureGuid, int menuToSelect, bool feedback = true\);/.test(gossipH), "silent pick option");

// ---- no ids in the AI, no population gate
const aiCode = strip(head) + calc.slice(iScript - 200, iScript + 400) + needed + missing + forBot + trig + exec;
expect(!/\b(80315|60140|80865|80900|1251|806)\b/.test(aiCode), "no quest/npc/item ids in the AI code");
for (const [n, t] of [["QuestItemSourceMissing", missing], ["trigger", trig], ["action", exec], ["NeededScriptItemSource", needed]])
    expect(!/IsRandomBot|TESTBOT|RNDBOT|GetAccountId/.test(t), n + ": no bot-population gate");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

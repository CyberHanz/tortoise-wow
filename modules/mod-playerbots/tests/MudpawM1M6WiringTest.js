// Source wiring test for the Mudpaw/Blackstone round (M1..M6, 20261025).
// Run: node tests/MudpawM1M6WiringTest.js
// Pure rules: tests/MudpawM1M6Test.cpp. This checks the hooks, that every new
// behaviour is gated to organic TESTBOTs, that no quest ids were hardcoded and
// that the diagnostics default to off.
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
const organicRe = /IsOrganicCreateBotAccount|IsOrganic\(\)|IsOrganicTestbot\(/;

const node = pb("TravelNode.cpp"), nodeH = pb("TravelNode.h");
const mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const accept = pb("strategy", "actions", "AcceptQuestAction.cpp");
const rpg = pb("strategy", "triggers", "RpgTriggers.cpp");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const drop = pb("strategy", "actions", "DropQuestAction.cpp"), dropH = pb("strategy", "actions", "DropQuestAction.h");
const cfg = pb("PlayerbotAIConfig.cpp"), cfgH = pb("PlayerbotAIConfig.h");
const conf = pb("aiplayerbot.conf.dist.in");
const heads = ["TravelGraphFallback.h", "QuestItemChain.h", "QuestAcceptLevel.h", "CleanQuestProgress.h", "QuestReturnPolicy.h", "OrganicQuestDiag.h"].map((h) => pb(h));

// ---- markers
for (const [m, files] of [
    ["TRAVEL_GRAPH_FALLBACK_M1_20261025", [node, nodeH, heads[0]]],
    ["QUEST_ITEM_CHAIN_M2_20261025", [qv, qvH, mgr, heads[1]]],
    ["QUEST_ACCEPT_LEVEL_M3_20261025", [mgr, mgrH, accept, rpg, heads[2]]],
    ["CLEANQUEST_PROGRESS_M4_20261025", [drop, dropH, heads[3]]],
    ["MINE_ROUTE_M5_20261025", [choose, heads[4]]],
    ["ORGANIC_DIAG_M6_20261025", [mgr, cfg, cfgH, conf, heads[5]]],
]) expect(files.every((f) => f.includes(m)), "marker " + m);

// ---- M1
const full = body(node, "TravelPath TravelNodeMap::getFullPath(");
expect(full.includes("fallbackApplies = noRouteSnapApplies") && !full.includes("IsOrganicCreateBotAccount"), "M1 uses synthetic bot scope");
expect(full.includes("ShouldUsePartialPath(fallbackApplies, sameMap, total, total - remaining, beginPath.size())"), "M1 reuses the existing prefix");
expect(full.includes("!walkAllowed(beginPath, safety)") && full.includes("partial.MarkPartialWalk("), "M1 checks R2 before marking the partial walk");
expect(!full.includes("ProgressCache"), "M1 has no shared cache");
expect(/IsOrganicOnlyNodeName\(node->getName\(\)\)/.test(node), "M1 SQL nodes tagged by name on load");
expect(/isGossipTaxiNode\(node\) \|\| isOrganicOnlyNode\(node\)/.test(node), "M1 organic-only nodes excluded for other units in getRoute");
expect(/m_organicOnlyNodes\.erase\(node\)/.test(node), "M1 removeNode keeps the set consistent");
expect(/std::set<TravelNode\*> m_organicOnlyNodes/.test(nodeH), "M1 node set declared");
expect(!/->find\([^)]*\)->second/.test(body(node, "void TravelNodeMap::loadNodeStore(")), "M1 safe link/path lookup on load");

// ---- M2
expect(/static QuestItemChainRegistry const registry = BuildQuestItemChains\(\)/.test(qv), "M2 registry built once (thread safe static)");
expect(/RequiresSpellFocus/.test(qv) && /SpellCreates\(/.test(qv) && /ReqSourceId\[i\]/.test(qv) && /GetSrcItemId\(\)/.test(qv), "M2 data driven: SrcItem/ReqSource, CREATE_ITEM, spell focus");
const rel = body(qv, "EntryQuestRelationMap EntryQuestRelationMapValue::Calculate(");
expect(/if \(fullTemplateRange && quest->ReqItemId\[objective\]/.test(rel), "M2 relations only in the full (organic) map");
expect(/GAI_VALUE2\(std::list<int32>, dropListName, link->sourceItem\)/.test(rel), "M2 source item drops become destinations");
expect(/rMap\[-static_cast<int32>\(goEntry\)\]/.test(rel), "M2 spell focus objects become destinations");
expect(/QuestChainItemUsableAt\(bot, itemId, gameObject->GetEntry\(\), &chainRange\)/.test(qv), "M2 CanUseItemOn uses the chain at the focus");
const usable = body(qv, "bool ai::QuestChainItemUsableAt(");
expect(/IsOrganicTestbot\(bot\)/.test(usable), "M2 usage gated to organic");
expect(/SpellFocusOfObject\(objectEntry\) && IsOrganicTestbot\(bot\)/.test(body(qv, "float ai::QuestUseRange(")), "M2 use range gated to organic");
expect(/addUnique\(requiredSpellItems, link->sourceItem\)/.test(mgr), "M2 focus object requires the source item (G2)");
expect(/GetEntry\(\) > 0 && info\.IsOrganic\(\) && !ai->HasRealPlayerMaster\(\)[\s\S]{0,200}QuestItemChainFor/.test(mgr), "M2 stop looting sources when enough are carried (organic)");

// ---- M3
expect(/info\.IsOrganic\(\) && !forceThisQuest &&\s*sTravelMgr\.IsOrganicPickupLevelBlocked\(/.test(mgr), "M3 giver IsPossible uses the objective level rule (organic)");
expect(/ObjectiveQuestLevelAllowed\(/.test(mgr) && /ObjectiveCreatureLevelAllowed\(/.test(mgr), "M3 objective IsPossible shares the rule");
const blocked = body(mgr, "bool TravelMgr::OrganicPickupBlockedForBot(");
expect(/IsOrganicCreateBotAccount/.test(blocked) && /HasRealPlayerMaster/.test(blocked), "M3 organic, no real master only");
expect(/FindQuestSlot\([^)]*\) < MAX_QUEST_LOG_SIZE/.test(blocked), "M3 quests already in the log stay");
expect(/TravelMgr::OrganicPickupBlockedForBot\(bot, quest->GetQuestId\(\)\)/.test(accept), "M3 accept refuses");
expect(/PickupRefused\(/.test(rpg) && /OrganicPickupBlockedForBot/.test(rpg), "M3 RPG giver check matches");
expect(/BuildQuestObjectiveLevelTable\(\);/.test(mgr) && /atomic_store/.test(mgr), "M3 table built at load, published once");

// ---- M4
const dq = body(drop, "void CleanQuestLogAction::DropQuestType(");
expect(organicRe.test(dq), "M4 organic gate");
expect(/MayDrop\(organic, progress, logFull, hasProgress\)/.test(dq), "M4 progress protected unless log full");
expect(/organic \? HasRealProgress\(bot, quest\) : HasProgress\(bot, quest\)/.test(dq), "M4 legacy HasProgress kept for others");
const real = body(drop, "bool CleanQuestLogAction::HasRealProgress(");
expect(real && !/ObjectiveText/.test(real), "M4 ObjectiveText is not progress");
expect(/ReqSourceId\[i\]/.test(real), "M4 carried source items count");
expect(/static bool HasRealProgress\(/.test(dropH), "M4 declared");

// ---- M5
const started = body(choose, "StartedObjectiveStillOpen(");
expect(/if \(organic\)[\s\S]*IsPossible\(\*info\)/.test(started), "M5 impossible objectives do not hold a turn-in (organic)");
expect(/ObjectiveDone\(/.test(started), "M5 done objectives do not hold a turn-in");
expect(/KeepOwnTurnIn\(organicTurnIn, ownTurnIn, startedObjective, logFull, staleTurnIn\)/.test(choose), "M5 stale hand-in rule");

// ---- M6
expect(/organicQuestDiag = false/.test(cfgH) && /GetBoolDefault\("AiPlayerbot\.OrganicQuestDiag", false\)/.test(cfg), "M6 config default off");
expect(/^AiPlayerbot\.OrganicQuestDiag = 0$/m.test(conf), "M6 conf.dist.in documents the key, off");
const en = body(mgr, "bool TravelMgr::OrganicDiagEnabled(");
expect(/organicQuestDiag/.test(en) && /IsOrganicCreateBotAccount/.test(en), "M6 organic only");
expect(/Throttle/.test(mgr) && /\.Allow\(/.test(body(mgr, "void TravelMgr::LogOrganicDiag(")), "M6 throttled");
expect(/Kind::NoRoute/.test(node) && /Kind::Drop/.test(drop) && /Kind::Objective/.test(choose), "M6 NO_ROUTE, drop and objective lines");

// ---- no quest ids / zone ids in the new rules
const stripComments = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");
const added = stripComments(heads.join("\n") + usable + body(qv, "QuestItemChainRegistry BuildQuestItemChains(") + full.slice(full.indexOf("fallbackApplies")) + blocked + real + started);
expect(!/\b(746|41169|5536|4702|4703|4954|17190)\b/.test(added), "no hardcoded quest/item/zone ids in M1..M6 code");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

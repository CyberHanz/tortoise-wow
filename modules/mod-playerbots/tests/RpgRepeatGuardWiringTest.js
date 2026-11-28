// Source wiring test for RPG_REPEAT_GUARD_20261122 (tmp/IMPL_RPG_REPEAT_20261122.md).
// Run: node tests/RpgRepeatGuardWiringTest.js
// Pure rules and loop model: tests/RpgRepeatGuardTest.cpp.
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
const count = (t, s) => t.split(s).length - 1;

const rules = pb("RpgRepeatGuard.h");
const trig = pb("strategy", "triggers", "RpgTriggers.cpp");
const choose = pb("strategy", "actions", "ChooseRpgTargetAction.cpp");
const subC = pb("strategy", "actions", "RpgSubActions.cpp"), subH = pb("strategy", "actions", "RpgSubActions.h");
const tval = pb("strategy", "values", "TargetValue.h"), vctx = pb("strategy", "values", "ValueContext.h");
const cfgH = pb("PlayerbotAIConfig.h"), cfgC = pb("PlayerbotAIConfig.cpp");
const conf = pb("aiplayerbot.conf.dist.in");
const travelC = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const qtFocus = pb("QuestTakerWorkFocus.h"), qtCond = pb("QuestTakerCondition.h");

// ---- markers / standalone
for (const [n, t] of Object.entries({ rules, trig, choose, subC, subH, tval, vctx, cfgH, cfgC, conf }))
    expect(t.includes("RPG_REPEAT_GUARD_20261122") || t.includes("RpgRevisitDelay"), `marker in ${n}`);
expect(!/#include "/.test(rules), "RpgRepeatGuard.h stays standalone");

// ---- no hardcoded ids in the new code
const added = [rules, body(trig, "bool RpgGossipTalkTrigger::IsActive"), body(subC, "void RpgHelper::AfterIdleExecute")].map(strip).join("\n");
expect(!/\b(51561|4732|384|1786|57367)\b/.test(added), "no bot / npc / quest ids");

// ---- 1. gossip trigger: database menu needs a conversation option
const gt = strip(body(trig, "bool RpgGossipTalkTrigger::IsActive"));
expect(/bool const scripted = sScriptDevAIMgr\.OnGossipHello\(bot, creature\);/.test(gt), "script hello result kept");
expect(/if \(!scripted\)\s*\{\s*bot->PrepareGossipMenu/.test(gt), "PrepareGossipMenu only without script (as before)");
expect(/IsConversationGossipOption\(menu\.GetItem\(i\)\.m_gOptionId\)/.test(gt), "option ids checked");
expect(gt.indexOf("scriptSource->option") < gt.indexOf("IsConversationGossipOption"), "script item source path first, unchanged");
expect(count(gt, "PrepareGossipMenu") === 1, "no extra menu preparation");

// ---- 2. revisit memory
expect(/class RpgRecentTargetsValue : public ManualSetValue<rpg_repeat::RecentTargets&>/.test(tval), "value class");
expect(/creators\["rpg recent targets"\]/.test(vctx), "value registered");
const gtg = strip(body(choose, "ChooseRpgTargetAction::GetTargets"));
expect(/bool const revisitGuard = sPlayerbotAIConfig\.rpgRevisitDelay && !recentTargets\.entries\.empty\(\);/.test(gtg), "no lookup while empty / off");
expect(/revisitGuard && rpg_repeat::BlocksRevisit\(recentTargets\.IsRecent\(guidP\.GetRawValue\(\), revisitNow\), isTravelTarget, rgpActionReason\[guidP\]\)/.test(gtg), "skip uses reason and travel target");
expect(gtg.indexOf("getMaxRelevance(guidP, definitions)") < gtg.indexOf("BlocksRevisit"), "after relevance (reason known)");
expect(gtg.indexOf("BlocksRevisit") < gtg.indexOf("relevance *= 1.5f"), "before travel scaling");
const cancel = strip(body(subC, "bool RpgCancelAction::Execute"));
expect(/"rpg recent targets"\)\.Note\(left\.GetRawValue\(\), uint32\(time\(nullptr\)\), sPlayerbotAIConfig\.rpgRevisitDelay\)/.test(cancel), "cancel remembers the target");
expect(cancel.indexOf(".Note(") < cancel.indexOf('RESET_AI_VALUE(GuidPosition, "rpg target")'), "noted before the target reset");
expect(/RESET_AI_VALUE2\(int32, "manual int", "rpg idle since"\)/.test(cancel), "idle clock reset on cancel");
expect(/ignoreList\.clear\(\);/.test(strip(body(choose, "bool ChooseRpgTargetAction::Execute"))), "native ignore list behaviour unchanged");
expect(/AllowIgnoreOnCancel/.test(cancel), "turn-in keep on cancel unchanged");

// ---- 3. bounded idle
const idle = strip(body(subC, "void RpgHelper::AfterIdleExecute"));
expect(/NoteIdleAction\([\s\S]*sPlayerbotAIConfig\.rpgMaxIdleTime\)/.test(idle), "idle budget from config");
expect(/AllowCancelRoll\(organic, organic && HasValidTurnIn\(\), organic \? TurnInFailures\(\) : 0\)/.test(idle), "hand-in keep honoured");
expect(/AfterExecute\(true, false, "rpg cancel"\)/.test(idle), "ends with rpg cancel");
expect(!/SetStatus|reset travel target|urand/.test(idle), "no travel status / no extra rolls");
expect(/class RpgStayAction[\s\S]*?rpg->AfterIdleExecute\(\);/.test(subH), "stay uses idle budget");
expect(/class RpgWorkAction[\s\S]*?rpg->AfterIdleExecute\(\);/.test(subH), "work uses idle budget");
expect(/if \(type != TEXTEMOTE_CHICKEN\)\s*rpg->AfterIdleExecute\(\);/.test(body(subC, "bool RpgEmoteAction::Execute")), "emote uses idle budget");
expect(count(strip(subH), "AfterIdleExecute()") === 3, "only stay/work (+declaration) in header");

// ---- config
expect(/uint32 rpgRevisitDelay = 300, rpgMaxIdleTime = 30;/.test(cfgH), "code defaults");
expect(/"AiPlayerbot\.RpgRevisitDelay", 300/.test(cfgC) && /"AiPlayerbot\.RpgMaxIdleTime", 30/.test(cfgC), "config read with defaults");
expect(/^AiPlayerbot\.RpgRevisitDelay = 300$/m.test(conf) && /^AiPlayerbot\.RpgMaxIdleTime = 30$/m.test(conf), "documented in conf.dist.in");

// ---- 6. reset travel target: native 60 s back-off, untouched; rpg code sets no travel status
const reset = strip(body(travelC, "bool ResetTargetAction::Execute"));
expect(count(reset, "SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN)") === 1 && /SetExpireIn\(60000\)/.test(reset), "reset back-off unchanged");
for (const [n, t] of Object.entries({ choose: strip(body(choose, "ChooseRpgTargetAction::GetTargets")), cancel, idle, gt }))
    expect(!/TRAVEL_STATUS_COOLDOWN|"reset travel target"/.test(t), `no travel cooldown from ${n}`);

// ---- Symbol of Life / quest taker fix untouched
expect(qtFocus.includes("QUESTITEM_TAKER_20261122") || qtFocus.includes("TakerActivation"), "QuestTakerWorkFocus.h still has part A");
expect(qtCond.includes("TakerActivationMissing"), "QuestTakerCondition.h unchanged marker");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);

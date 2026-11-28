// QUEST_TURNIN_EXEC_DIAG_20261027 wiring: logging only, organic only, switch-gated, throttled,
// no behaviour change in the end-quest path. Run: node tests/QuestTurnInExecDiagWiringTest.js
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");
let failed = 0;
function expect(c, n) { console.log((c ? "PASS " : "FAIL ") + n); if (!c) failed++; }
function body(text, sig) {
    const s = text.indexOf(sig); if (s < 0) return "";
    let i = text.indexOf("{", s) + 1, d = 1;
    while (i < text.length && d > 0) { if (text[i] === "{") d++; else if (text[i] === "}") d--; i++; }
    return text.slice(s, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");
const M = "QUEST_TURNIN_EXEC_DIAG_20261027";
const reliable = pb("TurnInReliable.h"), sub = pb("strategy", "actions", "RpgSubActions.cpp"), subH = pb("strategy", "actions", "RpgSubActions.h");
const talk = pb("strategy", "actions", "TalkToQuestGiverAction.cpp");
for (const [n, t] of Object.entries({ reliable, sub, subH })) expect(t.includes(M), `${M} in ${n}`);

const onq = strip(body(sub, "void RpgEndQuestAction::OnQuestAction"));
const iOrg = onq.indexOf("if (!IsOrganicRpgBot(ai))"), iLog = onq.indexOf("LogEndQuestExec(");
expect(iOrg >= 0 && iLog > iOrg, "organic early return before the exec diag");
expect(/if \(sPlayerbotAIConfig\.organicQuestDiag\)\s*LogEndQuestExec\(done, failures, next\);/.test(onq), "exec diag behind AiPlayerbot.OrganicQuestDiag");
expect(/NextFailures\(failures, done\)/.test(onq) && /"turnin keep", next/.test(onq), "N1 keep counter logic unchanged");

const log = strip(body(sub, "void RpgEndQuestAction::LogEndQuestExec"));
expect(log.length > 0 && subH.includes("void LogEndQuestExec(bool done, int32 keepBefore, int32 keepAfter);"), "LogEndQuestExec declared and defined");
expect(/TurnInDiagDue\(/.test(log) && /"turnin exec diag ms"/.test(log), "per-bot throttle");
expect(/QuestTaker/.test(log) && /entry != travel->GetEntry\(\)/.test(log), "only at the own taker");
expect(/m_rewarded/.test(log) && /EndQuestExecResult\(done, rewardedMem\)/.test(log), "phase (c) from the in-memory quest status");
for (const f of ["event=end_quest_exec", "executed=", "rewardedMem=", "qstatusMem=", "canReward=", "result=", "xp=", "money="])
    expect(log.includes(f), `exec diag logs ${f}`);
expect(/LOG_BOT_DIAG/.test(log), "botdiag channel");
expect(!/SET_AI_VALUE2\((?![^)]*"turnin exec diag ms")/.test(log), "no other value written (logging only)");
expect(!/(?<!Can)RewardQuest\(|DoSpecificAction|SetQuestStatus|SaveToDB/.test(log), "no reward/save call in the diag");
expect(/CanRewardQuest\(quest, false\)/.test(log), "CanRewardQuest asked without msg (sends nothing)");
// the RewardQuest call sites keep the t12u/QUEST_REWARD_SPACE order: logEvent only after a reward
const turn = strip(body(talk, "bool TalkToQuestGiverAction::TurnInQuest"));
expect(turn.indexOf("if (!rewarded)") >= 0 && turn.indexOf("if (!rewarded)") < turn.indexOf("logEvent(ai, \"TalkToQuestGiverAction\""), "bot_events TalkToQuestGiverAction only after RewardQuest");
expect(/rpg->AfterExecute\(doAction, true, ""\); if \(doAction\) rpg->setQuestDelay\(\); DoDelay\(\); OnQuestAction\(doAction\);/.test(subH), "RpgStartQuestAction::Execute unchanged");
for (const id of ["60142", "997", "\\b18\\b", "41926", "40085", "44934", "6031", "2080", "823"])
    expect(!new RegExp(id).test(log), `no hardcoded id ${id}`);
console.log(failed ? `FAILED ${failed}` : "OK");
process.exit(failed ? 1 : 0);

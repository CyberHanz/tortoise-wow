// QUEST_ITEM_CAST_STOP_20261122 wiring. Pure rules: tests/QuestItemUseTest.cpp (CastStop).
// Run: node modules/mod-playerbots/tests/QuestItemCastStopWiringTest.js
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

const mark = "QUEST_ITEM_CAST_STOP_20261122";
const rules = pb("QuestItemUse.h");
const qv = pb("strategy", "values", "QuestValues.cpp");
const qvH = pb("strategy", "values", "QuestValues.h");
const use = pb("strategy", "actions", "UseItemAction.cpp");
const useH = pb("strategy", "actions", "UseItemAction.h");
const mtt = pb("strategy", "actions", "MoveToTravelTargetAction.cpp");
const move = pb("strategy", "actions", "MovementActions.cpp");
const trig = pb("strategy", "triggers", "TravelTriggers.cpp");
const grind = pb("strategy", "values", "GrindTargetValue.cpp");

for (const [n, f] of [["QuestItemUse.h", rules], ["QuestValues.cpp", qv], ["QuestValues.h", qvH], ["UseItemAction.cpp", use],
    ["UseItemAction.h", useH], ["MoveToTravelTargetAction.cpp", mtt], ["MovementActions.cpp", move],
    ["TravelTriggers.cpp", trig], ["GrindTargetValue.cpp", grind]])
    expect(f.includes(mark), "marker in " + n);

// Generic: no quest, item, spell or creature ids in the new rules and helpers.
const helpers = ["quest_item_use::UseReason ai::QuestItemUseReasonFor(", "uint32 ai::QuestItemCooldownSeconds(",
    "Unit* ai::QuestItemUseKillFirst(", "bool ai::QuestItemCastRunning(", "bool SelfCastAtFocus("]
    .map((s) => strip(body(qv, s))).join("\n");
expect(helpers.length > 500, "helpers found");
expect(!/\b(1471|1504|1474|1513|9221|9222|7728|5676|6866|8593|6172|6177)\b/.test(strip(rules) + helpers),
    "no warlock/paladin ids in the new code");
expect(!/DropQuest|RemoveQuest|AbandonQuest|TeleportTo|NearTeleportTo|KilledMonster|CastedCreatureOrGO|AreaExploredOrEventHappens/.test(strip(rules) + helpers + strip(body(mtt, "bool UseQuestItemAction::Execute"))),
    "no quest drop, no teleport, no free credit");

// 1. UseItemInternal reports why a use did not happen.
const internal = strip(body(use, "bool UseAction::UseItemInternal("));
expect(/lastItemUse = ItemUseOutcome\(\);/.test(internal), "outcome reset per call");
expect(/lastItemUse\.itemCooldown = true;/.test(internal), "item cooldown reported");
expect(/lastItemUse\.castResult = int32\(result\)/.test(internal), "cast result reported");
expect(internal.indexOf("ForceSpellStart(&targets)") < internal.indexOf("lastItemUse.castMs = ai->GetSpellCastDuration(spell)"),
    "cast time read after a good start");
expect(/ItemUseOutcome const& LastItemUseOutcome\(\) const/.test(useH), "outcome getter");

// 2. Stop first, cast on a later tick, keep the cast time.
const action = strip(body(mtt, "bool UseQuestItemAction::Execute"));
expect(/MustStopBeforeCast\(sServerFacade\.isMoving\(bot\), !bot->movespline->Finalized\(\)\)/.test(action), "moving or spline = stop first");
const stopAt = action.indexOf("ai->StopMoving();");
const castAt = action.indexOf("use->UseCarriedItem(");
expect(stopAt > 0 && stopAt < castAt, "stop comes before the cast path");
expect(/ai->StopMoving\(\);[\s\S]{0,260}UseReason::Moving[\s\S]{0,200}return false;/.test(action), "a stop is no cast and no strike");
expect(/KeepCastDuration\(outcome\.castMs, sPlayerbotAIConfig\.globalCoolDown\)/.test(action), "cast time kept as action duration");
expect(/QuestItemCastStarted\(bot, outcome\.spellId\)/.test(action), "cast registered for MoveTo2");
expect(/QuestItemUseReasonFor\(outcome\.itemCooldown, outcome\.castResult\)/.test(action), "failures classified");
expect(/QuestItemCooldownSeconds\(recordItem\)/.test(action), "item cooldown passed to the memory");
expect(/IsNonMeleeSpellCasted\(false\)/.test(action), "no new attempt while casting");
expect((action.match(/MayMoveForUse\(work\)/g) || []).length === 2, "follower still never moves for the item");

// 3. MoveTo2 leaves a quest-item cast running (Hearthstone rule kept).
const moveTo2 = strip(body(move, "bool MovementAction::MoveTo2("));
expect(/cast->m_spellInfo->Id == 8690/.test(moveTo2), "Hearthstone rule kept");
expect(/ProtectQuestItemCast\(QuestItemCastRunning\(bot\), playerDirectedMovement, react,/.test(moveTo2), "quest-item cast protected");
expect(moveTo2.indexOf("ProtectQuestItemCast(") < moveTo2.indexOf("ai->InterruptSpell(false)"), "check runs before the interrupts");

// 4. Memory: waiting reasons never strike; diagnostics carry reason=.
const record = strip(body(qv, "quest_item_use::Outcome ai::QuestItemUseRecord(Player* bot, uint32 questId, uint8 objective, uint32 itemId,\n    quest_item_use::UseReason"));
expect(/reason=%s/.test(record) && /ReasonName\(reason\)/.test(record), "reason= in the diagnostics line");
expect(/LogWaiting\(attempt, reason, now\)/.test(record), "waiting lines throttled");
const reasonFor = strip(body(qv, "quest_item_use::UseReason ai::QuestItemUseReasonFor("));
for (const code of ["SPELL_FAILED_MOVING", "SPELL_FAILED_SPELL_IN_PROGRESS", "SPELL_FAILED_NOT_READY", "SPELL_FAILED_INTERRUPTED"])
    expect(reasonFor.includes(code), "classified: " + code);

// 5. Summoned objective creature: kill first, item does not block it.
const itemTrig = strip(body(trig, "bool QuestItemUseTrigger::IsActive()"));
expect(/QuestItemUseKillFirst\(bot, dest->GetQuestId\(\), dest->GetObjective\(\), dest->GetEntry\(\), killRange\)/.test(itemTrig),
    "trigger off while the summoned objective lives");
expect(/QuestItemUseKillFirst\(bot, questId, objective, entry,/.test(action) && /UseReason::SummonAlive/.test(action), "action waits, logs summon_alive");
const kill = strip(body(qv, "Unit* ai::QuestItemUseKillFirst("));
expect(/IsTappedBy\(bot\)/.test(kill) && /IsFriendlyTo\(bot, candidate\)/.test(kill) && /KillSummonedFirst\(/.test(kill),
    "only a free, attackable creature of the open kill objective");
const canUse = strip(body(qv, "bool CanUseItemOn::Calculate()"));
expect(/!QuestItemOnCooldown\(bot, itemId\)/.test(canUse) && /!SelfCastAtFocus\(spellInfo\)/.test(canUse),
    "an item on cooldown / a focus self-cast never replaces the attack");
const grindCalc = strip(grind);
expect(/activeKillEntry = ActiveQuestKillEntry\(ai\)/.test(grindCalc) &&
    /ActiveKillEntry\(objective->GetEntry\(\), quest->ReqCreatureOrGOId\[slot\]\)/.test(qv),
    "grind: gameobject trip helps its kill objective");

console.log(failed ? `QuestItemCastStopWiringTest: ${failed} FAILED` : "QuestItemCastStopWiringTest: all passed");
process.exit(failed ? 1 : 0);

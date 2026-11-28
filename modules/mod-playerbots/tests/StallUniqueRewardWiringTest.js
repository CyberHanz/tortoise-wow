// Source wiring test for STALL_UNIQUE_REWARD_20261123 (tmp/IMPL_STALL_UNIQUE_REWARD_20261123.md).
// Run: node tests/StallUniqueRewardWiringTest.js   Pure rules: tests/StallUniqueRewardTest.cpp.
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) { console.log((condition ? "PASS " : "FAIL ") + name); if (!condition) failed++; }
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) { if (text[i] === "{") depth++; else if (text[i] === "}") depth--; i++; }
    return text.slice(start, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const uniq = pb("QuestRewardUnique.h"), flp = pb("FollowLeaderPath.h");
const qv = pb("strategy", "values", "QuestValues.cpp"), choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const mgr = pb("TravelMgr.cpp"), move = pb("strategy", "actions", "MovementActions.cpp"), fm = pb("strategy", "values", "FreeMoveValues.cpp");
const chain = pb("QuestChainFix.h"), talk = pb("strategy", "actions", "TalkToQuestGiverAction.cpp");

for (const [n, t] of Object.entries({ uniq, flp, qv, choose, mgr, move, fm })) expect(t.includes("STALL_UNIQUE_REWARD_20261123"), `marker in ${n}`);
expect(!/\b(51561|57367|6866|1786|1790|6171|6172)\b/.test(strip(uniq) + strip(flp)), "no hardcoded ids");
expect(!/#include "/.test(flp), "FollowLeaderPath.h standalone");

// unique reward rule: live, in-memory, nothing destroyed
const live = strip(uniq.slice(uniq.indexOf("#ifndef QUEST_REWARD_UNIQUE_STANDALONE")));
expect(/CanStoreNewItem\(NULL_BAG, NULL_SLOT, dest, itemId, count\) == EQUIP_ERR_CANT_CARRY_MORE_OF_THIS/.test(live), "unique limit via CanStoreNewItem");
expect(!/DestroyItem|DestroyItemCount|RemoveItem|Query|PQuery|WorldDatabase|CharacterDatabase|SetQuestStatus|\bRewardQuest\(/.test(live), "no item removal, DB or quest state change");

// wiring of the three turn-in decisions
expect(/bot->CanRewardQuest\(quest, false\) && !quest_reward_unique::RewardBlocked\(bot, quest\)/.test(strip(body(qv, "bool HasQuestToTurnInValue::Calculate()"))), "has quest to turn in uses the rule");
expect(/travelerCanReward = !questStatus\.m_rewarded && bot->CanRewardQuest\(questTemplate, false\) && !quest_reward_unique::RewardBlocked\(bot, questTemplate\)/.test(strip(choose)), "own turn-in search fetch uses the rule");
expect(/OwnTakerStatusJustifies\([\s\S]{0,200}bot->CanRewardQuest\(ownQuest, false\) && !quest_reward_unique::RewardBlocked\(bot, ownQuest\)\)/.test(strip(body(mgr, "bool QuestRelationTravelDestination::IsActive("))), "taker destination IsActive uses the rule");

// Symbol of Life / chain rules untouched
expect(/inline bool TargetNeedsAutoStep\(Player\* bot, uint32 a\)/.test(chain) && /TakerActivationMissing\(/.test(chain), "QuestChainFix auto-step rule unchanged");
expect(/bool TalkToQuestGiverAction::RewardItemsFit\(/.test(talk), "RewardItemsFit kept");
expect(!/quest_reward_unique/.test(talk) && !/quest_reward_unique/.test(chain), "turn-in action and chain fix not modified");

// follow / wander
const follow = strip(body(move, "bool MovementAction::Follow(Unit* target, float distance, float angle)"));
expect(/longMove && longMove\.getMapId\(\) == bot->GetMapId\(\) &&\s*follow_leader_path::UseLeaderPathEnd\(botPos\.fDist\(longMove\), longMove\.fDist\(tarPos\), tDist, ai->GetRange\("follow"\)\)/.test(follow), "leader path end only when nearer the leader and not reached");
expect(/return MoveTo\(target, ai->GetRange\("follow"\)\);/.test(follow), "falls back to moving to the leader");
expect(!/PathFinder pathfinder\(bot\);[\s\S]*UseLeaderPathEnd/.test(follow), "no extra path search for the rule");
const center = strip(body(fm, "GuidPosition FreeMoveCenterValue::Calculate()"));
expect(/follow_leader_path::ShiftCenterToPathEnd\(bool\(PAI_VALUE\(WorldPosition, "last long move"\)\), sServerFacade\.isMoving\(player\)\)\)\s*loc \+= \(PAI_VALUE\(WorldPosition, "last long move"\) - player\);/.test(center), "center shift only while the leader moves");
expect(/return ai->GetRange\("wandermax"\);/.test(strip(body(fm, "float FreeMoveRangeValue::Calculate()"))), "wander range unchanged");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);

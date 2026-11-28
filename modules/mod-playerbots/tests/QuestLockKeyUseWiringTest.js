// Source wiring test for QUEST_LOCK_KEY_USE_20261107.
// Run: node tests/QuestLockKeyUseWiringTest.js
// Pure rules: tests/QuestLockKeyUseTest.cpp. This checks the hooks, that the
// mechanism applies to every bot population (TESTBOT and RNDBOT) while the
// M2 spell focus chain stays organic-only, that the existing quest item /
// spell focus / self-cast / random-cast paths are still there, and that no
// quest/item/spell/gameobject ids were hardcoded.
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
const marker = "QUEST_LOCK_KEY_USE_20261107";

const head = pb("QuestLockKeyUse.h");
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const ai = pb("PlayerbotAI.cpp"), aiH = pb("PlayerbotAI.h");
const use = pb("strategy", "actions", "UseItemAction.cpp");
const trig = pb("strategy", "triggers", "TravelTriggers.cpp");
const mtt = pb("strategy", "actions", "MoveToTravelTargetAction.cpp");

// ---- markers
for (const [n, f] of [["QuestLockKeyUse.h", head], ["QuestValues.cpp", qv], ["QuestValues.h", qvH],
    ["PlayerbotAI.cpp", ai], ["PlayerbotAI.h", aiH], ["UseItemAction.cpp", use]])
    expect(f.includes(marker), "marker in " + n);

// ---- registry: every link of the chain is checked
const build = body(qv, "QuestItemChainRegistry BuildQuestItemChains(");
const lockPart = build.slice(build.indexOf(marker));
expect(/ReqCreatureOrGOId\[objective\][\s\S]*ReqSpell\[objective\]/.test(lockPart), "registry reads ReqCreatureOrGOId and ReqSpellCast");
expect(/reqGo >= 0 \|\| !reqSpell \|\| !quest->ReqCreatureOrGOCount\[objective\]/.test(lockPart), "registry skips non-GO / no-spell / no-count objectives");
expect(/GetSrcItemId\(\)/.test(lockPart) && /ReqSourceId\[i\]/.test(lockPart), "registry candidates: SrcItem and ReqSource");
expect(/GetLockId\(\)/.test(lockPart) && /sLockStore\.LookupEntry\(lockId\)/.test(lockPart), "registry reads the objective gameobject lock");
expect(/SpellOpensGameObjectLock\(effects, targetsA, MAX_EFFECT_INDEX\)/.test(lockPart), "registry checks the spell opens a gameobject lock");
expect(/LockAcceptsKeyItem\(lockTypes, lockIndexes, MAX_LOCK_CASE, source\)/.test(lockPart), "registry checks the lock takes this item");
expect(/IsLockKeyObjective\(reqGo, reqSpell, source, spellData\.SpellId, onUse, opensLock, lockId, accepts\)/.test(lockPart), "registry uses the pure all-links rule");
expect(/ITEM_SPELLTRIGGER_ON_USE/.test(lockPart), "registry only on-use item spells");
expect(/lockKeyByObject\[goEntry\]\.push_back/.test(lockPart), "registry indexed by gameobject");

// ---- all bot populations, bounded lookup
const usable = body(qv, "bool ai::QuestLockKeyUsableAt(");
expect(/if \(!bot \|\| !goEntry\)/.test(usable), "QuestLockKeyUsableAt: null guard only");
expect(!/IsOrganic|Organic|TESTBOT|RNDBOT|IsRandomBot|GetAccountId|HasRealPlayerMaster/.test(strip(usable)), "QuestLockKeyUsableAt: no bot-population gate");
const rangeKey = body(qv, "float ai::QuestUseRange(");
const keyBlock = rangeKey.slice(rangeKey.indexOf("QUEST_LOCK_KEY_USE_20261107"));
expect(!/IsOrganic/.test(strip(keyBlock.slice(0, keyBlock.indexOf("keep(reach);")))), "QuestUseRange key block: no organic gate");
expect(/if \(!IsOrganicTestbot\(bot\) \|\| !itemId \|\| !goEntry\)/.test(body(qv, "bool ai::QuestChainItemUsableAt(")), "M2 spell focus chain stays organic-only");
expect(/SpellFocusOfObject\(objectEntry\) && IsOrganicTestbot\(bot\)/.test(rangeKey), "M2 chain block in QuestUseRange stays organic-only");
expect(/lockKeyByObject;[\s\S]*objects\.find\(goEntry\)/.test(usable), "QuestLockKeyUsableAt: one hash lookup by object");
expect(/QUEST_STATUS_INCOMPLETE/.test(usable) && /m_creatureOrGOcount\[link\.objective\]/.test(usable) && /GetItemCount\(link\.sourceItem, false\)/.test(usable),
    "QuestLockKeyUsableAt: open objective and carried item");
expect(!/GetNearest|FindNearest|GetGameObjectListWithEntry|nearest game objects/.test(usable), "QuestLockKeyUsableAt: no world scan");

// ---- QuestUseRange / trigger / action
const range = body(qv, "float ai::QuestUseRange(");
expect(/QuestLockKeyUsableAt\(bot, 0, objectEntry, &reach\)/.test(range), "QuestUseRange knows the key item objective");
expect(/QuestChainItemUsableAt\(bot, link->sourceItem, objectEntry, &reach\)/.test(range), "QuestUseRange keeps the spell focus chain");
expect(/RequiredNearbyGameObject\(spell->Id\) != objectEntry/.test(range), "QuestUseRange keeps the self-cast nearby rule");
expect(/QuestUseRange\(bot, dest->GetEntry\(\)\) > 0\.f/.test(trig), "quest item use trigger still keyed on QuestUseRange");
const mttUse = body(mtt, "bool UseQuestItemAction::Execute(");
expect(/QuestUseRange\(bot, dest->GetEntry\(\)\)/.test(mttUse) && /"can use item on"/.test(mttUse) && /UseCarriedItem\(/.test(mttUse),
    "use quest item action unchanged: range, can use item on, UseCarriedItem");

// ---- CanUseItemOn: new branch before the old ones, old ones kept
const canUse = body(qv, "bool CanUseItemOn::Calculate(");
const goBranch = canUse.slice(canUse.indexOf("else if (gameObject)"));
const iChain = goBranch.indexOf("QuestChainItemUsableAt("), iKey = goBranch.indexOf("QuestLockKeyUsableAt("),
    iSelf = goBranch.indexOf("SelfCastItemTargetsObject("), iRandom = goBranch.indexOf("return tryRandomCast;");
expect(iChain >= 0 && iKey > iChain && iSelf > iKey && iRandom > iSelf, "CanUseItemOn order: chain, key item, self-cast, random cast");
expect(/QuestLockKeyUsableAt\(bot, itemId, gameObject->GetEntry\(\), &keyRange, &keySpell\)/.test(goBranch), "CanUseItemOn asks for this item and object");
expect(/ObjectUseInRange\(bot->GetDistance\(gameObject\), keyRange\)/.test(goBranch), "CanUseItemOn: inside spell reach");
expect(/CanCastSpell\(keySpell, gameObject, 0, false, true, false, false, nullptr, keyItem\)/.test(goBranch), "CanUseItemOn: cast check with the key as cast item");
expect(/namedObjective/.test(canUse) && /SpellItemInsteadOfAttack/.test(canUse), "CanUseItemOn creature branch untouched");

// ---- PlayerbotAI: optional cast item, old behaviour without it
expect(/SpellCastResult\* checkResult = nullptr, Item\* castItem = nullptr\);/.test(aiH), "CanCastSpell(GameObject*) castItem defaults to nullptr");
const goCast = body(ai, "bool PlayerbotAI::CanCastSpell(uint32 spellid, GameObject* goTarget");
expect(/if \(castItem\)\s*spell->SetCastItem\(castItem\);/.test(goCast), "given cast item is used");
expect(/else\s*\{\s*spell->SetCastItem\(aiObjectContext->GetValue<Item\*>\("item for spell", spellid\)->Get\(\)\);\s*spell->m_targets\.setItemTarget\(spell->GetCastItem\(\)\);/.test(goCast),
    "without cast item: old item-for-spell lookup unchanged");

// ---- UseItemAction: the key item is the cast item
const internal = body(use, "bool UseAction::UseItemInternal(");
expect(/RequiresItemToUse\(proto, ai, bot\) \|\| \(gameObject && GameObjectLockTakesKeyItem\(gameObject, itemId\)\)/.test(internal), "UseItemInternal owns the key item for a locked object");
expect(/spell->SetCastItem\(itemUsed\);/.test(internal), "UseItemInternal still sets the owned item as cast item");
expect(/TARGET_FLAG_GAMEOBJECT \|\| spellTargets & TARGET_FLAG_LOCKED/.test(internal), "UseItemInternal targets the locked gameobject");
const keyFn = body(use, "static bool GameObjectLockTakesKeyItem(");
expect(/sLockStore\.LookupEntry\(lockId\)/.test(keyFn) && /LockAcceptsKeyItem\(types, indexes, MAX_LOCK_CASE, itemId\)/.test(keyFn), "lock key check from the lock row");
const req = body(use, "bool RequiresItemToUse(");
expect(/HasCheat\(BotCheatMask::item\)/.test(req) && /ITEM_CLASS_QUEST/.test(req), "RequiresItemToUse unchanged");

// ---- no hardcoded ids in the new code
const added = strip(head + lockPart.slice(0, lockPart.indexOf("QuestItemChainM2")) + usable + range.slice(range.indexOf(marker)) +
    goBranch.slice(goBranch.indexOf(marker), goBranch.indexOf("SelfCastItemTargetsObject(")) + keyFn + goCast);
expect(!/\b(877|5068|5206|3737|73|498|3467|3499|3366|1721|1722)\b/.test(added), "no hardcoded quest/item/spell/gameobject/lock ids");
expect(!/Teleport|NearTeleportTo|TeleportTo/.test(added), "no teleports");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

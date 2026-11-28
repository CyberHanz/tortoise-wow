// Source wiring test for GO_ITEM_TARGET_FIX_20261107.
// Run: node tests/GoItemTargetWiringTest.js
// Pure rule and target-selection model: tests/GoItemTargetTest.cpp. This checks
// the real UseItemInternal: the gameobject condition now also accepts an item
// spell whose effect targets TARGET_GAMEOBJECT, the branch order, cast item,
// cooldown and safety checks are unchanged, the compat shim is untouched and
// no ids were hardcoded.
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
const marker = "GO_ITEM_TARGET_FIX_20261107";

const use = pb("strategy", "actions", "UseItemAction.cpp");
const head = pb("GoItemTarget.h");
const internal = body(use, "bool UseAction::UseItemInternal(");
const code = strip(internal);

expect(use.includes(marker) && head.includes(marker), "marker in UseItemAction.cpp and GoItemTarget.h");
expect(/#include "playerbot\/GoItemTarget\.h"/.test(use), "helper header included");

// ---- the new condition
expect(/HasGameObjectTargetEffect\(effects, targetsA, targetsB, MAX_EFFECT_INDEX, TARGET_GAMEOBJECT\)/.test(code), "effect check with the core TARGET_GAMEOBJECT");
expect(/if \(gameObject\)\s*\{[\s\S]*?EffectImplicitTargetA\[e\][\s\S]*?EffectImplicitTargetB\[e\]/.test(code), "effect check only with a gameobject parameter, targets A and B");
expect(/if \(\(spellTargets & TARGET_FLAG_GAMEOBJECT \|\| spellTargets & TARGET_FLAG_LOCKED \|\| goTargetEffect\) && !validTarget\)/.test(code),
    "old mask terms kept, effect term added, still only without an earlier target");
const goBranch = code.slice(code.indexOf("goTargetEffect) && !validTarget)"));
expect(/if \(gameObject && gameObject->IsSpawned\(\)\)\s*\{\s*gameObjectTarget = gameObject;\s*targets\.setGOTarget\(gameObject\);\s*targets\.m_targetMask = TARGET_FLAG_GAMEOBJECT;/.test(goBranch),
    "gameobject branch body unchanged: spawned check, setGOTarget, mask");

// ---- branch order unchanged: dest -> unit -> gameobject -> item -> self
const iDest = code.indexOf("if (spellTargets & TARGET_FLAG_DEST_LOCATION)");
const iUnit = code.indexOf("if (spellTargets & TARGET_FLAG_UNIT && !validTarget)");
const iGo = code.indexOf("goTargetEffect) && !validTarget)");
const iItem = code.indexOf("if (spellTargets & TARGET_FLAG_ITEM && !validTarget)");
const iSelf = code.indexOf("targets.m_targetMask = TARGET_FLAG_SELF;");
expect(iDest >= 0 && iUnit > iDest && iGo > iUnit && iItem > iGo && iSelf > iItem, "target branch order unchanged");

// ---- cast item, cooldowns and safety checks unchanged
expect(/spell->SetCastItem\(itemUsed\);\s*itemUsed->SetUsedInSpell\(true\);/.test(code), "owned item still the cast item");
expect(/RequiresItemToUse\(proto, ai, bot\) \|\| \(gameObject && GameObjectLockTakesKeyItem\(gameObject, itemId\)\)/.test(code), "item ownership rule kept");
expect(/if \(HasItemCooldown\(itemId\)\)/.test(code), "item cooldown check kept");
expect(/bot->CanUseItem\(proto\)/.test(code) && /itemUsed->IsInTrade\(\)/.test(code), "usable / trade checks kept");
expect(/IsNonCombatSpell\(spellInfo\) && bot->IsInCombat\(\)/.test(code), "combat check kept");
expect(/spell->ForceSpellStart\(&targets\)/.test(code), "cast start unchanged");

// ---- compat shim untouched
const shim = fs.readFileSync(path.join(root, "cmangos-compat-shim.h"), "utf8");
expect(/#ifndef TARGET_FLAG_LOCKED\s*#define TARGET_FLAG_LOCKED 0x100/.test(shim), "shim TARGET_FLAG_LOCKED still 0x100");
expect(/#ifndef TARGET_FLAG_GAMEOBJECT\s*#define TARGET_FLAG_GAMEOBJECT 0x800/.test(shim), "shim TARGET_FLAG_GAMEOBJECT still 0x800");
expect(!shim.includes(marker), "no marker in the shim");

// ---- no ids, no quest special cases
const added = strip(head) + goBranch.slice(0, 0) + code.slice(code.indexOf("bool goTargetEffect"), iGo);
expect(!/\b(877|5068|5206|3737|73)\b/.test(added), "no hardcoded quest/item/spell/gameobject/lock ids");
expect(!/GetQuestId|QuestStatus|questId/.test(added), "no quest-specific logic in the target choice");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

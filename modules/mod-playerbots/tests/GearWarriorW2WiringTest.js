// Source wiring test for GEAR_WARRIOR_W2_20261026 (F1-F5).
// Run: node tests/GearWarriorW2WiringTest.js
// Pure rules + quest-33 model: tests/GearWarriorW2Test.cpp. This checks that the
// production code matches that model, that every change sits behind the organic
// TESTBOT predicate, that RNDBOT / real-spec paths are textually kept, and that the
// new code uses no item/quest ids, SQL, teleports or per-tick scans.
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
const esc = s => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");

const MARK = "GEAR_WARRIOR_W2_20261026";
const W1 = "GEAR_PROGRESS_W1_20261026";
const helper = pb("GearProgress.h");
const itemMgr = pb("RandomItemMgr.cpp");
const itemMgrH = pb("RandomItemMgr.h");
const usageCpp = pb("strategy", "values", "ItemUsageValue.cpp");
const quest = pb("strategy", "actions", "TalkToQuestGiverAction.cpp");
const aiFactory = pb("AiFactory.cpp");

// ---- markers ----
for (const [name, text] of [["GearProgress.h", helper], ["RandomItemMgr.cpp", itemMgr], ["RandomItemMgr.h", itemMgrH], ["ItemUsageValue.cpp", usageCpp]])
    expect(text.includes(MARK), "marker in " + name);
for (const tag of ["F1", "F2", "F3", "F4"])
    expect(helper.includes(tag + " ") && (itemMgr.includes(MARK + " " + tag) || usageCpp.includes(MARK + " " + tag)), "sub-tag " + tag);
expect((helper.match(/#include\s*[<"][^>"]+[>"]/g) || []).every(i => i === "#include <cstdint>"), "GearProgress.h still includes only <cstdint>");
expect(!aiFactory.includes(MARK), "AiFactory (combat spec / strategy) untouched");
expect(!quest.includes(MARK), "TalkToQuestGiverAction (incl. turn-in loop) untouched");

// ---- F1: gear spec for organic default-tab warriors ----
const specName = body(itemMgr, "std::string RandomItemMgr::GetPlayerSpecName(Player* player)");
const warrior = specName.slice(specName.indexOf("case CLASS_WARRIOR:"), specName.indexOf("case CLASS_PALADIN:"));
expect(/int tab = AiFactory::GetPlayerSpecTab\(player\);/.test(specName), "F1 spec tab still from AiFactory");
expect(/if \(tab == 2\)\s*\{\s*specName = "prot";/.test(warrior), "F1 tab 2 still prot by default");
expect(/if \(player->GetSession\(\) &&\s*ai::gear_progress::UseLevelingWarriorGearSpec\(\s*sPlayerbotAIConfig\.IsOrganicCreateBotAccount\(player->GetSession\(\)->GetAccountId\(\)\),\s*player->GetLevel\(\), player->CalculateTalentsPoints\(\) > player->GetFreeTalentPoints\(\)\)\)\s*specName = "arms";/.test(warrior),
    "F1 organic + DefaultSpecOnly(level, talents) -> arms");
expect(/else if \(tab == 1\)\s*specName = "fury";\s*else\s*specName = "arms";/.test(warrior), "F1 fury/arms branches unchanged");
expect((specName.match(/IsOrganicCreateBotAccount/g) || []).length === 1 && warrior.includes("IsOrganicCreateBotAccount"), "F1 organic lookup only in the warrior tab-2 branch");
expect(/inline bool DefaultSpecOnly\(std::uint32_t level, bool talentsSpent\)\s*\{\s*return level < kSpecLevel \|\| !talentsSpent;/.test(helper) && /constexpr std::uint32_t kSpecLevel = 10;/.test(helper),
    "F1 DefaultSpecOnly = level < 10 || no talents (same as AiFactory)");
expect(/return organic && DefaultSpecOnly\(level, talentsSpent\);/.test(helper), "F1 UseLevelingWarriorGearSpec requires organic");
expect(/bot->GetLevel\(\) >= 10 && \(\(tabs\[0\] \+ tabs\[1\] \+ tabs\[2\]\) > 0\)/.test(body(aiFactory, "int AiFactory::GetPlayerSpecTab(const Player* bot)")), "F1 AiFactory default rule matches");

// ---- F2: empty slot vs occupied slot ----
// GEAR_PIPELINE_W1_20261124 moved the comparison into the shared planner.
const qie = body(usageCpp, "GearEquipPlan ItemUsageValue::GetEquipPlan(");
const emptyPath = body(qie, "auto consider =");
expect(body(usageCpp, "ItemUsage ItemUsageValue::QueryItemUsageForEquip(").includes("GetEquipPlan"), "F2 all item usage delegates to the shared planner");
expect(qie.includes('gear_progress::LevelingEquipRuleApplies(IsOrganicGearBot(bot), bot->GetLevel())') && emptyPath.includes('EmptySlotShouldEquip(shouldEquip, leveling, score.weight > 0,'), "F2 organic leveling promotion retained");
expect(emptyPath.includes('realSpec && proto->Class == ITEM_CLASS_WEAPON'), "F2 real-spec weapon rule retained");
expect(/return shouldEquip \|\| \(levelingRule && weighted && !realSpecWeapon\);/.test(helper), "F2 EmptySlotShouldEquip only promotes");
expect(/return organic && level < kMaxLevel;/.test(helper), "F2 promotion still organic and below level 20");
expect(qie.includes('if (!contributes') && qie.includes('ShouldEquipArmorForSpec'), "F2 cosmetic guard and spec armor suitability retained");
expect(qie.includes('bot->CanUseItem(proto)') && qie.includes('bot->CanEquipItem(slot, dest, p, physical, true, true, true)'), "F2 native class/race/level/proficiency validation retained");
expect(!qie.includes('oldItemProto->SubClass <='), "F2 subtype number is no longer a combat-value veto");
expect(/bool ai::IsOrganicGearBot\(Player\* bot\)/.test(pb("strategy", "values", "BudgetValues.cpp")), "F2 organic policy predicate unchanged");

// ---- F3: prot delay limit ----
expect(/if \(!isWhitelist && spec == 3 && proto->IsWeapon\(\) && proto->Delay > 2300\)\s*\n\s*return 0;/.test(itemMgr), "F3 prot (spec 3) delay limit kept for real prot");
expect(/if \(!isWhitelist && spec == 5 && proto->IsWeapon\(\) && proto->Delay > 2400\)/.test(itemMgr), "F3 paladin prot limit unchanged");
expect(itemMgr.indexOf(MARK + " F3") > 0 && itemMgr.indexOf(MARK + " F3") < itemMgr.indexOf("spec == 3 && proto->IsWeapon() && proto->Delay > 2300"), "F3 documented at the limit");

// ---- F4: dps decimals ----
expect(/uint32 CalculateStatWeight\(uint8 playerclass, uint8 spec, ItemPrototype const\* proto, ItemSpecType &itSpec, bool preciseDps = false\);/.test(itemMgrH), "F4 preciseDps defaults to false");
const csw = body(itemMgr, "uint32 RandomItemMgr::CalculateStatWeight(");
expect(/if \(preciseDps\)\s*\{[\s\S]*?ai::gear_progress::PreciseDpsWeight\(std::int32_t\(scaleStat\.weight\), preciseDpsValue\)[\s\S]*?continue;\s*\}\s*dps = \(proto->Damage\[i\]\.DamageMin \+ proto->Damage\[i\]\.DamageMax\) \/ \(float\)\(proto->Delay \/ 1000\.0f\) \/ 2;/.test(csw),
    "F4 precise branch before the old truncated dps");
expect(/uint32 dps = 0;/.test(csw) && /statWeight \+= CalculateSingleStatWeight\(playerclass, spec, "mledps", dps\);/.test(csw), "F4 old truncated path kept for other callers");
expect(/float const preciseDpsValue = \(proto->Damage\[i\]\.DamageMin \+ proto->Damage\[i\]\.DamageMax\) \/ \(float\)\(proto->Delay \/ 1000\.0f\) \/ 2;/.test(csw), "F4 precise dps is a float");
expect(/proto->IsRangedWeapon\(\) \? "rgddps" : "mledps"/.test(csw), "F4 same ranged/melee stat as the old path");
expect(/uint32 statW = CalculateStatWeight\(clazz, spec, proto, tempSpec\);/.test(itemMgr), "F4 equip cache (RNDBOT/shared) call unchanged");
const isw = body(itemMgr, "uint32 RandomItemMgr::ItemStatWeight(Player* player, ItemQualifier& qualifier,");
expect(/bool const organicPreciseDps = player->GetSession\(\) &&\s*sPlayerbotAIConfig\.IsOrganicCreateBotAccount\(player->GetSession\(\)->GetAccountId\(\)\);\s*uint32 weight = CalculateStatWeight\(player->getClass\(\), specId, qualifier\.GetProto\(\), itSpec, organicPreciseDps\);/.test(isw),
    "F4 ItemStatWeight: precise dps only for organic accounts");
expect(isw.includes(W1) && isw.indexOf("CalculateStatWeight(") < isw.indexOf(W1), "F4 W1 bonus still after the base weight");
expect(/if \(proto && player->GetLevel\(\) < ai::gear_progress::kMaxLevel && player->GetSession\(\) &&\s*sPlayerbotAIConfig\.IsOrganicCreateBotAccount\(player->GetSession\(\)->GetAccountId\(\)\)\)/.test(isw), "F4 W1 organic gate intact");
expect(/if \(scaleWeight <= 0 \|\| !\(dps > 0\.0f\)\)\s*return 0;/.test(helper) && /\+ 0\.5;/.test(helper), "F4 PreciseDpsWeight rounds, ignores non-positive");

// ---- F5: quest reward selection uses the fixed usage / weight ----
const rmi = body(quest, "bool TalkToQuestGiverAction::RewardMultipleItem(");
const sel = body(quest, "int32 SelectQuestRewardByGain(");
expect(rmi.length > 0 && sel.length > 0, "F5 RewardMultipleItem / SelectQuestRewardByGain found");
expect(/ItemStatWeight\(/.test(rmi), "F5 statGain via ItemStatWeight (F1/F4 apply)");
expect(/ITEM_USAGE_EQUIP/.test(rmi) && /ITEM_USAGE_BAD_EQUIP/.test(rmi) && /ITEM_USAGE_FUTURE/.test(rmi), "F5 candidates by item usage (F2 applies)");
expect(sel.indexOf("tier") >= 0 && sel.indexOf("tier") < sel.indexOf("statGain"), "F5 tier ranks before statGain (model in the .cpp)");

// ---- hygiene for all new code ----
const newCode = [helper.slice(helper.indexOf(MARK)), warrior, emptyPath, isw.slice(0, isw.indexOf(W1)),
    csw.slice(csw.indexOf(MARK), csw.indexOf("dps = (proto->Damage[i].DamageMin"))].join("\n");
for (const [re, what] of [[/TeleportTo/, "teleport"], [/AddItem\(/, "item gift"], [/SetMoney|ModifyMoney/, "money"], [/SELECT|INSERT|UPDATE |DELETE /, "SQL"],
    [/ItemId\s*==\s*\d/, "item id"], [/GetZoneId|GetAreaId|GetMapId/, "location"], [/\b(80|6070|33)\b(?!\s*[\/\-])/, "quest/item id literal"],
    [/GetPlayers|sObjectAccessor|for \(auto& ?\w+ : .*Players/, "player scan"]])
    expect(!re.test(newCode), "new code has no " + what);

console.log(failed ? `GearWarriorW2WiringTest: ${failed} failed` : "GearWarriorW2WiringTest: all passed");
process.exit(failed ? 1 : 0);

// Source wiring test for GEAR_PROGRESS_W1_20261026 (B1, B2, B3, P).
// Run: node tests/GearProgressW1WiringTest.js
// Pure rules: tests/GearProgressW1Test.cpp. This checks that every new
// behaviour sits behind the organic TESTBOT predicate, that the old paths for
// every other bot are textually kept, and that nothing gifts items, sets money,
// teleports, or uses item/quest ids.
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
// Text of the first block that follows `head` (the braces after it).
function blockAfter(text, head) { return body(text, head); }

const MARK = "GEAR_PROGRESS_W1_20261026";
const helper = pb("GearProgress.h");
const usageCpp = pb("strategy", "values", "ItemUsageValue.cpp");
const equipCpp = pb("strategy", "actions", "EquipAction.cpp");
const equipH = pb("strategy", "actions", "EquipAction.h");
const itemMgr = pb("RandomItemMgr.cpp");
const buy = pb("strategy", "actions", "BuyAction.cpp");
const vendor = pb("strategy", "values", "VendorValues.cpp");
const budget = pb("strategy", "values", "BudgetValues.cpp");
const budgetH = pb("strategy", "values", "BudgetValues.h");

// ---- markers ----
for (const [name, text] of [["GearProgress.h", helper], ["ItemUsageValue.cpp", usageCpp], ["EquipAction.cpp", equipCpp],
    ["EquipAction.h", equipH], ["RandomItemMgr.cpp", itemMgr], ["BuyAction.cpp", buy], ["VendorValues.cpp", vendor],
    ["BudgetValues.cpp", budget], ["BudgetValues.h", budgetH]])
    expect(text.includes(MARK), "marker in " + name);
expect(/B1/.test(usageCpp.slice(usageCpp.indexOf(MARK))) && equipCpp.includes(MARK + " B2") && equipCpp.includes(MARK + " B3") && itemMgr.includes(MARK + " P"),
    "sub-tags B1/B2/B3/P present");

// ---- pure header: no core headers ----
expect((helper.match(/#include\s*[<"][^>"]+[>"]/g) || []).every(i => i === "#include <cstdint>"), "GearProgress.h includes only <cstdint>");

// ---- the organic predicate ----
const organic = body(budget, "bool IsOrganicTestbot(Player* bot)");
expect(/bot && bot->GetSession\(\) && sPlayerbotAIConfig\.IsOrganicCreateBotAccount\(bot->GetSession\(\)->GetAccountId\(\)\)/.test(organic),
    "IsOrganicTestbot = organic TESTBOT account rule (unchanged)");
expect(/return IsOrganicTestbot\(bot\);/.test(body(budget, "bool ai::IsOrganicGearBot(Player* bot)")), "IsOrganicGearBot delegates to IsOrganicTestbot");
for (const sig of ["uint32 ai::OrganicQuestItemReserve(Player* bot)", "uint32 ai::OrganicGearSpendableMoney(Player* bot)", "bool ai::OrganicGearBuyApplies("])
    expect(/if \([^)]*!IsOrganicTestbot\(bot\)\)\s*\n\s*return (0|false);/.test(body(budget, sig)), "organic gate first: " + sig);
expect(/if \(!OrganicGearBuyApplies\(bot, proto, usage\)\)\s*\n\s*return false;/.test(body(budget, "bool ai::OrganicGearBuyAllowed(")),
    "OrganicGearBuyAllowed requires OrganicGearBuyApplies");

// ---- B1 ----
expect(/bool const organicThrownIsWeapon = gear_progress::ThrownIsWeaponNotAmmo\(IsOrganicGearBot\(bot\),\s*\n\s*proto->Class, proto->SubClass, ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_THROWN\);/.test(usageCpp),
    "B1: organic thrown flag");
expect(/if \(!organicThrownIsWeapon &&\s*\n\s*\(proto->Class == ITEM_CLASS_PROJECTILE \|\| \s*\n\s*\(proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_THROWN\)\) &&\s*\n\s*bot->CanUseItem\(proto\) == EQUIP_ERR_OK\)/.test(usageCpp),
    "B1: ammo branch skipped only for organic thrown; projectiles and other bots keep it");
expect(/uint32 currentAmmoId = bot->GetUInt32Value\(PLAYER_AMMO_ID\);/.test(usageCpp) && /if \(betterAmmoStacks <= 0\)/.test(usageCpp) && /case ITEM_SUBCLASS_WEAPON_THROWN:/.test(usageCpp),
    "B1: arrow/bullet ammo logic intact");
expect(/return organic && itemClass == classWeapon && subClass == subclassThrown;/.test(helper), "B1: helper requires organic");
const qie = body(usageCpp, "ItemUsage ItemUsageValue::QueryItemUsageForEquip(");
expect(qie.length > 0 && !qie.includes(MARK), "B1: QueryItemUsageForEquip (class/level/equip checks) untouched");

// ---- B2 ----
const equipItem = body(equipCpp, "bool EquipAction::EquipItem(PlayerbotAI* ai, Player* requester, Item* item, bool silent, bool restore,");
expect(equipItem.length > 0, "B2: EquipItem returns bool");
expect(/static bool EquipItem\(PlayerbotAI\* ai, Player\* requester, Item\* item, bool silent = false, bool restore = false, uint8 targetSlot = NULL_SLOT\);/.test(equipH), "B2: header signature, defaults keep old callers");
expect(equipItem.includes("EquipConfirmed") && !equipItem.includes("if (IsOrganicGearBot(bot))"), "B2: confirmation generalized to all bots");
expect(/gear_progress::EquipConfirmed\(isAmmo, bot->GetUInt32Value\(PLAYER_AMMO_ID\), itemId,\s*\n\s*item->GetBagSlot\(\), item->GetSlot\(\), INVENTORY_SLOT_BAG_0, INVENTORY_SLOT_BAG_END\);/.test(equipItem),
    "B2: slot re-read after the equip");
expect(/if \(confirmed\)\s*\n\s*\{\s*\n\s*if \(!restore\)\s*\n\s*sPlayerbotAIConfig\.logEvent\(ai, "EquipAction"/.test(equipItem), "B2: EquipAction logged only when confirmed");
expect(/logEvent\(ai, "EquipFailed", item->GetProto\(\)->Name1, std::to_string\(itemId\) \+ " " \+ reason\)/.test(equipItem) &&
    /can_equip_result=/.test(equipItem) && /not_in_slot/.test(equipItem) && /ammo_not_set/.test(equipItem), "B2: failure logged with reason");
expect(!equipItem.includes("else\n        sPlayerbotAIConfig.logEvent"), "B2: no unconditional non-organic success log");
expect(equipItem.indexOf("EquipConfirmed") > equipItem.indexOf("HandleAutoEquipItemOpcode(packet)") && equipItem.indexOf("EquipConfirmed") > equipItem.indexOf("bot->SetAmmo(itemId)"),
    "B2: confirmation after the equip attempt");
expect(/bool confirmed = true;/.test(equipItem) && /return confirmed;/.test(equipItem), "B2: return the confirmed outcome for every bot");

// ---- B3 ----
const upgrades = body(equipCpp, "bool EquipUpgradesAction::Execute(Event& event)");
// GEAR_PIPELINE_W1_20261124 supersedes the organic-only implementation;
// keep the original safety properties, now for RNDBOTs as well.
expect(!upgrades.includes("IsOrganicGearBot"), "B3: generic equip correction has no population gate");
expect(upgrades.includes('context->ClearValues("item usage")'), "B3: every bot starts from fresh usages");
expect(upgrades.includes('RESET_AI_VALUE2(ItemUsage, "item usage", qualifier.GetQualifier())') && upgrades.includes('GetEquipPlan(qualifier, bot, item, &items)'), "B3: fresh live comparison per candidate");
expect(upgrades.includes('if (success)') && !upgrades.includes('equipped || !organic'), "B3: count only actual equip success");
const restore = body(upgrades, 'if (plan.partner &&');
expect(restore.includes('bot->GetItemByGuid(oldMainGuid)') && restore.includes('original, true, true, EQUIPMENT_SLOT_MAINHAND'), "B3: paired failure restores the previous hand through native equip");
expect(upgrades.indexOf('UnequipAction::') > upgrades.indexOf('if (!success)') && !upgrades.includes('mhMaxDmg'), "B3: no preparatory unequip, rollback only, stable evaluated destination");

// ---- P: weights ----
const isw = body(itemMgr, "uint32 RandomItemMgr::ItemStatWeight(Player* player, ItemQualifier& qualifier,");
expect(/if \(proto && player->GetLevel\(\) < ai::gear_progress::kMaxLevel && player->GetSession\(\) &&\s*\n\s*sPlayerbotAIConfig\.IsOrganicCreateBotAccount\(player->GetSession\(\)->GetAccountId\(\)\)\)/.test(isw),
    "P: weight bonus organic and below level 20 only");
expect(/m_weightScales\.find\(/.test(isw) && !/m_weightScales\[/.test(isw), "P: weight scale read without inserting");
expect(/ITEM_MOD_STAMINA/.test(isw) && /proto->Armor/.test(isw), "P: armor and stamina");
expect(isw.indexOf("CalculateStatWeight(") < isw.indexOf(MARK), "P: base weight computed unchanged before the bonus");

// ---- P: purchases ----
expect(/bool const organicQuestBuy = OrganicQuestVendorBuyAllowed\(bot, proto, price\);/.test(buy), "P: C2 quest buy line kept");
expect(/if \(!usageAllowed && !organicQuestBuy\)/.test(buy) && /if \(!organicQuestBuy\)\s*\n\s*\{\s*\n\s*RESET_AI_VALUE2\(uint32, "free money for", moneyKey\);/.test(buy),
    "P: normal usage and reserve checks kept for everything else");
const gearBranch = blockAfter(buy, "if (!organicQuestBuy && OrganicGearBuyApplies(bot, proto, usage))");
expect(gearBranch.length > 0 && /if \(!OrganicGearBuyAllowed\(bot, proto, price, usage\)\)\s*\n\s*break;/.test(gearBranch), "P: BuyAction organic gear rule");
expect(/ai->DoSpecificAction\("equip upgrades", event, true\);/.test(gearBranch) && /\n\s*break;\s*\n\s*\}$/.test(gearBranch), "P: one piece, then equip upgrades");
expect(buy.indexOf("OrganicGearBuyApplies") > buy.indexOf("organicQuestBuy = "), "P: quest buy keeps precedence");
expect(/if \(IsOrganicGearBot\(bot\) && bot->GetLevel\(\) < gear_progress::kMaxLevel && \(proto->Class == ITEM_CLASS_ARMOR \|\| proto->Class == ITEM_CLASS_WEAPON\)\)\s*\n\s*RESET_AI_VALUE2\(ItemUsage, "item usage", tItem->item\);/.test(buy),
    "P: fresh vendor usage for organic only");
const useful = body(vendor, "bool VendorHasUsefulItemValue::Calculate()");
expect(/if \(OrganicGearBuyApplies\(bot, proto, usage\)\)\s*\n\s*\{\s*\n\s*if \(OrganicGearBuyAllowed\(bot, proto, proto->BuyPrice, usage\)\)\s*\n\s*return true;\s*\n\s*continue;/.test(useful),
    "P: rpg buy trigger uses the same rule");
expect(useful.indexOf("OrganicQuestVendorBuyAllowed") < useful.indexOf("OrganicGearBuyApplies"), "P: vendor quest check first");
expect(/freeMoney\[ItemUsage::ITEM_USAGE_EQUIP\] = AI_VALUE2\(uint32, "free money for", \(uint32\)NeedMoneyFor::gear\);/.test(useful), "P: normal gear money for other bots");

const allowed = body(budget, "bool ai::OrganicGearBuyAllowed(");
expect(/bot->CanUseItem\(proto\) != EQUIP_ERR_OK/.test(allowed), "P: class/level/skill restrictions (CanUseItem)");
expect(allowed.includes("ItemUsageValue::GetEquipPlan") && body(usageCpp, "GearEquipPlan ItemUsageValue::GetEquipPlan(").includes("bot->CanEquipItem(slot, dest, p, physical, true, true, true)"), "P: native equip restrictions via shared planner");
expect(/bot->GetItemCount\(proto->ItemId, true\)/.test(allowed), "P: never a second copy");
expect(/gear_progress::IsClearUpgrade\(/.test(allowed) && /gear_progress::PriceAllowed\(price, bot->GetLevel\(\), OrganicGearSpendableMoney\(bot\)\)/.test(allowed), "P: upgrade margin and budget");
expect(/INVTYPE_2HWEAPON/.test(allowed) && /EQUIPMENT_SLOT_OFFHAND/.test(allowed), "P: two-hander counts the off-hand");
const applies = body(budget, "bool ai::OrganicGearBuyApplies(");
expect(/HasCheat\(BotCheatMask::gold\)/.test(applies) && /HasActivePlayerMaster\(\)/.test(applies), "P: cheat/master bots keep the normal rule");
const spend = body(budget, "uint32 ai::OrganicGearSpendableMoney(Player* bot)");
for (const k of ["repair", "ammo", "ah", "guild", "spells"])
    expect(new RegExp('AI_VALUE2\\(uint32, "money needed for", \\(uint32\\)NeedMoneyFor::' + k + '\\)').test(spend), "P: reserve kept: " + k);
expect(/gear_progress::TravelReserve\(bot->GetLevel\(\), bot->isTaxiCheater\(\)\)/.test(spend) && /OrganicQuestItemReserve\(bot\)/.test(spend), "P: travel (scaled) and quest-item reserve");
const reserve = body(budget, "uint32 ai::OrganicQuestItemReserve(Player* bot)");
expect(/OrganicQuestItemStillNeeded\(bot, itemId\)/.test(reserve) && /template_range::ItemVendorSources\(bot, itemId\)/.test(reserve) && /LotsNeeded\(stillNeeded, proto->BuyCount\)\) \* proto->BuyPrice/.test(reserve),
    "P: quest-item reserve = still-needed vendor lots x price");
expect(/moneyWanted = level \* level \* level; \/\/Or level\^3 \(10s @ lvl10/.test(budget) && /moneyWanted = bot->isTaxiCheater\(\) \? 0 : 1500;/.test(budget),
    "P: shared MoneyNeededFor values unchanged (RNDBOT reserves equal)");

// ---- nothing gifted, no money set, no teleport, no ids, no SQL ----
const newCode = [helper, body(budget, "uint32 ai::OrganicQuestItemReserve(Player* bot)"), spend, applies, allowed, gearBranch, restore,
    isw.slice(isw.indexOf(MARK)), equipItem.slice(equipItem.indexOf(MARK))].join("\n");
expect(!/TeleportTo|NearTeleport|StoreNewItem|AddItem\(|SetMoney|ModifyMoney|SendNewItem|CharacterDatabase|WorldDatabase|Execute\(\s*"/.test(newCode),
    "no gifts, money edits, teleports or SQL in new code");
expect(!/ItemId\s*==\s*\d|entry\s*==\s*\d|questId\s*==\s*\d|GetZoneId|GetAreaId|GetMapId/.test(newCode), "no item/quest/zone id exceptions");

console.log(failed ? `FAILED: ${failed}` : "OK");
process.exit(failed ? 1 : 0);

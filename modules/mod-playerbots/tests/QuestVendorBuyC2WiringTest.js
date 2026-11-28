// Source wiring test for QUEST_VENDOR_BUY_C2_20261025.
// Run: node tests/QuestVendorBuyC2WiringTest.js
// Pure rule: tests/QuestVendorBuyC2Test.cpp. This checks the proven failing
// check, that the override is organic-only and capped, and that the normal
// reserves (repair, ammo, food/drink, gear, tradeskill) are untouched.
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

const helper = pb("QuestVendorBuy.h");
const budget = pb("strategy", "values", "BudgetValues.cpp");
const budgetH = pb("strategy", "values", "BudgetValues.h");
const vendor = pb("strategy", "values", "VendorValues.cpp");
const buy = pb("strategy", "actions", "BuyAction.cpp");
const maint = pb("strategy", "values", "MaintenanceValues.h");
const mgr = pb("TravelMgr.cpp");

// The proven difference: trip = total money, purchase = free money for anything.
expect(/ReqItemCount\[[^\]]*\]\s*\*\s*proto->BuyPrice\s*>\s*info\.GetMoney\(\)/.test(mgr), "trip check uses total money (unchanged)");
expect(/freeMoney\[ItemUsage::ITEM_USAGE_QUEST\] = AI_VALUE2\(uint32, "free money for", \(uint32\)NeedMoneyFor::anything\)/.test(vendor),
    "normal quest purchase still uses free money for anything");
expect(/case ItemUsage::ITEM_USAGE_QUEST:/.test(buy) && /moneyKey = \(uint32\)NeedMoneyFor::anything/.test(buy), "BuyAction normal quest money key unchanged");
expect(/travel.*1500|1500/.test(budget), "travel reserve still present in BudgetValues");

// Helper: organic-only, capped, total money.
expect(/if \(!organicTestbot\)\s*\n\s*return false;/.test(helper), "PurchaseAllowed refuses non-organic bots");
const still = body(budget, "uint32 ai::OrganicQuestItemStillNeeded(");
expect(/IsOrganicTestbot\(bot\)/.test(still) && /QUEST_STATUS_INCOMPLETE/.test(still) && /GetItemCount\(itemId, false\)/.test(still), "still-needed: organic, incomplete quests, inventory count");
expect(!/getQuestStatusMap\(\)\[/.test(still), "still-needed does not insert quest status entries");
const allowed = body(budget, "bool ai::OrganicQuestVendorBuyAllowed(");
expect(/PurchaseAllowed\(true, OrganicQuestItemStillNeeded\(bot, proto->ItemId\), proto->BuyCount, lotPrice, bot->GetMoney\(\)\)/.test(allowed), "allowed: total money, BuyCount lots");
const organic = body(budget, "bool IsOrganicTestbot(Player* bot)");
expect(/IsOrganicCreateBotAccount/.test(organic), "organic = organic TESTBOT account rule");
expect(/OrganicHasAffordableQuestVendorItem\(Player\* bot\)/.test(budgetH), "can-buy helper declared");

// Call sites.
const useful = body(vendor, "bool VendorHasUsefulItemValue::Calculate()");
expect(/if \(OrganicQuestVendorBuyAllowed\(bot, proto, proto \? proto->BuyPrice : 0\)\)\s*\n\s*return true;/.test(useful), "VendorHasUsefulItem: organic quest item");
expect(/bool const organicQuestBuy = OrganicQuestVendorBuyAllowed\(bot, proto, price\);/.test(buy), "BuyAction: re-evaluated per lot");
expect(/if \(!usageAllowed && !organicQuestBuy\)/.test(buy), "BuyAction: usage gate kept for everything else");
expect(/if \(!organicQuestBuy\)\s*\n\s*\{\s*\n\s*RESET_AI_VALUE2\(uint32, "free money for", moneyKey\);/.test(buy), "BuyAction: reserve check kept for everything else");
expect(/!organicQuestBuy && usage == ItemUsage::ITEM_USAGE_USE/.test(buy) && /!organicQuestBuy && usage == ItemUsage::ITEM_USAGE_SKILL/.test(buy), "BuyAction: stack limits kept for everything else");
const canBuy = body(maint, "class CanBuyValue");
expect(/!AI_VALUE\(bool, "should repair"\)/.test(canBuy) && /\|\| OrganicHasAffordableQuestVendorItem\(bot\)\); \};/.test(canBuy), "can buy: repair first, organic quest term last");

// Ammo/food/drink/repair code paths untouched by C2.
expect(!/QUEST_VENDOR_BUY_C2_20261025/.test(pb("strategy", "values", "ItemUsageValue.cpp")), "ItemUsageValue untouched");
expect((buy.match(/QUEST_VENDOR_BUY_C2_20261025/g) || []).length === 1, "single C2 block in BuyAction");

// Generic: no quest ids.
expect(!/\b(384|375)\b/.test(helper + budget.slice(budget.indexOf("QUEST_VENDOR_BUY_C2_20261025"))), "no hardcoded quest ids");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);

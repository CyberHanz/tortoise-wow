// Source regression test for the quest-chain repairs from quest-chain-audit-20261024.md:
//   P2 QUEST_ITEM_PROTECT_20261024   quest items stay until turn-in (also when COMPLETE)
//   P3 QUEST_REWARD_SPACE_20261024   bag space checked before every RewardQuest; a refused turn-in is not a success
//   P1 QUEST_LOOT_VISIBLE_20261024   a corpse with only quest loot is lootable
//   P4 QUEST_LOOT_BAGPOLICY_20261024 the 80% bag rule does not block a needed quest item
// Run: node tests/QuestChainWiringTest.js   (from modules/mod-playerbots)
// The pure rules are covered by tests/QuestChainGuardsTest.cpp.
const fs = require("fs");
const path = require("path");
const crypto = require("crypto");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8").replace(/\r\n/g, "\n");
const readCore = (...parts) => fs.readFileSync(path.join(root, "..", "..", "src", "game", ...parts), "utf8").replace(/\r\n/g, "\n");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) {
        if (text[i] === "{") depth++;
        else if (text[i] === "}") depth--;
        i++;
    }
    return text.slice(start, i);
}
const code = (text) => text.replace(/\/\/.*$/gm, "").replace(/\/\*[\s\S]*?\*\//g, "");
const sha = (text) => crypto.createHash("sha256").update(text).digest("hex").slice(0, 16);
const count = (text, re) => (text.match(re) || []).length;

const guards = read("QuestChainGuards.h");
const usageH = read("strategy", "values", "ItemUsageValue.h");
const usage = read("strategy", "values", "ItemUsageValue.cpp");
const destroy = read("strategy", "actions", "DestroyItemAction.cpp");
const sellH = read("strategy", "actions", "SellAction.h");
const sell = read("strategy", "actions", "SellAction.cpp");
const lootAction = read("strategy", "actions", "LootAction.cpp");
const talk = read("strategy", "actions", "TalkToQuestGiverAction.cpp");
const talkH = read("strategy", "actions", "TalkToQuestGiverAction.h");
const lootValuesH = read("strategy", "values", "LootValues.h");
const lootValues = read("strategy", "values", "LootValues.cpp");
const stack = read("LootObjectStack.cpp");

// ---------------- P2 QUEST_ITEM_PROTECT_20261024 ----------------
expect(guards.includes("QUEST_ITEM_PROTECT_20261024") && /inline bool QuestHoldsItems\(/.test(guards) && /inline bool QuestReferencesItem\(/.test(guards),
    "P2: pure rules present in QuestChainGuards.h");
expect(/LogQuestState::Complete && !rewarded/.test(code(guards)), "P2: a COMPLETE, not rewarded quest holds its items");
expect(/static bool IsQuestItemReserved\(Player\* player, uint32 itemId\);/.test(usageH), "P2: IsQuestItemReserved declared");

const reserved = body(usage, "bool ItemUsageValue::IsQuestItemReserved(Player* player, uint32 itemId)");
expect(reserved.length > 0, "P2: IsQuestItemReserved defined");
expect(reserved.includes("MAX_QUEST_LOG_SIZE") && reserved.includes("GetQuestSlotQuestId"), "P2: walks the quest log");
expect(reserved.includes("statusMap.find(questId)") && !/getQuestStatusMap\(\)\s*\[/.test(code(reserved)),
    "P2: reads the status map with find(), never operator[] (no new entries)");
expect(reserved.includes("QUEST_STATUS_INCOMPLETE") && reserved.includes("QUEST_STATUS_COMPLETE") && reserved.includes("GetQuestRewardStatus(questId)"),
    "P2: INCOMPLETE and COMPLETE-not-rewarded both count (repeatables via GetQuestRewardStatus)");
expect(reserved.includes("ReqItemId") && reserved.includes("ReqSourceId") && reserved.includes("GetSrcItemId") && reserved.includes("ItemCreatedFrom"),
    "P2: required, source, provided and made-from items are covered");
expect(!/(questId|entry|GetQuestId\(\))\s*[=!]=\s*\d/.test(code(reserved)), "P2: no hard-coded quest id");
expect(/static_assert\(size_t\(QUEST_ITEM_OBJECTIVES_COUNT\) == ai::questchain::kItemObjectives/.test(usage) &&
       /static_assert\(size_t\(QUEST_SOURCE_ITEM_IDS_COUNT\) == ai::questchain::kSourceItems/.test(usage), "P2: array sizes checked against the core");

const calc = body(usage, "ItemUsage ItemUsageValue::Calculate()");
const questBlock = calc.slice(calc.indexOf("//QUEST"), calc.indexOf("// AMMO"));
expect(/if \(IsNeededForQuest\(bot, itemId\)\)\s*return ItemUsage::ITEM_USAGE_QUEST;/.test(questBlock), "P2: still collecting -> ITEM_USAGE_QUEST (loot strategy 'quest')");
expect(/else if \(IsQuestItemReserved\(bot, itemId\)\)\s*return ItemUsage::ITEM_USAGE_KEEP;/.test(questBlock), "P2: enough or COMPLETE -> ITEM_USAGE_KEEP");
expect(!/IsNeededForQuest\(bot, itemId, true\) && CurrentStacks/.test(code(questBlock)), "P2: old INCOMPLETE-only KEEP rule (stacks < 2) removed");
expect(calc.indexOf("//QUEST") < calc.indexOf("//VENDOR/AH"), "P2: quest check runs before the VENDOR/AH/NONE fall-through");
expect(/proto->Quality >= ITEM_QUALITY_UNCOMMON && !IsQuestItemReserved\(bot, itemId\)\)/.test(calc), "P2: no disenchant of a reserved item");
expect(/if \(!IsQuestItemReserved\(bot, itemId\)\)\s*if \(ItemUsage future = FutureGearUsage/.test(calc), "P2: reserved item never becomes ITEM_USAGE_FUTURE");

const smart = body(destroy, "bool SmartDestroyItemAction::Execute(Event& event)");
expect(!/push_back\(ItemUsage::ITEM_USAGE_QUEST\)/.test(code(smart)), "P2: smart destroy never lists ITEM_USAGE_QUEST");
expect(count(code(smart), /IsQuestItemReserved\(bot,/g) === 2, "P2: both smart destroy loops skip reserved items");
const gray = body(destroy, "bool DestroyAllGrayItemsAction::Execute(Event& event)");
expect(count(code(gray), /proto->Quality == ITEM_QUALITY_POOR && !ItemUsageValue::IsProtectedGear\(bot, pItem\) &&\s*!questchain::BlocksAutoRemoval\(ItemUsageValue::IsQuestItemReserved/g) === 2,
    "P2: destroy all gray (bags and backpack) skips reserved items");
const manualDestroy = body(destroy, "bool DestroyItemAction::Execute(Event& event)");
expect(!manualDestroy.includes("IsQuestItemReserved"), "P2: explicit 'destroy [item]' command unchanged");

expect(/bool protectQuestItems = true;/.test(sellH), "P2: SellAction protects by default");
const sellExec = body(sell, "bool SellAction::Execute(Event& event)");
expect(/event\.getSource\(\) != "rpg action" && owner &&/.test(sellExec) && /protectQuestItems = !realPlayerCommand;/.test(sellExec),
    "P2: rpg sell is always protected; only a real player's command is not");
expect(sellExec.indexOf("protectQuestItems = true;") < sellExec.indexOf("ItemUsageValue::GearInventoryChanged") &&
       sellExec.indexOf("ItemUsageValue::GearInventoryChanged") < sellExec.indexOf("return soldItems;"), "P2: protection restored before retry notification and return");
const sellItem = body(sell, "bool SellAction::Sell(Player* requester, Item* item)");
expect(/BlocksAutoRemoval\(ItemUsageValue::IsQuestItemReserved\(bot, item->GetProto\(\)->ItemId\), !protectQuestItems\)\)\s*break;/.test(sellItem) &&
       sellItem.indexOf("IsQuestItemReserved") < sellItem.indexOf("HandleSellItemOpcode"), "P2: guard before the sell packet");

expect(/IsFutureGearKeeper\(ai, candidate\)\)\s*return;\s*\/\/ QUEST_ITEM_PROTECT_20261024[\s\S]{0,200}?if \(ItemUsageValue::IsQuestItemReserved\(bot, candidateProto->ItemId\)\)\s*return;/.test(lootAction),
    "P2: StoreLoot full-bag trash pass never destroys a reserved item");

// ---------------- P3 QUEST_REWARD_SPACE_20261024 ----------------
expect(/bool RewardNoItem\(/.test(talkH) && /bool RewardSingleItem\(/.test(talkH) && /bool RewardMultipleItem\(/.test(talkH) &&
       /bool RewardItemsFit\(Quest const\* quest, uint32 rewardIndex\) const;/.test(talkH), "P3: reward helpers return bool");
const turnIn = body(talk, "bool TalkToQuestGiverAction::TurnInQuest(");
expect(/if \(!rewarded\)\s*return false;/.test(turnIn), "P3: a refused or postponed turn-in returns false");
expect(turnIn.indexOf("if (!rewarded)") >= 0 && turnIn.indexOf("if (!rewarded)") < turnIn.indexOf("logEvent(") && turnIn.indexOf("if (!rewarded)") < turnIn.indexOf('"equip upgrades"'),
    "P3: 'Quest completed' event and equip upgrades only after a real reward");
expect(count(code(turnIn), /return true;/g) === 1, "P3: exactly one success return in TurnInQuest");

const fit = body(talk, "bool TalkToQuestGiverAction::RewardItemsFit(Quest const* quest, uint32 rewardIndex) const");
expect(fit.includes("RewChoiceItemId[rewardIndex]") && fit.includes("RewItemId[i]") && fit.includes("GetRewItemsCount()"),
    "P3: chosen item and all fixed reward items are checked");
expect(fit.includes("CanStoreNewItem(NULL_BAG, NULL_SLOT, dest") && fit.includes("questchain::QuestRewardsFit("), "P3: real store check plus combined slot count");
expect(fit.length > 0 && !/SendQuestFailedAtTaker|CanRewardQuest\(quest, rewardIndex/.test(code(fit)), "P3: RewardItemsFit sends no packet");

const fns = ["bool TalkToQuestGiverAction::RewardNoItem(", "bool TalkToQuestGiverAction::RewardSingleItem(", "bool TalkToQuestGiverAction::RewardMultipleItem("];
let rewardCalls = 0;
for (const f of fns) {
    const b = code(body(talk, f));
    let at = 0;
    while ((at = b.indexOf("bot->RewardQuest(", at)) >= 0) {
        rewardCalls++;
        const before = b.slice(0, at);
        expect(before.lastIndexOf("RewardItemsFit(") >= 0 && before.lastIndexOf("RewardItemsFit(") > before.lastIndexOf("bot->RewardQuest("),
            `P3: ${f.split("::")[1]} checks RewardItemsFit before RewardQuest #${rewardCalls}`);
        at += 1;
    }
}
expect(rewardCalls === 4 && count(code(talk), /bot->RewardQuest\(/g) === 4, "P3: all four RewardQuest calls covered");
const multi = body(talk, "bool TalkToQuestGiverAction::RewardMultipleItem(");
expect(count(code(multi), /"awaiting_choice"\);\s*return false;/g) === 2, "P3: waiting for a player's choice is not a turn-in");
expect(/CanRewardQuest\(quest, false\) && RewardItemsFit\(quest, 0\)/.test(body(talk, "bool TalkToQuestGiverAction::RewardNoItem(")),
    "P3: fixed-reward-only quests (no choice) now checked");

// QUEST_REWARD_PICK_20261020 must be byte-for-byte unchanged.
const pickHelpers = talk.slice(talk.indexOf("// QUEST_REWARD_PICK_20261020: rank wearable"), talk.indexOf("bool TalkToQuestGiverAction::RewardMultipleItem"));
expect(sha(pickHelpers) === "5f8ac7ff85aca3ae", "P3: QUEST_REWARD_PICK_20261020 ranking helpers unchanged");
const pickLoop = talk.slice(talk.indexOf("        // QUEST_REWARD_PICK_20261020: among the options"), talk.indexOf("        // QUEST_REWARD_SPACE_20261024: RewardQuest used to run unchecked"));
// GEAR_PIPELINE_W1_20261124 intentionally replaces first-slot resolution and
// single-item gain. Ranking helpers and turn-in space/native checks stay above.
expect(pickLoop.includes("ItemUsageValue::GetEquipPlan(rewardQualifier, bot)") &&
       pickLoop.includes("plan.after.weight") && pickLoop.includes("plan.before.weight") &&
       pickLoop.includes("SelectQuestRewardByGain(wearable)"), "P3: reward candidates use shared slot/full-hand gain and retain existing ranking");
const best = talk.slice(talk.indexOf("ItemIds TalkToQuestGiverAction::BestRewards"), talk.indexOf("// QUEST_REWARD_PICK_20261020: rank wearable"));
expect(sha(best) === "92d6c16c922eb0f8", "P3: BestRewards (QUEST_REWARD_SELL_20261020) unchanged");

// ---------------- P1 QUEST_LOOT_VISIBLE_20261024 ----------------
expect(/std::vector<LootItem const\*> QuestLootFor\(Player const\* player\) const;/.test(lootValuesH) &&
       /bool HasQuestLootFor\(Player const\* player\) const;/.test(lootValuesH), "P1: LootAccess quest-loot accessors declared");
const questLoot = body(lootValues, "std::vector<LootItem const*> LootAccess::QuestLootFor(Player const* player) const");
expect(questLoot.includes("GetPlayerQuestItems()") && questLoot.includes("m_questItems[questItem.index]"), "P1: reads the per-player quest list");
expect(questLoot.includes("questItem.is_looted") && questLoot.includes("!item.is_looted") && questLoot.includes("AllowedForPlayer(player, loot->GetLootTarget())"),
    "P1: skips looted drops and re-checks AllowedForPlayer");
expect(questLoot.includes("questItem.index >= loot->m_questItems.size()"), "P1: index bound check");
const content = body(lootValues, "std::vector<LootItem*> LootAccess::GetLootContentFor(Player* player) const");
expect(/QuestLootFor\(player\)/.test(content), "P1: GetLootContentFor includes the player's quest drops");
const possible = body(stack, "bool LootObject::IsLootPossible(Player* bot)");
expect(/!creature->m_loot->CanLoot\(bot\) && !LootAccess\(creature->m_loot\)\.HasQuestLootFor\(bot\)/.test(possible),
    "P1: IsLootPossible accepts a quest-only corpse; quest list read only when CanLoot is false");
expect(/skillId != SKILL_SKINNING/.test(possible), "P1: skinning path unchanged");

// Core assumptions P1 relies on (read-only, the core is not changed).
const lootMgrH = readCore("LootMgr.h");
const lootMgr = readCore("LootMgr.cpp");
expect(/LootItemList m_questItems;/.test(lootMgrH) && /QuestItemMap const& GetPlayerQuestItems\(\) const/.test(lootMgrH),
    "core: m_questItems and GetPlayerQuestItems are public");
expect(/FillNotNormalLootFor\(pl\);/.test(body(lootMgr, "bool Loot::FillLoot(")) && /FillNotNormalLootFor\(loot_owner\);/.test(body(lootMgr, "bool Loot::FillLoot(")),
    "core: FillLoot builds the per-player quest list at kill time");
expect(/for \(LootItem const& item : items\)/.test(body(lootMgrH, "bool CanLoot(Player* player) const")) &&
       !/m_questItems/.test(body(lootMgrH, "bool CanLoot(Player* player) const")), "core: Loot::CanLoot still ignores quest drops (reason for P1)");

// ---------------- P4 QUEST_LOOT_BAGPOLICY_20261024 ----------------
const stackSpace = body(lootValues, "uint32 StackSpaceForItem::Calculate()");
const iMax = stackSpace.indexOf("proto->MaxCount > 0");
const iMaster = stackSpace.indexOf("ai->HasActivePlayerMaster()");
const iBag = stackSpace.indexOf('AI_VALUE(uint8, "bag space") <= 80');
const iQuest = stackSpace.indexOf("bot->HasQuestForItem(itemId) || ItemUsageValue::IsNeededForQuest(bot, itemId)");
const iBrake = stackSpace.indexOf("uint32 maxStack = proto->GetMaxStackSize();");
expect(iMax >= 0 && iMaster > iMax && iBag > iMaster && iQuest > iBag && iBrake > iQuest,
    "P4: quest exception sits after MaxCount/master/<=80% checks and before the brake (RNDBOT path below 80% unchanged)");
expect(/CanStoreNewItem\(NULL_BAG, NULL_SLOT, dest, itemId, 1\) == EQUIP_ERR_OK\)\s*return maxValue;/.test(stackSpace),
    "P4: real inventory decides; a full bag still falls through to the brake and the StoreLoot recovery");
expect(stackSpace.includes("QUEST_LOOT_BAGPOLICY_20261024"), "P4: marker present");
const should = body(lootValues, "bool ShouldLootObject::Calculate()");
expect(/if \(!AI_VALUE2\(uint32, "stack space for item", itemId\)\)\s*return false;/.test(should), "P4: goober create-item path uses the fixed stack space value");
expect(/isBagSpacePolicyOnly/.test(lootAction) && /usedBagSpace > 99/.test(lootAction), "P4: StoreLoot recovery and full-bag destroy pass kept");

// ---------------- markers ----------------
for (const [marker, texts] of [
    ["QUEST_ITEM_PROTECT_20261024", [usage, usageH, destroy, sell, sellH, lootAction]],
    ["QUEST_REWARD_SPACE_20261024", [talk, talkH]],
    ["QUEST_LOOT_VISIBLE_20261024", [lootValues, lootValuesH, stack]],
    ["QUEST_LOOT_BAGPOLICY_20261024", [lootValues]],
]) {
    expect(texts.every((t) => t.includes(marker)), `marker ${marker} in every touched file`);
}

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);

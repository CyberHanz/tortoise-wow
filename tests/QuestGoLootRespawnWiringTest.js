// Run with node tests/QuestGoLootRespawnWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const read = file => fs.readFileSync(path.join(__dirname, "..", "src/game", file), "utf8");
const player = read("Objects/Player.cpp");
const go = read("Objects/GameObject.cpp");
const loot = read("LootMgr.cpp");
const lootHeader = read("LootMgr.h");
const spell = read("Spells/Spell.cpp");
const effects = read("Spells/SpellEffects.cpp");
const handler = read("Handlers/LootHandler.cpp");

function section(source, start, end) {
    const from = source.indexOf(start);
    const to = source.indexOf(end, from + start.length);
    assert.ok(from >= 0 && to > from, start);
    return source.slice(from, to);
}

// Destroying one of the required items makes an incomplete quest eligible again.
const destroy = section(player, "void Player::DestroyItem(uint8", "void Player::DestroyItemCount(");
assert.match(destroy, /ItemRemovedQuestCheck\(pItem->GetEntry\(\), pItem->GetCount\(\)\)/);
const removed = section(player, "void Player::ItemRemovedQuestCheck", "void Player::KilledMonster");
assert.match(removed, /curItemCount - count[\s\S]*?q_status\.m_itemcount\[j\] = newItemCount;[\s\S]*?IncompleteQuest\(questid\)/);
const need = section(player, "bool Player::HasQuestForItem", "void Player::SendQuestCompleteEvent");
assert.match(need, /QUEST_STATUS_INCOMPLETE[\s\S]*?m_itemcount\[j\] < qinfo->ReqItemCount\[j\]/);
assert.match(section(loot, "bool LootItem::AllowedForPlayer", "bool LootStoreItem::AllowedForTeam"), /if \(needs_quest\)[\s\S]*?HasQuestForItem\(itemid\)/);

// Each native respawn/restock starts with fresh quest slots and registrations.
const clear = section(lootHeader, "void clear(bool", "void leaveOnlyQuestItems");
assert.match(clear, /m_playerQuestItems\.clear\(\);[\s\S]*?m_questItems\.clear\(\);[\s\S]*?ClearLooters\(\);/);
assert.match(lootHeader, /void ClearLooters\(\)\s*\{\s*m_playersLooting\.clear\(\);\s*groupLeaderGuid\.Clear\(\);/);
const ready = section(go, "        case GO_READY:", "        case GO_ACTIVATED:");
assert.match(ready, /m_respawnTime = 0;[\s\S]*?if \(m_spawnedByDefault && GetGoType\(\) == GAMEOBJECT_TYPE_CHEST\)\s+loot\.clear\(\);[\s\S]*?GetMap\(\)->Add\(this\);/);
const restock = section(go, "        case GO_JUST_DEACTIVATED:", "uint32 GameObject::ComputeRespawnDelay");
assert.match(restock, /chest\.chestRestockTime\)\s*\{\s*loot\.clear\(\);[\s\S]*?SetLootState\(GO_NOT_READY\)/);

// Inactive opens never version/register a window. Active reopens keep existing loot.
const open = section(player, "void Player::SendLoot(ObjectGuid", "        case HIGHGUID_ITEM:");
assert.match(open, /!go \|\| !go->isSpawned\(\)/);
assert.match(open, /state != GO_READY && state != GO_ACTIVATED\)\s*\{\s*SendLootRelease\(guid\);\s*return;\s*\}[\s\S]*?if \(state == GO_READY\)/);
assert.match(open, /loot->clear\(\);[\s\S]*?loot->FillLoot\(lootid, LootTemplates_Gameobject, this, !groupRules, false\);/);
assert.match(open, /else if \(go->getLootState\(\) == GO_ACTIVATED\)\s*loot->FillNotNormalLootFor\(this\);/);
assert.match(section(loot, "void LootTemplate::Process", "bool LootTemplate::HasQuestDrop"), /!itr\.Roll\(rate, lootOwner\)[\s\S]*?loot\.AddItem\(itr\)/);

// A vanished GO cannot reach the lock effect, including calls skipping late CheckCast.
const lock = section(spell, "                // we need a go target in case of TARGET_GAMEOBJECT", "                else if (Item* item = m_targets.getItemTarget())");
assert.match(lock, /if \(!go->isSpawned\(\)\)\s*return SPELL_FAILED_BAD_TARGETS;/);
assert.match(lock, /group->GetLeaderGuid\(\) == go->loot.groupLeaderGuid/);
assert.match(section(effects, "void Spell::EffectOpenLock", "void Spell::Effect"), /!gameObjTarget->isSpawned\(\)[\s\S]*?SendLoot\(guid,/);

// Old windows can't consume either kind of loot during a new cycle.
for (const [start, target] of [["HandleAutostoreLootItemOpcode", "go"], ["HandleLootMoneyOpcode", "pGameObject"]]) {
    const chest = section(handler, start, "        case HIGHGUID_ITEM:");
    assert.ok(chest.includes(`!${target}->isSpawned() || ${target}->getLootState() != GO_ACTIVATED`), start);
    assert.ok(chest.includes(`!${target}->loot.GetLootingPlayers().count(player->GetObjectGuid())`), start);
}

// Remaining legitimate group loot still holds the cycle. Closed quest-only slots use the existing timer.
const group = section(go, "bool ChestGroupLootStillClaimed", "void GameObject::TraceLootLock");
assert.match(group, /!loot\.IsAllowedLooter\(member->GetObjectGuid\(\), false\)/);
assert.match(group, /loot\.gold > 0 \|\| loot\.hasNonQuestItemFor\(member\)/);
assert.doesNotMatch(group, /m_playerQuestItems|m_questItems/);
assert.match(go, /if \(takeable \|\| groupHeld\)[\s\S]*?m_chestLootIdleSince = 0;[\s\S]*?CHEST_ABANDONED_LOOT_SEC/);

console.log("Quest GO loot respawn wiring checks passed.");


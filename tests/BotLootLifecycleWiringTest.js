// Run from the repository root with node tests/BotLootLifecycleWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const read = (file) => fs.readFileSync(path.join(__dirname, "..", file), "utf8");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);
const player = read("src/game/Objects/Player.cpp");
const packet = read("src/shared/WorldPacket.h");
const actions = bot("strategy/actions/LootAction.cpp");
const ai = bot("PlayerbotAI.cpp");
const go = read("src/game/Objects/GameObject.cpp");
const handler = read("src/game/Handlers/LootHandler.cpp");

function section(source, start, end) {
    const from = source.indexOf(start);
    const to = source.indexOf(end, from + start.length);
    assert.ok(from >= 0 && to > from, start);
    return source.slice(from, to);
}

const open = section(player, "    SetLootGuid(guid);", "void Player::SendNotifyLootMoneyRemoved");
assert.match(open, /SetLootGuid\(guid\);\s+uint32 const lootContextVersion = GetLootContextVersion\(\)/);
assert.match(open, /SMSG_LOOT_RESPONSE[^\n]*\r?\n\s+data.SetLootContextVersion\(lootContextVersion\)/);
assert.match(read("src/game/Objects/Player.h"), /if \(guid && \+\+m_lootContextVersion == 0\)/);
assert.equal((packet.match(/m_lootContextVersion\(packet.m_lootContextVersion\)/g) || []).length, 2);
assert.match(packet, /m_lootContextVersion = rhs.m_lootContextVersion/);
assert.match(section(packet, "void Initialize(", "uint16 GetOpcode"), /m_lootContextVersion = 0/);

const store = section(actions, "bool StoreLootAction::Execute", "bool StoreLootAction::IsLootAllowed");
assert.doesNotMatch(store, /SetLootGuid\(/);
assert.match(store, /GetLootGuid\(\) == guid && bot->GetLootContextVersion\(\) == version/);
assert.match(store, /!loot->GetLootingPlayers\(\).count\(bot->GetObjectGuid\(\)\)/);
assert.match(store, /if \(!p.ShouldFinishConsumableLoot\(\) && isCurrentLoot\(\)\)\s+bot->GetSession\(\)->DoLootRelease\(guid\)/);
assert.match(actions, /bot->GetLootGuid\(\) == prevLoot.guid && bot->GetLootContextVersion\(\) == previousLootVersion &&\s*!ai->IsRealPlayer\(\)\)\s*\{\s*bot->GetSession\(\)->DoLootRelease\(prevLoot.guid\)/);
assert.match(actions, /bot->GetLootGuid\(\) == guid && bot->GetLootContextVersion\(\) == version\)\s+bot->GetSession\(\)->DoLootRelease/);
assert.doesNotMatch(actions, /HandleLootReleaseOpcode|CMSG_LOOT_RELEASE/);

const movement = section(ai, "if (botMoving && !bot->IsBeingTeleported()", "else if (isMoving)");
assert.match(movement, /&& !IsRealPlayer\(\)/);
assert.match(store, /if \(ai->IsRealPlayer\(\)\)\s+return false;/);
assert.match(movement, /GAMEOBJECT_TYPE_FISHINGNODE[\s\S]*GAMEOBJECT_TYPE_FISHINGHOLE/);
assert.match(movement, /bot->GetLootGuid\(\) == lootGuid\)\s+bot->GetSession\(\)->DoLootRelease\(lootGuid\)/);
assert.doesNotMatch(movement, /loot->Release/);

const validation = section(go, "void GameObject::ValidateChestLooters", "void GameObject::Update");
assert.match(validation, /map->GetPlayer\(guid\)/);
assert.match(validation, /!player->IsInWorld\(\) \|\| player->GetLootGuid\(\) != GetObjectGuid\(\)/);
assert.match(validation, /!IsAtInteractDistance\(player\)/);
assert.doesNotMatch(validation, /ObjectAccessor::FindPlayer/);
assert.match(go, /loot.HasPlayersLooting\(\) && GetGoType\(\) == GAMEOBJECT_TYPE_CHEST[\s\S]*?ValidateChestLooters\(\);[\s\S]*?switch \(m_lootState\)/);
assert.match(go, /!m_goInfo->chest.consumable && m_goInfo->chest.chestRestockTime\)\s*\{\s*loot.clear\(\);[\s\S]*?SetLootState\(GO_NOT_READY\)/);

const release = section(handler, "GO_STALE_LOOT_RELEASE_FIX_20261108", "// Chest closed animation");
assert.match(release, /if \(go->getLootState\(\) != GO_ACTIVATED\)[\s\S]*?if \(go->getLootState\(\) == GO_JUST_DEACTIVATED\)[\s\S]*?RemoveLooter\(player\);\s+(?:GoLootLockDiag::Write\([^;]+;\s+)?return;/);
assert.match(handler, /recv_data.read_skip<uint64>\(\);\s*\/\/ guid;\s+if \(ObjectGuid lootGuid = GetPlayer\(\)->GetLootGuid\(\)\)/);
console.log("Bot loot lifecycle wiring checks passed.");

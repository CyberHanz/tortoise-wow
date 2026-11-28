// Run from the repository root with node tests/ConsumableGoLifecycleWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const read = (file) => fs.readFileSync(path.join(__dirname, "..", file), "utf8");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);
const go = read("src/game/Objects/GameObject.cpp");
const release = read("src/game/Handlers/LootHandler.cpp");
const player = read("src/game/Objects/Player.cpp");
const packet = read("src/shared/WorldPacket.h");

const scope = go.slice(go.indexOf("bool GameObject::UsesConsumableLootLifecycle"),
    go.indexOf("void GameObject::ValidateChestLooters"));
for (const field of ["consumable", "lootId", "chestRestockTime", "groupLootRules",
    "minSuccessOpens", "maxSuccessOpens", "eventId", "linkedTrapId", "ScriptId"])
    assert.ok(scope.includes(field), field);
assert.match(scope, /HasStaticDBSpawnData\(\)/);
assert.match(scope, /sGameObjectScripts.find\(GetGUIDLow\(\)\)/);

const template = read("sql/base/tw_world_gameobject_template.sql");
const spawns = read("sql/base/tw_world_gameobject.sql");
const scripts = read("sql/base/tw_world_gameobject_scripts.sql");
for (const [entry, count] of [[3290, 10], [3240, 14], [2010936, 17], [3000228, 13]]) {
    assert.doesNotMatch(scope, new RegExp(`\\b${entry}\\b`));
    const row = template.match(new RegExp(`\\(${entry},3,[^,]+,'[^']*',[^,]+,[^,]+,[^,]+,([^)]*)\\)`));
    assert.ok(row, `chest template ${entry}`);
    const data = row[1].split(",");
    assert.ok(Number(data[1]) > 0, `loot template ${entry}`);
    for (const i of [2, 4, 5, 6, 7, 15])
        assert.equal(data[i], "0", `entry ${entry} data${i}`);
    assert.equal(data[3], "1", `consumable ${entry}`);
    assert.equal(data.at(-1), "''", `template script ${entry}`);
    const rows = [...spawns.matchAll(new RegExp(`\\((\\d+),${entry},([^)]*)\\)`, "g"))];
    assert.equal(rows.length, count, `spawn count ${entry}`);
    for (const [, guid, fields] of rows) {
        assert.equal(fields.split(",")[0], "1", `static Kalimdor spawn ${guid}`);
        assert.ok(Number(fields.split(",")[9]) > 0, `positive native respawn ${guid}`);
        assert.doesNotMatch(scripts, new RegExp(`\\(${guid},`));
    }
}

const releaseStart = release.indexOf("if (go->UsesConsumableLootLifecycle())");
const releaseBlock = release.slice(releaseStart, release.indexOf("// Chest closed animation", releaseStart));
assert.match(releaseBlock, /RemoveLooter\(player\);[\s\S]*?!go->loot.HasPlayersLooting\(\)[\s\S]*?if \(lastWindow\)\s+go->SetLootState\(GO_JUST_DEACTIVATED\);\s+return;/);
assert.doesNotMatch(releaseBlock, /isLooted|loot.clear|ScriptsStart/);
assert.match(go, /if \(UsesConsumableLootLifecycle\(\)\)[\s\S]*?if \(!loot.HasPlayersLooting\(\)\)\s+SetLootState\(GO_JUST_DEACTIVATED\);\s+break;/);
assert.match(player, /state != GO_READY && state != GO_ACTIVATED[\s\S]*?SendLootRelease\(guid\);\s+return;/);
assert.match(player, /SetFinishConsumableLoot\(finishConsumableLoot && permission != NONE_PERMISSION\)/);
assert.equal((packet.match(/m_finishConsumableLoot\(packet.m_finishConsumableLoot\)/g) || []).length, 2);
assert.match(packet, /m_finishConsumableLoot = rhs.m_finishConsumableLoot/);
assert.match(packet, /m_finishConsumableLoot = false/);
assert.match(bot("PlayerbotScripts.cpp"), /void OnUpdate\(Player\* player, uint32 diff\)[\s\S]*?ai->FinishConsumableLootResponse\(\)/);
assert.match(bot("PlayerbotAI.cpp"), /if \(packet.GetOpcode\(\) == SMSG_LOOT_RESPONSE && packet.ShouldFinishConsumableLoot\(\)\)\s+consumableLootResponse = [^;]+;\s+else\s+queue.push/);
assert.match(bot("PlayerbotAI.cpp"), /TakeConsumableLootResponse\(\);[\s\S]*?StoreLootAction\(this\).Execute\(event\)/);
const store = bot("strategy/actions/LootAction.cpp");
assert.match(store, /bool const stored = StoreResponse\(event\);\s+if \(version && bot->IsInWorld\(\) && bot->GetLootGuid\(\) == guid && bot->GetLootContextVersion\(\) == version\)[\s\S]*?DoLootRelease\(guid\);/);
console.log("Consumable GO lifecycle and repository spawn checks passed.");

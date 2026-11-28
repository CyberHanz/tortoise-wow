// Static checks. Run with node tests/GoLootLockDiagWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const read = (file) => fs.readFileSync(path.join(__dirname, "..", file), "utf8");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);
const spell = read("src/game/Spells/Spell.cpp");
const go = read("src/game/Objects/GameObject.cpp");
const trace = read("src/game/GoLootLockDiag.h");
const config = read("src/mangosd/mangosd.conf.dist.in");

assert.match(config, /^GoLootLockDiag.Enable = 0$/m);
assert.match(config, /^GoLootLockDiag.Entry = 3290$/m);
assert.match(trace, /guid.IsGameObject\(\) && guid.GetEntry\(\) == entry/);
assert.match(trace, /steady_clock/);
assert.match(trace, /count.fetch_add\(1, std::memory_order_relaxed\) < budget/);
assert.match(trace, /Budget::BotRefusal \? botRefusals : playerRefusals/);
assert.match(trace, /packet.size\(\) >= 14 \? packet.read<uint8>\(13\)/);
assert.match(trace, /unix_ms=%lld.*go=%llu.*actor=%llu.*version=%u/);
assert.match(spell, /TraceLootLock\("deny_registered_looter"[^;]+;\s*return SPELL_FAILED_CHEST_IN_USE;/);
assert.match(spell, /TraceLootLock\("deny_in_use_flag"[^;]+;\s*return SPELL_FAILED_CHEST_IN_USE;/);

const snapshot = go.slice(go.indexOf("void GameObject::TraceLootLock"), go.indexOf("void GameObject::ValidateChestLooters"));
assert.match(snapshot, /map->GetPlayer\(guid\)/);
assert.doesNotMatch(snapshot, /ObjectAccessor|DoLootRelease|SetLootState|SetGoState/);
assert.match(snapshot, /printed >= 40/);
assert.match(go, /getMSTimeDiff\(m_lastLootLockTrace, tick\) >= 30000/);
assert.match(go, /TraceLootLock\(changed \? "claim_changed" : "chest_update", nullptr, 0, false, takeable, groupHeld\)/);
assert.match(read("src/game/Objects/Player.cpp"), /Packet\("response", GetObjectGuid\(\), data\);\s*SendDirectMessage\(&data\);/);
assert.match(bot("PlayerbotAI.cpp"), /Packet\("queue_added", diagnosticActor, packet\)/);
assert.match(bot("PlayerbotAI.cpp"), /m_botPacketMutex.unlock\(\);\s+for \([^\n]+\)\s+GoLootLockDiag::Packet\(delivered \? "queue_delivered" : "queue_no_trigger", diagnosticActor, \*packet\)/);
assert.match(bot("strategy/ExternalEventHelper.h"), /trigger->ExternalEvent\(p, owner\);\s+if \(delivered\)\s+\*delivered = true;/);
assert.match(bot("strategy/Engine.cpp"), /Packet\("trigger_fired"/);
assert.match(bot("strategy/actions/LootAction.cpp"), /traceStore\("store_abort", "version_mismatch"\)/);
assert.match(read("src/game/Handlers/LootHandler.cpp"), /Write\("release_complete"/);
console.log("GO loot lock diagnostic wiring checks passed.");

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const repo = path.resolve(__dirname, "../../..");
const read = (file) => fs.readFileSync(path.join(repo, file), "utf8").replaceAll("\r", "");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);

function ordered(source, ...tokens) {
    let previous = -1;
    for (const token of tokens) {
        const offset = source.indexOf(token, previous + 1);
        assert.ok(offset > previous, token);
        previous = offset;
    }
}

const planner = bot("TravelNode.cpp");
const trigger = bot("strategy/triggers/WithinAreaTrigger.h");
const areaAction = bot("strategy/actions/AreaTriggerAction.cpp");
const movement = bot("strategy/actions/MovementActions.cpp");
const ai = bot("PlayerbotAI.cpp");
const native = read("src/game/Database/DBCStores.cpp");

ordered(planner.slice(planner.indexOf("bool TravelPath::UpcommingSpecialMovement")),
    "startP->type == PathNodeType::NODE_AREA_TRIGGER",
    "sAreaTriggerStore.LookupEntry(startP->entry)", "sObjectMgr.GetAreaTrigger(startP->entry)",
    "IsPointInAreaTriggerZone(atEntry, startPos.getMapId(), startPos.getX(), startPos.getY(), startPos.getZ(), 0.5f)");
ordered(trigger, 'GetValue<LastMovement&>("last area trigger")', "if (!movement.lastAreaTrigger)",
    "return false;", "sAreaTriggerStore.LookupEntry(movement.lastAreaTrigger)",
    "sObjectMgr.GetAreaTrigger(movement.lastAreaTrigger)",
    "::IsPointInAreaTriggerZone(atEntry, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f)");
assert.ok(!trigger.includes("bool IsPointInAreaTriggerZone("));
ordered(movement.slice(movement.indexOf("bool MovementAction::HandleSpecialMovement")),
    "currentPoint.type == PathNodeType::NODE_AREA_TRIGGER", "if (currentPoint.entry)",
    'AI_VALUE(LastMovement&, "last area trigger").lastAreaTrigger = currentPoint.entry;');
ordered(areaAction.slice(areaAction.indexOf("bool AreaTriggerAction::Execute")),
    "uint32 triggerId = movement.lastAreaTrigger;", "movement.lastAreaTrigger = 0;",
    "if (ai->IsAreaTriggerRelaySuppressed())", "HandleAreaTriggerOpcode(p)");
ordered(native, "bool IsPointInAreaTriggerZone(", "if (mapid != atEntry->mapid)",
    "atEntry->id == 2166", "atEntry->id == 2171", "atEntry->id == 2173",
    "atEntry->id == 2175", "delta += 3.0f;");
console.log("PASS shared native zone, route selection, pending consume and relay guard");

ordered(ai.slice(ai.indexOf("void PlayerbotAI::UpdateAI(")),
    "updateExecutionMutex", "if (!updateLock.owns_lock())",
    "ObserveDeeprunExitWindow(this);", "ProcessPendingTransition()");
ordered(movement, "kDeeprunExitMaxWindows = 8", "kDeeprunExitMaxDecisions = 12",
    "case 50178:", "case 50708:", "case 51602:",
    'std::strcmp(step, "wait_enter")', "++window->waitCalls",
    "window->decisions == window->seen.size()");
ordered(movement.slice(movement.indexOf("bool MovementAction::WaitForTransport()")),
    '"wait_enter"', '"wait_no_leg"', '"wait_entry_mismatch"', '"wait_keep_aboard"', '"wait_resume_route"');
console.log("PASS diagnostic GUID, cap, update ownership and wait wiring");

// The optional fixture exercises the four shapes from the realm DBC. These
// cases model the native predicate. They execute without a C++ build.
if (process.argv[2]) {
    const dbc = fs.readFileSync(process.argv[2]);
    assert.equal(dbc.toString("ascii", 0, 4), "WDBC");
    const stride = dbc.readUInt32LE(12);
    const triggers = new Map();
    for (let i = 0; i < dbc.readUInt32LE(4); i++) {
        const start = 20 + i * stride;
        const id = dbc.readUInt32LE(start);
        if ([2166, 2171, 2173, 2175].includes(id)) {
            const [x, y, z, radius, width, depth, height, orientation] =
                Array.from({ length: 8 }, (_, field) => dbc.readFloatLE(start + 8 + 4 * field));
            triggers.set(id, { map: dbc.readUInt32LE(start + 4), x, y, z, radius, width, depth, height, orientation });
        }
    }

    function inside(id, [map, x, y, z], delta) {
        const entry = triggers.get(id);
        assert.ok(entry, `trigger ${id}`);
        if (map !== entry.map) return false;
        const dx = x - entry.x;
        const dy = y - entry.y;
        const dz = z - entry.z;
        if (entry.radius > 0) return Math.hypot(dx, dy, dz) <= entry.radius + delta;
        return Math.abs(dx * Math.cos(entry.orientation) + dy * Math.sin(entry.orientation)) <= entry.width / 2 + delta
            && Math.abs(dy * Math.cos(entry.orientation) - dx * Math.sin(entry.orientation)) <= entry.depth / 2 + delta
            && Math.abs(dz) <= entry.height / 2 + delta;
    }

    const stormwindLanding = [369, 67.7607, 2490.98, -4.29649];
    const ironforgeLanding = [369, 69.2277, 10.3932, -4.29665];
    for (const [id, point, oldPass] of [
        [2173, [0, -8346.46, 514.031, 91.80], true],
        [2175, [0, -4840.26, -1330.46, 501.87], true],
        [2171, stormwindLanding, false],
        [2166, ironforgeLanding, false]
    ]) {
        assert.equal(inside(id, point, 0.5), oldPass, `old ${id}`);
        assert.ok(inside(id, point, 3.5), `shared ${id}`);
        assert.ok(!inside(id, [point[0] === 0 ? 369 : 0, ...point.slice(1)], 3.5));
        assert.ok(!inside(id, [point[0], point[1] - 50, ...point.slice(2)], 3.5));
    }
    assert.ok(!inside(2171, ironforgeLanding, 3.5));
    assert.ok(!inside(2166, stormwindLanding, 3.5));
    console.log("PASS four realm DBC volumes, both overlapping return points, wrong map and out-of-range");
}

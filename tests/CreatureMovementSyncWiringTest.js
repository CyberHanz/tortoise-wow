// Source contracts only. Native behavioral coverage is in the two C++ tests.
// Run with node tests/CreatureMovementSyncWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = file => fs.readFileSync(path.join(root, file), "utf8").replace(/\r\n/g, "\n");
function section(text, start, end) {
    const first = text.indexOf(start);
    const last = end ? text.indexOf(end, first + start.length) : text.length;
    assert.ok(first >= 0 && last > first, start);
    return text.slice(first, last);
}
function before(text, first, second) {
    assert.ok(text.indexOf(first) >= 0 && text.indexOf(second) > text.indexOf(first), `${first} precedes ${second}`);
}

const socket = read("src/framework/Network/MangosSocketImpl.h");
const send = section(socket, "::SendPacket(const WorldPacket&", "::open(void");
before(send, "GuardType lock(m_OutBufferLock)", "m_PacketQueue.is_empty()");
assert.match(send, /if \(!m_PacketQueue\.is_empty\(\) \|\| \(\(SocketName\*\)this\)->iSendPacket\(pct\) == -1\)/);
assert.match(send, /enqueue_tail\(npct\)/);
const serialize = section(socket, "::iSendPacket(const WorldPacket&", "::iFlushPacketQueue()");
before(serialize, "m_OutBuffer->space()", "m_Crypt.EncryptSend");
before(serialize, "m_Crypt.EncryptSend", "m_OutBuffer->copy");
assert.match(section(socket, "::iFlushPacketQueue()", ""), /dequeue_head[\s\S]*enqueue_head/);

const unit = read("src/game/Objects/Unit.cpp");
const advance = section(unit, "void Unit::UpdateSplineMovement()", "void Unit::MonsterMove(");
assert.match(advance, /UpdateFromTime\(WorldTimer::getMSTime\(\), IsCreature\(\) \? sWorld\.GetTimeRate\(\) : 1\.f\)/);
assert.doesNotMatch(advance, /updateState\(.*(?:p_time|logicalDiff|update_diff)/);
assert.match(advance, /SMSG_MONSTER_MOVE_TRANSPORT[\s\S]*transport->GetPackGUID\(\)/);
assert.match(advance, /CreatureRelocation\(\(Creature\*\)this, loc\.x, loc\.y, loc\.z, loc\.orientation\)/);
assert.match(unit, /GetMotionMaster\(\)->UpdateMotion\(p_time\)/);
assert.match(unit, /_UpdateSpells\(update_diff\)/);
const spline = read("src/game/Movement/spline/MoveSpline.cpp");
assert.match(section(spline, "void MoveSpline::Initialize(", "MoveSpline::MoveSpline()"), /m_lastUpdateMs = WorldTimer::getMSTime\(\)/);
const clock = section(spline, "int32 MoveSpline::UpdateFromTime(", "/// ===");
before(clock, "now - m_lastUpdateMs", "m_lastUpdateMs = now");
assert.match(clock, /std::fmod\(diff, double\(Duration\(\)\)\)/);
assert.match(clock, /std::min\(diff, double\(timeElapsed\(\)\)\)/);
before(clock, "diff - double(timeElapsed())", "diff = std::min(diff");
assert.match(clock, /if \(Finalized\(\)\)\s+return -1;/);
assert.match(clock, /!isCyclic\(\) && diff >= double\(timeElapsed\(\)\)/);
assert.match(clock, /std::numeric_limits<int32>::max\(\)/);
assert.match(clock, /return Finalized\(\) \? arrivalIdle : -1;/);

const beginMotion = section(unit, "void Unit::BeginMotionUpdate(", "void Unit::EndMotionUpdate()");
assert.match(beginMotion, /UNIT_STAT_CAN_NOT_MOVE \| UNIT_STAT_DISTRACTED/);
assert.match(beginMotion, /IsNoMovementSpellCasted\(\)/);
assert.match(beginMotion, /m_motionRealDiff = blocked \? logicalDiff : update_diff/);
const unitUpdate = section(unit, "void Unit::Update(uint32", "bool Unit::IsInTeam(");
before(unitUpdate, "BeginMotionUpdate(update_diff, p_time)", "m_Events.Update(update_diff)");
before(unitUpdate, "m_splineArrivalIdleMs = -1", "UpdateSplineMovement()");
before(unitUpdate, "GetMotionMaster()->UpdateMotion(p_time)", "EndMotionUpdate()");
before(unitUpdate, "EndMotionUpdate()", "GetMotionMaster()->UpdateMotionAsync(p_time)");
assert.match(advance, /int32 const arrivalIdle = movespline->UpdateFromTime/);
before(advance, "DisableSpline()", "m_splineArrivalIdleMs =");
assert.match(advance, /std::min<uint32>\(uint32\(arrivalIdle\), m_motionRealDiff\)/);
const unitHeader = read("src/game/Objects/Unit.h");
assert.match(unitHeader, /uint32 m_motionRealDiff = 0/);
assert.match(unitHeader, /int32 m_splineArrivalIdleMs = -1/);
assert.match(unitHeader, /m_stateFlags & f & \(UNIT_STAT_CAN_NOT_MOVE \| UNIT_STAT_DISTRACTED\)/);
assert.match(section(unit, "void Unit::InvalidateMotionTime()", "void Unit::Update(uint32"), /RANDOM_MOTION_TYPE[\s\S]*InvalidatePauseTime/);
const random = read("src/game/Movement/RandomMovementGenerator.cpp");
const randomUpdate = section(random, "bool RandomMovementGenerator::Update(", "void RandomMovementGenerator::UpdateAsync(");
assert.match(randomUpdate, /i_expireTime -= diff/);
assert.match(randomUpdate, /pauseTimeChanged \|\| !creature.HasMotionRealDiff\(\) \? diff/);
assert.match(randomUpdate, /arrivalIdle >= 0 \? uint32\(arrivalIdle\) : creature.GetMotionRealDiff\(\)/);
assert.match(randomUpdate, /std::max<int32>\(i_nextMoveTime.GetExpiry\(\), 0\)/);
assert.match(randomUpdate, /std::min<uint32>\(credit, uint32\(remaining\)\)/);
assert.doesNotMatch(randomUpdate, /getMSTime|pauseUntil|deadline/i);
assert.match(random, /i_nextMoveTime.Reset\(10 \* IN_MILLISECONDS\)/);
assert.match(random, /i_nextMoveTime.Reset\(50\)/);
assert.match(random, /i_nextMoveTime.Reset\(0\)/);
assert.doesNotMatch(section(random, "void RandomMovementGenerator::UpdateAsync(", "bool RandomMovementGenerator::GetResetPosition("), /i_nextMoveTime.Update/);
assert.match(read("src/game/Movement/RandomMovementGenerator.h"), /void AddPauseTime[\s\S]*InvalidatePauseTime\(\)/);
const launch = read("src/game/Movement/spline/MoveSplineInit.cpp");
before(launch, "if (!args.Validate(&unit))", "unit.ClearSplineArrivalIdle()");
before(launch, "unit.ClearSplineArrivalIdle()", "move_spline.Initialize(args)");
assert.match(launch, /if \(args.flags.done\)\s+unit.InvalidateMotionTime\(\);/);
const spells = read("src/game/Spells/Spell.cpp");
assert.match(section(spells, "void Spell::cast(bool", "void Spell::finish(bool"), /IsNoMovementSpellCasted\(\)[\s\S]*InvalidateMotionTime\(\)/);
before(section(spells, "void Spell::finish(bool", "void Spell::"), "InvalidateMotionTime()", "m_spellState = SPELL_STATE_FINISHED");
assert.match(read("modules/mod-playerbots/src/playerbot/strategy/actions/DebugAction.cpp"), /mm->UpdateMotion\(10\)/);

const object = read("src/game/Objects/Object.cpp");
const create = section(object, "void Object::BuildCreateUpdateBlockForPlayer(", "void Object::SendCreateUpdateToPlayer(");
assert.match(create, /BuildMovementUpdate\(&buf, updateFlags, false\)/);
assert.match(create, /if \(IsCreature\(\) && target->GetSession\(\) && target->GetSession\(\)->GetSocket\(\)\)\s+ToCreature\(\)->BuildSplineMovementUpdate\(data\)/);
const replay = section(unit, "void Unit::BuildSplineMovementUpdate(", "void Unit::UpdateSplineMovement()");
assert.match(replay, /!movespline->Initialized\(\) \|\| movespline->Finalized\(\)/);
assert.match(replay, /flags\.isSmooth\(\) \|\| flags\.cyclic \|\| flags\.falling/);
assert.match(replay, /Movement::MoveSpline snapshot\(\*movespline\)/);
assert.match(replay, /snapshot\.UpdateFromTime\(WorldTimer::getMSTime\(\)/);
assert.match(replay, /WriteMonsterMove\(snapshot, movement\)/);
assert.doesNotMatch(replay, /setLastPointSent|SendMovementMessageToSet|WriteCreate|CreatureRelocation/);
before(replay, "addRunSpeed(velocity)", "AddPostCreatePacket(std::move(movement))");
before(replay, "AddPostCreatePacket(std::move(movement))", "addRunSpeed(runSpeed)");

const updates = read("src/game/Objects/UpdateData.cpp");
const updateSend = section(updates, "void UpdateData::Send(", "void UpdateData::Clear()");
before(updateSend, "for (const auto& itr : m_datas)", "for (WorldPacket const& packet : m_postCreatePackets)");
assert.match(updateSend, /if \(!BuildPacket\(&data, &itr, hasTransport\)\)\s+return;/);
assert.match(section(updates, "void UpdateData::Clear()", "void MovementData::SetSplineOpcode("), /m_postCreatePackets\.clear\(\)/);
const player = read("src/game/Objects/Player.cpp");
before(section(player, "void Player::UpdateVisibilityOf(WorldObject const* viewPoint, WorldObject* target)", "template<class T>"), "SendCreateUpdateToPlayer(this)", "AddMovementViewer(GetObjectGuid())");
before(read("src/game/Maps/GridNotifiers.cpp"), "i_data.Send(player.GetSession())", "player.ActivateBroadcastListeners(i_visibleNow)");

const builder = read("src/game/Movement/spline/packet_builder.cpp");
assert.match(builder, /data << Vector3\(move_spline\.ComputePosition\(\)\)/);
assert.match(builder, /WriteLinearPath\(spline, data, move_spline\.point_Idx \+ 1\)/);
assert.match(builder, /spline\.length\(lastNode\) - move_spline\.time_passed/);
assert.match(builder, /move_spline\.point_Idx_offset \+ lastNode - spline\.first\(\)/);
assert.match(builder, /if \(move_spline\.Finalized\(\)\)[\s\S]*uint8\(MonsterMoveStop\)/);
assert.match(builder, /splineflags\.enter_cycle = move_spline\.isCyclic\(\)/);
assert.match(builder, /MoveSplineFlag::Runmode/);
assert.match(builder, /\[-ZERO\][\s\S]*data\.appendPackXYZ/);

// Check that every new native test fragment resolves before a future build.
const cmake = read("tests/architecture/CMakeLists.txt");
const nativeTests = section(cmake, "set(socket_impl ", "set(TRAVEL_ROOT ");
const variables = {
    CORE_ROOT: root,
    socket_impl: path.join(root, "src/framework/Network/MangosSocketImpl.h"),
    socket_template: "template <typename SessionType, typename SocketName, typename Crypt>\n",
    spline_dir: path.join(root, "src/game/Movement/spline")
};
const expand = value => value.replace(/\\n/g, "\n").replace(/\$\{([^}]+)\}/g, (_, key) => {
    assert.ok(key in variables, key);
    return variables[key];
});
const fragments = new Set();
for (const match of nativeTests.matchAll(/extract_native_fragment\("([^"\n]+)"\s*"([^"\n]*)"\s*"([^"\n]*)"\s*(\w+\.inc)\)/g)) {
    const source = fs.readFileSync(expand(match[1]), "utf8").replace(/\r\n/g, "\n");
    section(source, expand(match[2]), expand(match[3]));
    fragments.add(match[4]);
}
assert.equal(fragments.size, 26);
for (const file of ["SocketPacketOrderTest.cpp", "CreatureMovementSyncTest.cpp", "CreatureRandomMovementCases.inc"])
    for (const match of read(`tests/architecture/${file}`).matchAll(/#include "(Native\w+\.inc)"/g))
        assert.ok(fragments.has(match[1]), match[1]);
console.log("Creature movement sync, random pause source contracts and 26 native test extractions passed.");

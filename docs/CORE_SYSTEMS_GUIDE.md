# Turtle core: native systems and change contracts

Source baseline: `mantech-turtle`, `b2d5a8549194f7ffa38e324dcb7a82ccc0ba2132`, reviewed 2026-09-05. This guide is a navigational and ownership reference, not a substitute for reading the current implementation. Line numbers below describe this baseline and will drift.

Start with the [compatibility audit](CORE_COMPATIBILITY_AUDIT_2026-09-05.md), [map coverage](core-audit/COVERAGE.md), and [diagnostic inventory](../doc/TURTLE_DIAGNOSTICS.md). `AGENTS.md` requires using native mechanisms and checking their full contract before making changes.

## How to investigate the next bug

`GEAR_PIPELINE_W1_20261124` adds a default-off, read-only planning option to
native `Player::CanEquipItem`. Bot plans preserve permanent eligibility while
deferring transient state, storage and the other hand; execution always uses
ordinary native validation and `SwapItem`. The shared item-usage planner chooses
an explicit slot/full hand set without stripping equipped weapons. Never use
the planning option to authorize a move. See
[the contract and regression record](../doc/GEAR_PIPELINE_W1_20261124.md) for
protection, rollback, event-driven retry, cost and unverified live behavior.

1. Record the exact build, config, client version, entity entry/GUID, map/instance, reproduction and expected behavior. A local source tree is not proof of the running binary.
2. Find the public entry point: opcode, AI hook, spell effect, gossip/event script, DB loader or maintenance callback. Find its callers and the authoritative state it changes.
3. Identify the selected implementation, not just a filename. Check database binding, build inclusion, registration and native fallback. Check optional modules and runtime Lua separately.
4. Trace eligibility checks, caster/target roles, ownership, state transitions, notifications, persistence and failure cleanup. Identify which thread owns the object when each step runs.
5. Compare another working consumer of that same native API. Use CMaNGOS/upstream as references, not as proof of equivalent Turtle semantics.
6. Correct the demonstrated cause in the responsible layer. Do not put an isolated fix in an outer handler when the generic implementation already supports the behavior. Conversely, do not rewrite a shared spell effect to compensate for an invalid caller.
7. Test supported variants, rejected/repeated requests, transitions and persistence; include other consumers of any changed shared function. Record what was not exercised.
8. Update this guide, the finding ledger and regression tests when contracts change. Audit snapshots are evidence at a timestamp, not an evergreen content database.

Useful searches: `rg -n 'SymbolName' src modules tests`, literal `script_name` in the audit JSON, and `git diff <verified-base> -- <path>`. Do not search only dungeon folders: `generic_spell_ai` is registered in the game library.

## Execution and ownership map

Bot startup provisioning (`RandomPlayerbotFactory::CreateRandomBots`) must keep
account-creation futures separate from character-save futures. `get()` consumes
a future; waiting on it again throws `std::future_error`. Drain and clear both
bounded eight-task windows before advancing phases. Keep native `SaveToDB`,
cache registration with the session attached, and subsequent player/session
cleanup in that order. `BotCreationLifecycleTest` executes the production loops
with real futures and mock account/player services; it is not a realm startup
or database-persistence test.

Staged TESTBOT inflow (`AiPlayerbot.TestbotWave*`, off by default) is not a
second login path. `RandomPlayerbotMgr` keeps the native sequence
`AddRandomBots` (fill `currentBots`) → login loop → `ProcessBot(uint32)` →
`AddPlayerBot`. The scheduler only lowers the fill target, filters TESTBOT
candidates in `AddRandomBots`, gates the TESTBOT login branch of
`ProcessBot(uint32)` and reuses the bounded drain for TESTBOTs outside the
released waves. All of that runs on the world thread. The main-thread login
callback refuses a TESTBOT whose wave is still closed. Wave layout and the
released frontier persist in
`ai_playerbot_random_bots`, which has no unique key on `(owner, bot, event)`:
read with `MIN`/`MAX`. A character's wave row is inserted only when it
has none. If stored waves are not packed as `TestbotWaveCount` by
`TestbotWaveSize` in existing-wave then guid order, startup updates those
wave values and the released frontier in one direct transaction. Characters,
levels and quests are not modified. That frontier is the stable percent
chain of the new waves, and it does not include a next wave whose members
sat outside the previous frontier. Activation otherwise
releases wave 1 only. Each later check opens at most the next wave, and only
when the configured percent of that frontier wave is at the release level.
Offline members count. Earlier waves are not summed. When the layout already
matches, the stored frontier is restored and is not recomputed from levels
during load. Login
batches cannot start a closed wave. `AsyncBotLogin` (`PlayerBotLoginMgr`) is not gated, so the scheduler
refuses to start with it. Pure decisions: `TestbotWaveSchedule.h`,
`TestbotWaveScheduleTest`. Replacing that population is the offline script
`tools/testbot-wipe/testbot-wipe.sh`. World startup does not call it.
`CreateRandomBots` only fills up to `TestbotCharacterCount`.

| Boundary | Current source entry points | Contract to preserve |
| --- | --- | --- |
| World lifecycle | [World.cpp](../src/game/World.cpp), `World::Update` at 2731 | Global services, transports, session/result processing and map orchestration are separate phases. World-thread maintenance must not mutate a map concurrently with its owner. |
| Map jobs | [MapManager.cpp](../src/game/Maps/MapManager.cpp), `Update` at 336; [Map.cpp](../src/game/Maps/Map.cpp), `DoUpdate` at 1528 | Selected maps get joined owner jobs; transfers/unload occur across the ownership barriers. Serial/parallel choices are alternatives, not permission to execute both. |
| Object discovery and update | `Map::UpdateDiscoveredCells` at 802; [Creature.cpp](../src/game/Objects/Creature.cpp), `Update` at 716 | Discovery collects/deduplicates candidates; the owner runs native object logic. Players/cameras/corpses have separate handling. A second collector is not a second combat engine. |
| Completion and instance state | `Map::CompleteUpdate` at 1673 | Instances complete inside their update; continents use a later manager phase. Retain `UpdateScriptedEvents`, `ScriptsProcess`, optional Eluna, `i_data->Update`, weather and grid lifecycle. |
| Player and bot simulation | `Map::UpdatePlayers` at 1274, `UpdatePlayerAI` at 1396; [PlayerbotScripts.cpp](../modules/mod-playerbots/src/playerbot/PlayerbotScripts.cpp) | Core player state, module bookkeeping, individual AI and synthetic session work are distinct. The idle batch hands off the whole map's AI and waits; do not fan out mutating bots on one map independently. |
| Motion | [Unit.cpp](../src/game/Objects/Unit.cpp), [MotionMaster.cpp](../src/game/Movement/MotionMaster.cpp), `Map::UpdateActiveObjects`/motion work | Native motion and deferred `UpdateAsync` are distinct stages. Preserve queue-or-inline exclusivity, pending-set cleanup, map transitions and generator lifetime. |
| Packet ownership | [WorldSession.cpp](../src/game/WorldSession.cpp), `ProcessPackets` at 480; opcode registration/filter definitions | A handler must execute in the context its opcode permits. Extra queue-drain checkpoints must consume packets, not replay them. Synthetic bot packets retain handlers but intentionally have different socket admission. |
| Persistence | [Database sources](../src/shared/Database), native entity save methods | SQL worker execution and application of results are different ownership stages. Priority queues can reorder work across priorities; callbacks and object references must survive cancellation/shutdown safely. |
| Maintenance | [RandomPlayerbotMgr.cpp](../modules/mod-playerbots/src/playerbot/RandomPlayerbotMgr.cpp), auction module | Population counts include pending work; resumable plans need identity/generation checks. A cooperative budget cannot interrupt a single expensive operation. Preserve native final teleport/auction operations. |

`EMOTE_INIT_RACE_FIX_20261115` initializes the shared bot animation and text
emote tables with one `std::call_once` in the base action constructor. Map
workers can construct emote and talk actions concurrently. Both tables are
complete before any action looks up an ID, and lookups use const iterators.

Autonomous overworld creature quest WORK observes exhaustion on the owning map.
One bounded, no-load creature query starts an exhaustion period. Point memory
holds four map, world partition and spawn-counter keys and is copied into async
quest search.
The decision path uses observed availability and the existing work budget.
Copied and player-directed targets, instances, battlegrounds, grind and quest
gameobjects keep their existing rules. See
[CreatureWorkRespawn.h](../modules/mod-playerbots/src/playerbot/CreatureWorkRespawn.h).

There is no source evidence in these inspected paths of two complete simulation engines. That does **not** mean the architecture port is behavior-neutral, or that every shared-state race is excluded. See findings A1–A6 in the audit.

## Creature movement synchronization, November 17

Socket packet admission preserves FIFO under `m_OutBufferLock`. Once the
native packet queue is nonempty, later packets join its tail. Headers are
encrypted only when the packet reaches the output buffer, including queue
flushes and partial-write recovery.

`MoveSpline::Initialize` anchors a movement clock to launch time.
`Unit::UpdateSplineMovement` advances that clock from real elapsed time,
retaining the creature time-rate multiplier. Map/background `logicalDiff`
continues to drive MotionMaster and AI. Launching a replacement spline resets
its movement clock, so a deferred Unit update cannot charge its preceding
elapsed time to that new trajectory.

The November 19 random-wander pause correction is a narrow exception for the
RandomMovementGenerator waiting timer. `MoveSpline::UpdateFromTime` returns
`-1` unless that call naturally finishes a noncyclic spline; otherwise it
returns the scaled idle remainder after arrival, saturated to `int32`.
Unit exposes that remainder and real update elapsed only during its synchronous
motion update. The generator clamps credit to its remaining pause, preserving
the ten-second ground pause, flying zero pause and logical lifetime timer.
Other generators still receive the original MotionMaster diff. Direct callers
outside Unit's timing scope, including playerbot motion debugging, keep their
explicit diff.

Reset/Initialize, interruption and explicit pauses invalidate preceding credit
and retain native logical-diff accounting once. Unit snapshots movement blocks
before events/spells; control-state release and blocking cast completion also
invalidate credit if they happen before the next Unit update. Stop/replacement
paths discard stale arrival data. These are update-local validity guards, not
absolute deadlines or an additional MotionMaster clock. Async movement only
revalidates and launches under the existing lock; it never debits the timer.
The extended `CreatureMovementSyncTest` extracts native random, owner-spline,
timing-scope, control-release and MotionMaster bodies. Acceptance still needs
an independently reviewed server build and in-world validation; the isolated
fixture supplies deterministic paths/storage rather than production terrain.

Creature creates retain their Classic crash protection. For a running linear,
noncyclic, nonfalling spline, `Object::BuildCreateUpdateBlockForPlayer` captures
an ordinary movement replay in `UpdateData`. A private spline snapshot advances
to the send time. The complete create batch is sent before these packets and
before native listener activation. Transport-local coordinates and the native
speed-limit workaround remain part of the replay. Socketless recipients skip
the replay. Observer snapshots never mutate the shared continuation index.

Linear continuation packets start at the current spline position and contain
the remaining route with its endpoint timestamp. Their continuation index uses
native path offsets. Catch-up past an unsent endpoint emits a normal stop.
Smooth, cyclic and falling visibility replay remains unresolved because an
ordinary Classic restart cannot preserve its elapsed curve/phase/acceleration
through the implemented linear suffix path.

The focused native regression harnesses are `SocketPacketOrderTest` and
`CreatureMovementSyncTest`. They are registered for a future authorized test
build. This change was validated without compilation using source contracts
and native-fragment extraction checks. See
[the implementation record](../doc/CREATURE_POSITION_SYNC_FIX_20261117.md) for
remaining client/gameplay validation and the visibility-race limitation.

## Creature, boss and trash AI: actual selection

The important chain is:

`creature` spawn definition / dynamic summon → `creature_template` → `Creature::AIM_Initialize` → `FactorySelector::selectAI` → native `Creature::Update` → selected `AI()->UpdateAI` and lifecycle hooks.

- [CreatureAISelector.cpp](../src/game/AI/CreatureAISelector.cpp), `selectAI` at 37, asks the script manager first for eligible ordinary creatures/non-controlled pets. Possession, controlled pets, charm, totems and guards have special selection rules. Named AI, permit selection and fallback follow.
- [ScriptMgr.cpp](../src/game/ScriptMgr.cpp), `GetCreatureAI` at 1767, supports legacy registered scripts, typed script registries, global creature hooks and optional Eluna. An empty or stale `ai_name` alone does not establish which implementation actually runs.
- [ScriptLoader.cpp](../src/scripts/ScriptLoader.cpp) invokes `AddSC_*`; [scripts CMake](../src/scripts/CMakeLists.txt) and [game CMake](../src/game/CMakeLists.txt) determine source inclusion. File presence and successful compilation do not prove registration was invoked.
- [CreatureAI.cpp](../src/game/AI/CreatureAI.cpp) loads `creature_spells` through `SetSpellsList`; its spell-list update and cast helpers are native mechanisms. [CreatureEventAI.cpp](../src/game/AI/CreatureEventAI.cpp) separately loads `creature_ai_events` and can still run its spell list and melee with no event rows.
- `creature_ai_scripts` stores command scripts referenced by events; it is **not** the table of EventAI event rows. Mixing those schemas leads to incorrect audits and fixes.
- [GenericSpellAI.cpp](../src/game/AI/GenericSpellAI.cpp), registration at 154 and initialization at 390, derives generic behavior from template spell slots. Its presence outside `src/scripts` resolved 52 apparent missing bindings in the first scanner pass.
- [ScriptedAI](../src/game/AI/ScriptedAI.h) and [ScriptedInstance](../src/game/AI/ScriptedInstance.h) provide native combat/instance helpers. Reuse those instead of separate hand-built targeting, spell, door or respawn systems.

### Architecture implications for every encounter

[BackgroundWorldScheduling.h](../src/shared/BackgroundWorldScheduling.h) returns no distant-creature interval for non-continents. `DescribeBackgroundCreature` in `Map.cpp:770` additionally protects script IDs, non-ordinary selected AI types, zone scripts, world-boss rank, escorts, controlled units, combat, relevant auras/events/casting, active objects and transport passengers.

Therefore dungeon/raid actors are outside this particular continent-only throttle. They still depend on shared discovery, map ownership, movement/protocol, spell clocks, DB callbacks and visibility. World-boss protection applies to the boss once selected; nearby helpers, trigger objects, grid activation and custom global hooks still need tracing. Do not interpret the guard as proof that every encounter dependency is protected.

No special conversion is required in each boss file to use the new map scheduling: it runs underneath the native AI. Conversely, adding an extra boss-update loop to "enable the new tech" would risk duplicate mechanics.

## Instances, doors, summons and persistence

- `map_template.script_name` selects the instance implementation. [InstanceData](../src/game/Maps/InstanceData.h) defines lifecycle hooks; [ScriptedInstance.cpp](../src/game/AI/ScriptedInstance.cpp) implements helpers including `DoUseDoorOrButton` at 11.
- Trace `OnCreatureCreate`/`OnObjectCreate`, stored GUIDs, `SetData`/`GetData`/`GetData64`, encounter states, reset/evade/death, save/load and world-object recreation. Correctly opening a door once is insufficient if it remains closed after reload or opens on a failed encounter.
- Default examples: [Blackwing Lair instance](../src/scripts/dungeons/blackwing_lair/instance_blackwing_lair.cpp), [Deadmines instance](../src/scripts/dungeons/deadmines/instance_deadmines.cpp). Custom examples: [Lower Karazhan](../src/scripts/dungeons/lower_karazhan_halls/instance_lower_karazhan_halls.cpp) registers multiple trash AIs as well as the instance; [Solnius](../src/scripts/dungeons/emerald_sanctum/boss_solnius.cpp) connects gossip, instance lookup and boss behavior.
- Summoned bosses/adds may have no ordinary spawn row. Search creature entry constants, summon spells, `SummonCreature`, event commands and summon callbacks. Check cleanup on wipe, phase transitions and grid/map unload.
- Blank `map_template.script_name` is not automatically a bug: some content relies on creature/GO/EventAI/native mechanisms. Identify the intended state owner before adding an instance controller.
- Portals may be visual gameobjects plus separate area-trigger/teleport data. A missing visual object's script binding warrants investigation, not an automatic extra teleport handler.

## Other native entry points and change boundaries

This is a navigation index. The targeted audit did not execute every behavior in the following systems.

| System | Start here | Related consumers / checks before changing |
| --- | --- | --- |
| Casts, melee, damage and death | [SpellHandler.cpp](../src/game/Handlers/SpellHandler.cpp) `HandleCastSpellOpcode:325`; [Spell.cpp](../src/game/Spells/Spell.cpp) `prepare:3507`, `cast:3775`, `CheckCast:5561`; [Unit.cpp](../src/game/Objects/Unit.cpp) `DealDamage:756`, `Kill:1190` | Players, creatures, pets, triggered spells, threat, immunity, procs, auras, rewards and script hooks share these paths. A scheduler must not replay elapsed time as duplicate effects. |
| Spell effects and auras | [SpellEffects.cpp](../src/game/Spells/SpellEffects.cpp), [SpellAuras.cpp](../src/game/Spells/SpellAuras.cpp), [UnitAuraProcHandler.cpp](../src/game/UnitAuraProcHandler.cpp) | Dispatch by actual effect/type. Preserve caster vs target, trigger flags, resources, duration, death/removal and proc ordering. |
| Trainers | [NPCHandler.cpp](../src/game/Handlers/NPCHandler.cpp) `HandleTrainerBuySpellOpcode:285`; [Player.cpp](../src/game/Objects/Player.cpp) `LearnSpell:4670`, `HasSpell:5383`; spell effects 2254/3152 | Player training and pet training are different supported services. The pet path requires a player caster, native eligibility/training-point checks, pet persistence and owner notification. Verify successful learning before payment; failure must not later finish as a free delayed purchase. |
| Loot and inventory | [LootMgr.cpp](../src/game/LootMgr.cpp) `LootTemplate::Process:1324`; [LootHandler.cpp](../src/game/Handlers/LootHandler.cpp) `HandleAutostoreLootItemOpcode:41`; `Player::SendLoot:9451` | Template/reference/group/condition selection is separate from allowed-player checks and inventory storage. Include group distribution, quest loot, pickpocket/skinning, full bags, release/retry and persistence. Do not replace the native eligibility/store sequence. |
| Quests, rewards and XP | [QuestHandler.cpp](../src/game/Handlers/QuestHandler.cpp) `HandleQuestgiverCompleteQuest:588`; `Player::RewardQuest:15269`; [QuestDef.cpp](../src/game/QuestDef.cpp) | Acceptance, objectives, item/money requirements, repeatability, reputation, XP rate modifiers, reward scripts and persistence. A quest relation alone is not proof that objectives work. |
| Trade | [TradeHandler.cpp](../src/game/Handlers/TradeHandler.cpp) `HandleAcceptTradeOpcode:293` | Both accept states, item ownership, bag space, enchant spell targets, money, cancellation and saves. Native code saves both players; that alone is not proof of one cross-player atomic transaction. |
| Chat, WHO and commands | [ChatHandler.cpp](../src/game/Handlers/ChatHandler.cpp) `HandleMessagechatOpcode:176`; [MiscHandler.cpp](../src/game/Handlers/MiscHandler.cpp) `HandleWhoOpcode:271`; [Chat sources](../src/game/Chat) | Client request parsing, filters, result counts/wire fields, security levels, channel membership and visibility. Do not special-case one displayed name or confuse account authority with character level. |
| Travel | [TaxiHandler.cpp](../src/game/Handlers/TaxiHandler.cpp) `HandleActivateTaxiOpcode:203`; [MotionMaster.cpp](../src/game/Movement/MotionMaster.cpp); [TransportMgr.cpp](../src/game/Transports/TransportMgr.cpp) `Update:538`; `Player::TeleportTo:2670` | Taxi flight is not moving-transport simulation. Preserve route data, client/server templates, embark/disembark offsets, transfer ACKs, native relocation, visibility and generator lifetime. Client WDB cache and server DBC/data are distinct. |
| Gameobjects and interaction | [GameObject.cpp](../src/game/Objects/GameObject.cpp) `Use:1477`; ScriptMgr gossip/GO hooks | GO type determines native behavior. Check door/button state, spell activation, use conditions, area triggers, event callbacks and cooldowns before attaching a new script. |
| PvP/group systems | [Battleground sources](../src/game/Battlegrounds), [OutdoorPvP sources](../src/game/OutdoorPvP), [Group.cpp](../src/game/Group/Group.cpp), [ThreatManager.cpp](../src/game/Threat/ThreatManager.cpp) | Team/faction and controlled-unit rules, match lifecycle, objective scripts, group state and threat ownership. PvP is not certified by a PvE test. |

Guild charter packets identify the charter item. Signature rows use the petition
ID from enchantment slot 0 of that item and the signer GUID as their key. The
native sign path enforces the account restriction. When replacing a signature,
delete the exact persisted row before adding the new one. The bot sign action
uses the native result, with persistence through the existing database queue.
With `DISABLE_INVITE_THANKS_20261115`, bots accept group, guild, and arena team
invites and sign guild and arena charters without a scripted acknowledgment.
While `AiPlayerbot.RandomBotFormGuild = 0`, the bot charter buy, offer and
turn-in actions also stop at their execution boundary. Client charter handlers
and bot signatures on received offers retain their native entry points. Bot
turn-in readiness uses the same exact signature count as the native handler.

Bot-led raids require a leader of level 60 or higher. `GetGrouperType`
caps lower-level synthetic bots at five, including saved raid overrides;
invite, create-group, LFG and acceptance paths enforce the same boundary.
Real player leaders, including real sessions with bot AI, retain native
raid capacity and may invite bots of any level. Only the level-difference
security gate is skipped for their actual pending invitation, including the
first party invitation needed before raid conversion. Other security,
faction, Hardcore, capacity and invitation checks remain native.
The existing `leave far away` action queues an underlevel bot leader's raid
for native disband through the existing world-task queue. It retains only
group/leader identities, rechecks ownership and level before mutation, and
defers while an online member is loading, transferring, in combat, in an
instance/BG/queue, on a transport or on taxi. Native disband owns packets,
rolls, instance bindings, hooks and persistence. Player-led raids are not
selected. `BotRaidPolicyTest.js` exercises extracted source with stand-ins;
no C++ build, gameplay or concurrency stress validation is claimed.

### Trainer lesson to retain

Knowing that a service touches `SPELL_EFFECT_LEARN_SPELL` is only the start. The sibling `SPELL_EFFECT_LEARN_PET_SPELL` uses different state and side effects. The original direct player-learning approach did not cover it. At this baseline the handler reuses the native pet spell path, and a handler regression test covers success/failure/repeat variants. The test uses mocks and does not prove the entire live spell engine. Future changes must inspect sibling effect types and other callers before narrowing a generic service.

## Evidence maintenance

- November 16 `CONSUMABLE_GO_LIFECYCLE_FIX_20261116`: ordinary static
  consumable loot chests end their use when their last registered window
  closes, including partial and empty windows. The native map update handles
  deactivation, loot clearing and configured respawn. While a valid window
  is open, this class bypasses the legacy empty-loot and idle-timer decisions.
  Existing validation can deregister a vanished window. The native spell
  completion and loot open paths reject an inactive chest before another
  window can be registered. Mining, fishing, restock, reusable chests, group
  loot rules and objects with special native/script bindings keep their
  existing paths. Classification uses spawn and template contracts.
  The repository snapshot includes 3290 (10 spawns), 3240 (14),
  2010936 (17) and 3000228 (13) with matching templates, static positive
  respawns and no per-spawn gameobject script rows.
  The successful response carries an internal routing bit. The bot's
  packet helper retains the latest such response for the existing owning
  player-update hook, which runs after native registration and outside
  strategy selection. The existing storage code is shared. A still-current
  GUID and version finish through native release even if storage failed or
  skipped every slot. Runtime acceptance should cover repeated cycles,
  simultaneous allowed windows, stale responses, full bags, script and
  group roll behavior, and movement or transfer during packet delivery.

- November 8 `GO_STALE_LOOT_RELEASE_FIX_20261108` (cleanup correction):
  `DoLootRelease` requires registration in `GetLootingPlayers()` for an
  ordinary non-vein chest. A registered player in `GO_JUST_DEACTIVATED`
  closes the chest and calls `RemoveLooter` only, then returns without
  processing claims, events or timers. `GO_ACTIVATED` retains normal release.
  Since November 15, `GO_READY` and `GO_NOT_READY` deregister a registered
  looter without changing the GO state. Player cleanup still runs first.
  Native chest deactivation also restores the separate `GoState` to
  `GO_STATE_READY` before restock and despawn exits, independently of packets.
  The original guard skipped both close and deregistration cleanup after
  automatic deactivation; the chest lifecycle did not itself close the chest.
  An earlier cycle's unregistered release must not mutate a respawned chest.
  The existing
  vein predicate (`minSuccessOpens != 0 && maxSuccessOpens > minSuccessOpens`)
  bypasses the guard; fishing and other GO types retain their native paths.
  Static checks cover normal release, automatic deactivation before release,
  late release after despawn/respawn, two group members, unregistered players,
  vein/fishing bypass and native reset ordering. No compilation or gameplay test
  was performed. Live coverage still needs repeated loot/respawn cycles,
  delayed releases, group members, full bags, veins and fishing. Registration
  is not a generation token: an old release after that same player has already
  joined a new active cycle cannot be distinguished by this guard.

- November 15 `BOT_LOOT_LIFECYCLE_FIX_20261115`: moving bots close their
  current loot window through `DoLootRelease`, including the existing
  fishing bobber exception and the native range exception for fishing holes.
  Bot actions release only the intended current context. Each successful
  native open versions the player's loot window. The response carries that
  version in server-only packet metadata preserved by bot queue copies.
  Store actions require the current GUID, version and native looter
  registration. A delayed response for a reopened GUID cannot replace the
  new context. The client packet format and release opcode checks are unchanged.
  On the owning map, chest updates discard offline, cross-map or mismatched
  registrations before timeout and vein branching. An active matching window
  beyond native interaction range goes through normal release so a vein can
  account for a completed use. Group claim checks remain separate. Restock
  clears the completed loot cycle before going not ready.
  Runtime acceptance needs interleaved bot responses, group rolls, repeat
  quest chest/vein openings, restock and fishing with both bots and players.

- November 15 quest GO loot lifecycle. Default chest respawn and chest restock
  discard the previous loot, per-player slots and looter registrations.
  The general loot reset clears the recorded group leader. Chest loot responses
  require a spawned GO in READY or ACTIVATED state. Item and money requests
  require an active registered chest window. `OPEN_LOCK` checks spawn state
  before use effects. The normal quest-need check and loot template rolls still
  govern the new cycle. Group holds use existing eligible members on the owning
  map. Source wiring checks cover these paths. Live validation still requires
  destroying a collected quest item and reopening the same chest after respawn.

- November 8 `AI_ACTIONNODE_CACHE_20261108`: each Engine caches ActionNode
  lookup metadata (selected Strategy, canonical node name, explicit generation),
  never nodes. The first matching strategy in map order still wins; the native
  strategy factories are constructor-installed and have no GetAction overrides.
  Every strategy insert/erase/clear invalidates the whole cache before lifecycle
  callbacks, including remove/re-add changes with an unchanged final set token.
  Duplicate pushes use a private stack node for virtual action initialization
  and the native Queue merge policy: only higher relevance replaces relevance
  and event; node, prerequisite flag, creation time and position remain intact.
  Multipliers still run in DoNextAction. Engine/cache/queue remain owner-local;
  this introduces no cross-bot access or synchronization. ActionNodeCacheTest
  extracts production lookup, mutation and queue bodies with deterministic
  services. It covers invalidation, ordering, independent ownership and push
  semantics, not live AI/gameplay. Added without compiling or running C++ tests.

- September 6 bot dispatch: `MovementAction::DispatchMovement` must choose one
  native movement path. Direct/free-flying/single-point requests use MovePoint;
  generated multi-point requests use MovePath after hazard avoidance, with no
  stale point generator underneath. Preserve the first route vertex when
  MoveSplineInit replaces vertex zero with the live position, and pass walking
  mode through Turtle's explicit walk argument. Empty requests do not interrupt
  existing motion. BotMovementDispatchTest executes the real dispatcher,
  MovePath and point initialize/update bodies with deterministic unit/spline
  services. It covers double launches, options, walking, short/empty paths,
  hazard-point retention and point speed reinitialization, not full live trips.

- [Bot technology integration](BOT_TECH_INTEGRATION_2026-09-05.md) adapts the
  CMaNGOS bounded retry engine after native eligibility, excluding combat and
  human-directed activity. Do not move retry admission ahead of prerequisites.
  The shared bot UseTaxi helper validates both Turtle endpoints and discovers
  an unknown source only through a matching interactable flight master; it
  never bypasses native anticheat. MinimalMove must retain failed flight legs.
  Dungeon/avoid-list behavior uses the existing strategy/trigger/action/value
  registries and the existing MoveAwayFromCreature path implementation.
  RPG crowd selection tallies eligible nearby bot targets once per selection;
  do not restore the old >=200-neighbor exemption or per-candidate scan.
  RPG_TARGET_REUSE_20261114 keeps fixed stock RPG node definitions for one
  target selection. Resolve strategy membership and trigger/action instances
  per candidate, preserve live check and handler order, and build dynamic
  strategy definitions at their original point. BotRpgTargetReuseTest compares
  the production scoring fragment with per-candidate construction.
  MoveToRpgTargetAction consumes the corrected nav coordinates, rejects stale/
  unreachable targets through native values, and only pauses creature patrols.
  ClosestCorrectPoint must preserve its input on query failure (also used by
  corpse recovery). BotRpgMovementTest covers these native boundary fragments.
  The temporary BehaviorTrace hook reads owner-local state and uses the existing
  core performance log with bounded, rotating GUID samples. It must never run
  target-selection triggers, change masters or enable global verbose logging.
  Controls, limits and removal sites are in TURTLE_DIAGNOSTICS.md.
  A Unit owns a MoveSpline before its first path is initialized: check native
  `Initialized()` before reading Duration()/length-dependent data. Trace callers
  must handle absent/fresh/cleared paths without changing the movement API's
  contract. BotTraceSnapshotTest covers the full enabled snapshot body with
  checked spline storage; limiter-only tests cannot establish snapshot safety.
  The September 6 taxi-specific extension reports requested path/from/to and
  probes the nearest flagged flight master within 20 yards only after trace
  admission. It visits both native object containers, including unavailable
  NPCs, without loading grids, and asks CanInteractWithNPC for its optional
  rejection explanation. The predicate's original checks, order and bool
  result remain unchanged; the probe never supplies a new NPC or changes
  eligibility for gameplay. An activation logs route IDs without probing its
  post-taxi state. NpcInteractionTraceTest exercises the native predicate and
  formatter with deterministic map/DBC/reputation services, not a live flight.

- Selected fork adaptations are recorded in
  [SELECTED_FORK_INTEGRATION_2026-09-05.md](SELECTED_FORK_INTEGRATION_2026-09-05.md).
  Null-owner PathInfo calls return NOPATH, not partial paths; native AB discovery
  retains range/eligibility/capture checks; bot broadcasts honor their global gate.
  PetIsDeadValue caches only its database fallback per value instance, not live
  pet state, and Reset/live-pet observations invalidate that fallback. Do not
  replace this with a global cache or a blanket slow cadence for pet reactions.
  ForkIntegrationTest exercises these boundary fragments, not a live realm.

- Dead party bots (November 18): `MovementAction::CanFollow` admits only living,
  non-ghost bots. `Follow` checks it before routing or transport handling;
  follow, flee-to-master and come-to-player eligibility use the same predicate.
  Corpse/graveyard recovery retains `CanMove` and `MoveTo`. A nearby real master
  can hold an unreleased body for resurrection, but cannot hold a released
  ghost's corpse run. Adding stay cannot interrupt ghost recovery, and stay
  cannot disable corpse reclaim. Released ghosts do not wait for or rendezvous
  with a dead master. Player-led non-Hardcore groups retain unreleased bodies
  while a member in that instance is alive. Autonomous groups, including bot
  leaders, wait only while a living member has a ready resurrection spell and
  its required resources/items, for at most 120 seconds. The per-death deadline
  survives repeated evaluations and healer/master changes; resurrection resets
  it. Full wipes release through the native handler. A corpse-run command can
  request immediate release or explicitly retry a
  blocked entrance; external resurrection also clears that request.
  Cross-map instance corpses resolve a portal on the ghost's map from native
  `GetAreaTriggersMap`/`GetAreaTriggerTeleport` data and dungeon ancestry.
  Prefer complete walk routes to the corpse and rank by their length to
  distinguish disconnected wings on a shared instance map. If none is complete,
  rank native landing destinations by 3D distance to the corpse, not the ghost's
  distance to the exterior door. Missing mmaps and lava/off-mesh/transport corpse
  positions must not prevent selecting a native entrance. Use the
  existing bounded `TravelNav::Build` with an optional native instance filter;
  graph callers keep their default filter unchanged. One local 8192-node
  query is reused for selection and freed afterwards; the normal movement
  query remains unchanged. Pin topology during each geometry check. Cache
  selection by corpse identity, release time, coordinates and map context.
  CMaNGOS's DBC destination compatibility fields are not the teleport table.
  The existing transition controller owns final path/volume checks and native
  entry (six attempts/15 seconds); a per-corpse/map record prevents reopening
  it after failure. The approach pauses after two failed moves or 30 seconds
  without distance progress. It reports the failure to a master once; a new
  corpse/map context or explicit corpse-run command permits another attempt.
  Relay suppression defers recovery and does not exhaust its retry allowance.
  No path failure here forces a spirit healer. Native entry restrictions, BG
  recovery and the optional solo-dungeon repop setting remain authoritative.
  Existing Hardcore release/repop and genuine-human repop behavior are retained;
  only machine-driven non-Hardcore bots lose the unconditional entrance shortcut.
  Ghost travel does not use activity/graph teleport shortcuts. ComeToPlayer
  expiry runs on the AI owner only while the come-to-once strategy is active,
  including while the dead engine or a transition owns movement. Idle bots do
  no command-state value lookup/string copy. Normal follow resumes through the existing resurrection state
  transition. No account classification or new diagnostics.
  `tests/DeadPartyFollowRegressionTest.py` and its recovery companion compile
  production predicates, strategy/queue ordering, release/reclaim gates, native
  portal validation, transition limits and command expiry with deterministic
  services. Full engine scheduling, navmesh/client trips, persistence, live
  instance fights and healer interaction remain unverified. The optional
  `tests/DeadPartyEntranceGeometryTest.py` uses actual mmaps and the read-only
  entrance/corpse-position fixture for Scarlet Monastery, Dire Maul, Maraudon
  and the Molten Core lava sample; it also tests absent mmaps.

- `DEATH_RECOVERY_CONSISTENCY_20261115` shares the healer decision between
  corpse movement and reclaim for autonomous bots, including RNDBOTs and
  TESTBOTs. Hardcore, instances and battlegrounds keep their existing
  rules: an instance corpse is never abandoned because a path failed, and
  a missing corpse is the healer fallback. Healer failures delay another
  attempt by 10 seconds, including for released ghosts without a corpse.
  Both corpse actions check live aggro and enabled terrain hazards at the
  ghost's position. A matching assessment can pass from corpse movement
  to the immediately following reclaim action in the same AI decision. A
  change in position, recovery state or action order requires a fresh
  assessment. Reclaim retains the native reclaim restrictions, calls the
  native handler and clears the corpse-run flag on confirmed resurrection.
  A released ghost without a corpse can use its own graveyard's healer
  through the native interaction.

- `RECOVERY_DESTINATION_LATCH_20261121` keeps one recovery destination.
  The corpse walk comes first for every released ghost outside instances,
  battlegrounds and Hardcore, including player-led bots. The spirit healer
  is chosen after two failed corpse moves, 30 seconds in which the ghost
  neither gets 2 yards closer nor has a corpse move accepted, a committed
  unsafe corpse, a zone that reached `escalateDeaths`, or
  `ShouldGiveUpCorpseRun`. An accepted move keeps a detour. Durability, aura 15007, the
  global death count and ghost time do not abandon a reachable corpse.
  Standing inside reclaim range does not start that 30 second clock. A
  healer failure does not walk back to the corpse, and a flickering path
  query does not reopen the walk. While a safe corpse is inside
  `CORPSE_RECLAIM_RADIUS` on the same map, the healer action does not
  activate, so `SpawnCorpseBones` cannot destroy that reclaim. A healer
  spline is not counted as corpse progress.

- `GHOST_GRAVEYARD_SPAWN_20261121` places a machine-driven ghost at the linked
  graveyard during release. `BuildPlayerRepop` still creates the corpse and
  the ghost in place. A real client ACKs the ghost speed and water-walk
  changes, so `ScheduleRepopAtGraveyard` teleports it before it is seen on
  the corpse. A bot never sends those ACKs, and the same-map teleport waits
  for `MSG_MOVE_TELEPORT_ACK`, so the ghost stayed on the corpse and only
  reached the graveyard after the timeout. Machine-driven release calls
  `RepopAtGraveyard` immediately and finishes a same-map teleport in place.
  Real players keep the ACK gate. The corpse walk, reclaim, spirit-healer
  latch and resurrection-sickness hold are unchanged. A cross-map graveyard
  still completes through the existing worldport ACK.

- `RESURRECTION_SICKNESS_WAIT_20261121` reads aura 15007 and, when the race
  DBC names a different spell, that aura. The wait is the holder's real
  duration: none at levels 1-10, shorter at 11-19, and the full holder at
  20 and above. While the bot is alive and not a ghost, it does not start
  a fight: attack-anything, pulls, and a group or quest target stay off.
  Combat opens when an enemy is targeting this bot. The existing flee
  action then has the same priority as panic, and the existing flee
  multiplier still applies. If retreat does not run, the bot attacks the
  enemy that is hitting it. During the aura the bot stays at the
  graveyard. Every travel purpose, a prepared search, a group-copy
  destination, follow and generic RPG movement are refused, and voluntary
  movement stops while nothing is attacking this bot. On resurrection any
  real travel target is expired. A search that is still preparing is left
  in place and is not installed until the aura is gone. When the aura is
  gone the same gates open again. Corpse reclaim does not apply the aura
  and is not blocked.

- `GRAVEYARD_SAFETY_FIX_20261115` shares the native spirit healer landing
  rule with bot planning. A mismatched ghost grave can send the player to
  the corpse grave. Eligible autonomous bots check that landing against
  the existing faction danger grid for guards and ordinary mobs. Before
  activation they also check live aggro and enabled terrain hazards at
  same-map landings using loaded objects. An unsafe activation enters the
  existing healer retry. A safe in-range reclaim still runs during that
  retry. `RECOVERY_DESTINATION_LATCH_20261121` does not restart the corpse
  walk from a failed healer or from a path query that becomes viable again.

- `SPIRIT_HEALER_APPROACH_FIX_20261115` prefers a safe, immediately
  interactable spirit healer. If the native predicate rejects a healer only
  for range, the bot tries up to three native contact points for each of two
  nearby candidates. It checks the navmesh endpoint against native 3D range
  and predicted landing safety, and validates interaction again on arrival.
  Progress uses the existing movement status. Failed approaches are skipped
  across the next healer retry. The corpse walk is not restarted when those
  alternatives are exhausted. `SPIRIT_HEALER_PATH_CRASH_FIX_20261115`
  constructs the contact probe's native `PathFinder` once per action and
  passes it by reference. The reusable `WorldPosition` overload borrows a
  constructed finder from its caller.

- Due background AI timer accounting (2026-11-24): `Map::UpdatePlayerAI`
  retains the full native `GetAIElapsed` sample in a due background request.
  Admission still probes/advances a not-yet-due wait with the configured cap;
  foreground/instance caps, budgets, cursor, ownership checks and joined batch
  remain. Dispatch consumes the clock once. Previously the consumed sample
  could be tens of seconds but only 250 ms reached `ReactionEngine::Update`,
  so a running reaction blocked ordinary action selection over several queue
  rounds, including a ready PREPARE result. The native chooser still competes
  normally and keeps all travel gates. `TravelPrepareSchedulingTest` extracts
  map admission, native reaction updates, queue selection and chooser gates;
  live gameplay and attribution to Damord's original snapshot remain unverified.
  See [the focused record](../doc/TRAVEL_PREPARE_SCHEDULING_20261124.md).

- Native bot travel searches own `std::async` futures. Resetting/replacing an
  unfinished future can join the worker and block the map owner. Full reset
  expires the travel target, retaining unfinished ownership; all three request
  variants reject replacement until ready. Only PREPARE results are eligible
  for adoption. `GetPartitions` releases its existing five-worker permit on
  exception as well as success. Do not detach workers, skip map joins or add a
  second travel engine. `TravelFutureLifecycleTest` covers the native fragments;
  bot destruction still joins outstanding work and is not a bounded cancellation.

  Automatic movement `unstuck` must preserve PREPARE (pending or ready) before
  testing RouteSafety activity or danger. A full reset expires the target and
  clears its search metadata; retaining the future alone does not retain the
  chooser's authority to adopt it. Also defer automatic movement reset while
  an already invalidated future is still pending; once ready, the existing
  request guards permit fresh work, without reviving the invalidated result.
  This rule applies to every bot type, including safe cells and RouteSafety
  disabled. Death/combat recovery and explicit full resets keep their native behavior.
  `UnstuckTravelSearchTest.js` executes the search guard with a lifecycle model;
  `TravelFutureLifecycleTest` additionally extracts the guard for real-future
  checks (the November 18 extension has not been compiled or run). See
  [the recovery investigation](../doc/UNSTUCK_TRAVEL_SEARCH_FIX_20261118.md).

- The playerbot node graph persists links, point geometry and derived costs in
  `ai_playerbot_travelnode*`. Runtime loading now recomputes walk distance and
  water exposure from those stored points while retaining creature-risk data,
  and restores the original/upstream 3,600-divisor taxi route preference. This
  avoids a destructive graph/account reset when derived costs are stale. A*
  retains one native graph and applies a stable, bounded per-party preference
  to comparable edges so large populations do not all select one corridor.
  Destination/point ordering is also seeded by party, purpose and coarse
  position rather than wall-clock timing. Short water crossings retain native
  swim timing; sustained swims receive a bounded safety cost so roads, taxis
  and transports win when available without making a required swim impossible.
  `TravelRoutePolicyTest` covers time units, determinism and the preference
  bound; live validation still requires observing route distribution, taxi
  completion and ordinary player travel at the configured population.

- Travel level guard (`TravelLevelGuard.h`, `AiPlayerbot.TravelLevelGuard`):
  a travel point in a place whose level is known and more than
  `TravelLevelGuardMargin` above the bot is rejected, for every purpose
  including quest hand-ins. The level is the area level where the area
  resolves, otherwise the median level of the hostile spawns around the point
  from a grid built once at startup (`TravelMgr::LoadMobLevelGrid`); an unknown
  level is never rejected by this rule. It is applied in
  `TravelMgr::IsLocationLevelValid` ahead of the per-purpose gates (not while
  a player's focus-quest list is active), and for non-forced targets in
  `SetBestTarget` (group copies) and `RefreshTravelTargetAction`. Nothing above target selection can bypass it:
  every request, including one an LLM preference moved to the front, gets its
  points through `GetPartitions`. It judges the destination only, not the route
  to it; `TravelNodePath::getCost` still prices mob levels along an edge and
  does not forbid them. `TravelLevelGuardTest` covers the rule and the grid.

- Quest travel recovery (`QuestTravelRecovery.h`, per-bot memory on the
  persistent `TravelTarget`): a quest point is skipped after two real route
  failures for 10 minutes, doubling to at most 2 hours; arrival clears it.
  Failures are the MoveTo retry limit, an expired budget with little progress
  beyond 25 yards (`IsStalledTrip`), and since `QUEST_TAKER_DEADZONE_20261020`
  an expired budget 7-25 yards from a quest giver/taker with under 5 yards of
  progress while the bot stands still (`IsDeadzoneTrip`). Combat, death,
  taxi/transport and pending loot never count; group copies, forced trips and
  real-player trips are never remembered. `QuestTravelRecoveryTest` and
  `QuestTravelRecoveryWiringTest` cover the rule and call sites.
  Since `TRAVEL_COOLDOWN_STUCK_FIX_20261121`, `NoteQuestTravelFailure` /
  `NoteNonQuestRouteFailure` return whether memory recorded the failure;
  spent move retries expire the travel target only then
  (`RouteFailureShouldExpire`), otherwise the native destination `COOLDOWN`
  remains the re-search throttle. This does not fix navmesh/`no_path` stuck
  positions (separate NavUnstuck/movement scope).

- Travel lifecycle (`TRAVEL_LIFECYCLE_20261122`): native
  `PlayerScript::OnPlayerCompleteQuest` runs after COMPLETE is stored and
  releases a matching finished objective via `ReleaseCompletedObjective`.
  CheckStatus uses that same live-counter gate before any WORK extension;
  the extension also requires an active destination and conditions. Partial
  objectives, AT/explore and near group members are judged with their native
  counters; unknown custom objectives, unknown copied owners, forced orders
  and PREPARE futures are retained. Only travel becomes EXPIRED. Normal quest
  search, CanRewardQuest, questtaker interaction and native rewards remain.
  On admitted non-combat updates, CheckStatus now also runs after packet
  handling and before action selection, using the existing five-second
  `next travel check` clock. It cannot lose to check-mail or service actions.
  Death/ghost, combat, sickness, taxi/transport and real-player gates remain;
  forced orders and pending searches are not checked by this new call site.
  Spirit-healer value, usefulness and execution now additionally reject a
  living bot, including stale ghost flags. Existing resurrection reaction,
  corpse walk, safety/latch/retry, sickness and collapsed-path rules remain.
  [Evidence, tests and limitations](../doc/TRAVEL_LIFECYCLE_20261122.md).

- Quest cycle blocking follow-up (2026-11-24): `NeedsLeashedRelease` now reads
  the live movement/follower block for TRAVEL after move retries are spent;
  previously only READY populated those inputs. Forced, copied and free
  class-trainer trips retain their exemptions. `LootObjectStack::CanLoot`
  applies the existing `LootAction` corpse/master-distance rule, so travel
  does not yield to loot selection that must refuse every candidate. Stack
  insertion, pending attempts, native loot rights and storage are unchanged.
  `modules/mod-playerbots/tests/QuestCycleBlockingTest.py` executes both native
  bodies with deterministic storage. See
  [evidence and validation limits](../doc/QUEST_CYCLE_BLOCKING_20261124.md).

- Group quest objective progress (`GroupObjectiveProgress.h`,
  `GroupObjectiveProgressWiring.h`, `GROUP_OBJECTIVE_PROGRESS_20261121`, all
  bot types): a leader's quest search already offers the objectives of every
  member, but the `TravelTarget` progress decisions read only the traveler's
  own log, so a leader without the quest got no WORK extension, a dry visit
  per WORK (suppressed after two), no remember/resume and no keep/started
  preference, and members without the quest skipped its grey/no-xp creatures.
  The WORK baseline is now a per-member snapshot (the bot plus group members
  on its map within `ReactDistance`, via `Map::GetPlayer`, map thread,
  read-only). Progress means at least one member present in both samples has
  a higher counter; counters are never summed (a shared kill credits each
  member), and a member that joined, left or re-took the quest is no
  progress. The extension retry cap, route recovery, `NoteFailure` and
  dry-visit suppression are unchanged and now fire when no member advances.
  Remember/resume and the `SetBestTarget` keep/started/gather preferences also
  count a near member that is short, except for group copies (a remembered
  copy would replace the next copy of the leader's target).
  `StartedObjectiveStillOpen` also counts an objective a near member has
  started and is short of (per member, with the traveler's own route/work
  suppressions), so a turn-in does not pre-empt it unless the log is full or
  an organic turn-in is overdue. The organic
  gather keep (`TravelTarget::QuestObjectiveStillShort`) still reads the own
  log. `GrindTargetValue` treats only the creature entry of the followed
  objective trip ("leader travel target", TRAVEL/WORK) as needed for a quest
  while a near member is short, also when it is grey; every other grey or
  no-xp creature keeps its filter. For organic TESTBOTs a grey objective that
  a near member (the bot included) has started and is short of is not refused
  as far in a group, and the grey clean-up keeps the quest of the group's
  active objective trip; givers, solo bots and the generic `DropQuestType`
  rules are unchanged.   `GroupObjectiveProgressTest` and
  `GroupObjectiveProgressWiringTest.js` cover the rules and call sites.

- Quest-item summon-to-kill handoff (`QUEST_ITEM_KILL_HANDOFF_20261122`,
  `QuestItemUse.h`, `QuestValues.cpp`): a dynamic kill objective does not need
  a static travel spawn. `NeedForQuestValue` and the TESTBOT non-grey lookup
  first read its native positive entry, zero `ReqSpell`, and unfilled kill
  counter. Existing destination lookups still handle loot and other relations.
  For a resolved indirect ritual/script objective in TRAVEL/WORK,
  `ActiveQuestKillEntry` reads the followed destination and near members' live
  counters on the owning map. Grind and voluntary attack consume the same
  entry; the selected summon can be pulled within the existing 40-yard quest
  range without depending on facing or the creature initiating aggro.
  Sickness, rest, pull/add/level limits, leash, legal attackability, tap, CC,
  elite and unreachable filters remain. Real-player masters and BGs do not
  receive this new handoff. No creature flags or core combat behavior change.
  Resolved ritual/script item relations, rather than an all-effects-on-caster
  guess, prevent a summon item replacing the attack on its kill objective.
  Direct/corpse links and chain/lock-key precedence stay. A known GO registry
  refusal cannot fall through to random item casting. The trigger and action
  both read live objective counters before use, including direct requests and
  cached triggers. Kill-first filters free candidates before choosing nearest
  in loaded cells. Native damage/tap, kill/group reward, quest credit,
  completion and persistence remain authoritative and unchanged. Details,
  evidence, tests and live acceptance are in
  [the focused record](../doc/QUEST_ITEM_KILL_HANDOFF_20261122.md).

- Class quest priority (`ClassQuestPriority.h`, `CLASS_QUEST_PRIORITY_20261121`,
  all bot types): a destination was the nearest point, and one search in
  eleven kept only class quests, so an unfinished class quest lost to a
  nearer ordinary objective and the two swapped. Status
  `QUEST_STATUS_INCOMPLETE` (3) is not a hand-in; `CanRewardQuest` is what
  puts a taker in the search. A class quest of this bot that is already in
  the log now outranks an ordinary quest unless going there first adds at
  most 120 yards (40 when a reward spell is still missing). A finished class
  quest is handed in before that. The current class trip sticks; an ordinary
  trip sticks only when the reward spell is already known. Forced trips,
  group copies, timed deliveries and a player focus list that does not name
  the class quest stay. Organic TESTBOTs no longer drop that in-log class
  quest for being far and grey; grey pickups, grey grind and other grey
  quests are unchanged.   `ClassQuestPriorityTest.cpp` and
  `ClassQuestPriorityWiringTest.js` cover the rule and the call sites.

- Class-quest and trainer planning (`ClassQuestTrainerPlan.h`,
  `CLASS_QUEST_TRAINER_PLAN_20261121`, all bot types): a new target was
  already requested with quest travel above grind (`6.36` over `6.35`, and
  the money quest request `6.78` over money grind `6.77`). An active trip
  zeroed every later request, so a class giver or class trainer the bot was
  standing next to could not replace grind, explore or an aimless RPG visit.
  Those three may now be dropped, and only when the giver or trainer is
  already in the RPG list, the trip has been underway for two minutes, and
  the same interrupt has not run in the last ten minutes. A nearby turn-in,
  a quest, service, trainer, forced order or group copy is not dropped for a
  class pickup. The nearby-turn-in reset is registered; its age test is two
  minutes (`GetExpiredTime` is milliseconds). A class-trainer search is 800
  yards for one spell under ten silver and 2000 yards otherwise, and an
  organic facility cap still only tightens that. One affordable rank is
  enough to go; `TrainerAction::Learn` still buys only the ranks that fit
  and still charges unless the existing free-train or gold cheat is on. A
  class-quest pickup needs one free log slot with or without the LLM plan.
  Since `QUEST_ACTIVITY_20261125`, ordinary pickups also need only one free
  slot, matching native acceptance and avoiding the grey-cleanup slot gap.
  Nothing is teleported, granted or
  completed. `ClassQuestTrainerPlanTest.cpp` and
  `ClassQuestTrainerPlanWiringTest.js` cover the rules and the call sites.

- Quest activity corrections (`QUEST_ACTIVITY_20261125`): `NeedForQuestValue`
  and the TESTBOT non-grey lookup match destination entries only in the open
  objective slot, retaining the native dynamic-kill handoff and both template
  ranges. Taker fetch suppression now requires every visible taker destination
  to be suppressed; selection still rejects each failed entry separately.
  Existing entry-level route keys, expiry, group-copy and player-order rules
  remain. Quest-item failure backoff is per item, not a veto on the entire
  objective's destinations. Missing items/targets use existing availability and
  WORK recovery; real failed uses retain strike spacing, cast protection and
  5/15/60-minute backoff, capped at the existing hour for all quests. A native
  counter change invalidates the item's failure record before testing its
  cooldown. No scheduler, credit, reward, teleport, configuration or diagnostics
  were changed. Five focused Node checks passed; no compilation or gameplay
  validation was performed. See [scope and remaining risks](../doc/QUEST_ACTIVITY_FIX_20261125.md).

- Quest crowd rollback (25 November): the `QUEST_UPTIME_20261125` own-trip
  crowd bypass and its later start/end/repeat precheck were removed. The RPG
  source is byte-identical to the saved version before those changes. Crowd
  rejection again precedes broad scoring, retaining the older organic
  hand-in exception, crowd tally, WORK recovery, ranking, facility and movement
  rules. The removed paths added scoring/trigger work before rejection and
  could admit more busy targets, without measured throughput justification.
  Crowded quest pickups can therefore be rejected/suppressed under the old
  policy again. This rollback does not establish the cause of the reported
  worker CPU increase; see [scope and limits](../doc/QUEST_UPTIME_20261125.md).

  The same rollback removes the temporary `QuestItemUseCombatNote` probes from
  grind selection, attack and summon observation, with their four diagnostic
  timestamps. Their bot/near-party quest-log walks served only diagnostics.
  Native combat, indirect-kill handoff, free-summon search, quest counters and
  cast guards remain; retirement is recorded in `doc/TURTLE_DIAGNOSTICS.md`.

  Retained CPU follow-up: both mob-priority consumers test static entry membership
  before constructing an objective qualifier or reading its AI value. The
  native kill shortcut and per-slot completion check remain. `GetPartitions` returns
  an empty destination lookup before seed/escape/reachability work, retaining
  the permit's RAII release. Nonempty searches keep their route-safety checks.
  Three focused Node source checks passed; no build or live CPU claim is made.

- Bot duels (`DuelWatchdog.h`, `AiPlayerbot.DuelUnstartedTimeout`,
  `AiPlayerbot.DuelMaxDuration`): the core creates `DuelInfo` on both players
  at the request (`startTime` 0 until the countdown ends) and its duel code has
  no timeout. A duel ends through `Player::DuelComplete` (win, cancel/forfeit,
  10 s out of range of the flag, flag gone, leaving the map, logout); the flag
  itself lives for the duration of spell 7266, which was not checked against
  Spell.dbc. On the bot side the opponent counts as an attacker in
  `AttackersValue` only while the duel is started, not finished and
  `IsValidAttackTarget` accepts the opponent; a mere `DuelInfo` no longer does.
  The opponent stays exempt from the distance check there, so one beyond
  `SightDistance` or immune to damage can still be an attacker with nothing to
  select, now for at most `DuelMaxDuration`. `PlayerbotAI::UpdateDuelWatchdog`
  is called from `UpdateAIInternal` in any bot state, whatever strategies the
  bot has (not for a real player's own character), and ends a request that has
  not started after the timeout and a started duel past the maximum, against
  any opponent. It and `unstuck` (duels at least a minute old) end a duel only
  through `PlayerbotAI::CancelDuel`, which sends the client's
  `CMSG_DUEL_CANCELLED`: a request ends interrupted, a running duel as a
  forfeit by the bot. Nothing on the bot side writes `m_duel`. Unchanged and
  still open: `WorldObject::IsValidAttackTarget` rejects players of the same
  group before its duel check and `RpgDuelTrigger` does not exclude group
  members, so such a duel can start but not be fought; it now ends by the
  flag-range rule or the watchdog. `DuelWatchdogTest` covers the timing rule
  only.

- September 6 flight-ID contract: persisted `flightPath` objects are identifiers
  in the currently loaded native TaxiPath DBC, not stable across client/data
  layouts. The compat `sTaxiNodesStore` reads ObjectMgr's DB-backed taxi nodes;
  `sTaxiPathStore` and path geometry come from `DataDir/dbc`. The SQL `taxipath`
  mirror can be empty and is not the runtime authority. On a complete cached
  graph, `generateAll()` now calls the existing `generateTaxiPaths()` before
  coverage warming. Partial/full generation already calls it and must not call
  it twice. Refresh both IDs and geometry through `setPathTo`, retaining native
  cost/eligibility rules. Do not dirty `hasToSave` solely for this startup pass,
  rewrite all cached geometry in SQL, reset bots, or bypass NPC source checks.
  Native point arrays can contain null holes: generation skips incomplete data
  with a startup count. It does not remove arbitrary cached/custom links when
  native data is missing. `BotTaxiCacheRefreshTest` executes these production
  boundaries; see the bot integration ledger for the all-270 live-data audit.

- Custom aura types 227–230 are native non-immediate modifiers. Registration
  must cover both `AuraHandler` and `AuraProcHandler` and the `TOTAL_AURAS`
  bound. Actual arithmetic belongs in rage, skill cast time, periodic damage
  done and chain damage taken, using existing aura lists/multiplier helpers.
  Do not substitute attacker spell-ID checks for recipient damage reductions.
  Tests: `NativeCustomAuraTest`; exact affected data and limits: audit ledger.

- The [audit correction ledger](AUDIT_FIXES_2026-09-05.md) supersedes resolved
  baseline findings. In particular, use the live native spell map rather than
  adding another capability cache, retain AI elapsed time across admission
  deferrals, and never write item progress into packed creature/GO quest slots.
- Turtle's `quest_cast_objective` defines player-target spell objectives.
  `World::SetInitialWorldSettings` loads those after quests/player cache;
  `ObjectMgr::LoadQuestSpellCastObjectives` deliberately creates synthetic
  objective IDs. A missing creature-template join is not sufficient evidence
  of a broken objective for these quests.

- [audit-core-contracts.ps1](../tools/audit-core-contracts.ps1) regenerates lexical source indexes and content joins. Without `-RefreshDatabase` it only reads the saved snapshot. Explicit refresh takes the existing local query adapter and issues read-only SELECTs against `tw_world`; it requires network access and valid credentials outside the report.
- The script is an investigator's helper, not a C++ parser. It does not resolve preprocessor branches, dynamic registration, runtime Lua, all summon dependencies, expected encounter design, or live availability. CMake hints for modules/shared are unknown rather than assumed enabled.
- The snapshot contains NPC/content information, not player accounts, characters or credentials. DB reads were sequential, not a consistent-transaction snapshot.
- Existing architecture tests are under [tests/architecture](../tests/architecture). `ContentHookContract.cmake` checks source wiring by lexical/regex assertions; passing it does not establish exactly-once execution or all boss mechanics.
- Diagnostic controls/removal belong in the existing [diagnostic inventory](../doc/TURTLE_DIAGNOSTICS.md), not scattered permanent logs. Disabled summary logging does not necessarily remove timers/atomics.
- Record source revision and fresh evidence on every significant update. Repository documentation makes the knowledge reusable; it does not make an assistant infallible or remove the need to reopen current source.

- November 8 temporary Undercity NO_ROUTE observations: `Maps/UcRouteDiag.h`
  carries a scoped thread-local capture across the existing TravelNodeMap ->
  WorldPosition -> PathInfo call chain. It does not add path/geometry queries
  or change routing contracts. Admission, bounded memory, truncation and removal
  are documented in `doc/TURTLE_DIAGNOSTICS.md` under `[UcNoRoute]`.

### Bot swim shortcuts and off-mesh starts

- `ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A2_CORRECTION` samples ADT on guarded bot swim shortcuts. Only a sample below the ADT tolerance asks native liquid detection whether WMO liquid accepts that position. Dry samples still fail the guard. The existing model collision checks, surface route and navmesh remain part of the decision.
- `GHOST_WATER_PATH_PROGRESS_20261120`: on a surface swim route (bot in water, destination not under water, the condition under which MoveTo2 lifts underwater points to the surface) `TravelPath::getNextPoint` treats a walkable route point straight below the swimmer as reached and projects horizontally onto segments whose ends both lie below it (`WaterPathProgress.h`). The start index is the route-order join (`RouteOrderJoin.h`); these rules only advance that index in order, and special nodes, points above the bot and routes to an underwater destination keep their own rules, so underwater detours, transport boundaries and real heights are preserved. The rules need the mover and run only when it is already known to be in water (a player's cached environment flag, another unit's swim flag), so dry routes make no extra water queries. MoveTo2 marks a path whose points it all lifted onto the surface (`TravelPath::IsSurfaceLifted`); `DispatchMovement` refuses only such a lifted leg that rises straight above a swimmer at the surface (in water, not under water) while the request is horizontally away. Unlifted legs such as native start/up/over/end ascents (also from just below the surface), ascents from depth, dives and every leg with horizontal length are dispatched as before. Found with ghosts walking to the Sepulcher spirit healer that stood in Lordamere Lake above navmesh vertex 929.333,924.533 (bed z 25.25, water 32.93) for hours. `WaterPathProgressTest` covers the helpers, `WaterPathRouteTest.py` the production selection, clipping, surface lift and dispatch block, including the real Lordamere navmesh route, the shallow native ascent and a water-query count on a dry route, and `WaterPathProgressWiringTest` the call sites.
- `GHOST_STEEP_START_POCKET_20261120`: an ambiguous lake-bed start under a swimming machine-driven player may use a steep seed only to discover an exit. The seed preserves native include flags and every other exclude bit, rejects forbidden magma/slime and off-mesh polygons, and is never retained in the output corridor. A bounded prefix follows the native smoothed curve at actual swim depth, with native liquid, terrain and model validation; level legs avoid rise-only vertices after the player depth clamp. Only allowed polygons remain after that validated water entry. Dry players, creatures, pets and the existing actual-steep-start escape keep their native behavior. GhostSteepStartTest covers the forbidden terrain, dry slope, liquid and collision failures. WaterPathRouteTest re-plans both Lordamere starts with the actual map assets and the native 3072-node machine-driven query, checking the substituted corridor has no steep polygon. Full server build and in-world acceptance remain separate.
- `STEEP_START_TIE_FIX_20261121`: under `ExcludeSteepSlopes`, the C1 `STEEP_START_TIE_DIST` swap is refused for a dry non-steep candidate with no neighbour that passes the steep-exclusion filter (Detour `passFilter` flags only — ground and off-mesh exits both count). The steep polygon is kept as `startOnSteep` so Detour can leave onto its non-steep neighbours. Swimmers still take the tie so `GHOST_STEEP_START_POCKET` can recover. SteepStartTieFixTest covers usable ground neighbour, usable off-mesh exit, Ravanne-style dead-end reject, and swim keep-tie; SteepStartTieFixWiringTest checks the call site. No `ExcludeSteepSlopes` disable and no Ravanne-specific branch.
- `ROUTE_CLIP_GAP_20261121`: `TravelPath::ClipPath` compared a squared length with 125, so any walkable step past about 11.2 yards ended the leg. A stored route whose first vertex sat on the bot (0.81 yard up) and whose next vertex was the road therefore launched only that rise. Launch started a spline and the move counted as progress, so the travel retry stayed at 0. Land movement uses 125 yards. A segment that limit newly keeps may not climb steeper than the player limit of 52 degrees (`NAV_STEEP_SLOPES`); the leg ends before it. `DispatchMovement` refuses a ground leg with no horizontal progress before `MovePath` or `MovePoint`, so no spline is left running. `MoveTo2` records that failure and holds the destination for `PathFailureRetryMs` instead of relaunching the same leg every update. Swimmers keep the historical gap, so a vertical ascent stays its own leg. Short steps, drops, elevators, transport, taxi and flight are unchanged. `ExcludeSteepSlopes` is unchanged. No teleport. `RouteOrderJoinTest` covers the gap, the climb and the vertical-leg predicate. `BotMovementDispatchTest` covers a vertical ground leg and the same leg kept for a swimmer, a taxi, a transport and flight. `WaterPathRouteTest.py` covers the overhead vertex plus the road, a steep long climb, a short stair and a drop.
- `ROUTE_ORDER_JOIN_20261121`: `TravelPath::getNextPoint` joins in route order for every bot (`RouteOrderJoin.h`). Within 5 yards of a walkable segment the bot resumes there (the later segment when two are equally close, and the segment end when the bot is already on that end). Off the route a later vertex replaces an earlier one only when it is closer and every skipped point stays within 5 yards of the chord, or the step is adjacent and does not cross a special or other-map point. A ridge vertex that is closer in 3D while the road detours does not win, so the spline does not cut the rock. Transport still starts at the first point. The water rules above still run after this index and still query water only when they can change the result. `DispatchMovement` treats a ground `MovePath` whose spline is not running as a failed move (`GroundMovePathRequiresSpline`). Taxi, transport and flight keep their previous result. `MoveTo2` still records that failure and the travel caller still counts a move retry. No teleport. `RouteOrderJoinTest` covers the join and the ground/taxi/transport/flight predicate. `BotMovementDispatchTest` covers a collapsed ground launch, and the same launch left running for taxi, transport and flight. `WaterPathRouteTest.py` covers the ridge, resuming on the far vertex and a mid-route join.
- `GHOST_HEALER_ANCHOR_PROGRESS_20261120`: autonomous healer-anchor progress uses the remaining already committed route as well as direct distance, and requires actual displacement before renewing the 30-second budget. Detours count; oscillating or stationary replans cannot repeatedly count as progress. Explicit waits pause the observation; anchor identity, recovery identity, visible-healer handoff, failed attempts and recovery-exception transitions reset it. Sparse observations no longer infer a pause. The existing player-led, instance, BG and Hardcore recovery exceptions are preserved for all bot populations. SpiritHealerApproachTest exercises route projection, detours, oscillation, no-motion replans, short waits, anchor/phase/corpse changes and sparse observations; GhostRecoveryP3WiringTest checks the actual call sites. No teleport or diagnostic was added.
- Off-mesh travel paths carry their snap provenance through clipping and dispatch as path metadata. The first launched leg uses the final coordinates after hazard and height resolution. The limits are +1.8 and -14.5 yards, with native LOS on the bot's own map instance. A later movement request replans from the current position before resuming a snap route.

### RouteSafety and partial walks

- `GENERIC_DANGER_ESCAPE_FIX_20261115` permits bounded, directional
  egress when an autonomous travel request starts in a dangerous cell.
  Guard and mob exposure cannot increase independently. Graph selection
  and live routing share the link rule, and the final spline is checked.
  Reachability uses an outward search while escaping, without requiring
  a return into danger. After a failed travel move the bot tries a local
  native walk before using its actual Hearthstone through the item opcode.
  The existing movement-stuck triggers also let a targetless autonomous bot
  in danger use the same recovery before reset. A PREPARE search is left for
  the native chooser. The attempt respects travel activity, movement and
  loot gates, and the free-move range. A launched spline or active Hearthstone
  cast is protected from the movement-stuck reset while it runs. Both entry
  points share the per-bot ten-second retry. Earlier ghost recovery still
  uses the native reclaim and healer checks.
  `GenericDangerEscapeWiringTest` checks these call sites and state gates.

- `ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A3` uses R2 for autonomous open-world bot travel. The A* graph still uses the stored walk and vessel-arrival danger. The direct path, connectors, M1 and dispatched walking geometry use the same thresholds for the travelling team and the lowest local group level. Combat and reaction movement, instances, BGs, real-player masters and leaders, and explicit player travel orders retain native route choice.
- M1 uses the already computed native prefix when the graph yields no usable route. Its same-map, 1,000-yard and 20-yard progress rules use one progress record per bot AI. It dispatches the walk through native splines. Private walk nodes and gossip taxi eligibility retain their organic gates. R3 destination reachability and recovery retain their legacy scope.

### General travel and death recovery

- `LOCAL_PULL_SAFETY_20261123` shares the existing pull limits between
  autonomous overworld RNDBOTs and TESTBOTs. Native eligibility, quest-item,
  quest-priority and self-defense rules remain authoritative. New voluntary
  targets use at most eight ranked candidates and 64 cached GUIDs, prefer
  fewer native aggro/assist neighbors within a quest tier, and consult the
  existing death-zone memory. Native family-assistance and CallForHelp faction
  rules differ and are both retained. ClipPath checks at most four generated
  walk segments, including the live connector, and never dispatches an
  unassessed suffix after exhausting a budget. Monotonic egress from danger
  remains possible. Missing target observations retain native routing; movement
  never creates a world scan. Blocked empty prefixes reuse the native movement
  retry deadline. Combat, reactions, player orders, Hardcore, instances, BGs
  and player-led bots keep their prior contracts. See
  [the implementation/validation record](../doc/LOCAL_PULL_SAFETY_20261123.md).

- ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A4 extends R3 to autonomous open-world bots. Destination workers use the owner's taxi-mask and money snapshot. Reachability compares least fares in both directions using the native endpoint and fare stores. Scripted gossip endpoints and historical private walk nodes are available to synthetic bots. Live interaction uses the native NPC and the matching script option; graph flights receive no money injection.
- Route and recovery readers use an immutable roster published by native Group membership and leader changes. Player group switches publish the corresponding source. The player-holder lock covers live player lifetime when resolving the snapshot's GUIDs. This does not replace the group's existing writer ownership.
- The recovery context judges the actual landing at the bot's own level, including ghosts. Existing player-command, Hardcore, instance and battleground exceptions apply. Creature-work death-loop rejection can advance to the next ranked same-map spawn with the existing partition-scoped history and one bounded route budget.
- Cached M1 prefixes can be reused for the same request while they still make progress. The existing per-bot progress check runs on movement requests and R2 checks the launched geometry. Transport-local spline starts are converted using the native transport lookup before sampling world danger. Native ship/dock and transport handling remain in charge of passenger movement.

### Bot boarding at transport stops

Teleport boarding checks the full model clearance first. If it finds no
placement, it reuses the same candidates for the 1-yard tier. Both tiers
require deck floor, height, footprint and free-space checks. When a model
navmesh is present, one wall-distance query per candidate covers both tiers.
The existing 100-candidate limit and walk-on path checks apply. Boat,
zeppelin, tram and elevator boarding still uses native `AddPassenger`.
`UseTransport` reports an ashore bot as boarded only after attachment.
`HandleSpecialMovement` retains the lift and tram exit fallback after a
failed boarding attempt at the dock. Boats and zeppelins use the existing
wait and retry path. Boarding events require the passenger list, bot
transport and movement GUID to agree.

### Deeprun area-trigger handoff

The travel path and the bot's `WithinAreaTrigger` use the same DBC entry
and native zone predicate with a 0.5-yard tolerance. The predicate applies
the existing Deeprun allowance to triggers 2171, 2173, 2166 and 2175.
A chosen route must still name the trigger before the bot can relay it.
The explicit master-requested transition path retains its existing checks.
The area-trigger action consumes the pending ID and the native opcode
handler owns validation and transfer. An entrance landing can overlap the
exit volume without starting a return trip by itself.

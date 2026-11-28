# Temporary Turtle architecture diagnostics

## Deeprun disembark decisions (November 17)

`DRT_EXIT_DIAG` in `botdiag.log` watches Labenk (50178), Avienna (50708)
and Ernorgrok (51602) on the six Deeprun cars. The serialized bot AI
update observes the existing 3D dock radius and writes a window begin
and end. Records contain the car and movement GUIDs, bot and destination
maps, travel status, stored leg and dock, sampled distance, and observed
AI, Follow, MoveTo2 and WaitForTransport counts. Decision lines add the
action and actual movement goal map where available. The UseTransport
lines report the native guard and MoveOffTransport return value. The
existing passenger and safe-exit logs confirm removal and landing.

Three fixed slots are mutex-protected and hold only copied values.
Unwatched GUIDs exit before taking the lock. Each slot logs up to eight
observed windows per process with at most twelve distinct decisions,
plus begin and end, per window (336 lines total). The closing summary
keeps counts and the final UseTransport decision even when details reach
the cap. There is no polling thread or pathfinding. Windows are sampled
on existing AI updates. An entire window without an AI update is
observable through the existing car telemetry only. A missing dock before
window entry remains visible through the existing leg diagnostics.

Disable with `kDeeprunExitTrace = false` in `MovementActions.cpp`. Remove
the new window and decision helpers, their call sites and the declaration
and call in `PlayerbotAI.cpp` after capture. Keep `ELEV_LEG_DIAG`,
`TRANSPORT_SAFE_EXIT_DIAG` and the native passenger handling.

## Autonomous bot group test cleanup (November 11)

`BOT_GROUP_TEST_CLEANUP_20261111` is temporary startup maintenance. In
`mangosd.conf`, `BotGroupTestCleanup.Mode` defaults to `off`. The opt-in
values are `dry-run` and `apply`. Set `BotGroupTestCleanup.Manifest` to an
absolute path to the reviewed file. The bot configuration must already have
`AiPlayerbot.RandomBotGroupNearby = 0`.

- Prepare the manifest from the read-only full-roster inventory and review
  each group's original context. Omit any group with a human, unknown
  account, bind, dungeon or PvP context, or a known or unresolved LFG/LFT
  origin. Runtime LFG/LFT context cannot be reconstructed after shutdown.
  Never treat a missing database flag as proof of overworld origin.
- The first non-comment line must be
  `BOT_GROUP_TEST_CLEANUP_20261111 overworld-reviewed`. Each following
  non-comment line contains a decimal leader low GUID followed by the
  complete member low GUIDs in strictly increasing order, including the
  leader. Separate fields with spaces. Blank lines and lines beginning with
  `#` are allowed. Use the same reviewed file for dry-run and apply.
- Run `dry-run` on an isolated snapshot or under maintenance with admission
  held. Review each `would_remove` entry and every exclusion. Dry-run only
  skips the cleanup writes; the regular startup and subsequent login paths
  still run. Any persisted LFT listing blocks the cleanup because signup
  references can be stored by name in its serialized roster.
- Before apply, take a consistent, restore-tested backup of `tw_char` while
  `mangosd` is stopped. Capture the protected group, instance, PvP and LFT
  baseline. Use a MyISAM-compatible locked dump or a consistent stopped-DB
  snapshot. A transaction-only dump cannot protect MyISAM tables.
- Start once with `apply` under maintenance. The world thread claims the
  manifest by creating a sibling `<manifest>.used` directory before the
  per-group pass, including when every roster is skipped. The manifest's
  directory must allow this write. After verification the cleanup creates
  a `complete` subdirectory. A completed receipt skips repeated apply.
  An incomplete receipt blocks startup in apply mode. Keep it for recovery
  review and keep admission closed until that review is complete.
  The native disband runs with synchronous character DB writes and its
  persisted rows are checked before the next removal. The realm stays
  closed on a failed preflight or an unverified removal.
- Verify removed and protected rosters by leader and member GUIDs. Check
  orphan membership and instance rows before releasing admission. MyISAM
  needs backup restore for rollback. If verification fails, stop the server
  and restore the consistent pre-start backup before reopening. Do not
  reinsert selected old IDs after startup has packed group or instance IDs.
- Return the mode to `off`. To remove the feature, delete
  `BotGroupTestCleanup.h`, the world-thread startup barrier, the World
  declaration, module and no-playerbots stubs, and this entry. Remove the
  temporary configuration keys. Archive the reviewed manifest, logs and
  receipt with the test evidence.

## Karo movement: REAL_PLAYER_MOVEMENT_DIAG_20261108 (November 8)

- Temporary `sLog.outInfo`, exact canonical name `Karo` AND a session socket.
  Includes a real client with selfbot AI. No bot population logging, config
  switch, AI creation, packet sends, movement correction or gameplay fallback.
- `MovementHandler.cpp` records native pre-relocation exits for ordinary
  movement, speed/flag/root/knockback ACKs, spline completion and inactive mover;
  includes skipped ACK relocation while the native flags/speed ACK still runs.
  Also records active-mover GUID rejection and the one-shot ignored relocation.
  Reasons distinguish timestamp, mover, spline, teleport, world coordinates,
  transport bounds/coordinates, pending ACK and anticheat failures.
- `WorldSession.cpp` additionally records movement-queue antiflood denial,
  receive-hook veto, not-in-world skips and malformed-packet exceptions. This is not a socket-level
  packet capture, nor a record of packets never received or still queued.
- Incoming observations contain wire client position/flags/time, transport
  offset/GUID, server player and mover positions, player/current/incoming/client/
  confirmed GUIDs, spline active/ID/origin, teleport aggregate/near/far and exact
  PlayerbotAI slot presence (false in builds without playerbots). Missing or
  malformed payload is marked `client_decoded=0`; its coordinate fields must
  not be interpreted. Ordinary movement carries no wire mover GUID.
- Every rejection is immediate, unthrottled. Accepted pre-relocation samples
  are emitted at most every five seconds, or once per second for a client-to-
  mover distance >=5 yards. `samples` counts accepted calls since the last
  emitted sample, not a distance average. Distance is measured BEFORE native
  relocation: legitimate motion/transport transitions can exceed the threshold.
  Counters belong to the session and are used only by the packet/map owner.
- `PlayerbotScripts.cpp` logs each relevant outgoing move/spline/speed/control/
  teleport/transfer packet consumed by its existing CanPacketSend hook, before
  the existing AI dispatch. That hook may run on another sender's thread:
  it logs identity/opcode/size/AI presence only, never mutable movement state
  or the map-owned sampling counters. Broadcaster direct socket sends bypass
  this hook; this marker does not claim to observe those.
- Cost: name/socket gate for other sessions; Karo's samples read owner-local
  state and occasionally copy/decode packets. Early rejections decode a PRIVATE
  copy with caught ByteBufferException; native bytes/cursor are untouched.
  Wire-length prechecks avoid the decoder exception's own unmarked error log.
  Every emitted line incurs synchronous info logging. Rejection/outgoing floods
  are intentionally not sampled, so their output is not bounded.
- Removal: remove all additions bearing this marker, the diagnostic logger and
  reason helper, its WorldSession declaration/three counters, module presence
  probe and call sites, plus this inventory entry. No runtime toggle.
- Validation: static source/control-flow/format/API checks only; no compilation,
  install, server restart or live reproduction. This adds evidence, not a fix.

## ActionNode cache accounting (November 8)

`AI_ACTIONNODE_CACHE_20261108` adds no diagnostic switches or output. Existing
EngineCostDiag `nodeCreates` counts heap-node creation requests; duplicate pushes
handled with a private stack node no longer increment it. `nodeScans` counts
strategy GetAction probes (one on a positive cache hit, zero on a cached
fallback). `queueMerged` still counts all merged requests, including those whose
allocation was avoided. Existing EngineCostDiag enable/removal controls apply.

## Fishing chance: FISHING_CHANCE_DIAG_20261108 (November 8)

- Temporary, unconditional `sLog.outInfo` in the owned fishing-bobber branch of
  `GameObject::Use` (`src/game/Objects/GameObject.cpp`). Output goes to stdout
  and the existing `nostalriusLogFile` when open; no debug log level required.
- One line per owner use reaching this branch. Ready bobbers record player
  name/full GUID, bobber GUID, map, bobber zone/subzone, pure skill and effective
  skill (permanent + temporary bonuses), resolved signed `zone_skill`, original
  chance/roll, final success, pool presence/use/override, failure configuration,
  actual fish-escaped outcome and failure reason. Snapshot precedes skill gain.
  Non-ready/repeated uses record `chance=NA roll=NA`, state and the native
  `fish_not_hooked` / `already_deactivated` reason. Earlier opcode/script
  rejections and unattended bobber expiry do not perform chance rolls and are
  outside this marker's scope.
- Pool presence uses the existing nearest-eligible-pool query and radius. When
  the native path skips that query (failed roll with pool failures enabled, or
  a non-ready click), diagnostics perform one additional read-only grid visit.
  That result never feeds gameplay. Normal ready successes reuse the native
  result. No extra RNG, DB queries, callbacks, retained state or worker jobs.
- Overhead: one synchronous, flushed info line per observed use (also bots),
  plus the above conditional grid visit and skill reads. No sampling, throttle
  or runtime toggle: every evaluated attempt is requested. Remove both marked
  diagnostic blocks and this section after capture; no config change needed.
- Source evidence: SQL schema uses signed `smallint`; ObjectMgr loads via
  `GetInt32`, stores/returns `int32`. Only zero falls back from subzone to zone;
  negative thresholds remain valid through the signed chance calculation.
  The supplied base SQL intentionally includes -70 and -20. Effective 31
  against -70 yields chance 106 (always succeeds); against -20 yields 56.
  A nonzero subzone threshold takes precedence over its parent zone.
- Validation: source path/format review and arithmetic checks only. No build,
  server lifecycle operation, SQL mutation or live gameplay validation. Local
  source/data do not establish the running binary or loaded DB values.

Purpose: explain server-side action latency at the configured population without logging every bot action. This is an instrumentation/removal inventory, not a claim of live performance validation.

Current contract review: see `docs/CORE_COMPATIBILITY_AUDIT_2026-09-05.md` and
`docs/CORE_SYSTEMS_GUIDE.md` at baseline `b2d5a854`. Historical port coverage below
does not certify runtime behavior or exact native equivalence. In particular,
the capability cache uses a short-lived fingerprint, not a full spellbook
revision, and disabling summary logs does not eliminate ExecutionWatch costs.

## September 5 baseline and remaining movement port

Baseline commit: `3833da48e4c3d2b1ef7e905c6027257d1135d1f8`, branch
`perf/6k-playerbot-scheduler`. It records the pre-existing work, including the
measured-diff reporting candidate. It is a source baseline, not a statement
that the running server has that binary. GitHub publication is separately gated
on approval of the destination; a local commit is not a successful push.

The follow-up changes are:

- NPC movement uses an inverse viewer GUID index, following the CMaNGOS
  `Unit::SendMessageToAllWhoSeeMeMove` / `GetClientGuidsIAmAt` approach. It no
  longer searches camera cells for each NPC spline packet. Normal session
  delivery remains in place for humans AND bots; no bot packet hooks are
  discarded. Snapshot locks are released before map/session/visibility work.
- Visibility creation registers viewers after create packets, including batched
  and stealth creates. Out-of-range, destroy, stealth loss, relog, logout and
  map removal unregister them. World removal/map changes clear the inverse
  index; delivery re-resolves player GUIDs and checks current visibility.
  The player broadcaster and transport-gameobject delivery remain native.
- Packet compression uses one libdeflate workspace per sending thread rather
  than allocating/freeing twice per packet. A compression-level change replaces
  that thread's workspace; failure throws instead of dereferencing null. The
  size bound covers every level, including reload between bound/compression.
  Zlib format, bundle framing, root/walk/speed restoration packets and opcode
  ordering are unchanged. Memory is bounded by the number of sending threads.
- Random wandering retains path scratch capacity, as the reference generator
  does. Each request resets old routes, topology pointers and movement filters;
  it acquires the current thread's query anew. This deliberately does NOT carry
  stale polygon references across tile/map changes. Turtle's destination,
  steep-slope policy, flying paths and successful wander delay are retained.
- Failed navmesh-query lookup now clears the previous mesh pointer.
- TD15 adds `random_path`, `spline_launch`, `packet_compression` and
  `movement_delivery` to the existing bounded `TW_WORK` diagnostics. They are
  inclusive/nested measurements, not additive totals. Disable/remove together
  with TD11 after acceptance.

### Port coverage ledger

References are the local ManTech TBC `b4354d59d`, WotLK `9f47f9a121`,
Classic `5064f7682`, and unified Playerbots `811d6f1e` trees. The commit groups
below distinguish already-recorded implementation from this follow-up; they
are not claims of byte-for-byte code identity or measured performance parity.

| Reference area / representative commits | Turtle implementation / disposition |
|---|---|
| VMangos compatibility, map workers, packet ownership (`578d1be99`, `472803b2d`) | Baseline: `MapManager`, `Map`, `WorldSession`; joined owners, native broadcaster integration and socket safety. Native transport/custom map hooks preserved. |
| Parallel pathfinding and human-login priority (`865a694ea`) | Baseline: thread-owned queries, navmesh lifetime gate, DB priority completions and bounded bot admission. |
| Arch 2 cell/map scheduling (`af9a06ba5`, `d4881c7e4`, `57655f6b6`) | Baseline: discovery snapshots, owner-thread application, staggered idle work, bounded batches and memory telemetry. |
| Corrected idle-AI ownership / stale transitions (`03e066156`, `30c308969`) | Baseline: one serial AI batch per map on a separate joined pool; GUID/map/generation validation. No concurrently mutating independent bots on one map. |
| Arch 3 core (`52270e962`) | Baseline: cell fallback/drain, adaptive idle budget/recovery/age promotion, memory admission guards, spline validation, watchdog/phase diagnostics and warning aggregation. Turtle retains facing/stop/custom spline cases. |
| AI cache/retry work (`185b1f44`, `9e354d93`, `34a09916`, `014f532c`) | Baseline: map-owned cleanup, bounded failed-retry cache, lazy cache accounting and cancellation/retry control. |
| Portal transitions (`0081875b`, `2ec313e4`, `f7086751`, `e7326160`) | Baseline: deferred urgent-transition request, deduplication, generation guards and owner-thread execution. |
| Arch 3 bot capabilities/actions (`74372022`, `407f4cd5`) | Baseline: short-lived spell-capability fingerprint cache (not a true revision; see audit A4), admission counting including pending work, trainer/loot/target/movement guards. Native Turtle spell content retained. |
| Summon direction / stale graveyard (`811d6f1e`, `394afced`) | Baseline: explicit bot-to-requester summon, no implicit human hearthstone use, stale corpse/map guards. |
| World-thread maintenance and service work | Baseline: resumable teleport filtering, static area index, weighted selection, occupancy snapshot, bounded auction completion and synthetic packet draining. These adapt the reference ownership model rather than copying its synchronous stalls. |
| NPC movement recipient lookup | This follow-up: inverse visibility GUID index instead of repeated camera-cell traversal. |
| Random-motion scratch reuse | This follow-up: retained scratch with fresh topology/filter context per request. |
| Compression allocation churn | This follow-up: thread-owned reusable libdeflate workspace; wire behavior retained. |
| Timings / input checkpoints | Baseline: measured max/current/average diff and map-owner human input checkpoints; follow-up TD15 separates movement costs. |

Expansion-only spells, portable convenience items and expansion-specific SQL
inside reference commits are not architecture ports and are not substituted for
Turtle's data. No production database, population or configuration change is
required by this follow-up. Static coverage and successful compilation cannot
certify every gameplay path or establish CMaNGOS-level latency: live checks at
the selected 6,000-bot workload remain necessary.

New tests exercise compressor reuse/reload and zlib round trips across packet
sizes, parallel independent contexts, invalid-level recovery, viewer uniqueness,
removal/reset and concurrent snapshots. The source contract checks visibility
lifecycle wiring and fresh path context. These are not a full client/server
visibility or transport simulation.

### TD16: real-character loading screen

The human login request already uses `DelayQueryHolderUnsafePriority`.
Admission priority does not make the later character/map initialization
asynchronous or eliminate client asset-loading time. The previous logs recorded
successful login but did not measure the phases leading to it.

The follow-up emits `PLAYER_LOGIN_STAGE` for socket-backed human requests only,
under the existing architecture diagnostic switch: request dispatch queue age,
DB-results callback, existing-character resolution, character load, social load,
initial packets, map/initial-object addition, corpse/pet work, cleared login flag,
and completed login hooks. `stage_ms` is elapsed since the preceding marker;
`since_request_ms` is elapsed since request handling began. The DB-results stage
includes request preparation, DB queue/execution and callback dispatch; it is
NOT a measurement of SQL execution alone. No passwords, IPs or character names
are added; correlation uses account and character IDs.

`PLAYER_CLIENT_SIGNAL signal=active_mover` records client control messages and
their server queue age. `since_in_game_ms` is relative to the server's existing
in-game timestamp, NOT an exact measurement of client loading duration. This
message can also accompany possession/mover changes, so correlate it with a
preceding login rather than labeling every instance a login completion.

These probes do not alter queue priority, map loading, packets, login hooks or
bot population. They are needed before attributing the reported loading-screen
pause to SQL, map initialization, server queues or client-side work. Remove or
disable with the other temporary diagnostics after validation.

Validation for the movement/TD16 candidate: full Windows x64 Release build
succeeded; a repeat build reported no pending work. The executable's `--version`
smoke test exited successfully without starting the server. All 14 standalone
tests passed in both ordinary and AddressSanitizer builds. Compressor/viewer
tests each also passed ten consecutive runs in both builds. Live load-screen
and 6,000-bot performance acceptance are still pending.

- World executable SHA-256: `E135871E41008D525D4B073142D6433706A9017BD57A14CF0A5943BB353A2B6B`
- Matching symbols SHA-256: `B9737EF7606FDAD9E7AE984B2CFD36E0442AD5E37BFC38E0A2C9FED406347831`

The build's legacy `--version` revision is unavailable (1970 placeholder); use
these hashes to identify the candidate. This update needs only the world EXE
and matching PDB, not a login-server replacement, SQL or config edits.

## September 5 measured diff reporting correction

`GetMaxDiff()` formerly returned a literal zero and `GetCurrentDiff()` a literal
100. Both now publish measured tick intervals in milliseconds. Maximum and
average share Turtle's existing 50-tick window (not the CMaNGOS history/reset
policy); old peaks expire on leaving that window. The existing zero-padded
startup average is preserved so this reporting correction does not retune
load-sensitive scheduling. A world-owned ring uses a 64-bit sum and atomic
published values for readers; the hardcoded current/max placeholders are gone.
Tests cover zero startup, exact readings, peak expiry, repeated ring wrap and
sum overflow. This does not speed up the simulation or change bot activity.

## September 5 static-destination and input-checkpoint candidate

Built after the user increased the live configuration from 1,000 to 6,000 bots.
The running process, production database and share-root files are not changed
by preparing this candidate. No SQL or bot-population change is required.

- Teleport source positions are classified once after the startup caches are
  assembled. An exact map/XYZ index deduplicates repeated level/race entries.
  Faction, active-zone and custom-race filters use this read-only index, not
  terrain lookups per bot. Missing keys fail closed; no lazy runtime insertion.
  Final landing height and offset validation still use current terrain.
- `TELEPORT_AREA_INDEX preparing` (at most every five seconds) and `ready`
  expose startup progress and unique/invalid counts. This intentionally moves
  classification I/O into startup; it can increase startup time and transient
  terrain memory. Index entries retain IDs/teams, not loaded terrain references.
  Restart after changing source teleport locations or static area definitions.
- Ordinary NPC eligibility uses exact selected AggressorAI, ReactorAI, NullAI
  and CritterAI types. Their idle update paths were checked locally: offensive
  spell lists need a victim; critter timers need combat. Custom subclasses,
  scripts, escorts, bosses, events, controlled units and transports stay
  protected. Combat, casts and real-player neighborhoods remain immediate.
- Only permanent, positive, self-cast passive auras with no duration,
  heartbeat, channel, specialized/periodic/area/persistent effect can defer an
  idle NPC. Existing elapsed-clock handling and movement intervals are retained.
- Map-owned input checkpoints now include MAP actions alongside movement and
  spells, plus checkpoints after the joined AI phase and cell phase. They use
  a responsive GUID snapshot and re-resolve membership. Each session/category
  checkpoint is bounded to 32 packets or two milliseconds between handlers;
  an individual handler remains atomic. WORLD packets retain their owner.
  Existing `MapUpdate.UpdatePacketsDiff` is respected, not silently overridden.
- TD14: `creature_foreground`, `creature_interactive`,
  `creature_script_protected`, `creature_aura_protected`, `creature_other`
  count mutually exclusive scheduling categories in the order listed, before
  the interval decision. `background_creature_deferred` records actual skips.
  They use the existing diagnostic switch and 30-second aggregation; no
  per-creature log spam. Remove these temporary counters after acceptance.

Validation must compare steady-state populations, activity and real cast/loot
inputs. The earlier 1,000-bot improvement is not evidence of parity at 6,000.
Synthetic index/policy tests and static hook guards do not replace in-game
combat, trainer, instance, transport and teleport regression checks.

## September 5 execution-model completion candidate

Live TD11 evidence at 1,000 bots: individual `maintenance_bot` peaks of
1,425-1,576 ms coincide with `world_tail` peaks of 1,430-1,638 ms. Auction
completion was negligible in those samples. This identifies a blocking region,
not yet the exact inner operation. The new inner probes below close that gap.

Reference pass: local `mangos-classic-full-arch`, `mangos-tbc-mantech-integration`,
`mangos-wotlk-mantech-integration`, and their previously listed playerbot trees.
The inspected TBC/WotLK code uses one owning map batch, including its idle-AI
worker phase; it does not safely permit independent bots to mutate the same
map concurrently. The reference also runs random maintenance synchronously.
Blindly copying it would retain that blocking point. The following inventory
distinguishes retained ports from changes in this candidate:

| Execution area | Candidate state |
|---|---|
| Map workers / transfers / destruction | Existing ManTech-style single-owner batches and join-before-transfer retained; old worker-to-worker barriers remain removed |
| Cells / visibility | Existing snapshot/discovery workers and owner-thread application retained |
| Real-player priority / idle AI | Existing foreground classification, budget, GUID cursor, age promotion and generation checks retained |
| Login / database | Existing bounded asynchronous admission, player-priority completions and owner-thread application retained; zero DB-queue limit now means disabled, as in the reference |
| Synthetic bot packets | Replaced empty `HandleBotPackets` stub with native validated handler dispatch; socketless bot actions now actually drain |
| Bot sessions | Separated ACK/packet progression from maintenance/react timers; random and companion holders run only from world hook after map joins |
| Packet bounds / lifetime | Up to 32 packets or 2 ms per synthetic processing category; one handler remains atomic. Limits include script-consumed/requeued packets. Completed synthetic logout sessions are reclaimed and timed logouts finish |
| Battleground join | Removed direct-handler workaround for the missing queue pump; world owner now applies the queued join |
| Weighted selection | Replaced repeated-distribution O(N squared) shuffle with O(N log N) exponential-clock permutation, preserving weight-proportional sampling without replacement and uniform zero-weight tail |
| Teleport occupancy | Value-only spatial snapshot replaces a whole-population scan per destination; queries preserve same-map/zone radius caps |
| Small correctness defects | Empty pointer candidate list no longer indexes element zero; nearest-inn comparison now actually selects the minimum distance |
| Custom gameplay | No SQL, spell-duration, loot, quest, boss-script, race, map or transport-route changes |

Read-only comparison of live Turtle/TBC configs also confirmed both use
`Continents.Instanciate = 0`. Their background-AI count (128), timer advance
(250 ms), budget (20 ms), minimum (16), maximum deferral (15 seconds) and
recovery ticks (20) match. TBC's idle-AI worker is a whole-map batch that the
map owner joins; Turtle executes the equivalent batch on its existing owner
instead of adding an extra worker handoff. No live config was changed.

Tests: weighted distribution (100,000 seeded trials), conditional probabilities,
zero-weight behavior, uniqueness through 20,000 candidates; spatial queries
against brute force with 6,000 points, negative coordinates, boundaries and
map/zone isolation. Existing pool, ownership, discovery, background scheduling
and navmesh lifetime tests retained. Static contracts assert a single world-owner
bot-session path and preserve Turtle script/transport hooks. Static contracts
are not a runtime integration test.

Optimized `/O2` synthetic shuffle benchmark on the build machine, 12,000
candidates: reference 335,757 us; replacement 857 us (one sample). Earlier
unoptimized harness result was 1,430,073 vs 2,778 us. These measure only the
algorithm, not total server speed or a proven resolution of gameplay latency.

TD12 extends TD11 with bot packet dispatch, cache cleanup, nearby-player checks,
randomization, strategy change, event reads, refresh, teleport faction filtering,
weighted shuffle, active-area filtering, area eligibility and final placement.
Bot-generated packet timings are excluded from real-player input-delay metrics.
The probes use the existing diagnostic switch and bounded summary interval.

Acceptance still requires user-started gameplay testing of casts/loot/login at
the fixed 1,000-bot baseline, then larger populations. Do not call this a fully
validated wholesale replacement of every CMaNGOS subsystem. Broad unrelated
content/data replacements are deliberately not part of this execution-model port.

## Temporary additions

| ID | Measurement | Question answered | Removal boundary |
|---|---|---|---|
| TD01 | World/map elapsed time, map job queue time, tick/map/instance/thread identity | Which map or queue holds up a tick? | `ArchitectureDiagnostics.h` and `TurtleDiagnostics::` call sites |
| TD02 | Selected cells, discovery, worker wait, object counts and ordered update time | Is traversal or simulation expensive? | Map discovery probes; keep discovery implementation |
| TD03 | Creature, game-object, dynamic-object, creature AI, movement and pathfinding timings | What inside simulation costs time? | Timing scopes only; keep gameplay calls |
| TD04 | Synchronous DB connection wait/read execution and callback execution | Is game work waiting on the DB? | Timing scopes; never log SQL/passwords |
| TD05 | Gameplay packet queue/handler time | When does input actually reach gameplay? | Diagnostic samples; existing slow-input warning can remain |
| TD06 | Per-window sample count, mean, histogram p95/p99 upper bounds and maximum | Typical latency versus rare stalls | Fixed-size diagnostic summaries |
| TD07 | Bounded failed-action cache size/peak, expiry/eviction, suppressed actions and transition counters | Are retry loops and cache growth controlled? | `TW_DIAG_BOT_COUNTERS` logging call; keep retry safeguards |
| TD08 | Map completion, DB/instance scripts and grid maintenance | Is post-simulation work delaying the next world tick? | Completion timing frame/scopes; keep all script and grid calls |
| TD09 | Creature-only phase totals and one slowest creature per map/report window | Which part of Creature/Unit update explains the object simulation cost? | `CreatureProbe`, `CreatureProbe::Stage` calls, and the creature sample/phase fields in `ArchitectureDiagnostics.h` |
| TD10 | World prelude, sessions, owner tasks, transports, map batch, services and remaining tail | Which world phase accounts for gaps outside map simulation? | `diagnosticPrelude` through `diagnosticTail` scopes in `World::Update` and corresponding enum/name entries |
| TD11 | Maintenance, auction and movement suboperations (`TW_WORK`) | Which individual operation blocks its owner? | `DetailedWorkDiagnostics.h`, `DetailedWork::Scope` call sites and report storage |
| TD12 | Teleport filter/commit, bot packets, cache/nearby/strategy work | Which part of maintenance stalls? | Corresponding `DetailedWork` kinds/names/scopes; keep resumable plans, indexes and packet handling |
| TD13 | `TW_TELEPORT_PLANS`, `TW_WORLD_TASK_SLOW`, `TW_BOT_HANDLER_SLOW`, `PLAYERBOT_CACHE_MEMORY` | Are queues progressing, or is one callback/handler blocking? | Logging sites in `RandomPlayerbotMgr.cpp`, `World.cpp`, `WorldSession.cpp`; retain planner, handler, owner-queue and cache implementations |
| TD14 | Foreground/interactive/script/aura/other NPC category counters | Which NPCs can safely defer? | Category counter calls and enum/name entries; keep the actual eligibility policy |
| TD15 | Random path, spline launch, compression, movement delivery | Which part of moving NPCs remains expensive? | The four `DetailedWork` kinds/names/scopes; keep workspace reuse and viewer index |
| TD16 | Human login stages and client active-mover signal | Where does the character loading-screen delay occur? | `LoginQueryHolder` request timestamp/accessors; `CharacterHandler.cpp` stage lambda/calls; `MovementHandler.cpp` client-signal logging |
| TD17 | Watchdog phase breadcrumbs, thread/map/GUID slots | Where was execution when progress stopped? | `ExecutionWatch.h` phase scopes/setters and diagnostic dump integration in `Master.cpp`; preserve ordinary watchdog/crash reporting |
| TD18 | Upstream dungeon-clear / Arathi banner troubleshooting | Why did an altar, follower, encounter or banner interaction stall? | Diagnostic throttle/log sites in `DcEngageActions.cpp`, `DcFollowerActions.cpp`, `DungeonEventExecutor.cpp`, `BattleGroundTactics.cpp`; keep gather movement retry state and the actual gameplay fixes |
| TD19 | Active non-player activators per reason: objects, gross area cells, newly marked cells (`active_np_{objects,area_cells,new_cells}_{viewer,spawnflag,doorflag,largego,creature_aoi,formation,summon,other}`) | Which activation reasons cause `cells_active_nonplayers`? | `ClassifyActiveNonPlayer`, the TD19 arrays/records in `Map::UpdateDiscoveredCells`, and the TD19 Kind/name entries in `ArchitectureDiagnostics.h`; keep all active-object marking unchanged |
| TD19b | Split of TD19 `spawnflag` into creature/GO and creature alive/dead (`active_np_{objects,area_cells,new_cells}_spawnflag_{creature,go,creature_alive,creature_dead}`); TD19 totals unchanged | Are map-1 spawnflag cells driven by creatures or GOs, and by dead (respawn-waiting) creatures? | The TD19b arrays, split block and records in `Map::UpdateDiscoveredCells`, and the TD19b Kind/name entries in `ArchitectureDiagnostics.h`; remove together with or before TD19 |
| TD20 | Active creature small-radius eligibility per verdict and gross area saving (`active_np_small_radius_{eligible,ineligible_dead,ineligible_combat,ineligible_controlled,ineligible_scripted,ineligible_motion,ineligible_waypoint_script,full_area_cells,small_area_cells,saved_area_cells,applied}`) | How many active creatures could use `MapUpdate.ActiveCreatureSmallRadius`, and how many area cells would it save? | TD20 Kind/name entries and the TD20 record block in `Map::UpdateDiscoveredCells`; keep `EvaluateActiveCreatureSmallRadius`, `ActiveCreatureSmallRadius`, the radius overload and the config switch (functional code) |

TD18 integration (upstream 0f6b92d9): repeated per-bot diagnostic throttles now
use `BoundedBotThrottle`, bounded to 65,536 IDs per site and synchronized across
map workers. Those diagnostic checks are gated by `Diagnostics.Architecture.Enabled`;
their original per-site 1/5/10/30-second intervals remain independent of the summary
interval. `DcFollowerActions::s_issuedAt` is **gameplay retry state**, not tracing:
keep it enabled when diagnostics are off and retain it during diagnostic removal.
The trainer index and prerequisite catch-up are gameplay/performance code, not probes.

Upstream also added ordinary INFO event lifecycle and test-run logs in GameObject,
Spell, Uldaman/ZulFarrak scripts and the DungeonClear module. These are not all
controlled by the architecture switch. Include `[GO]`, `[DC-DIAG]`, `TESTRUN`,
gather/snap and pyramid/keeper messages in the eventual logging cleanup; preserve
missing-template errors, event execution, retry decisions and test verdict logic.
Never remove a surrounding gameplay block just to remove its log message.

Deployment boundary for the 2026-09-05 upstream integration: production currently
links mod-playerbots, not mod-dungeon-clear. Keep MODULES=disabled with
MODULE_MOD_PLAYERBOTS=static; the corrected playerbot build gate does not change
the global module selection. DungeonClear source updates and TD18 DC probes are
integrated but not active in this production candidate. Enabling that optional
automation later requires its own build, module config, roster/route packaging
and gameplay/load acceptance. The live explicit LoadSpellsFromSql=0 is also
preserved; adopting upstream's new default is not an implicit production migration.

Controls: `Diagnostics.Architecture.Enabled` and `Diagnostics.Architecture.IntervalMs`. Disable after collecting a matched loading and steady-state run. Histogram percentiles are approximate bucket upper bounds; nested timings are inclusive and must not be added together. Elapsed time is not CPU utilization.

### Resource cost and final cleanup contract

The switch suppresses the architecture scope timing/aggregation/output and TD16
human-login output. It is NOT a promise of zero overhead: checks and some
diagnostic fields remain, and `ExecutionWatch` breadcrumbs currently take their
own clock readings/atomic stores independently of that switch. Bot-memory
reports have the separate `AiPlayerbot.MemoryTelemetryInterval` setting. Track
these separately when comparing diagnostic-on/off measurements.

After matched loading/steady-state gameplay validation, first compare a run with
temporary profiling disabled, then remove the diagnostic-only calls, storage,
login timestamp fields, configuration keys and associated test assertions in a
separate cleanup commit. Keep ordinary error/crash logs and rate-limited stall
warnings. Verify no `TW_DIAG`, `TW_WORK`, `PLAYER_LOGIN_STAGE` or
`PLAYER_CLIENT_SIGNAL` output remains in the cleaned build.

Do not remove clocks used for real scheduling, time budgets, admission guards
or gameplay timers. Some current operational budgets call
`TurtleDiagnostics::Micros()`; move those callers to the ordinary monotonic
clock helper before deleting the diagnostic header. Likewise keep the measured
world-diff values used by adaptive scheduling, generation guards, synchronization,
functional indexes/caches, normal packet delivery and gameplay regression tests.
The cleanup build must pass those tests and repeat the same population/gameplay
checks; do not obtain lower overhead by accidentally disabling the fixes.

The staged configuration enables the temporary probes at a 30-second reporting interval and writes them to the existing `logs/perf.log`. It retains the 6,000-bot target, 1,000 random-bot accounts and activity value 10. All optional memory-admission thresholds remain zero (disabled). Configuration comparison against the production share confirmed that only the planned architecture keys differ.

`TW_DIAG` is a window summary; its tick is the last tick in that window, not a trace of one tick. `TW_DIAG_SLOW` is a single tick taking at least 250 ms, rate-limited to once per second per map. It shares map/instance/tick IDs with `GAMEPLAY_INPUT_DELAY`'s `diag_*` fields. World-owner work uses diagnostic map 4294967295. Diagnostics disabled means tick 0. Counter telemetry uses the existing playerbot memory-telemetry interval. Counters without a time suffix are totals/levels, not milliseconds.

Limitations: these are wall-clock scopes, not CPU profiles or instrumentation of every lock. Worker wait includes scheduling and worker execution. DB timing covers synchronous reads on instrumented owner threads, not all SQL workers. It does not print raw queries. A profiler may still be necessary if a scope is expensive but its nested measurements do not explain why.

### September 5 creature breakdown candidate (diagnostics only)

`TW_CREATURE_PHASE` reports 17 sequential phases: creature hooks/state handling, unit hooks, pending visibility, events, spell/aura updates, deleted-aura cleanup, unit combat timers/attacks, reactives, movement checks, spline advancement, synchronous motion, deferred motion, world-object delayed actions, creature combat/leash checks, script AI and regeneration. These accumulate only while the exact creature is inside `Creature::Update`; player updates are excluded. A phase can include callbacks and waiting, so it is elapsed time rather than CPU time. Nested creature updates, if any, remain inclusive, as with the existing parent `creature` metric.

Each phase total uses the same map/report window. `n` is the number of completed creature calls (including calls where that phase did no work); compare `total_us` and its share of the parent creature total, not just the integer-truncated mean. One `TW_CREATURE_SLOWEST` line identifies the slowest observed creature in that window by map, instance, actual tick, GUID, template entry, initial death/combat state and incoming update diff. Its phase values belong to that single update and sum to its elapsed time. It is not a list of every slow creature, and one worst creature may not explain a cost distributed across many creatures.

The existing `Diagnostics.Architecture.Enabled` switch controls all new probes; the existing interval controls reporting. At the current 30-second interval there are at most 18 additional creature lines per active map/window, plus seven world phase summaries. No per-creature log writes occur inside the simulation loop. Storage is fixed-size per map and stack-local per update; identity snapshots retain no creature pointers after a call. There are no gameplay, cadence, configuration, SQL or bot-count changes in this candidate.

Deployment needs only the newly built `mangosd.exe` and its matching PDB. The current server can keep running until the user stops it and replaces those files. No realmd replacement is needed. After the restart, retain 6,000 bots, allow population to settle, and repeat casting/looting for 2–3 minutes. Read the new phase totals and slowest samples alongside the original input/map timing rows. If a phase is dominated by waiting or still unexplained work, capture a bounded CPU/wait-stack profile of that phase using the matching PDB rather than infer its internal cause.

No packet contents, chat, account credentials, SQL text, or per-bot per-tick logging. No automatic deletion of logs. No database migration. Keep instrumentation in its own named header and identifiable calls so it can be removed without reverting architecture fixes.

Removal checklist: remove the `ArchitectureDiagnostics.h` includes and `TurtleDiagnostics::` scopes/frames/records; remove Map's `m_archDiagnostics`, `m_archTick`, `m_archQueuedAt`, `MarkUpdateQueued` and `GetDiagnosticTick` and their manager calls; remove the two diagnostic configuration reads/defaults; remove the `diag_*` suffix from the existing slow-input warning and `TW_DIAG_BOT_COUNTERS`. Remove the diagnostic-only assertions from `MapDiscoveryTest`, retaining executor tests. Do not remove the map scheduler, joins, transition guards, DB lanes, ordinary performance warnings or retry caches.

### September 5 background-world scheduling candidate

This candidate includes the creature/world diagnostics above **and changes scheduling**. The diagnostic-only baseline is retained locally in `release/CREATURE_DIAGNOSTICS`. Its SHA-256 is `AE2B3E7BE0516428275FEC9B6CD0C459F44F95AFCB798F29A10848007E17452C` (exe), with PDB `D1277E9340F12E9E697BBDDE0CFCF30817632FE4BEDF5A2CA6442D190A8B23AB`. The baseline compiled and passed its version-only check with the existing runtime DLLs; it was not started as a server.

Source comparison: current ManTech Classic `c6dfe497a`, TBC `63d0260d3`, WotLK `703f12a98`, and the running TBC revision `efc893079`. All three share bot-grid loading separated from full surrounding-NPC activation and player-near protection for background shedding. TBC/WotLK additionally have individual object deadlines; Classic does not have that gate in its object loop. This was a behavioral gap in the earlier Turtle port, despite shared executor and bot scheduling work.

Candidate behavior:

- Background bots on continents load their current grid without automatically scheduling a full visibility-radius NPC neighborhood. Combat/casting bots explicitly retain their own cell and the neighborhoods of their victim, selected target and attackers; this is a Turtle-specific safety adaptation, not a literal copy of the CMaNGOS bot shortcut.
- Real players and responsive companions retain their normal activation areas. Non-continent maps retain the previous path. Active scripted, escort, event, non-idle movement and transport work bypass the added load-shedding policy. Transport routes and the transport-manager update loop are untouched.
- Background bots' pets, guardians, totems, minipets and non-player charms are queued directly by GUID for owner-thread updates, even if no neighborhood was activated. Their combat targets stay discoverable. The owner deduplicates these with discovered objects after all collection workers join. Charmed players stay exclusively in the separate player update path. Farsight/camera viewers protect active-object discovery as well.
- A background bot's selected NPC/gameobject and current loot object are also queued directly, retaining interaction/corpse processing without reactivating a whole region. Turtle's player selection is distinct from its Unit attack target; combat discovery considers both.
- Ordinary distant living idle creatures receive stable 500–1000 ms deadlines; ordinary random-moving creatures receive 250–500 ms deadlines. Combat, ownership/pets/totems, pending events, casting, **any** auras, script/AI/template spell lists, zone scripts, world bosses, escorts, explicit active status, transports and other movement types bypass those deadlines. Gameobjects, doors, corpses and respawn processing are not assigned new deadlines.
- A deferred creature keeps its existing real elapsed-time tracker. Spell/aura/regeneration clocks receive real elapsed time on the eventual update. Eligible idle/random motion and generic AI catch up with a maximum 1000 ms logical step, avoiding an hours-long movement replay after cell inactivity. Protected objects retain the old logical-diff path. No extra per-creature state, map registry or object pointers are retained.
- `bot_grid_only` counts background-bot grid-loading decisions (a combat bot may also activate combat cells). `background_creature_deferred` counts skipped not-yet-due creature calls. `discovered_objects` still includes collected/deferred objects; the `creature` phase and detailed creature probes count only executed creature updates. Compare those counts with input queue latency and map wall-clock times.

`MapUpdate.BackgroundWorld.CmangosScheduling = 1` is the new candidate default. It is read once and requires a restart. Set it to `0` and restart to recover the diagnostic baseline's scheduling path without replacing the binary; diagnostics stay enabled independently. Startup identifies the selected policy with `BACKGROUND_WORLD_SCHEDULING`. Existing 6000-bot counts and activity settings are unchanged. No SQL or realmd changes are required. Only `mangosd.exe` and its matching PDB should be deployed after successful verification; do not start the realm automatically.

Tests cover protection flags, supported motion modes, stable per-GUID intervals, population-independent decisions through 20000 synthetic GUIDs, retained elapsed time, bounded logical catch-up and uint32 clock wrap, plus the existing owner/executor/content-hook tests. These do not reproduce 6000 live players or prove every Turtle script correct. The acceptance test remains player casting/loot/combat responsiveness, bot population convergence, and transport/escort/instance regression checks at the same settled population. TBC's trace spans loading and a three-continent distribution; it is not an identical-load benchmark or proof of a particular speedup.

### September 5 candidate verification and deployment

The Windows x64 Release world build completed successfully. The final build included the selected/loot-target guard in `Map.cpp`; the follow-up build reported no work pending. All four standalone tests passed in both the normal and AddressSanitizer builds. The executable's `--version` path exited successfully with the existing runtime DLLs, without starting the server or opening a database connection.

With ports 8088 and 3727 not listening and exclusive file-access checks successful, only `mangosd.exe` and its matching `mangosd.pdb` were overwritten in `\\10.0.0.109\turtle`. Source and destination SHA-256 matched:

- `mangosd.exe` (20879360 bytes): `3CEA55E75F4991F5D25C068A79FA9CB1D8ADDE1456AEAB59D46F0C481F1AF066`
- `mangosd.pdb` (230281216 bytes): `75591DE30C5A8101312C5687D877D2924956CA21452C53BF15FF93E8D1DB2C06`

No production config, SQL, realmd, DLL, extracted data or bot-count changes were made during this deployment. The existing configuration was verified at 6000 bots, activity 10, and diagnostics enabled every 30000 ms. No server was started. Live latency and gameplay acceptance checks remain outstanding; build/test success is not a measured performance improvement.

### September 5 navigation/terrain lifetime crash correction

Evidence: `crash_20260905_053547.dmp` belongs to the executable with SHA-256 `3CEA55E75F4991F5D25C068A79FA9CB1D8ADDE1456AEAB59D46F0C481F1AF066`. Its exception is a read access violation at executable RVA `0xB0AEB9`; the matching PDB resolves that instruction to `dtNavMesh::connectExtLinks` in `DetourNavMesh.cpp:415`, inside the neighboring-tile polygon lookup. Candidate return addresses from the crashing thread's raw stack also identify tile loading and asynchronous playerbot travel/area discovery. This is a raw stack scan, not a fully unwound call stack. Code review found tile removal unprotected against concurrent tile loading and navigation queries, and terrain cleanup unprotected against asynchronous terrain readers. The exact historical thread interleaving is not recoverable from this small dump. The available evidence does not identify the friend's trainer purchase as the crashing handler.

The correction adds reentrant shared-read/exclusive-write scopes to the actual Detour entry points. Different threads' queries can still run concurrently; tile insertion/removal waits for readers and excludes other mutations. Explicit read scopes also cover the two server callers that dereference returned tile/polygon pointers. Sliced queries reject a changed mesh revision between slices instead of using stale topology. Locks end at each navigation operation: there is no broad pathfinding lock covering terrain lazy loading, which would create a read-to-write lock upgrade.

Terrain height/area/liquid reads now protect their complete use of tile data against cleanup. Lazy loading publishes its atomic terrain pointer only after terrain, collision and navigation loading finishes. The cleanup timer does not acquire the exclusive lifetime gate until cleanup is due. The terrain registry is snapshotted and released before waiting for readers. Map unload retains terrain and navigation owner objects/query pools until shutdown because existing asynchronous code caches raw pointers; unreferenced terrain, collision and navigation tile payloads are still reclaimed. This retains some owner/pool memory, not all extracted tile data, and is not a promise of lower RAM usage.

`MMapTileUnload` remains enabled. No navigation file format, extraction, route, spell/trainer, bot-population, activity, SQL or realmd change is needed. The startup marker `NAVMESH_LIFETIME shared_queries=1 exclusive_tile_changes=1 guarded_terrain_cleanup=1` identifies the enabled lifetime protection.

Verification adds `NavMeshLifetimeTest` against the actual Detour implementation: a two-tile path, a deterministic unload waiting for a raw-pointer reader, nested gate behavior, concurrent readers, stale polygon/sliced-query rejection, and two tile writers versus two querying threads performing 20,000 actual tile mutations per run. All five standalone tests passed normally and ten consecutive repetitions under AddressSanitizer after these additions. AddressSanitizer is not a data-race detector, and these tests are not a live 6,000-bot acceptance run. Recheck full population loading, action latency, navigation/transports and trainer purchases after the user starts the replaced binary; do not infer stability or a performance gain from compilation alone.

Deployment verification for this correction: the full Windows x64 Release build succeeded, the incremental follow-up included the cleanup-timer adjustment, and the final build reported no work pending. The executable exited successfully through `--version` using the existing runtime DLLs. Before replacement, the share still had the expected crashed-build hash, port 8088 did not accept the bounded connection probe (timeout), and both destination files passed exclusive read/write-open checks. A timeout alone is not evidence of process state; the exclusive executable check is the additional replacement safeguard. Only the world executable and PDB were overwritten; both destination SHA-256 values matched the locally tested outputs:

- `mangosd.exe`, 20894720 bytes: `0382C5488B92CCB5E7C82803F976FBA97BF156CC8E8743C01F562A5A412DEEE4`
- `mangosd.pdb`, 230428672 bytes: `1E05BD446852CBF470BDB17FA7F1C1AC82275DBDB91634C95DC7052BE63510EB`

Production configuration remained at 6000 bots, 1000 bot accounts, activity 10, tile unloading enabled and architecture diagnostics enabled. No database, configuration, realmd, data-file or DLL changes were made. No server was started. Live crash/latency acceptance remains outstanding.

## Permanent architecture coverage

### September 5 full-port reconciliation and maintenance follow-through

The current source comparison additionally uses ManTech TBC `b4354d59d`,
WotLK `9f47f9a121` and the unified playerbots tree `811d6f1e`. The separate
`playerbots-tbc` and `playerbots-wotlk` directories are older than that unified
tree. In particular, the dedicated idle worker handoff from TBC `03e066156`
and Arch 3 `52270e962`, plus playerbot revisions `74372022`, `407f4cd5`,
`394afced` and `811d6f1e`, were compared with Turtle rather than assumed present.

Changes in this candidate, beyond the previously deployed architecture:

- Dedicated shared idle-AI workers now receive one serial batch per map. The
  submitting map owner waits for completion before continuing. This matches
  ManTech's later threat-state safety correction; there is no per-bot parallel
  mutation of one map. `MapUpdate.IdleBotThreads = 2` is the default (0 runs
  inline; restart required). Workers initialize/end their MySQL thread context,
  drain accepted work on shutdown and propagate failures to the waiting owner.
  Diagnostic attribution follows the joined handoff without resetting its map.
- Area-flag lookups use an index built from Turtle's own SQL area storage, with
  the original exact-map/duplicate fallback semantics. This replaces repeated
  whole-area-table scans and the header-local map fallback copies. It does not
  replace Turtle areas with a CMaNGOS DBC or change transport routes.
- Random teleport selection is resumable across world ticks: candidate copy,
  faction checks, active-area and custom race/zone filters, and destination
  attempts share one 2 ms / 8192-attempt budget. Only the active request owns
  expanded candidate arrays. GUID, map, instance, transition generation, level,
  race, combat, group and player lifetime are checked before continuing. Current
  Turtle destination restrictions remain. Weighted shuffle, occupancy snapshot,
  individual terrain calls and final gameplay commit are still atomic and can
  overrun a cooperative budget; this is not a hard real-time deadline.
- Bot session work now uses a shared 2 ms / 8192-attempt slice with a GUID cursor,
  in addition to the existing per-session packet limits. Login admission counts
  outstanding holders, rejects duplicate requests, rechecks the target on
  completion and expires/clears failed login markers. Sync candidate scans resume
  under a 512-attempt / 2 ms budget; async queued admissions also recheck capacity.
  These limits do not encode a particular total population or alter the config's
  requested bot count.
- ManTech's bounded one-second spell-capability cache and early invalid/unknown
  spell rejection are included. Race-trigger pruning uses learned spells so
  Turtle race IDs do not inherit expansion-specific assumptions. Trainer,
  auto-learn, target, LFG, loot-roll and explicit summon guards were reconciled;
  corpse zone checks use terrain coordinates instead of a stale corpse map.
- Bot event reads cache absent rows as well as present events. Expired transient
  cache entries are reclaimed in slices, while permanent spec/init/selfbot state
  stays. Cache access is synchronized across map actions and world maintenance;
  synchronous SQL reads happen outside its mutex, with generation/merge checks
  protecting writes, removals and resets. No SQL schema migration is required.
  AI cache-size estimation uses maintained byte estimates, not a full object
  walk; the figures are estimates, not measured process RSS.

Temporary TD13 additions: `TW_TELEPORT_PLANS` reports planner backlog and stage;
`TW_WORLD_TASK_SLOW` identifies atomic owner callbacks taking at least 50 ms;
`TW_BOT_HANDLER_SLOW` identifies synthetic opcode handlers taking at least 25 ms.
The slow records are rate-limited and controlled by architecture diagnostics.
`PLAYERBOT_CACHE_MEMORY` extends existing cache telemetry. Remove these probes
only after settled-load action latency and queue convergence pass acceptance.
`MANTECH_IDLE_AI` is the startup marker for worker count/ownership policy.

The native Turtle movement broadcaster, adaptive visibility/respawn and keyed
SQL lanes remain intentional engine-specific implementations of those features;
no overlapping second controller was added. Expansion gameplay/balance changes
are not architecture ports. This is not a byte-for-byte CMaNGOS replacement,
nor proof that every reference hunk or every gameplay subsystem is identical.

Validation covers compilation, executor initialization/failure/drain/reuse,
joined diagnostic ownership, area-index equivalence, resumable stable filtering
and the existing navigation/content-hook tests. Synthetic populations up to
20000 do not simulate live bots. Acceptance still requires the chosen live bot
population to converge and cast/melee/loot input latency to improve, then checks
of transitions, bot following, transports, trainers and instances. The previous
live improvement was around 1000 bots, not a validated 6000-bot result.

Deployment verification for this candidate: the full Windows x64 Release build
completed, the follow-up reported no pending work, and `mangosd --version`
exited successfully using the existing runtime DLLs without starting the realm.
All ten standalone tests passed ten consecutive times in both the ordinary and
AddressSanitizer builds. Those tests are not a live gameplay/load simulation.
The executable still reports the checkout's archived/unknown revision string;
use the hashes below to identify this build, not that version string.

With the world port not accepting the bounded connection probe and exclusive
read/write opens acquired on every destination before writing, these share-root
files were overwritten and their destination SHA-256 values verified:

- `mangosd.exe`: `E8160A4B304CFBAF00BEB8385E2061EC9627BB1030BF5CE977ECA78972347510`
- `mangosd.pdb`: `6EEB5CC1960CCC4914E3B60AA17C7D5BD8B403F2E17E4AC1B4C4E16FDFF65F37`
- `mangosd.conf`: `6D8D2A23228E6170C9774613A597725C45D75DE6D7E45620ED814FA4446E3DE4`

The only configuration addition is `MapUpdate.IdleBotThreads = 2`; all prior
lines were compared before replacement. The bot config remains untouched at
1000 minimum/maximum bots, 1000 accounts and activity 10. No production SQL,
realmd, DLL or extracted-data change was necessary or performed. No server was
started. Deployment is complete; live acceptance, especially at 6000, remains
outstanding.

Reference revisions reviewed: ManTech Classic `2b03fc85b` (Arch), `ec6ae5a74` (Arch 2), `8870edeeb` (Arch 3), and the later `7112fdd6b` per-map AI serialization correction. Playerbot reference: the ManTech integration tree through `407f4cd5`, including transition revisions `2ec313e4`, `f7086751`, `e7326160` and Arch 3 `74372022`.

This is an architectural adaptation, not a blind cherry-pick or a claim that the two engines are identical.

| Area | Turtle implementation |
|---|---|
| Shared map ownership | Existing rework: shared map-owner pool, manager join/completion/transfer phases; no worker-to-worker continent barrier |
| Cell workers | New: bounded shared discovery workers, minimum-work threshold, chunk limit, joined timeout with serial cooldown; ordered GUID-resolved gameplay updates |
| Object packet workers | New: shared disjoint serialization batches, owner-thread sends after all jobs join; Lua-enabled builds use inline serialization |
| Old overlapping workers | Per-map object pool removed; old concurrent cell path removed; motion/visibility mutation workers clamped off |
| Player priority/core cadence | Existing real-player/companion priority, GUID-staggered background work, bounded elapsed catch-up retained; cached player-work lists now store GUIDs instead of pointers surviving a logout/transfer |
| Bot AI scheduling | Map-owned serial execution; count/time budgets, minimum progress, GUID round-robin, age promotion, gradual budget recovery |
| Population/admission | Existing target reconciliation and retry backpressure retained; async completion batches bounded; optional soft/hard/recovery memory guard added, disabled by default |
| SQL | Existing asynchronous reads and owner-thread budgeted callbacks; unkeyed writes now ordered on worker 0; explicit keyed read/write chains retain Turtle's lane contract; fair priority bursts and full shutdown draining |
| Bot transitions | Owner-thread handoff, generation invalidation, deduplicated cancellation, bounded portal retry/timeout, official trigger geometry and reachable path validation |
| Bot caches | Existing staggered value-cache expiry retained; bounded failed-action retry cache and context-keyed path-failure backoff added |
| Navigation/movement | Existing per-thread Detour queries retained; model-query table locking fixed; finite/zero-motion spline checks; existing global spline IDs retained |
| Movement networking | Native broadcaster retained; socket lifetime/queue locking fixed; safe stats snapshots and actual slow-map publication; reconfiguration re-buckets listeners once; coalescing limited to consecutive compatible heartbeats, preserving transition/ACK packets |
| Listener/network buffers | Existing kernel/user output buffer controls retained; configurable bounded listen backlog added |
| Adaptive visibility/respawn | Turtle's native per-map visibility/grid adaptation and dynamic-respawn logic retained; no duplicate respawn controller |
| Diagnostics/operations | Existing nonfatal watchdog, crash breadcrumbs, console QuickEdit protection and startup log rotation retained; repeated runtime DB-script warnings coalesced with counts; temporary probes listed above |

Deliberate differences from reference: idle AI is serialized within each map following the later ManTech correction. Cell timeout drains running jobs before falling back; it never detaches work holding world pointers. Age promotion stays within a hard batch limit instead of dispatching every overdue bot at once. Memory pressure slows/pauses only new background admissions; map-owned cache expiry is not replaced with a global AI-cache mutation pass. Existing queued SQL operations with a serial ID keep their ordering contract instead of being routed blindly into separate pools.

Unrelated gameplay edits bundled in reference commits (specific Bloodthirst/racial spell changes, expansion IDs, balance and convenience items) are not architecture and are not imported over Turtle content. No quest, boss, loot-table, transport route, account-rank or database-schema migration is included in this package.

## September 4 architecture package validation (historical)

The standalone suite checks executor concurrency, varying work populations, exact-once task processing, failure/drain/reuse behavior, timing histogram bounds/context restoration and static preservation of gameplay hooks. All three tests passed ten consecutive repetitions in both the ordinary and AddressSanitizer builds. Work sizes include 8, 156, 186, 1,000, 4,000, 5,217, 6,000, 3,000 and 20,000 with zero, one, two and four executor workers. These are synthetic task counts: the tests do not emulate that many players or validate every boss/quest.

Both full Windows x64 Release targets built successfully on September 4, 2026. A second build reported no pending work. The final ordinary and AddressSanitizer standalone test runs also passed. Both executables exited with code 0 through their `--version` paths; neither check started a server or connected to the database. Live latency, bot population convergence and gameplay regression checks remain required after the user starts the candidate.

Candidate SHA-256 identifiers (use these to distinguish this package from earlier builds):

- `mangosd.exe`: `59317D4032DB2D6ABE077B18E77A51DA7A450C8D8E0598C3FAE5A730D38E3618`
- `realmd.exe`: `F3501268496A270805DD7D161C3AE97D04219D58A61522BB172C340FED6B21F4`

Historical deployment for the September 4 package: with world and login stopped, copy the two executables, matching PDBs and two configuration files from `ARCH_REWORK` over the corresponding files in the Turtle share root. Keep the existing `realmd.conf`, DLLs and extracted data. No SQL is required. This is not the deployment instruction for the newer September 5 world-only candidate above. Server startup is left to the user.

## Evidence to capture after user starts the candidate

Keep the chosen 6,000-bot population and activity settings. Record population and client actions during loading, then after population settles. Match diagnostic tick/map identifiers to existing `GAMEPLAY_INPUT_DELAY` records. Compare time spent selecting/discovering cells with time updating creatures/AI, pathfinding, DB waits and map queue delay. Use a short CPU/wait stack profile only if elapsed timings leave unexplained waits. Do not infer average latency from slow-only warnings.

## Removal acceptance

### September 5 maintenance slices and TD11 candidate

Reference review used the local `mangos-classic-full-arch`,
`mangos-tbc-mantech-integration`, and `mangos-wotlk-mantech-integration` core
trees plus `playerbots-mantech-integration`, `playerbots-tbc`, and
`playerbots-wotlk`. These are source references, not a claim that each working
tree exactly matches its currently deployed binary. All three inspected
`ahbot/AhBot.cpp` files have SHA-256
`E969C782C00B13A596ACB831AF803B84BD903E4DC6B11C507825B0766A92BD28`.

The reference auction scans run in a background thread; winning bids call
CMaNGOS `AuctionBidWinning`, and ordinary bids persist their bid without
finalizing the sale. Turtle instead hands purchase/mail completion to the
world owner and contains extra direct-equipment work. The candidate retains
that existing ownership boundary and bounds the completion queue; it does
not port raw auction pointers across threads or alter the current purchase
semantics. Both implementations rebuild an auction mirror and use a shared
auction-action mutex, so those alone are not proof of the lag cause.

CMaNGOS random movement advances the waiting timer only after spline completion
and backs off after failed location selection (100 ms controlled, 500 ms
otherwise). Turtle's new failure delay uses a GUID-staggered 1-2 seconds while
retaining its custom successful wander cadence. Reference maintenance also
counts successful ProcessBot operations; bounding every attempt is an explicit
Turtle safeguard rather than a claim of a verbatim CMaNGOS port. The TBC/WotLK
map schedulers' budget/round-robin pattern is the reference for fair admission
to each slice. Existing Turtle map-owned AI scheduling is retained.

The preceding random-motion optimization did not pass live acceptance: at about
5,975 bots the world continued to stall for seconds; a subsequent run targeting
1,000 also showed intermittent world-tail stalls over one second. Neither the
shared ikebots ancestry nor aggregate CPU/RAM proves the responsible operation.

This candidate counts every maintenance candidate against RandomBotsPerInterval
(default fallback 64) and stops between operations after 5 ms. The existing GUID
cursor resumes on the next pass. Group/taxi eligibility is checked before cache
cleanup. Loading characters are excluded from ghost homebind recovery. Failed
random destinations retry after 1-2 seconds rather than every tick; successful
wandering keeps its previous delay. Auction completion queues alternate FIFO
purchases/propositions, at most four operations or 5 ms per world tick. A single
operation is atomic and can still exceed the cooperative time budget.

TD11 adds `TW_WORK` summaries to perf.log using the existing diagnostic enable
switch and report interval. Timings are inclusive and nested; do not add parent
and child totals together. Fields include map/instance, count, total, mean,
histogram p95 bound, maximum and slowest GUID. Phases distinguish bot sessions,
teleport ACK/homebind recovery, activity scaling, memory telemetry, population
and individual maintenance, facing/location logging, auction mirroring,
auction purchases/propositions/cleanup, random-motion mutex wait, destination
selection and spline launch, targeted-motion wait/location, navmesh query
lookup, nearest walk polygon, random nav search and height lookup.

ExecutionWatch now restores enclosing phase/start/GUID on return. The old
`bot-maintenance` marker remained set during later auction work and could not
prove that the manager itself consumed the entire reported stall. New nested
markers distinguish those operations and identify movement lock/target waits.
Auction action and mirror locks use RAII to prevent a caught exception from
leaving the mutex permanently locked. This is preventative; no lock leak has
been demonstrated in the live run.

No database migration or population/config change is required. The candidate
must be tested with the user's chosen population and real cast/loot inputs;
build and synthetic tests alone do not establish a latency fix. The Fireball
animation report is part of that validation, not a reason to change spell
durations or globally discard elapsed simulation time.

Remove/disable temporary measurements only after the implicated code is fixed and the same workload shows improved action latency, stable population, and no regression in combat, loot, instances, transports, trainers, and bot following. Preserve ordinary crash/error logging and lightweight stall breadcrumbs. A successful build/unit test is not this live acceptance test.

## 2026-09-05 audit correction instrumentation impact

Stall follow-up adds one ordinary error message, `Playerbot travel search failed
for bot ...`, only when consuming an exceptional async result. It is not a
per-tick probe, has no new counter/timer/storage, and should remain as normal
error reporting. Each failed future is consumed once; repeated failed searches
can produce repeated errors and should be investigated, not silently suppressed.
Existing stall breadcrumbs remain diagnostic-only. The retained pending future
and scoped permit release are lifecycle corrections, not temporary diagnostics.
The historical stall has no captured process stack; passing regression tests
does not prove its exact cause or guarantee that another blocking path is absent.

No new runtime probes or log streams were added by the audit fixes. The generic
failed-action cache and redundant spell-capability cache were removed, including
their storage/pruning and failure-cache atomics. Existing telemetry field names
remain for compatibility but report zero for the retired caches. This is not a
disabled diagnostic hiding active cache work. The four old failed-action cache/
retry configuration settings are ignored; path-specific retry settings remain.

The new tests/audit collectors run outside the server and add no production tick
work. Existing ExecutionWatch clocks/atomics and other TD probes remain and still
require their own overhead/cleanup evaluation. The candidate has not been
profiled at 6,000 bots. See `docs/AUDIT_FIXES_2026-09-05.md` for remaining gates.

Aura/loot follow-up adds no runtime logging, counters or timed probes. Four
native aura-list slots per Unit and the corresponding native calculation hooks
are functional state, not temporary diagnostics. Skill-index lookup is gated
on a nonempty skill-cast aura list. Their total runtime/memory effect has not
been profiled. Source/DBC/DB audit outputs and fragment tests run externally.

## 2026-09-05 CMaNGOS bot behavior integration

Supersedes the retired-retry paragraph above: the existing retry config keys
now control a bounded CMaNGOS cache for autonomous NONCOMBAT Execute failures,
after native prerequisites/usefulness/possible checks. Combat, reactions,
high-priority actions, explicit packet/owner events, real-player AI and bots
following real players are excluded. Movement, resources, reset and transitions
invalidate it. Impossible predicates are never suppressed (that gauge is zero).

The existing failure/cache telemetry getters now return actual relaxed-atomic
counts, including expiry/eviction. No new log stream, per-action print or timer
was added. FailedActionRetryBase=0 or FailedActionRetryMax=0 disables caching;
empty caches skip key construction and pruning. Cache bounds default to 64
entries per engine and 30s TTL, with a default 2s maximum retry delay. State and
counters are functional retry/measurement overhead, not free when enabled.
This has not yet been profiled with the new build at 6,000 bots.

BotRetryIntegrationTest and BotTaxiIntegrationTest exercise extracted native
functions with deterministic stand-ins. Both suites passed Release and ASAN;
they are not a live route, encounter or per-class combat certification.

The subsequent RPG movement correction adds no logs, timers, permanent per-bot
cache or diagnostic counters. The occupancy tally is local to target selection
and replaces repeated scans; its lifetime ends with the call. BotRpgMovementTest
runs externally. Candidate inspection restores the temporary next-action value
so the existing debug command cannot leave proximity checks overridden.

## 2026-09-05 Southshore area behavior trace (temporary)

`AiPlayerbot.BehaviorTrace=1` enables `TW_BOT_BEHAVIOR` in the existing core
performance log. Map/X/Y/Radius select the area (default map 0, -800/-530,
200 yards; instance 0 only for enrolling a new sample). Sampled GUIDs continue
to be observed after leaving that area or changing maps/instances. This is
independent of EnableActionLog/BotLogFile.
It does not enable the old global per-bot action/aura files or console spam.

Limits are fixed: 12 GUID-only slots, 8 accepted lines per bot per second,
8,000 accepted lines per process and ten minutes from the first eligible event.
Slots not seen for 30 seconds can be replaced; named bots need not be chased.
One of the eight per-second slots is reserved for a periodic position/spline
sample (at most one every five seconds). Generic engine-action text is also
limited to one every five seconds per sampled bot. Other event records share
the remaining seven slots; the 8,000-line/ten-minute caps still apply.
An END marker records completion on the next eligible call. Each record has
a sequence and cumulative suppression count: this is sampled evidence, not a
complete event transcript. The limit is process-wide and starts over on restart.

Hooks: Engine terminal action messages, RPG selection/cancellation/next-action,
RPG approach rejection/movement results, and shared taxi activation rejection.
Snapshots include position, motion, combat/AFK/taxi flags, master GUID, RPG
target GUID/entry/coordinates, next RPG action, travel state/entry, path size,
next waypoint and final destination. No player account credentials are recorded.
September 6 adds an AI-owner entry hook for periodic progress, including during
taxi flight or action waits: monotonic tick, instance, enrollment-area flag,
level, group leader, travel purpose/goal, next leg type/entry, spline ID,
elapsed/duration/finalized state/endpoint, target lifetime and retry counts.
Spline timing is read only when the native `MoveSpline::Initialized()` check
passes. A freshly allocated or cleared spline is recorded with zero timing
and `spline_initialized=0`, not treated as a completed valid trip. A non-null
MoveSpline pointer alone does not satisfy Duration()'s storage precondition.
GUID + ordered ticks + goal/purpose changes let the log reader reconstruct
sampled journeys; gaps and the END marker must not be treated as arrivals.
Manual AI values are read on their existing owner; no action/trigger is run by
the trace and no entity pointer is stored across calls.

Overhead: disabled is a boolean gate (Engine also gates before calling); enabled
checks eligibility and a small mutex-protected 12-slot limiter. Retaining bots
outside the area means enabled calls outside the area also check that limiter;
unsampled remote bots cannot enroll. Only admitted
records read manual state/format/write. After completion an atomic gate prevents
further sampling work. Logging cost is not zero or yet benchmarked live.
To disable, set BehaviorTrace=0 and restart; removal sites are BotDiagnostics.h/
.cpp, PlayerbotAI.cpp, Engine.cpp, ChooseRpgTargetAction.cpp, MoveToRpgTargetAction.cpp,
RpgSubActions.cpp, MovementActions.cpp, PlayerbotAIConfig.h/.cpp and the template.
BoundedBotTrace.h and BoundedBotTraceTest are diagnostics-only support.
Do not remove the unrelated behavior fixes when retiring these hooks.

26/26 tests passed in the normal and ASAN builds, including caps, slot turnover,
rate limits, timeout and clock wrap. Native taxi/RPG fragment tests run with
no-op diagnostic hooks; full compilation checks their production wiring.
Live trace output and the underlying repeated-travel cause remain to validate.

### September 6: enabled-snapshot startup crash

The extended trace introduced an unchecked `MoveSpline::Duration()` read for
newly loaded bots before their first movement. Dump `crash_20260906_024603.dmp`
from executable SHA256 `02D7A8BA06B4657427B1AAD086880859E1C97C4673B5BEB3229AAB7A170EA8CD`
faulted at RVA `0x5e4e91`, inside TraceBehavior. The fault instruction reads
`[rax+rcx*4]` with both registers zero, matching the empty spline-length array
indexed by the native Duration() method. This was introduced by diagnostics,
not a user account-reset mistake or proof that the movement correction failed.

The caller now guards native initialization before any spline snapshot reads;
the shared movement API is unchanged. `BotTraceSnapshotTest` executes the
complete enabled trace body and native Duration() accessor with checked
stand-in storage. It failed before the guard, then passed for absent, fresh,
active, completed, cleared, and transferred bot snapshots, plus disabled and
ineligible admission. Earlier limiter/dispatch tests did not cover this enabled
snapshot boundary. Full realm startup remains a separate user-run validation.

## 2026-09-05 Southshore trace result and retirement

The bounded trace completed normally: 7,185 records were admitted and 17,771
were suppressed before the ten-minute cutoff. It repeatedly captured valid
Southshore travel paths reaching the flight-master position, followed by
`taxi_reject: no matching interactable flight master` and native travel-target
failure/cooldown. The production configuration is to return to
`AiPlayerbot.BehaviorTrace=0`; the compiled bounded facility remains dormant for
future targeted runs.

Taxi service discovery now uses the core's live
`Player::FindNearestInteractableNpcWithFlag` grid query at interaction time,
then verifies that NPC resolves to the requested source node. It no longer
depends on the generic cached `nearest npcs` AI value after a long route. Native
interaction, faction, learned-node, endpoint, cost and activation checks remain
in force.

A crash dump from the same run established a separate heap-corruption fault in
expired AI-value cleanup. The manager pass was erasing a bot's context map while
the map worker evaluated it. Cleanup is now requested atomically and executed
only inside that bot's serialized `UpdateAI` path. Named context maps also use
the same recursive-mutex protection as the established CMaNGOS implementation,
and predicate inspection plus erase is one locked transaction. This is a
functional safety correction, not temporary diagnostic overhead.

Release and AddressSanitizer architecture suites pass 26/26, and the complete
optimized Windows world server links successfully. Live 6,000-bot stability and
Southshore route behavior still require production observation; no server was
started by the build process.

## September 6: exact NPC-interaction rejection trace

The 02:56 startup's bounded sample ended at 03:08:17 with 2,768 records and
983,078 suppressed attempts. Of these, 85 records report no matching flight
master. The prior summary message alone cannot distinguish failed discovery,
native interaction rejection or a mismatched requested source node.

The next diagnostic build forwards the real UseTaxi path ID into TraceBehavior.
Only an admitted taxi-rejection record runs an additional 20-yard raw
flight-master search through Cell::VisitAllObjects (no grid loading). It reports
taxi_path, taxi_from, taxi_to, taxi_probe, npc_guid, npc_entry, npc_node,
npc_source_match, npc_distance, npc_alive, npc_combat, npc_flags,
npc_interactable and npc_reject. The probe includes dead/unavailable flagged
NPCs so rejection is observable. It uses the native CanInteractWithNPC predicate
with an optional const-string reason output; no copied eligibility rules,
mutation or NPC substitution occurs. Activation records retain path IDs but
do not probe the post-activation NPC state. Probe observations describe the
nearest flagged NPC at trace time, not the earlier cached candidate list.

Interpretation: npc_reject identifies the first native failure. An interactable
NPC with npc_source_match=0 indicates the nearby service is not the requested
source. An interactable matching NPC after a failed gameplay lookup points to
the discovery path. npc_missing means no flagged NPC was found within the probe
radius, not proof that the creature has no database spawn.

This retains BehaviorTrace's 12 slots, 8 records/bot/second, 8,000 records and
10-minute process cap. Formatting/scanning occurs after admission, never when
disabled or expired. Additional scan/format cost is bounded but unbenchmarked;
the optional native reason argument also adds unmeasured small branch/call
overhead for ordinary interaction checks. Disable with BehaviorTrace=0 at the
next coordinated restart. Removal sites: the taxiPath argument/calls,
DiagnosticFlightMasterCheck and DescribeTaxiInteraction in BotDiagnostics.cpp,
and the optional reason output in Player.h/Player.cpp. The tests identify the
added diagnostic contract; no functional flight or destination change is part
of this update.

Release architecture tests passed 32/32. NpcInteractionTraceTest covers every
native predicate exit, default/no-reason equivalence, 4,096 combined failure
states, unavailable/missing NPCs, source mismatch, both mock map containers,
range and malformed-path snapshots. BotTraceSnapshotTest verifies fresh-spline
safety and that disabled/expired/rate-rejected snapshots do not run the probe.
These two tests and BotTaxiIntegrationTest also passed AddressSanitizer.
The full optimized world executable and PDB linked successfully at local
05:41 on September 6. The formatted snapshot also passed the AddressSanitizer
recheck. No mangosd/realmd process was started. Deployment and the subsequent
live rejection capture remain pending the user's shutdown confirmation;
production files, configuration and database were not changed by this build.

Deployment follow-up: after the user confirmed shutdown, exclusively opened
and overwrote only the share's mangosd.exe/PDB and verified SHA-256 against the
tested local artifacts. EXE: F5FFFF3C165F792DF4405E9ADF7DC94ED72C5A98E3487A8D1FB42EC670859EC7.
PDB: CB7C167ABBED940506399F357102B9EC3C9FA6761D5143BC9F1CC389D968EE11.
Both production configs were hash-verified unchanged; BehaviorTrace remains 1
for the Southshore sample, bot count remains 6,000 and account deletion is off.
No DB writes or server start were performed. Runtime rejection evidence from
this new build is still pending the user's next startup.

### Live result and flight-cache correction

The 03:45:06 startup produced the needed evidence: interactable Darla at node
14 while bots request path 272 (native source 71/destination 5). The full
read-only audit found all 270 bundled flight edges using mismatched IDs; all
have unique current replacements and complete native geometry. See
BOT_TECH_INTEGRATION_2026-09-05.md for the source provenance and audit limits.

The functional startup refresh adds one bounded summary in TravelNode.cpp:
`Refreshed N bot taxi links from native data (C corrected cached IDs, I incomplete paths skipped)`.
With the audited, unchanged production data, expect N=270, C=270, I=0 on the
first and subsequent startups (SQL is intentionally not rewritten). This is
one startup graph pass, not a per-tick scan; wall-clock cost is unmeasured until
the next startup. The bounded BehaviorTrace remains unchanged for validation
of the actual flight activations and progress, then should be disabled at a
coordinated restart. Do not remove the functional startup refresh when removing
temporary diagnostics.

The new executable is SHA256
`655B9E4BCBD0D77ACAB08A3732479F15AC9FB087D7412CC36EBDBB10D8BA61C8`;
its matching PDB is
`7700575960D7F081DF4F04BF0C6DA59DA1F4A113B1187C6FFD2D4A27DA9B58B2`.
No mangosd/realmd process was started during building/tests. The user confirmed
shutdown before replacement; deployment verification is pending below.

Deployment completed after shutdown confirmation: replaced only mangosd.exe
and its matching PDB on `\\10.0.0.109\turtle`, with exclusive destination
handles and exact SHA-256 verification against the hashes above. The world
port was not listening. Both production config hashes remained unchanged;
no DB writes, bot resets, backups or server starts occurred. The final Release
suite passed 33/33, including the captured source-mismatch adapter case; both
taxi tests passed AddressSanitizer. Source indexes were regenerated without DB
refresh. The user's next startup/flight observation remains the live acceptance
step, not a completed gameplay validation.

Live acceptance follow-up, session `server_2026-09-06_04-21-25.log`: at
04:22:54 the native startup summary reports 270 refreshed links, 270 corrected
cached IDs, zero incomplete paths skipped. The user observed bot departures
from the Southshore flight master. The new-run bounded sample through 04:26:22
contains 524 behavior records, six accepted taxi activations and zero taxi
rejections. Paths 17 (14->6), 99 (14->7) and 101 (14->16) are represented.
Silnorion subsequently has taxi=0, spline_done=1 and position near Refuge Pointe;
Morence has taxi=0, spline_done=1 near Menethil. Melias shows advancing flight
time/position toward Ironforge. This verifies actual departures, progress and
two completed flight legs, not merely an activation return code. It does not
certify every route, all bot destinations or full-population crowd distribution.
Checks were read-only against production; the bounded trace remains unchanged.

## September 24 TD19: active non-player activation by reason (diagnostics only)

Question: runtime `selected_cells` showed `cells_active_nonplayers` at ~72-75%
of all selected cells on maps 0/1. TD19 attributes that pre-pass to the reason
an object is in `m_activeNonPlayers`, without changing activation, marking,
staggering or scheduling.

- Location: `Map::UpdateDiscoveredCells` active-object pre-pass, only for
  objects that actually call `MarkCellsAroundObject` (staggered skips remain
  `background_skipped`). Runs only while the architecture diagnostics frame is
  active (`TurtleDiagnostics::current`); otherwise the original call is taken.
- Reason precedence: viewer > spawnflag (DB `SPAWN_FLAG_ACTIVE`; GO row must
  match entry and map) > doorflag (`IsInfiniteGameObject`: door/flagstand/
  flagdrop) > largego (`IsLargeGameObject`) > creature_aoi (LARGE/GIGANTIC/
  INFINITE_AOI extra flags) > formation > summon (temporary summon or no DB
  spawn row) > other (script/SET_ACTIVEOBJECT, remaining GOs incl. transports).
- Per reason and cell pass: `objects`, `area_cells` (gross square from
  `CalculateCellArea` with `GetGridActivationDistance`, before dedupe) and
  `new_cells` (cells this object newly marked). One record per reason per pass,
  zeros included, so TW_DIAG `mean` is per pass and `n` is passes per window.
  `new_cells` depends on `std::set<WorldObject*>` pointer order for overlaps;
  its sum equals `cells_active_nonplayers`. Compare reasons by `area_cells`.
- Cost: one classification (at most two DB-spawn hash lookups) and one area
  calculation per marking active object per cell pass; included in
  `cell_select`. Removal: delete the TD19 entries listed in the table.
- Validation performed: header enum/name consistency compiled and checked
  standalone. Full server build, runtime output and gameplay are unverified.

## September 24 TD19b: spawnflag split (diagnostics only)

Question: TD19 showed `spawnflag` as the largest `cells_active_nonplayers`
source on map 1. TD19b splits only that reason; the eight TD19 reasons and the
TD19 spawnflag totals are recorded exactly as before, so TD19 windows remain
comparable.

- Same location, gate and objects as TD19 (only objects that call
  `MarkCellsAroundObject` while the diagnostics frame is active). No change to
  activation, `SPAWN_FLAG_ACTIVE` handling, staggering, scheduling or movement.
- Split per cell pass: `spawnflag_creature`, `spawnflag_go`,
  `spawnflag_creature_alive` (`Creature::IsAlive()`, i.e. death state ALIVE) and
  `spawnflag_creature_dead` (every other death state, e.g. corpse or waiting for
  respawn), each as `objects`, `area_cells` and `new_cells`.
- Identities (per pass, therefore also for per-window means):
  `spawnflag = spawnflag_creature + spawnflag_go` and
  `spawnflag_creature = spawnflag_creature_alive + spawnflag_creature_dead`.
  `new_cells` keeps TD19's order-dependent overlap attribution.
- Cost: one type/death-state check per spawnflag activator per cell pass,
  inside `cell_select`. Removal: delete the TD19b entries listed in the table.
- Validation performed: header enum/name consistency (all TD19 and TD19b
  names and contiguous groups) compiled and checked standalone. Full server
  build, runtime output and gameplay are unverified.

## September 24 active creature small radius (switch default off) + TD20 shadow

Functional change behind `MapUpdate.ActiveCreatureSmallRadius.Enable` (default
0) and `MapUpdate.ActiveCreatureSmallRadius.MinRadius` (default 40). With the
switch off, marking is byte-for-byte the previous path (same radius, same
`MarkCellsAroundObject` logic via the new radius overload).

- Scope: continent active-object pre-pass (`cmangosScheduling`) in
  `Map::UpdateDiscoveredCells`, creatures only. Game objects, players, bots,
  staggering, `critical`, activation, `SPAWN_FLAG_ACTIVE`, grid loading/crossing
  (`CreatureCellRelocation`), grid keep-alive (`ActiveObjectsNearGrid`, unload
  locks) and movement are untouched.
- Eligibility (`EvaluateActiveCreatureSmallRadius`, first failing test is the
  verdict): alive; not in combat and not casting; no viewers, transport, pet/
  totem/owner/charmer, and no own controlled units (pet, minipet, guardians,
  totems, charm); `DescribeBackgroundCreature` script reasons none and not a
  creature-linking trigger; current movement idle, random, or waypoint whose
  running path (`WaypointMovementGenerator::GetLoadedPath`, new read-only
  accessor) has no node with `script_id`. Unknown/missing path is ineligible.
- Radius: max(MinRadius, MaxCreaturesAttackRadius * Rate.Creature.Aggro,
  CreatureFamilyAssistanceRadius, CreatureFamilyFleeAssistanceRadius, template
  call_for_help_range, template detection_range), capped at the object's
  current GridActivationDistance. Combat immediately restores the full area.
- TD20 shadow metrics (only while diagnostics are active; one record per cell
  pass, zeros included): verdict counts (`eligible` + six `ineligible_*`),
  `full_area_cells` and `small_area_cells` (gross squares for eligible
  creatures), `saved_area_cells` (difference) and `applied` (0 while off).
  `new_cells` savings cannot be computed without marking; compare TD19
  `new_cells` before/after enabling instead. TD19 `area_cells` now reflects the
  radius actually used (identical to before while the switch is off).
- Cost: with diagnostics on, one eligibility test (including one
  `DescribeBackgroundCreature`) per marking active creature per cell pass,
  inside `cell_select`. With diagnostics and switch both off: none.
- Validation performed: header enum/name consistency compiled and checked
  standalone. Full server build, runtime output and gameplay are unverified; the
  switch has not been enabled.

## September 27 transport deck placement v3-combined: `TRANSPORT_PLACE_DIAG` (temporary)

- Source: `modules/mod-playerbots/src/playerbot/WorldPosition.cpp`,
  `kTransportPlaceDiag` / `LogTransportPlacement()` in the anonymous namespace
  above `RandomPointOnTrans`. Teleport boarding only (walk-on path mode logs
  nothing).
- Output (`sLog.outError`): one line per teleport-boarding placement with
  `result=full|relaxed|none`, transport entry/displayId, chosen local
  (transport-relative) and world position, footprint radius, floor-sample
  count, min/max sample height relative to the candidate floor, largest
  ring-to-ring step, candidate `source=navmesh|square` (transport model
  navmesh or the old random square), and per-reason reject counts for that
  call (`nocenter, margin, hole, raised, lowered, step, headroom, wall,
  navpoint, navwall`).
- The 1-yard tier reuses the full search's candidates. The counters include
  both tiers. `navwall` counts candidates that fail even the 1-yard navmesh
  margin. `tries` counts sampled candidates.
- Volume: `full`/`relaxed` once per selected placement. `none` is limited to
  one line per second server-wide. `BoardTransport` records attachment.
- Cost: string formatting only when a line is emitted; no extra raycasts.
- Purpose: confirm zeppelin placements (e.g. Booseankie on the stairwell/cabin
  edge) are rejected and that boat boarding does not start returning `none`.
- Removal: set `kTransportPlaceDiag = false` or delete `LogTransportPlacement`
  and its three call sites once placement is accepted. The placement checks
  themselves are not diagnostics and stay.
- Validation: the placement block was syntax-checked standalone against stubs.
  Full server build, runtime output and gameplay are unverified.

## September 28 flightpath: `TAXI_ROUTE_DIAG` (temporary, kept)

- Source: `src/game/Handlers/TaxiHandler.cpp`,
  `WorldSession::HandleActivateTaxiExpressOpcode`, the block marked
  "TEMPORARY flightpath diagnostics" before the
  `OnBeforeActivateTaxiExpress` hook.
- Output (`sLog.outString`): one line per CMSG_ACTIVATETAXIEXPRESS with
  player, guid, node count, client-computed cost and the exact node chain the
  client sent (before any mod-flightpath-overrides rewrite).
- Volume/cost: one line per express flight request; string building only.
- Purpose: find the client chain of a route that should get a
  `flightpath_route_override` row.
- Removal: delete that block once no more route rewrites are being set up.
  Not diagnostics (they stay): the module's `TAXI_ROUTE_OVERRIDE` and
  `TAXI_JOIN_WAYPOINTS` lines, which log each applied rewrite / waypoint set.

## Party stall: `TW_PARTY_STALL` (opt-in, kept)

- Source: `modules/mod-playerbots/src/playerbot/BotDiagnostics.cpp`, hooked from
  `PlayerbotAI::UpdateAI`, `PlayerbotAI::DoNextAction`,
  `PlayerbotAI::~PlayerbotAI` and `Engine::ListenAndExecute` only.
  `PartyStallFrame` is constructed only after `updateExecutionMutex` is held,
  so its destructor observes the group before that lock is released. A failed
  `try_to_lock` only stamps an already owned slot from the guid; it does not
  read AI or group state and does not construct the frame.
- Config: `AiPlayerbot.PartyStallTrace` (default 0). While off, each hook is
  one bool test. No `EnableActionLog`, no per-bot file, no database write.
- Output (`sLog.outString`): one `TW_PARTY_STALL` line per watched party bot,
  at most once per 10 seconds, and at most 4 lines per second server-wide.
  Only bots in a group with a real player are watched. The real player's own
  update copies member guids and reads the atomic snapshot; it does not call
  `GetBotAI` on those members.
- Gates: `no_update`, `lock`, `transition`, `reaction`, `delay`, `cast`,
  `internal`. `cast` is recorded and never alerted. A countdown delay, an
  in-progress area-trigger move, a successful heal/buff/cure/resurrect,
  follow, chase or another non-idle generator that has moved at least a yard
  since the last such sample, a melee timer that is still changing, and a
  bot standing within 20 yards while neither it nor its combat engine is
  engaged are not alerted. A follow or chase generator that does not gain
  that yard does not refresh those clocks. Executing follow does not either.
  Idle displacement does not refresh them.
- Removal: leave `AiPlayerbot.PartyStallTrace = 0`, or delete
  `PartyStallFrame` / `PartyStallPublish` / `PartyStallNoteAction` /
  `PartyStallNoteTick` / `PartyStallNoteLock` / `PartyStallRelease` and their call sites.
  This does not change AI decisions, movement, strategies, or persistence.
- Validation: not compiled in this change. Runtime output and gameplay are
  unverified until a `-j 8` build is approved.

## Smooth-path stall fallback: `SMOOTH_STALL_FALLBACK_20261014` (behaviour change + log line)

- Source: `src/game/Maps/PathFinder.cpp` / `PathFinder.h`
  (`PathInfo::findSmoothPath`, `PathInfo::BuildPointPath`,
  `PathInfo::BuildStraightPathFallback`, member `m_smoothPathStalled`).
  Originals kept as `PathFinder.{cpp,h}.before-smooth-stall-fallback-20261014`.
- Cause it addresses: at some tile seams (`0011844`/`0011843` y=-6400, Camp
  Mojache `0014031` x=-4266.67 and y=0) `findSmoothPath()` stops making
  progress (portal corner skipped within SLOP / multi-layer external links),
  fills 256 points and returns `DT_FAILURE`, so the route became NOPATH.
- Detection (observe only): stagnation (8 consecutive iterations moving
  < 0.05 yd) or repetition (same poly and position within 0.05 yd seen twice in
  the last 8 iterations). It does not change the smoothing loop itself.
- Fallback: only when the smooth path failed (`pointCount < 2` or failed status)
  AND a stall was detected AND `m_useStraightPath` is off. Uses the existing
  poly corridor: every poly valid, GROUND type, passes the corridor filter,
  consecutive polys linked; `findStraightPath` without off-mesh corners and all
  corners on the corridor. Points are sampled on the corridor surface (probe
  0.5 yd, emitted every 4 yd, at corners and around height changes > half
  `walkableClimb`). Rejected when a polygon-boundary height jump exceeds
  2 x tile `walkableClimb` (Detour's own seam-link tolerance) or the point
  limit is exceeded. Holds the navmesh read scope (`acquireRead`) while it
  reads tile/poly pointers. Otherwise the old NOPATH result is kept.
- Log: one `DETAIL_LOG` line per use: `PathFinder: smooth path stalled for
  <name>, using corridor fallback path (...)`. Visible only at detail log
  level; the fallback is never silent at that level.
- Volume/cost: offline 132 of 26,244 test routes (0.5 %) used it; about
  +0.3 ms per such route. No cost on other routes (one bool test).
- Offline validation (copies of 0014031/0011844/Karo/Muckgill tiles): 26,112
  non-fallback routes byte-identical; all height steps > walkableClimb on
  fallback paths lie on existing Detour tile-seam links (max +2.38 / -3.49 yd);
  normal smooth paths cross the same seams with up to +5.52 yd.
- Removal: restore the `.before-smooth-stall-fallback-20261014` files, or
  remove the `BuildStraightPathFallback()` call in `BuildPointPath()` (the
  detection then only sets the flag).
- Validation status: `PathFinder.cpp` compiled offline with the game target's
  flags (ACE/MySQL headers stubbed). The full `-j 8` server build and gameplay
  are not verified yet.

## Quest turn-in apply: `[TravelApply]` and `[TravelMove]` (log only)

- Source: `QuestLevelingDiag.cpp`, called from `ChooseTravelTargetAction`,
  `MoveToTravelTargetAction::isUseful` and the empty travel-node return in
  `MovementAction::MoveTo`. `TravelTurnInDiag.h` only names reasons and
  throttle slots.
- Output (`LOG_BOT_DIAG` / `botdiag.log`): `[TravelApply]` when a quest search
  fails to apply a target, and again when a QuestTaker is applied.
  `[TravelMove]` when that applied target is then refused. Ravanne guid 970
  and Malurith guid 2190 only. One line per reason per bot per 10 seconds.
- Apply reasons: `ok`, `empty`, `moved`, `can_turn_in`, `hostile`,
  `inactive_other`, `enemy_zone`, `area_level`, `none`, `not_taker`.
  `active=1` means `IsActive` was true. Move reasons: `follow`, `stay`,
  `wander`, `guard` (joined when more than one is set), `loot_pending`,
  `loot`, `free_move`, `empty_path`. Each line includes `dist`. `empty_path`
  also includes `cutoff`.
- The return values, strategy checks, path stop and travel priorities are
  unchanged. A non-QuestTaker target produces no `[TravelMove]`.
- Removal: delete `LogTravelApply`, `LogTravelMove`, `LogTravelMoveTarget`
  and their call sites. Leave `LogTakerInactive` as it was.
- Validation: `node tests/TravelTurnInDiagTest.js` passed. Not compiled and
  not installed. Runtime output is unverified until the server is rebuilt.

## Trainer purchase rows: `bot_trainer_spells.csv` (log only)

- Source: `TrainerAction::Learn` only, after the existing gold check and after
  each `learnSpell(..., false)` that actually runs. Selecting a trainer
  destination does not write a row. Other spell paths are unchanged.
- Output (`LogsDir/bot_trainer_spells.csv`, append, existing `log()` mutex):
  one `TRAINER` row per executed learn. `transactionId` is shared by the
  spells of one `Learn()` call. `paidCopper` is the single `ModifyMoney`
  amount and is stored on the first row of that transaction only; later rows
  of the same id are 0. `knownAfter` is `HasSpell` immediately after the call.
  `botGuid` is the low GUID used by `character_spell`.
- The previous `bot_events.csv` `TrainerAction` line stays. It still records
  the teaching spell, not the learned spell.
- Removal: delete `LogTrainerSpellLearn` and the `noteLearned` calls.
- Validation: not installed. Runtime output is unverified until the server
  is rebuilt and a bot buys a spell.

## TESTBOT wave inflow: `PLAYERBOT_TESTBOT_WAVE*` (operational log, kept)

- Source: `RandomPlayerbotMgr::LoadTestbotWaves`, `UpdateTestbotWaves` and the
  wave drain in `UpdateAIInternal`. Nothing is logged while
  `AiPlayerbot.TestbotWaveEnabled = 0`.
- Output (server log): `PLAYERBOT_TESTBOT_WAVE_CONFIG` at config load;
  `PLAYERBOT_TESTBOT_WAVE_LOAD` once per run (summary plus one line per wave);
  `PLAYERBOT_TESTBOT_WAVE_RELEASE` per opened wave;
  `PLAYERBOT_TESTBOT_WAVE_DRAIN` per drain batch; `PLAYERBOT_TESTBOT_WAVE`
  status at `AiPlayerbot.PopulationLogInterval` (0 = off).
- Overhead: the status line is formatting only. The counters it reports come
  from the scheduler's own 5-second walk over online bots, which runs whenever
  the scheduler is on.
- Validation: `TestbotWaveScheduleTest` covers the pure decisions. Not
  compiled, not installed; runtime output is unverified.

## November 15 chest lock trace: `GO_LOOT_LOCK_DIAG_20261115` (temporary)

Configure these keys in the worldserver's `mangosd.conf` before starting a
diagnostic run:

```ini
GoLootLockDiag.Enable = 1
GoLootLockDiag.Entry = 3290
GoLootLockDiag.File = "go-loot-lock.log"
GoLootLockDiag.Seconds = 600
GoLootLockDiag.MaxLines = 500
```

The template defaults to disabled. The filename is relative to `LogsDir` and
uses normal logfile rotation. On the Linux installation with `LogsDir` set to
`/home/hans/tortoise-server/logs`, the default output is
`/home/hans/tortoise-server/logs/go-loot-lock.log`. Start the reproduction
promptly. The window begins on the first event that matches the entry, which
can occur before Lixily logs in. Duration is clamped to 1–3600 seconds and the
cap to 10–20000 lines per process. Ten percent each is reserved for bot and
real-player denial snapshots. The remaining budget covers lifecycle history.
No character or spawn GUID filter is needed to watch all ten sacks.

- Find Lixily's `deny_registered_looter` or `deny_in_use_flag` row. It records
  the exact check, the live flags and both states, the complete actor and GO
  GUIDs, DB spawn, group exception and up to 40 registered holders. Compare
  each holder's current loot GUID, version and interaction range. `map_local=0`
  means the GUID could not be resolved as an in-world player on this map.
  `deny_inactive_chest` covers a chest outside the ready/activated states.
- Follow the holder and object by full GUIDs and the response/window version.
  `response`, `registered`, `queue_added`, `queue_delivered`, `trigger_fired`,
  `store_begin` and native release are separate events. A gap establishes the
  last observed stage while the history budget is still available. A pending
  expiry or open-start row reports the bot's then-current version. The
  response assigns the version used by the window. `store_requests` counts
  calls to the native store handler. `store_native_success` confirms storage.
  Ordinary consumables handled by `CONSUMABLE_GO_LIFECYCLE_FIX_20261116` show
  `queue_delivered_owner`, followed by storage and `store_release_owner`
  when that context is current. `release_consumable` reports whether this
  closed the last window. This route uses the player-update hook and has no
  strategy trigger event.
- Chest samples run at most once per 30 seconds per matching spawn. State,
  claim and idle transitions also report when they change. A denial snapshot
  does not rerun the claim logic. `last_claim_bits` is the last observed claim
  state, with bit 0 for takeable and bit 1 for group-held. Value 4 means no
  claim sample is available for that state. Use `unix_ms` across stages.

When disabled, hot paths use a cached entry check. Detailed snapshots only
walk GUIDs already registered on a matching object using its owning map.
Bot enqueue logs use the existing packet and the recipient GUID. File I/O is
bounded and denial snapshots reserve their own budget. Under a heavy workload,
history can reach its cap before a denial. Use a larger bounded cap or a
shorter reproduction window if the needed history is missing.

After capture, set `GoLootLockDiag.Enable = 0` for the next run. To remove
the instrumentation, remove `src/game/GoLootLockDiag.h`, its trace-only
call sites, the `TraceLootLock` method and its two sampling members,
`LOG_GO_LOOT_LOCK_DIAG`, the logging/config keys, the diagnostic test and
this section. Remove the optional logfile default parameter if no other
caller uses it. Preserve the adjacent native release, validation, versioning,
and restock code marked `BOT_LOOT_LIFECYCLE_FIX_20261115`.

## October 21 chest despawn: `[GO_LOOT_DIAG]` (temporary)

- Source: `src/game/Handlers/LootHandler.cpp` (`WorldSession::DoLootRelease`)
  and `src/game/Objects/GameObject.cpp` (`GameObject::Update`, only the
  `GO_JUST_DEACTIVATED` case). File-local entry filters; no shared header.
- Watched entries only: Trash `3000227`, `3000228`, `3000229` and Coalpile
  `2020063`. Every other gameobject takes the same path as before, plus one
  entry compare on a gameobject loot release and one entry compare when a
  gameobject is already in `GO_JUST_DEACTIVATED`.
- Output (`sLog.outString`): one `release` line per loot release of a watched
  object. `gold`, `unlootedCount` and `isLooted` are the values before
  `loot.clear()`. One `deactivate` line per processing of
  `GO_JUST_DEACTIVATED` for a watched object, including `respawnTime` before
  and after, `spawnedByDefault`, `isSpawned`, and whether
  `UpdateObjectVisibility()` ran (`visibilityUpdate`). `exit` names the
  existing branch (`chest_restock`, `spell_owner_keep`, `spell_owner_delete`,
  `no_respawn_delay`, `despawn_wait_respawn`). The deactivate line is emitted
  before `JustDespawnedWaitingRespawn()`, which may delete a pooled object.
- `GameObject::Update` does not log while the object stays in `GO_READY`.
  The chest idle timer logs one `idle` line only when the stamp starts,
  is reset, or expires (`event=start|reset|expire`). A reset names `takeable`
  or `group`. Fields: `personal`, `unlootedCount`, `takeable`, `groupHeld`,
  `idleSince`. No line while the stamp stays unchanged.
- Release lines also carry `player`, `playerGuid` (the releaser, a real player
  such as Lixily included), `idleSince`, `takeable` (the open window still has
  something that player can take) and `timeout`. Deactivate lines carry
  `player`, `playerGuid`, `timeout` (1 when the abandoned-loot timer fired)
  and `idleSince` (the stamp copied before it is cleared). An empty window
  does not reset that stamp. A group member who still needs the quest item
  but does not have it in their loot view does not hold the timer either.
  A visible item, gold, or an open non-quest roll still does.
- `Loot::ReleaseUnclaimableLoot` runs for non-vein chests on open, on release,
  and in the `GO_ACTIVATED` chest update. An online owner who no longer
  qualifies loses that quest count before `isLooted()` is checked, so an empty
  window with no remaining claim deactivates on that release. A player who
  still qualifies, including one who is offline, keeps the count and the
  300s timeout.
- Removal: delete the anonymous helpers (`IsGoLootDiagEntry`, `LogGoLootIdle`) and the `goLootDiag` / `LogGoLootIdle` call sites.
- Validation: not compiled, not installed, server not started. Runtime output
  and gameplay are unverified. No SQL or database change.

## Start quest dry run: `[StartQuestDry]` (log only, temporary)

- Source: `StartQuestDryRun.h`, called from `PlayerbotAI::UpdateAI` when
  `GetZoneId()` changes. TESTBOT accounts only.
- A quest is listed when it is incomplete or failed, its positive
  `ZoneOrSort` is the creation zone or unset, and every creature and
  gameobject giver spawn lies in that zone. The creation zone is
  `PlayerInfo.areaId` resolved through `AreaEntry` (`Id` when it is a zone,
  otherwise `ZoneId`). Nothing is abandoned.
- Output (`LOG_BOT_DIAG` / `botdiag.log`): one line per quest,
  `bot`, `quest`, `leftZone`. Rejections are counted, not used to change
  selection, and flushed at most once a minute as
  `[StartQuestDry] reject=<reason> n=<count>`. Reasons: `zone_change`,
  `not_testbot`, `no_createinfo`, `no_start_area`, `still_home`,
  `quest_not_open`, `quest_other_zone`, `no_giver`, `no_spawn`,
  `giver_other_zone`, `listed`.
- Removal: delete `StartQuestDryRun.h` and the `OnZone` call.
- Validation: not compiled, not installed, server not restarted.

## Item 80155 inventory gap: `[Item80155]` (log only, temporary)

- Source: `Player::_LoadInventory` when a row cannot be placed, and
  `Player::_SaveInventory` when a queued item is no longer in its slot.
- Only item entry 80155. One `sLog.outError` line per event in `errors.log`:
  `load_unplaced` or `save_missing`, plus player GUID, item GUID, entry and
  stack count. Inventory, mail and quest status are unchanged.
- Removal: delete both `sLog.outError("[Item80155]` calls.
- Validation: not compiled, not installed, server not restarted.

## Quest probe: `[QuestProbe]` (log only, temporary)

- Source: `QuestProbeDiag.h`, called from `setNewTarget`, `MoveToTravelTarget`
  when the move retry reaches cooldown, `TravelTarget::CheckStatus` when a
  quest gameobject is down, `NoteWorkEnd` when that object times out,
  `RpgItemAction` when no quest item is used, `TalkToQuestGiverAction` when
  `CanRewardQuest` fails, and the quest credit / failed-timer actions.
- Quests: 5441, 60050, 80120, 3364. A TESTBOT account only
  (`PopulationOfAccountId`). `GetQuestId` is read only after a
  `QuestTravelDestination` cast. Other bots and other quests return before
  that lookup.
- Output (`LOG_BOT_DIAG` / `botdiag.log`): one `[QuestProbe]` line per
  quest and reason, at most once a minute, with the count since the previous
  line and the latest sample (`lastGuid`, `dist`, `entry`, `have`, `need`,
  `slot`, `bank`, `status`, `action`). Reasons: `target_left` (a different destination took over),
  `remembered`, `resumed`, `recovery_blocked`, `move_stop`, `go_down`,
  `go_timeout`, `item_attempt`, `item_success`, `item_fail`, `turn_in_fail`,
  `timer_fail`, `credit`. `turn_in_fail` records the first `CanRewardQuest`
  refusal: `action` is `challenge`, `autocomplete`, `not_complete`,
  `rewarded`, `deliver_bag` or `money`. For `deliver_bag`, `entry` is the
  required item, `have` the bag count, `need` the required count, `slot` the
  quest counter, `bank` the bank-only count and `status` the quest status.
  `item_attempt` is the cast itself.
  Resuming the same destination does not write `target_left`. No line per AI tick.
- Travel, movement, item use, loot and turn-in behaviour are unchanged.
- Removal: delete `QuestProbeDiag.h` and every `quest_probe::Note` call.
- Validation: not compiled, not installed, server not restarted. Runtime
  output is unverified. No SQL change.

## Undercity NO_ROUTE: `[UcNoRoute]` (temporary, 2026-11-08)

- Gate: existing `AiPlayerbot.OrganicQuestDiag`; only its organic TESTBOTs,
  map 0, start within +/-3 yards on each axis of (1628.3, 198.1, -40.6).
  One line in `botdiag.log` per failed `getFullPath` node route, at most once
  per GUID per 60 seconds. Successful routes emit nothing and do not consume
  the quota. The existing OrganicQuestDiag NO_ROUTE log is unchanged.
- `decisions` lists at most five start candidates (name, position, distance),
  each attempted start/end pair and graph/start-connection/end-connection
  failure. A candidate may remain untested when an end connection fails first;
  do not interpret that as a rejected start. `graph_route_empty` includes
  existing graph eligibility/safety/cost rejection; it does not prove the
  absence of a graph edge. Pair positions disambiguate equal node names.
- `detail` observes the existing native calculate calls: returned bool, numeric
  PathType, point count, start/end poly refs, 3-yard poly height rejection,
  Detour findPath status, corridor completion and smooth point-path result.
  Endpoint checks report XY and Z distances and their native limits.
  `snap` records the existing NoRouteFix outcome; `snap_los` and
  `native_collision`/`swim_collision` record existing map collision checks
  (including vmap/dynamic geometry), not additional visibility probes.
  `collision_checks=0` means none of these checks ran, not that LOS is clear.
  `swim_guard` reports the existing terrain guard; no speculative vmap or
  height queries are performed. Native lookup `ref=0` means no usable poly;
  no inferred mesh-generation cause is reported.
- Capture is thread-local and scoped to the synchronous request, with previous
  scope restored on every return. It retains no Unit, query or polygon objects.
  The synchronized limiter holds at most 8192 GUIDs; new GUIDs are refused when
  full, never evicting an entry to bypass its quota. Each of the decisions and
  detail buffers stops after 12 KB (+ one bounded 511-character record);
  `truncated=1` explicitly marks incomplete observations. Candidate decisions
  have a separate buffer so verbose native steps cannot hide them. No worker,
  retry, motion, route result or fallback changes. No new DB/config setting.
- Removal/disable: set OrganicQuestDiag=0 through the normal config lifecycle;
  remove UcRouteDiag.h and `uc_route_diag` / `ucDiag` / `ucCapture` observation
  blocks in TravelNode.cpp, WorldPosition.cpp and PathFinder.cpp. Restore the
  original ignored calculate result and inline collision predicates if removing.
- Validation: source/diff review only; not compiled, installed or live-tested.
  Server not restarted. Buffer truncation and live output remain unverified.

## 2026-11-11 sampled party search CPU diagnostic

- `AiPlayerbot.PartySearchDiag` defaults to `0`. With this flag and
  `AiPlayerbot.AiBatchProfileEnabled` enabled, the two target values `friendly
  unit without aura` and `party member to dispel` sample about 1 in 256 BG
  recalculations. Sampling uses private thread-local state. Each sampled
  recalculation writes one `PARTY_SEARCH_DIAG` record to the performance log.
  No live configuration has been changed for this diagnostic.
- Group refs include self and skipped entries. Group GUIDs are the entries
  retained by the existing filter. `nearby_guids` is the returned list size and
  `nearby_used` counts appended entries. `candidate_guids` includes duplicates
  and unresolved GUIDs. `classified` counts the resolved candidates passed to
  role classification. Player, pet and RPG checks count predicate calls.
- Each phase reports call counts and inclusive thread CPU nanoseconds.
  `nearby_scan` measures the grid visit on a cache refresh. `contains` is the
  PlayerbotAI call and `engine_contains` counts its Engine calls. Talent fallback
  is recorded separately, including how many calls are for candidates under
  level 10. Aura-holder totals describe the units scanned and are not a count of
  effects visited. Phase timings can overlap. Use `cpu_ok=1` for CPU analysis.
- Outside a sample the hooks have a flag or thread-local check and take no
  CPU timestamps. Inside a sample each timed call takes two thread CPU readings.
  These add overhead to the inclusive timings, especially for short calls.
  Formatting and logging happen after the sample timer and still cost time in
  the outer BG profiler. No shared aggregation, GUID history, or extra search
  is performed. Overhead has not been benchmarked.
- Disable by setting `AiPlayerbot.PartySearchDiag=0` through the normal config
  lifecycle. Remove `PartySearchDiag.h` and the `party_search_diag` hooks in
  `PlayerbotAIConfig.cpp`, `PlayerbotAI.cpp`, `Engine.cpp`, `PartyMemberValue.cpp`,
  `PartyMemberToDispel.cpp`, `PartyMemberWithoutAuraValue.cpp` and
  `NearestFriendlyPlayersValue.cpp` after collecting the matched windows.

## 2026-11-12 possible-targets scan overlap

- `AiPlayerbot.PossibleTargetsScanDiag` defaults to `0`. With it and
  `AiPlayerbot.AiBatchProfileEnabled` enabled, the joined BG batch profiler
  emits `AI_BG_TARGET_SCAN` in `perf.log` on the existing per-map/instance
  minute window, one record per variant with work. This includes inline BG
  batches. `plain` and `no_los` have no qualifier. `qualified` includes any
  nonempty qualifier on the same value, including the attackers scan.
- `scans` counts completed `Calculate()` calls, each of which performs one
  native scan. `calc_us` is total wall time from before qualifier parsing
  through result construction, including observation overhead. `scan_us`
  covers `FindPossibleTargets`. `validation_us` covers the subsequent
  filter and GUID materialization, including the no-validation variant.
  `raw_candidates` sums the native scan's output sizes before that step.
- `first` and `repeat` use the full bot GUID and exact float radius bits in
  the existing thread-local memo epoch, across the three variants.
  Each entry retains the first scan's candidate count and 64-bit fingerprint
  of full GUIDs in native list order, including duplicates. `repeat_match`
  counts repeats that match both fields. `repeat_mismatch` counts the others.
  Their sum equals `repeat`. `repeat_scan_us` sums scan wall time for all
  repeats, and `mismatch_scan_us` is the subset for mismatches. Both are
  attributed to the variant of the repeated scan.
  A nested decision uses a fresh epoch, as does a resumed outer decision.
  Action execution closes the window. `outside_window` covers closed
  windows, including disabled `EngineValueMemo`, or a changed epoch across
  the scan. `overflow` counts unclassified new keys after 32 distinct keys
  in an epoch. Known keys can still match. The sum of these four counts
  (`first`, `repeat`, `outside_window`, `overflow`) equals `scans`.
- The difference `sum(repeat_scan_us) - sum(mismatch_scan_us)` estimates
  scan wall time for matching repeats, up to the output's microsecond
  rounding. A mismatch falsifies equivalence for that sample. A match is
  weaker evidence because hash collisions are possible and the same ordered
  GUID list can conceal changes to world state within the epoch.
- `AiPlayerbot.EngineValueMemo` already defaults to `1`. Leave its existing
  setting in place for this diagnostic. With it disabled, scans still have
  timings and candidate counts and are classified under `outside_window`.
- With the switch off, a value calculation checks the flag and takes no
  diagnostic timestamps or key lookups. When enabled, each calculation
  reads five wall timestamps and searches a bounded thread-local key table.
  The fingerprint adds one linear pass over the already collected list, a
  GUID read, XOR and multiply per candidate, and two 64-bit fields per entry
  (512 extra bytes per initialized thread-local table). There are no extra
  timestamps, per-unit timers, allocations, or grid visits for fingerprints.
  Fingerprinting is inside `calc_us` and outside `scan_us` and
  `validation_us`. Minute totals merge after the existing batch join.
  This is a source-level overhead estimate. Runtime cost is unmeasured.
- Disable with `AiPlayerbot.PossibleTargetsScanDiag = 0` through the usual
  config lifecycle. For removal, delete the switch and the target-scan
  instrumentation in `PossibleTargetsValue.cpp`, `AiValueMemo.h`,
  `BgAiMeasure.h`, `PlayerbotAIConfig.cpp`, `aiplayerbot.conf.dist.in`,
  and `Map.cpp`.
  Source review only. No build, deployment or live validation was performed.

## Minimal-mode queue iterations in AI_ENGINE_COST_DIAG

- `execs_minimal` counts regular `Engine::DoNextAction` calls that reach
  the existing diagnostic scope with minimal mode enabled. It includes
  calls that execute no action.
- `minimal_spin_iters` is a theoretical count of **additional** queue
  iterations after the highest basket below relevance 100 is encountered
  in minimal mode. The encounter iteration already ran. The old loop
  continued while `++iterations <= iterationsPerTick`, so each exit adds
  `max(0, iterationsPerTick - iterations)` to the existing minute total.
  It assumes the queue and admission state would have stayed the same.
  No extra iterations are executed or timed.
- Both counters use the existing population and foreground/background
  buckets and the `AiPlayerbot.EngineCostDiag` switch. There are no new log
  lines or clocks. Disable that switch to stop collecting the counters.
  To remove the counters, drop their fields, updates and log fields from
  `AiEngineCostDiag.h` and their call-site inputs from `Engine.cpp`.

## 2026-11-15 creature quest WORK exhaustion

- `spot_empty`, `spot_tapped` and `target_unusable` appear in the existing
  quest travel status diagnostic when an owning bot leaves creature WORK.
  The existing focus-bot filter controls output. No per-tick log is added.
- The reason is scoped through `TravelStatusReason` in `TravelTarget::CheckStatus`.
  Remove that annotation to drop these labels without changing recovery.

## 2026-11-18 movement unstuck / travel search ownership

- No diagnostics, counters, logging, polling loops or fallback movement were
  added. The existing movement-stuck action checks PREPARE before RouteSafety,
  then uses the existing zero-time `IsTravelSearchPending` check for invalidated
  workers. PREPARE short-circuits that check. No new timer or persistent state.
- Position unchanged duration is not the age of a PREPARE request. Neither
  supplied debug snapshot exposes the worker stack or future readiness.
- Investigation, reproduction and unverified live behavior are recorded in
  `doc/UNSTUCK_TRAVEL_SEARCH_FIX_20261118.md`.

## 2026-11-22 quest-item summon-to-kill handoff

Related follow-up: `TRAVEL_LIFECYCLE_20261122`, documented below, releases
finished objectives and maintains travel state before competing actions.

- Marker `QUEST_ITEM_KILL_HANDOFF_20261122`. Existing `[QuestItemUse]`
  attempt/cast reasons remain. New `event=combat` has
  `stage=observed/selected/attack/rejected`, reason, full target GUID, entry,
  alive/health, distance, `no_aggro`, native `attackable`, foreign `tapped`,
  and raw kill `have/need/req_spell`. Observed means the kill-first query found
  a free live objective; it does not assert a verified summoner GUID.
  Attack means the existing AttackAction returned `attack_started` or
  `attack_refused`; it does not assert damage or a kill. Rejections are only
  sampled when `grind_target.csv` is enabled in the existing bot log list.
- A timestamp per bot/quest/objective/stage throttles combat lines to one per
  15 seconds (`kWaitLogSeconds`). Four `time_t` fields were added to the
  existing `Attempt`; they are diagnostic only, never consulted for decisions.
  The existing use-memory mutex covers their access. No Unit/Player pointers
  persist. Group quest status reads use `ForEachNearMember` on the owning map;
  the log identifies the observing bot and does not sum member counters.
- `event=credit ... target=... entry=... have=... need=...
  objective_open=... source=native_packet` comes from the existing
  `QuestUpdateAddKillAction` handling `SMSG_QUESTUPDATE_ADD_KILL` for a resolved
  indirect kill. It records the packet after native counter mutation, never
  awards credit. Packets can be handled after quest completion/travel changes.
  No `outcome=progress` attempt line is promised after completion, since the
  now-closed trigger intentionally stops invoking the item action.
- Output uses existing `LOG_BOT_DIAG` / `BotDiagLogFile`; an empty filename
  disables file output, not probe computation. Cost: bounded quest-log reads
  for the bot and near members at observed/selected/attack points (and rejected
  candidates only with grind CSV logging); matching indirect objectives take
  one mutex/hash/timestamp check. Only accepted samples format the detail.
  Four extra timestamps per existing attempt; no new periodic scan or thread.
  The kill-first loaded-cell search is functional, not a diagnostic fallback.
  Runtime overhead is unmeasured.
- Remove temporary diagnostics by deleting `QuestItemUseCombatNote` and calls,
  `Attempt::combatLog`, and the credit annotation in `QuestAction.cpp`; retain
  the live objective/registry/selection/cast guards. No fallback or diagnostic
  state grants credit, suppresses real failures or controls combat.
- November 25 CPU rollback: `QuestItemUseCombatNote`, all selected/attack/observed
  and CSV-rejection callers, and the four `Attempt::combatLog` timestamps were
  removed. This retires the repeated bot/near-party quest-log walks and matching
  memory-lock/formatting work at those call sites. Native kill-first, cast,
  selection and credit logic remain. The separate native-packet credit annotation
  and other item-use diagnostics remain; no new logging or controls were added.
- Executed: 17 Node source/data regression tests, including production pure
  expressions and nearest-free predicate with mocks. C++ tests were extended
  and registered for the user's build, not compiled/run here. No server
  restart, production write or live gameplay validation. Full record:
  `doc/QUEST_ITEM_KILL_HANDOFF_20261122.md`.

## 2026-11-22 travel lifecycle after quest progress

- `TRAVEL_LIFECYCLE_20261122`, `[TravelLifecycle]` in existing
  `LOG_BOT_DIAG` / `BotDiagLogFile`. `event=objective_complete` records
  source (`native_complete`, `ai_lifecycle` or the existing CheckStatus caller),
  bot/GUID, quest/index/entry, old/new travel status and group-copy flag.
  `reward=normal_questtaker` describes the retained reward policy, not a reward
  or a claim that a questtaker has already been selected. No quest state changes
  here. The old objective is EXPIRED; native search decides what comes next.
- `event=status_check source=before_action` records a status transition with
  old/new status and old time left. The existing focus `[TravelStatus]` reasons
  additionally distinguish completion, arrival, extension, timer expiry and
  invalid destination/conditions. No per-tick global heartbeat is added.
- `event=healer_rejected reason=alive` records raw ghost flag and current AI
  state for a rejected living bot. The usefulness site is focus-bot-only and
  uses existing `QuestLevelingDiag::Allow` channel `0x544C0001`, 15-second
  throttle. Direct execution rejection is also focus-only. A historical
  `last action=spirit healer` alone is not evidence of current healer movement.
- Functional checks are on the map owner, not an extra thread/timer. Ordinary
  admitted non-combat decisions read the existing target/time values; the
  status check runs at the existing five-second cadence. Completion reads
  one native quest row/index per relevant same-map group member, plus its
  copied owner when resolvable, without grid or DB queries. Group counters
  are not summed. Diagnostics format only transitions/completions and focused
  rejections. Runtime cost has not been measured.
- Empty `BotDiagLogFile` disables output, not the functional lifecycle checks
  or argument construction. Remove temporary `[TravelLifecycle]` output and
  the focused healer `Allow` calls to remove diagnostics; retain completion,
  live-life and native CheckStatus calls. Existing focus status output retains
  its own controls. No diagnostic value is consulted to make a decision.
- Executed: 24 Node regressions, including source-extracted completion
  aggregation and pre-action dispatch with mocks. The older healer-approach
  wiring test failed identically against the starting source because its regex
  omitted the existing `noteHealerWalk()` block; its expectation now checks
  that block. No gameplay, C++ compilation, restart or production writes.
  See `doc/TRAVEL_LIFECYCLE_20261122.md` and the saved test output under
  `tmp/travel-lifecycle-20261122/`.
## GEAR_PIPELINE_W1_20261124: equip confirmation and rollback failure

No temporary tracing, periodic diagnostic scan, counter or new log file was
added. Existing `EquipAction`/`EquipFailed` events now confirm physical landing
for RNDBOTs as well as TESTBOTs. Paired moves suppress intermediate success
messages and log success only after both hands land.

The ordinary bot error logger emits `GEAR_PIPELINE_W1_20261124: failed to restore
bot ... mainhand` only when a failed second hand swap also cannot restore the
original mainhand through native validation. This is an invariant failure,
not a normal retry or fallback success. It must remain visible while that
failure is unresolved. There is no new runtime flag; existing bot logging
routing applies. Overhead is one branch on an already failed paired move.

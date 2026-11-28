#pragma once
// Temporary TD01-TD10: remove this header and TurtleDiagnostics call sites after
// matched workload acceptance. No gameplay decisions depend on these counters.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <algorithm>

namespace TurtleDiagnostics
{
using Clock = std::chrono::steady_clock;
inline uint64_t Micros() { return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count(); }
enum Kind { MapTotal, MapQueue, Selection, Discovery, DiscoveryWait, ObjectUpdates,
    CreatureUpdate, GameObjectUpdate, DynamicObjectUpdate, CreatureAI, Motion, Path,
    PlayerCore, BotAI, SendObjects, Visibility, DatabaseWait, DatabaseRead, Callback,
    InputQueue, InputHandler, Completion, Scripts, GridMaintenance,
    WorldPrelude, WorldSessions, WorldTasks, WorldTransports, WorldMaps, WorldServices, WorldTail,
    CellCount, ObjectCount, StaleObject, BackgroundSkipped, BotGridOnly, BackgroundCreatureDeferred,
    ResponsiveCellCount, BotActivityCellCount, ActiveNonPlayerCellCount, CollectedObjectRefs, DuplicateObjectRefs,
    CreatureForeground, CreatureInteractive, CreatureScriptProtected,
    ScriptReasonScriptId, ScriptReasonNoAI, ScriptReasonNonOrdinaryAI, ScriptReasonZoneScript,
    ScriptReasonWorldBoss, ScriptReasonEscort, ScriptReasonInitAI, ScriptReasonEvade,
    CreatureAuraProtected, CreatureOther,
    // TD19 (temporary): active non-player cell activation per activation reason.
    // Each group is ordered viewer, spawnflag, doorflag, largego, creature_aoi,
    // formation, summon, other; Map.cpp indexes a group as base + reason.
    ActiveNpObjectsViewer, ActiveNpObjectsSpawnFlag, ActiveNpObjectsDoorFlag, ActiveNpObjectsLargeGO,
    ActiveNpObjectsCreatureAOI, ActiveNpObjectsFormation, ActiveNpObjectsSummon, ActiveNpObjectsOther,
    ActiveNpAreaCellsViewer, ActiveNpAreaCellsSpawnFlag, ActiveNpAreaCellsDoorFlag, ActiveNpAreaCellsLargeGO,
    ActiveNpAreaCellsCreatureAOI, ActiveNpAreaCellsFormation, ActiveNpAreaCellsSummon, ActiveNpAreaCellsOther,
    ActiveNpNewCellsViewer, ActiveNpNewCellsSpawnFlag, ActiveNpNewCellsDoorFlag, ActiveNpNewCellsLargeGO,
    ActiveNpNewCellsCreatureAOI, ActiveNpNewCellsFormation, ActiveNpNewCellsSummon, ActiveNpNewCellsOther,
    // TD19b (temporary): split of the TD19 spawnflag reason (totals above stay
    // unchanged). Each group is ordered creature, go, creature_alive,
    // creature_dead; Map.cpp indexes a group as base + split.
    ActiveNpSpawnFlagObjectsCreature, ActiveNpSpawnFlagObjectsGO,
    ActiveNpSpawnFlagObjectsCreatureAlive, ActiveNpSpawnFlagObjectsCreatureDead,
    ActiveNpSpawnFlagAreaCellsCreature, ActiveNpSpawnFlagAreaCellsGO,
    ActiveNpSpawnFlagAreaCellsCreatureAlive, ActiveNpSpawnFlagAreaCellsCreatureDead,
    ActiveNpSpawnFlagNewCellsCreature, ActiveNpSpawnFlagNewCellsGO,
    ActiveNpSpawnFlagNewCellsCreatureAlive, ActiveNpSpawnFlagNewCellsCreatureDead,
    // TD20 (temporary): active creature small-radius eligibility/shadow savings.
    // Verdict group order: eligible, dead, combat, controlled, scripted, motion,
    // waypoint_script, eventai_ooc, eventai_spawn (TD20b); Map.cpp indexes it as
    // ActiveNpSmallRadiusEligible + verdict. TD20b adds two subsets of eligible
    // (patrol follower, combat-only EventAI) after applied.
    ActiveNpSmallRadiusEligible, ActiveNpSmallRadiusIneligibleDead, ActiveNpSmallRadiusIneligibleCombat,
    ActiveNpSmallRadiusIneligibleControlled, ActiveNpSmallRadiusIneligibleScripted,
    ActiveNpSmallRadiusIneligibleMotion, ActiveNpSmallRadiusIneligibleWaypointScript,
    ActiveNpSmallRadiusIneligibleEventAIOoc, ActiveNpSmallRadiusIneligibleEventAISpawn,
    ActiveNpSmallRadiusFullAreaCells, ActiveNpSmallRadiusSmallAreaCells, ActiveNpSmallRadiusSavedAreaCells,
    ActiveNpSmallRadiusApplied,
    ActiveNpSmallRadiusEligiblePatrol, ActiveNpSmallRadiusEligibleEventAICombat,
    // TD21 (temporary): ForceActive doorflag/largego split by self-only safety
    // class. Each group is ordered doorflag_{safe,unsafe,unknown},
    // largego_{safe,unsafe,unknown}; Map.cpp indexes a group as
    // base + reasonSlot * ForceActiveGoClassCount + class.
    ForceActiveGoObjectsDoorFlagSafe, ForceActiveGoObjectsDoorFlagUnsafe, ForceActiveGoObjectsDoorFlagUnknown,
    ForceActiveGoObjectsLargeGOSafe, ForceActiveGoObjectsLargeGOUnsafe, ForceActiveGoObjectsLargeGOUnknown,
    ForceActiveGoAreaCellsDoorFlagSafe, ForceActiveGoAreaCellsDoorFlagUnsafe, ForceActiveGoAreaCellsDoorFlagUnknown,
    ForceActiveGoAreaCellsLargeGOSafe, ForceActiveGoAreaCellsLargeGOUnsafe, ForceActiveGoAreaCellsLargeGOUnknown,
    ForceActiveGoNewCellsDoorFlagSafe, ForceActiveGoNewCellsDoorFlagUnsafe, ForceActiveGoNewCellsDoorFlagUnknown,
    ForceActiveGoNewCellsLargeGOSafe, ForceActiveGoNewCellsLargeGOUnsafe, ForceActiveGoNewCellsLargeGOUnknown,
    // TD22 (temporary): ForceActive GO self-only eligibility/shadow savings.
    ForceActiveGoSelfOnlyEligible, ForceActiveGoSelfOnlyFullAreaCells, ForceActiveGoSelfOnlySelfAreaCells,
    ForceActiveGoSelfOnlySavedAreaCells, ForceActiveGoSelfOnlyApplied,
    // TD23 (temporary): SPAWN_FLAG_ACTIVE creatures (TD19 reason spawnflag)
    // cross-tabbed by TD20 small-radius verdict. Each group is ordered eligible,
    // dead, combat, controlled, scripted, motion, waypoint_script, eventai_ooc,
    // eventai_spawn (= TD20 verdict order), not_evaluated; Map.cpp indexes a
    // group as base + verdict.
    SpawnFlagCreatureVerdictObjectsEligible, SpawnFlagCreatureVerdictObjectsDead, SpawnFlagCreatureVerdictObjectsCombat, SpawnFlagCreatureVerdictObjectsControlled, SpawnFlagCreatureVerdictObjectsScripted,
    SpawnFlagCreatureVerdictObjectsMotion, SpawnFlagCreatureVerdictObjectsWaypointScript, SpawnFlagCreatureVerdictObjectsEventAIOoc, SpawnFlagCreatureVerdictObjectsEventAISpawn, SpawnFlagCreatureVerdictObjectsNotEvaluated,
    SpawnFlagCreatureVerdictAreaCellsEligible, SpawnFlagCreatureVerdictAreaCellsDead, SpawnFlagCreatureVerdictAreaCellsCombat, SpawnFlagCreatureVerdictAreaCellsControlled, SpawnFlagCreatureVerdictAreaCellsScripted,
    SpawnFlagCreatureVerdictAreaCellsMotion, SpawnFlagCreatureVerdictAreaCellsWaypointScript, SpawnFlagCreatureVerdictAreaCellsEventAIOoc, SpawnFlagCreatureVerdictAreaCellsEventAISpawn, SpawnFlagCreatureVerdictAreaCellsNotEvaluated,
    SpawnFlagCreatureVerdictNewCellsEligible, SpawnFlagCreatureVerdictNewCellsDead, SpawnFlagCreatureVerdictNewCellsCombat, SpawnFlagCreatureVerdictNewCellsControlled, SpawnFlagCreatureVerdictNewCellsScripted,
    SpawnFlagCreatureVerdictNewCellsMotion, SpawnFlagCreatureVerdictNewCellsWaypointScript, SpawnFlagCreatureVerdictNewCellsEventAIOoc, SpawnFlagCreatureVerdictNewCellsEventAISpawn, SpawnFlagCreatureVerdictNewCellsNotEvaluated,
    // TD24 (temporary): SPAWN_FLAG_ACTIVE creatures with TD20 verdict scripted
    // (maps 0/1, continent path). Exclusive bucket groups are ordered
    // linking_trigger, escort, world_boss, zone_script, transient_state, no_ai,
    // eluna_ai, scriptname_generic_spell, scriptname_other, guard_ai,
    // guard_event_ai, pet_event_ai, other_ai_class; Map.cpp indexes a group as
    // base + bucket. Flags (non-exclusive, objects only) are ordered script_id,
    // no_ai, non_ordinary_ai, zone_script, world_boss, escort, init_ai, evade,
    // linking; indexed as SpawnFlagScriptedFlagScriptId + flag bit.
    SpawnFlagScriptedObjectsLinkingTrigger, SpawnFlagScriptedObjectsEscort, SpawnFlagScriptedObjectsWorldBoss, SpawnFlagScriptedObjectsZoneScript,
    SpawnFlagScriptedObjectsTransientState, SpawnFlagScriptedObjectsNoAI, SpawnFlagScriptedObjectsElunaAI, SpawnFlagScriptedObjectsScriptNameGenericSpell,
    SpawnFlagScriptedObjectsScriptNameOther, SpawnFlagScriptedObjectsGuardAI, SpawnFlagScriptedObjectsGuardEventAI, SpawnFlagScriptedObjectsPetEventAI,
    SpawnFlagScriptedObjectsOtherAIClass,
    SpawnFlagScriptedAreaCellsLinkingTrigger, SpawnFlagScriptedAreaCellsEscort, SpawnFlagScriptedAreaCellsWorldBoss, SpawnFlagScriptedAreaCellsZoneScript,
    SpawnFlagScriptedAreaCellsTransientState, SpawnFlagScriptedAreaCellsNoAI, SpawnFlagScriptedAreaCellsElunaAI, SpawnFlagScriptedAreaCellsScriptNameGenericSpell,
    SpawnFlagScriptedAreaCellsScriptNameOther, SpawnFlagScriptedAreaCellsGuardAI, SpawnFlagScriptedAreaCellsGuardEventAI, SpawnFlagScriptedAreaCellsPetEventAI,
    SpawnFlagScriptedAreaCellsOtherAIClass,
    SpawnFlagScriptedNewCellsLinkingTrigger, SpawnFlagScriptedNewCellsEscort, SpawnFlagScriptedNewCellsWorldBoss, SpawnFlagScriptedNewCellsZoneScript,
    SpawnFlagScriptedNewCellsTransientState, SpawnFlagScriptedNewCellsNoAI, SpawnFlagScriptedNewCellsElunaAI, SpawnFlagScriptedNewCellsScriptNameGenericSpell,
    SpawnFlagScriptedNewCellsScriptNameOther, SpawnFlagScriptedNewCellsGuardAI, SpawnFlagScriptedNewCellsGuardEventAI, SpawnFlagScriptedNewCellsPetEventAI,
    SpawnFlagScriptedNewCellsOtherAIClass,
    SpawnFlagScriptedFlagScriptId, SpawnFlagScriptedFlagNoAI, SpawnFlagScriptedFlagNonOrdinaryAI, SpawnFlagScriptedFlagZoneScript,
    SpawnFlagScriptedFlagWorldBoss, SpawnFlagScriptedFlagEscort, SpawnFlagScriptedFlagInitAI, SpawnFlagScriptedFlagEvade,
    SpawnFlagScriptedFlagLinking,
    // TD25 (temporary): audited safe-script bypass of the TD20 scripted gate.
    ActiveNpSafeScriptCandidate, ActiveNpSafeScriptWouldBeEligible, ActiveNpSafeScriptBlockedByLaterCheck,
    ActiveNpSafeScriptFullAreaCells, ActiveNpSafeScriptSmallAreaCells, ActiveNpSafeScriptSavedAreaCells,
    ActiveNpSafeScriptApplied,
    WorldTickDiff, // PLAYERBOT_RUNTIME_V2_PHASE0_20261111: incoming tick interval, us
    Count };
inline constexpr unsigned ActiveNpReasonCount = 8;
static_assert(ActiveNpAreaCellsViewer - ActiveNpObjectsViewer == ActiveNpReasonCount &&
    ActiveNpNewCellsViewer - ActiveNpAreaCellsViewer == ActiveNpReasonCount &&
    ActiveNpSpawnFlagObjectsCreature - ActiveNpNewCellsViewer == ActiveNpReasonCount,
    "TD19 reason groups must stay contiguous");
inline constexpr unsigned ActiveNpSpawnFlagSplitCount = 4; // creature, go, creature_alive, creature_dead
static_assert(ActiveNpSpawnFlagAreaCellsCreature - ActiveNpSpawnFlagObjectsCreature == ActiveNpSpawnFlagSplitCount &&
    ActiveNpSpawnFlagNewCellsCreature - ActiveNpSpawnFlagAreaCellsCreature == ActiveNpSpawnFlagSplitCount &&
    ActiveNpSmallRadiusEligible - ActiveNpSpawnFlagNewCellsCreature == ActiveNpSpawnFlagSplitCount,
    "TD19b spawnflag split groups must stay contiguous");
inline constexpr unsigned ActiveNpSmallRadiusVerdictCount = 9; // eligible + eight ineligible reasons
static_assert(ActiveNpSmallRadiusFullAreaCells - ActiveNpSmallRadiusEligible == ActiveNpSmallRadiusVerdictCount &&
    ActiveNpSmallRadiusEligiblePatrol - ActiveNpSmallRadiusFullAreaCells == 4 &&
    ForceActiveGoObjectsDoorFlagSafe - ActiveNpSmallRadiusEligiblePatrol == 2, "TD20/TD20b groups must stay contiguous");
inline constexpr unsigned ForceActiveGoReasonCount = 2; // doorflag, largego
inline constexpr unsigned ForceActiveGoClassCount = 3;  // safe, unsafe, unknown
inline constexpr unsigned ForceActiveGoGroupSize = ForceActiveGoReasonCount * ForceActiveGoClassCount;
static_assert(ForceActiveGoAreaCellsDoorFlagSafe - ForceActiveGoObjectsDoorFlagSafe == ForceActiveGoGroupSize &&
    ForceActiveGoNewCellsDoorFlagSafe - ForceActiveGoAreaCellsDoorFlagSafe == ForceActiveGoGroupSize &&
    ForceActiveGoSelfOnlyEligible - ForceActiveGoNewCellsDoorFlagSafe == ForceActiveGoGroupSize, "TD21 groups must stay contiguous");
static_assert(SpawnFlagCreatureVerdictObjectsEligible - ForceActiveGoSelfOnlyEligible == 5, "TD22 group must stay contiguous");
inline constexpr unsigned SpawnFlagCreatureVerdictCount = ActiveNpSmallRadiusVerdictCount + 1; // + not_evaluated
static_assert(SpawnFlagCreatureVerdictAreaCellsEligible - SpawnFlagCreatureVerdictObjectsEligible == SpawnFlagCreatureVerdictCount &&
    SpawnFlagCreatureVerdictNewCellsEligible - SpawnFlagCreatureVerdictAreaCellsEligible == SpawnFlagCreatureVerdictCount &&
    SpawnFlagScriptedObjectsLinkingTrigger - SpawnFlagCreatureVerdictNewCellsEligible == SpawnFlagCreatureVerdictCount, "TD23 groups must stay contiguous");
inline constexpr unsigned SpawnFlagScriptedBucketCount = 13;
inline constexpr unsigned SpawnFlagScriptedFlagCount = 9;
static_assert(SpawnFlagScriptedAreaCellsLinkingTrigger - SpawnFlagScriptedObjectsLinkingTrigger == SpawnFlagScriptedBucketCount &&
    SpawnFlagScriptedNewCellsLinkingTrigger - SpawnFlagScriptedAreaCellsLinkingTrigger == SpawnFlagScriptedBucketCount &&
    SpawnFlagScriptedFlagScriptId - SpawnFlagScriptedNewCellsLinkingTrigger == SpawnFlagScriptedBucketCount &&
    ActiveNpSafeScriptCandidate - SpawnFlagScriptedFlagScriptId == SpawnFlagScriptedFlagCount, "TD24 groups must stay contiguous");
static_assert(WorldTickDiff - ActiveNpSafeScriptCandidate == 7, "TD25 group must stay contiguous");
inline char const* const names[] = {"map_total", "map_queue", "cell_select", "cell_discovery", "cell_worker_wait", "object_updates",
    "creature", "gameobject", "dynamicobject", "creature_ai", "motion", "path", "player_core", "bot_ai",
    "send_objects", "visibility", "db_connection_wait", "db_read", "db_callback", "input_queue", "input_handler",
    "map_completion", "scripts", "grid_maintenance",
    "world_prelude", "world_sessions", "world_tasks", "world_transports", "world_maps", "world_services", "world_tail",
    "selected_cells", "discovered_objects", "stale_objects", "background_skipped", "bot_grid_only", "background_creature_deferred",
    "cells_responsive", "cells_bot_activity", "cells_active_nonplayers", "collected_object_refs", "duplicate_object_refs",
    "creature_foreground", "creature_interactive", "creature_script_protected",
    "script_reason_script_id", "script_reason_no_ai", "script_reason_nonordinary_ai", "script_reason_zone_script",
    "script_reason_world_boss", "script_reason_escort", "script_reason_init_ai", "script_reason_evade",
    "creature_aura_protected", "creature_other",
    "active_np_objects_viewer", "active_np_objects_spawnflag", "active_np_objects_doorflag", "active_np_objects_largego",
    "active_np_objects_creature_aoi", "active_np_objects_formation", "active_np_objects_summon", "active_np_objects_other",
    "active_np_area_cells_viewer", "active_np_area_cells_spawnflag", "active_np_area_cells_doorflag", "active_np_area_cells_largego",
    "active_np_area_cells_creature_aoi", "active_np_area_cells_formation", "active_np_area_cells_summon", "active_np_area_cells_other",
    "active_np_new_cells_viewer", "active_np_new_cells_spawnflag", "active_np_new_cells_doorflag", "active_np_new_cells_largego",
    "active_np_new_cells_creature_aoi", "active_np_new_cells_formation", "active_np_new_cells_summon", "active_np_new_cells_other",
    "active_np_objects_spawnflag_creature", "active_np_objects_spawnflag_go",
    "active_np_objects_spawnflag_creature_alive", "active_np_objects_spawnflag_creature_dead",
    "active_np_area_cells_spawnflag_creature", "active_np_area_cells_spawnflag_go",
    "active_np_area_cells_spawnflag_creature_alive", "active_np_area_cells_spawnflag_creature_dead",
    "active_np_new_cells_spawnflag_creature", "active_np_new_cells_spawnflag_go",
    "active_np_new_cells_spawnflag_creature_alive", "active_np_new_cells_spawnflag_creature_dead",
    "active_np_small_radius_eligible", "active_np_small_radius_ineligible_dead", "active_np_small_radius_ineligible_combat",
    "active_np_small_radius_ineligible_controlled", "active_np_small_radius_ineligible_scripted",
    "active_np_small_radius_ineligible_motion", "active_np_small_radius_ineligible_waypoint_script",
    "active_np_small_radius_ineligible_eventai_ooc", "active_np_small_radius_ineligible_eventai_spawn",
    "active_np_small_radius_full_area_cells", "active_np_small_radius_small_area_cells", "active_np_small_radius_saved_area_cells",
    "active_np_small_radius_applied",
    "active_np_small_radius_eligible_patrol", "active_np_small_radius_eligible_eventai_combat",
    "force_active_go_objects_doorflag_safe", "force_active_go_objects_doorflag_unsafe", "force_active_go_objects_doorflag_unknown",
    "force_active_go_objects_largego_safe", "force_active_go_objects_largego_unsafe", "force_active_go_objects_largego_unknown",
    "force_active_go_area_cells_doorflag_safe", "force_active_go_area_cells_doorflag_unsafe", "force_active_go_area_cells_doorflag_unknown",
    "force_active_go_area_cells_largego_safe", "force_active_go_area_cells_largego_unsafe", "force_active_go_area_cells_largego_unknown",
    "force_active_go_new_cells_doorflag_safe", "force_active_go_new_cells_doorflag_unsafe", "force_active_go_new_cells_doorflag_unknown",
    "force_active_go_new_cells_largego_safe", "force_active_go_new_cells_largego_unsafe", "force_active_go_new_cells_largego_unknown",
    "force_active_go_self_only_eligible", "force_active_go_self_only_full_area_cells", "force_active_go_self_only_self_area_cells",
    "force_active_go_self_only_saved_area_cells", "force_active_go_self_only_applied",
    "spawnflag_creature_verdict_objects_eligible", "spawnflag_creature_verdict_objects_dead", "spawnflag_creature_verdict_objects_combat", "spawnflag_creature_verdict_objects_controlled", "spawnflag_creature_verdict_objects_scripted",
    "spawnflag_creature_verdict_objects_motion", "spawnflag_creature_verdict_objects_waypoint_script", "spawnflag_creature_verdict_objects_eventai_ooc", "spawnflag_creature_verdict_objects_eventai_spawn", "spawnflag_creature_verdict_objects_not_evaluated",
    "spawnflag_creature_verdict_area_cells_eligible", "spawnflag_creature_verdict_area_cells_dead", "spawnflag_creature_verdict_area_cells_combat", "spawnflag_creature_verdict_area_cells_controlled", "spawnflag_creature_verdict_area_cells_scripted",
    "spawnflag_creature_verdict_area_cells_motion", "spawnflag_creature_verdict_area_cells_waypoint_script", "spawnflag_creature_verdict_area_cells_eventai_ooc", "spawnflag_creature_verdict_area_cells_eventai_spawn", "spawnflag_creature_verdict_area_cells_not_evaluated",
    "spawnflag_creature_verdict_new_cells_eligible", "spawnflag_creature_verdict_new_cells_dead", "spawnflag_creature_verdict_new_cells_combat", "spawnflag_creature_verdict_new_cells_controlled", "spawnflag_creature_verdict_new_cells_scripted",
    "spawnflag_creature_verdict_new_cells_motion", "spawnflag_creature_verdict_new_cells_waypoint_script", "spawnflag_creature_verdict_new_cells_eventai_ooc", "spawnflag_creature_verdict_new_cells_eventai_spawn", "spawnflag_creature_verdict_new_cells_not_evaluated",
    "spawnflag_scripted_objects_linking_trigger", "spawnflag_scripted_objects_escort", "spawnflag_scripted_objects_world_boss", "spawnflag_scripted_objects_zone_script",
    "spawnflag_scripted_objects_transient_state", "spawnflag_scripted_objects_no_ai", "spawnflag_scripted_objects_eluna_ai", "spawnflag_scripted_objects_scriptname_generic_spell",
    "spawnflag_scripted_objects_scriptname_other", "spawnflag_scripted_objects_guard_ai", "spawnflag_scripted_objects_guard_event_ai", "spawnflag_scripted_objects_pet_event_ai",
    "spawnflag_scripted_objects_other_ai_class",
    "spawnflag_scripted_area_cells_linking_trigger", "spawnflag_scripted_area_cells_escort", "spawnflag_scripted_area_cells_world_boss", "spawnflag_scripted_area_cells_zone_script",
    "spawnflag_scripted_area_cells_transient_state", "spawnflag_scripted_area_cells_no_ai", "spawnflag_scripted_area_cells_eluna_ai", "spawnflag_scripted_area_cells_scriptname_generic_spell",
    "spawnflag_scripted_area_cells_scriptname_other", "spawnflag_scripted_area_cells_guard_ai", "spawnflag_scripted_area_cells_guard_event_ai", "spawnflag_scripted_area_cells_pet_event_ai",
    "spawnflag_scripted_area_cells_other_ai_class",
    "spawnflag_scripted_new_cells_linking_trigger", "spawnflag_scripted_new_cells_escort", "spawnflag_scripted_new_cells_world_boss", "spawnflag_scripted_new_cells_zone_script",
    "spawnflag_scripted_new_cells_transient_state", "spawnflag_scripted_new_cells_no_ai", "spawnflag_scripted_new_cells_eluna_ai", "spawnflag_scripted_new_cells_scriptname_generic_spell",
    "spawnflag_scripted_new_cells_scriptname_other", "spawnflag_scripted_new_cells_guard_ai", "spawnflag_scripted_new_cells_guard_event_ai", "spawnflag_scripted_new_cells_pet_event_ai",
    "spawnflag_scripted_new_cells_other_ai_class",
    "spawnflag_scripted_flag_script_id", "spawnflag_scripted_flag_no_ai", "spawnflag_scripted_flag_non_ordinary_ai", "spawnflag_scripted_flag_zone_script",
    "spawnflag_scripted_flag_world_boss", "spawnflag_scripted_flag_escort", "spawnflag_scripted_flag_init_ai", "spawnflag_scripted_flag_evade",
    "spawnflag_scripted_flag_linking",
    "active_np_safe_script_candidate", "active_np_safe_script_would_be_eligible", "active_np_safe_script_blocked_by_later_check",
    "active_np_safe_script_full_area_cells", "active_np_safe_script_small_area_cells", "active_np_safe_script_saved_area_cells",
    "active_np_safe_script_applied", "world_tick_diff"};
static_assert(sizeof(names) / sizeof(names[0]) == Count, "diagnostic metric names must match their enum");

// Creature-only phases: Unit::Update probes attach only to this exact creature,
// never to the independent player update pass. No world pointers are retained.
enum CreaturePhase { CreatureHooks, CreatureState, UnitHooks, UnitVisibility,
    UnitEvents, UnitSpells, UnitAuraCleanup, UnitCombat, UnitReactives,
    UnitMovementChecks, UnitSpline, UnitMotion, UnitDeferredMotion, UnitWorld,
    CreatureCombat, CreatureScriptAI, CreatureRegen, CreaturePhaseCount };
inline char const* const creaturePhaseNames[] = {"hooks", "state", "unit_hooks", "visibility",
    "events", "spells", "aura_cleanup", "unit_combat", "reactives", "movement_checks",
    "spline", "motion", "deferred_motion", "world_actions", "creature_combat", "ai", "regen"};
static_assert(sizeof(creaturePhaseNames) / sizeof(creaturePhaseNames[0]) == CreaturePhaseCount,
    "creature phase names must match their enum");
struct CreatureSample
{
    uint64_t guid = 0, tick = 0, elapsed = 0;
    uint32_t entry = 0, state = 0, updateDiff = 0;
    bool combat = false;
    std::array<uint64_t, CreaturePhaseCount> phases{};
};
struct Metric
{
    uint64_t count = 0, total = 0, peak = 0;
    std::array<uint64_t, 32> buckets{};
    void Add(uint64_t value)
    {
        ++count; total += value; peak = std::max(peak, value);
        unsigned bucket = 0; uint64_t bound = 1;
        while (bound < value && bucket + 1 < buckets.size()) { bound <<= 1; ++bucket; }
        ++buckets[bucket];
    }
    uint64_t Percentile(unsigned percent) const
    {
        if (!count) return 0;
        uint64_t target = (count * percent + 99) / 100, seen = 0;
        for (unsigned n = 0; n < buckets.size(); ++n)
            if ((seen += buckets[n]) >= target)
                return n + 1 == buckets.size() ? peak : std::min(peak, uint64_t(1) << n);
        return peak;
    }
};
struct Summary
{
    std::array<Metric, Count> metrics{};
    std::array<Metric, CreaturePhaseCount> creaturePhases{};
    CreatureSample slowestCreature;
    uint64_t creatureSamples = 0, lastReport = Micros(), lastSlowReport = 0;
};
struct Context { uint32_t map = UINT32_MAX, instance = 0; uint64_t tick = 0; };
inline std::atomic<bool> enabled{false};
inline std::atomic<uint32_t> intervalMs{30000};
inline void (*sink)(char const*) = nullptr; // assigned once before worker startup
inline thread_local Summary* current = nullptr;
inline thread_local Context context;
// The submitting map owner must remain joined/inactive until this scope ends.
// Unlike Frame this only transfers attribution; it does not report/reset data.
class OwnerHandoff
{
public:
    OwnerHandoff(Summary* owner, Context next) : previous(current), prior(context)
    { current = owner; context = next; }
    ~OwnerHandoff() { current = previous; context = prior; }
    OwnerHandoff(OwnerHandoff const&) = delete;
    OwnerHandoff& operator=(OwnerHandoff const&) = delete;
private:
    Summary* previous;
    Context prior;
};
inline void ObserveCreature(Summary& summary, CreatureSample const& sample)
{
    for (unsigned n = 0; n < CreaturePhaseCount; ++n)
        summary.creaturePhases[n].Add(sample.phases[n]);
    if (!summary.creatureSamples || sample.elapsed > summary.slowestCreature.elapsed)
        summary.slowestCreature = sample;
    ++summary.creatureSamples;
}
class CreatureProbe;
inline thread_local CreatureProbe* activeCreature = nullptr;
class CreatureProbe
{
public:
    CreatureProbe(void const* unit, uint64_t guid, uint32_t entry, uint32_t state, bool combat, uint32_t updateDiff)
        : owner(current), previous(activeCreature), unit(unit)
    {
        if (!owner) return;
        sample.guid = guid; sample.entry = entry; sample.state = state;
        sample.combat = combat; sample.updateDiff = updateDiff; sample.tick = context.tick;
        started = phaseStarted = Micros();
        activeCreature = this;
    }
    ~CreatureProbe()
    {
        if (!owner) return;
        uint64_t const now = Micros();
        sample.phases[phase] += now - phaseStarted;
        sample.elapsed = now - started;
        ObserveCreature(*owner, sample);
        activeCreature = previous;
    }
    static void Stage(void const* unit, CreaturePhase next)
    {
        CreatureProbe* probe = activeCreature;
        if (!probe || probe->unit != unit) return;
        uint64_t const now = Micros();
        probe->sample.phases[probe->phase] += now - probe->phaseStarted;
        probe->phase = next;
        probe->phaseStarted = now;
    }
    CreatureProbe(CreatureProbe const&) = delete;
    CreatureProbe& operator=(CreatureProbe const&) = delete;
private:
    Summary* owner;
    CreatureProbe* previous;
    void const* unit;
    CreatureSample sample;
    CreaturePhase phase = CreatureHooks;
    uint64_t started = 0, phaseStarted = 0;
};
inline void Record(Kind kind, uint64_t value)
{
    if (current) current->metrics[kind].Add(value);
}
class Scope
{
public:
    explicit Scope(Kind kind) : owner(current), kind(kind), start(owner ? Micros() : 0) {}
    ~Scope() { Finish(); }
    void Finish() { if (owner) { owner->metrics[kind].Add(Micros() - start); owner = nullptr; } }
private:
    Summary* owner;
    Kind kind;
    uint64_t start;
};
class Frame
{
public:
    Frame(Summary& summary, uint32_t map, uint32_t instance, uint64_t tick)
        : summary(summary), previous(current), previousContext(context), map(map), instance(instance), tick(tick)
    {
        current = enabled.load(std::memory_order_relaxed) ? &summary : nullptr;
        context = current ? Context{map, instance, tick} : Context{};
        if (current)
        {
            started = Micros();
            for (unsigned n = 0; n < Count; ++n) baseline[n] = summary.metrics[n].total;
        }
    }
    ~Frame()
    {
        uint64_t const now = current ? Micros() : 0;
        if (current && sink && now - started >= 250000 && now - summary.lastSlowReport >= 1000000)
        {
            auto delta = [this](Kind kind) { return static_cast<unsigned long long>(summary.metrics[kind].total - baseline[kind]); };
            char line[768];
            std::snprintf(line, sizeof(line),
                "TW_DIAG_SLOW map=%u inst=%u tick=%llu elapsed_us=%llu queue_us=%llu select_us=%llu discovery_us=%llu objects_us=%llu creature_ai_us=%llu path_us=%llu player_us=%llu bot_ai_us=%llu send_us=%llu visibility_us=%llu db_wait_us=%llu db_read_us=%llu callback_us=%llu completion_us=%llu scripts_us=%llu grids_us=%llu",
                map, instance, static_cast<unsigned long long>(tick), static_cast<unsigned long long>(now - started),
                delta(MapQueue), delta(Selection), delta(Discovery), delta(ObjectUpdates), delta(CreatureAI), delta(Path),
                delta(PlayerCore), delta(BotAI), delta(SendObjects), delta(Visibility), delta(DatabaseWait), delta(DatabaseRead), delta(Callback),
                delta(Completion), delta(Scripts), delta(GridMaintenance));
            sink(line);
            summary.lastSlowReport = now;
        }
        if (current && sink && Micros() - summary.lastReport >= uint64_t(intervalMs.load()) * 1000)
        {
            auto const thread = static_cast<unsigned long long>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
            char line[512];
            uint64_t const window = Micros() - summary.lastReport;
            for (unsigned n = 0; n < Count; ++n)
            {
                auto& m = summary.metrics[n];
                if (m.count)
                {
                    std::snprintf(line, sizeof(line), "TW_DIAG map=%u inst=%u tick=%llu thread=%llu window_us=%llu kind=%s unit=%s n=%llu total=%llu mean=%llu p95_upper=%llu p99_upper=%llu max=%llu",
                        map, instance, static_cast<unsigned long long>(tick), thread, static_cast<unsigned long long>(window),
                        names[n], n >= CellCount && n != WorldTickDiff ? "count" : "us",
                        static_cast<unsigned long long>(m.count), static_cast<unsigned long long>(m.total), static_cast<unsigned long long>(m.total / m.count),
                        static_cast<unsigned long long>(m.Percentile(95)), static_cast<unsigned long long>(m.Percentile(99)), static_cast<unsigned long long>(m.peak));
                    sink(line);
                }
                m = {};
            }
            if (summary.creatureSamples)
            {
                for (unsigned n = 0; n < CreaturePhaseCount; ++n)
                {
                    Metric& m = summary.creaturePhases[n];
                    std::snprintf(line, sizeof(line),
                        "TW_CREATURE_PHASE map=%u inst=%u window_us=%llu phase=%s n=%llu total_us=%llu mean_us=%llu p95_upper_us=%llu max_us=%llu",
                        map, instance, static_cast<unsigned long long>(window), creaturePhaseNames[n],
                        static_cast<unsigned long long>(m.count), static_cast<unsigned long long>(m.total),
                        static_cast<unsigned long long>(m.count ? m.total / m.count : 0),
                        static_cast<unsigned long long>(m.Percentile(95)), static_cast<unsigned long long>(m.peak));
                    sink(line);
                    m = {};
                }
                auto const& slow = summary.slowestCreature;
                char detail[1024];
                int written = std::snprintf(detail, sizeof(detail),
                    "TW_CREATURE_SLOWEST map=%u inst=%u tick=%llu guid=%llu entry=%u state=%u combat=%u update_diff_ms=%u elapsed_us=%llu",
                    map, instance, static_cast<unsigned long long>(slow.tick), static_cast<unsigned long long>(slow.guid),
                    slow.entry, slow.state, unsigned(slow.combat), slow.updateDiff, static_cast<unsigned long long>(slow.elapsed));
                size_t used = written > 0 ? std::min(size_t(written), sizeof(detail) - 1) : 0;
                for (unsigned n = 0; n < CreaturePhaseCount && used < sizeof(detail) - 1; ++n)
                {
                    written = std::snprintf(detail + used, sizeof(detail) - used, " %s_us=%llu",
                        creaturePhaseNames[n], static_cast<unsigned long long>(slow.phases[n]));
                    if (written <= 0) break;
                    used += std::min(size_t(written), sizeof(detail) - used - 1);
                }
                sink(detail);
                summary.slowestCreature = {};
                summary.creatureSamples = 0;
            }
            summary.lastReport = Micros();
        }
        current = previous;
        context = previousContext;
    }
private:
    Summary& summary;
    Summary* previous;
    Context previousContext;
    std::array<uint64_t, Count> baseline{};
    uint64_t started = 0;
    uint32_t map, instance;
    uint64_t tick;
};
}

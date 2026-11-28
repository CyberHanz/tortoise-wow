cmake_minimum_required(VERSION 3.16)
project(TurtleArchitectureTests LANGUAGES C CXX)
enable_testing()
# LOCAL_PULL_SAFETY_20261123: execute production adapter/ClipPath/assist
# fragments with deterministic object storage, without linking the realm.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_test(NAME TravelPrepareSchedulingTest
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/mod-playerbots/tests/TravelPrepareSchedulingTest.py"
            --out "${CMAKE_CURRENT_BINARY_DIR}/travel-prepare-scheduling")
    set_tests_properties(TravelPrepareSchedulingTest PROPERTIES TIMEOUT 20)
    add_test(NAME LocalPullSafetyRegressionTest
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/mod-playerbots/tests/LocalPullSafetyRegressionTest.py"
            --compiler "${CMAKE_CXX_COMPILER}"
            --out "${CMAKE_CURRENT_BINARY_DIR}/local-pull-safety")
    set_tests_properties(LocalPullSafetyRegressionTest PROPERTIES TIMEOUT 60)
endif()
# TRAVEL_LIFECYCLE_20261122: source-derived regression, no server required.
find_program(TRAVEL_LIFECYCLE_NODE_EXECUTABLE NAMES node nodejs)
if(TRAVEL_LIFECYCLE_NODE_EXECUTABLE)
    add_test(NAME TravelLifecycleTest COMMAND "${TRAVEL_LIFECYCLE_NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/mod-playerbots/tests/TravelLifecycleTest.js")
    set_tests_properties(TravelLifecycleTest PROPERTIES TIMEOUT 20)
    add_test(NAME QuestActivityTest COMMAND "${TRAVEL_LIFECYCLE_NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/mod-playerbots/tests/QuestActivityTest.js")
    set_tests_properties(QuestActivityTest PROPERTIES TIMEOUT 20)
endif()
add_executable(BoundedBotTraceTest BoundedBotTraceTest.cpp)
target_compile_features(BoundedBotTraceTest PRIVATE cxx_std_17)
target_include_directories(BoundedBotTraceTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(BoundedBotTraceTest PRIVATE /EHsc)
endif()
add_test(NAME BoundedBotTraceTest COMMAND BoundedBotTraceTest)
set_tests_properties(BoundedBotTraceTest PROPERTIES TIMEOUT 20)

function(extract_native_fragment source start end output)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" body)
    string(FIND "${body}" "${start}" first)
    if(first LESS 0)
        message(FATAL_ERROR "Cannot find native regression start: ${output}")
    endif()
    string(SUBSTRING "${body}" ${first} -1 body)
    if(end STREQUAL "")
        string(LENGTH "${body}" length)
    else()
        string(FIND "${body}" "${end}" length)
        if(length LESS 0)
            message(FATAL_ERROR "Cannot extract native regression fragment: ${output}")
        endif()
    endif()
    string(SUBSTRING "${body}" 0 ${length} fragment)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${output}" "${fragment}")
endfunction()
set(CORE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME DeadPartyFollowRegressionTest
            COMMAND "${CMAKE_COMMAND}" -E env "CXX=${CMAKE_CXX_COMPILER}"
                "${Python3_EXECUTABLE}" "${CORE_ROOT}/tests/DeadPartyFollowRegressionTest.py")
        set_tests_properties(DeadPartyFollowRegressionTest PROPERTIES TIMEOUT 30)
    endif()
endif()
set(socket_impl "${CORE_ROOT}/src/framework/Network/MangosSocketImpl.h")
set(socket_template "template <typename SessionType, typename SocketName, typename Crypt>\n")
extract_native_fragment("${socket_impl}"
    "${socket_template}int MangosSocket<SessionType, SocketName, Crypt>::SendPacket("
    "${socket_template}int MangosSocket<SessionType, SocketName, Crypt>::open(" NativeSocketSend.inc)
extract_native_fragment("${socket_impl}"
    "${socket_template}int MangosSocket<SessionType, SocketName, Crypt>::handle_output("
    "${socket_template}int MangosSocket<SessionType, SocketName, Crypt>::handle_close(" NativeSocketOutput.inc)
extract_native_fragment("${socket_impl}"
    "${socket_template}int MangosSocket<SessionType, SocketName, Crypt>::iSendPacket("
    "" NativeSocketSerialize.inc)
set(spline_dir "${CORE_ROOT}/src/game/Movement/spline")
extract_native_fragment("${spline_dir}/MoveSplineFlag.h"
    "namespace Movement\n" "#endif // MANGOSSERVER_MOVESPLINEFLAG_H" NativeMoveSplineFlag.inc)
extract_native_fragment("${spline_dir}/MoveSpline.cpp"
    "void MoveSpline::Initialize(" "MoveSpline::MoveSpline()" NativeSplineInitialize.inc)
extract_native_fragment("${spline_dir}/MoveSpline.cpp"
    "int32 MoveSpline::UpdateFromTime(" "/// ============================================================================================" NativeSplineClock.inc)
extract_native_fragment("${spline_dir}/MoveSpline.cpp"
    "Location MoveSpline::ComputePosition()" "void MoveSpline::computeFallElevation(" NativeSplinePosition.inc)
extract_native_fragment("${spline_dir}/MoveSpline.cpp"
    "MoveSpline::UpdateResult MoveSpline::_updateState(" "std::string MoveSpline::ToString()" NativeSplineUpdate.inc)
extract_native_fragment("${spline_dir}/MoveSpline.cpp"
    "void MoveSpline::_Finalize()" "int32 MoveSpline::currentPathIdx()" NativeSplineFinalize.inc)
extract_native_fragment("${spline_dir}/MoveSpline.h"
    "            void updateState(int32 difftime)" "            Location ComputePosition()" NativeSplineAdvance.inc)
extract_native_fragment("${spline_dir}/packet_builder.cpp"
    "namespace Movement\n" "" NativeMovementPacketBuilder.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "void Unit::BuildSplineMovementUpdate(" "void Unit::UpdateSplineMovement()" NativeObserverSplineUpdate.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/UpdateData.cpp"
    "void UpdateData::Send(" "void MovementData::SetSplineOpcode(" NativeMovementUpdateSend.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "void Unit::BeginMotionUpdate(" "void Unit::Update(uint32" NativeMotionTimeScope.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "void Unit::UpdateSplineMovement()" "void Unit::MonsterMove(" NativeOwnerSplineUpdate.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "void Unit::StopMoving(" "void Unit::SetFleeing(" NativeMotionStop.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "void Unit::DisableSpline()" "void Unit::SendSpellGo(" NativeMotionDisable.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.h"
    "        void ClearUnitState(" "        uint32 GetUnitState()" NativeMotionClearState.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/UnitDefines.h"
    "enum UnitState\n" "enum UnitVisibility" NativeMotionStates.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/RandomMovementGenerator.h"
    "class RandomMovementGenerator :" "#endif" NativeRandomMovementClass.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/RandomMovementGenerator.cpp"
    "void RandomMovementGenerator::_setRandomLocation(" "bool RandomMovementGenerator::GetResetPosition(" NativeRandomMovement.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/MotionMaster.cpp"
    "void MotionMaster::UpdateMotion(" "void MotionMaster::DirectClean(" NativeMotionDispatch.inc)
extract_native_fragment("${spline_dir}/MoveSplineInit.cpp"
    "    // A replacement cannot inherit" "    /*if (Player* pPlayer" NativeSplineTimingReset.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Spells/Spell.cpp"
    "    // Cast completion may release movement" "    // BotActionLog hook: cast start." NativeCastPauseRelease.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Spells/Spell.cpp"
    "    if (m_casterUnit && m_casterUnit->IsCreature() && m_casterUnit->IsNoMovementSpellCasted())\n        m_casterUnit->InvalidateMotionTime();\n\n    m_spellState = SPELL_STATE_FINISHED;"
    "    // BotActionLog hook: cast result." NativeFinishPauseRelease.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/MotionMaster.cpp"
    "void Creature::PauseOutOfCombatMovement(" "" NativeRandomInteractionPause.inc)
find_package(Threads REQUIRED)
foreach(test SocketPacketOrderTest CreatureMovementSyncTest)
    add_executable(${test} ${test}.cpp)
    target_compile_features(${test} PRIVATE cxx_std_17)
    target_include_directories(${test} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${spline_dir}")
    target_link_libraries(${test} PRIVATE Threads::Threads)
    if(MSVC)
        target_compile_options(${test} PRIVATE /EHsc)
    endif()
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES TIMEOUT 30)
endforeach()
set(TRAVEL_ROOT "${CORE_ROOT}/modules/mod-playerbots/src/playerbot")
# TRIGGER_RELEVANCE_CACHE_20261114: use the production constructors and getter.
extract_native_fragment("${TRAVEL_ROOT}/strategy/Trigger.h"
    "    class TriggerNode\n" "\n}\n" NativeTriggerNode.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Trigger.cpp"
    "TriggerNode::TriggerNode(" "" NativeTriggerNodeMethods.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Action.h"
    "    class NextAction\n" "    //----------------------------------------------------------------" NativeNextAction.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Action.cpp"
    "int NextAction::size(" "Value<Unit*>* Action::GetTargetValue()" NativeNextActionMethods.inc)
add_executable(TriggerRelevanceCacheTest TriggerRelevanceCacheTest.cpp)
target_compile_features(TriggerRelevanceCacheTest PRIVATE cxx_std_17)
target_include_directories(TriggerRelevanceCacheTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME TriggerRelevanceCacheTest COMMAND TriggerRelevanceCacheTest)
set_tests_properties(TriggerRelevanceCacheTest PROPERTIES TIMEOUT 20)

# AI_ACTIONNODE_CACHE_20261108: exercise production lookup, mutation and queue bodies.
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.h"
    "        struct ActionNodeLookup" "        void LogAction(" ActionNodeCacheMembers.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "void Engine::InvalidateActionNodeLookups()" "ActionResult Engine::ExecuteAction(" ActionNodeCachePush.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "void Engine::addStrategy(" "void Engine::addStrategies(" ActionNodeCacheAdd.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "bool Engine::removeStrategy(" "void Engine::toggleStrategy(" ActionNodeCacheRemove.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Strategy.h"
    "enum StrategyType" "enum ActionPriority" StrategyTypeEnum.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "StrategyType Engine::FindPreferredStrategyType(" "Action* Engine::InitializeAction(" StrategyTypeLookup.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Queue.cpp"
    "bool Queue::Merge(" "bool Queue::Find(" ActionNodeCacheQueue.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Queue.cpp"
    "bool Queue::Find(" "int Queue::Size(" ActionNodeCacheFind.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "// An action can teleport the bot." "        float relevance = " MinimalTransitionGuard.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "                if (minimal && (relevance < 100))" "                // NOTE: queue.Pop()" MinimalBasketGate.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "    queue.RemoveExpired();" "    return actionExecuted;" MinimalCandidateTail.inc)
extract_native_fragment("${TRAVEL_ROOT}/AiEngineCostDiag.h"
    "        void MinimalSpin(" "        ExecScope(ExecScope const&)" MinimalSpinCounter.inc)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/MinimalBasketGate.inc" minimal_gate)
string(REGEX REPLACE [=[engineCostDiag\.MinimalSpin\(iterations, iterationsPerTick\);[ \t\r\n]+break;]=]
    "++lowBasketVisits; continue;" legacy_minimal_gate "${minimal_gate}")
if(legacy_minimal_gate STREQUAL minimal_gate)
    message(FATAL_ERROR "Cannot reconstruct the legacy minimal basket gate")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/LegacyMinimalBasketGate.inc" "${legacy_minimal_gate}")
file(READ "${TRAVEL_ROOT}/strategy/Queue.cpp" queue_source)
string(FIND "${queue_source}" "int Queue::Size()" queue_tail_start)
string(SUBSTRING "${queue_source}" ${queue_tail_start} -1 queue_tail)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ActionNodeCacheQueueTail.inc" "${queue_tail}")
add_executable(ActionNodeCacheTest ActionNodeCacheTest.cpp)
target_compile_features(ActionNodeCacheTest PRIVATE cxx_std_17)
target_include_directories(ActionNodeCacheTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${TRAVEL_ROOT}/strategy")
add_test(NAME ActionNodeCacheTest COMMAND ActionNodeCacheTest)
set_tests_properties(ActionNodeCacheTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/TravelNode.cpp"
    "void TravelNodeMap::generateTaxiPaths()" "void TravelNodeMap::removeLowNodes()" NativeTaxiGeneration.inc)
extract_native_fragment("${TRAVEL_ROOT}/TravelNode.cpp"
    "void TravelNodeMap::generateAll()" "void TravelNodeMap::printMap()" NativeTravelGeneration.inc)
extract_native_fragment("${TRAVEL_ROOT}/TravelNode.h"
    "        TravelNodePath* setPathTo(" "        bool hasCompletePathTo(" NativeTravelSetPath.inc)
extract_native_fragment("${TRAVEL_ROOT}/TravelNode.h"
    "        void setPathAndCost(" "        //void setPortal(" NativeTravelSetCost.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Database/DBCStructure.h"
    "struct TaxiPathNodePtr" "typedef Path<TaxiPathNodePtr" NativeTaxiNodePtr.inc)
add_executable(BotTaxiCacheRefreshTest BotTaxiCacheRefreshTest.cpp)
target_compile_features(BotTaxiCacheRefreshTest PRIVATE cxx_std_17)
target_include_directories(BotTaxiCacheRefreshTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(BotTaxiCacheRefreshTest PRIVATE /EHsc)
endif()
add_test(NAME BotTaxiCacheRefreshTest COMMAND BotTaxiCacheRefreshTest)
set_tests_properties(BotTaxiCacheRefreshTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/BotDiagnostics.cpp"
    "    void TraceBehavior(" "\n}}" BotTraceBody.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/spline/MoveSpline.h"
    "int32 Duration() const" "int32 Duration(int first" BotNativeSplineDuration.inc)
add_executable(BotTraceSnapshotTest BotTraceSnapshotTest.cpp)
target_compile_features(BotTraceSnapshotTest PRIVATE cxx_std_17)
target_include_directories(BotTraceSnapshotTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CORE_ROOT}/src/shared")
if(MSVC)
    target_compile_options(BotTraceSnapshotTest PRIVATE /EHsc)
endif()
add_test(NAME BotTraceSnapshotTest COMMAND BotTraceSnapshotTest)
set_tests_properties(BotTraceSnapshotTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Player.cpp"
    "bool Player::CanInteractWithNPC(" "GameObject* Player::GetGameObjectIfCanInteractWith(" NativeNpcInteraction.inc)
extract_native_fragment("${TRAVEL_ROOT}/BotDiagnostics.cpp"
    "    class DiagnosticFlightMasterCheck" "    void TraceBehavior(" TaxiInteractionTrace.inc)
add_executable(NpcInteractionTraceTest NpcInteractionTraceTest.cpp)
target_compile_features(NpcInteractionTraceTest PRIVATE cxx_std_17)
target_include_directories(NpcInteractionTraceTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(NpcInteractionTraceTest PRIVATE /EHsc)
endif()
add_test(NAME NpcInteractionTraceTest COMMAND NpcInteractionTraceTest)
set_tests_properties(NpcInteractionTraceTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/MovementActions.cpp"
    "bool MovementAction::DispatchMovement(" "Unit* MovementAction::GetMover(" BotMoveDispatch.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/MotionMaster.cpp"
    "void MotionMaster::MovePath(" "void MotionMaster::MoveWaypointAsDefault(" BotNativeMovePath.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/PointMovementGenerator.cpp"
    "template<class T>\nvoid PointMovementGenerator<T>::Initialize(" "template<class T>\nvoid PointMovementGenerator<T>::Finalize(" BotNativePointInit.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Movement/PointMovementGenerator.cpp"
    "template<class T>\nbool PointMovementGenerator<T>::Update(" "template<>\nvoid PointMovementGenerator<Player>::MovementInform(" BotNativePointUpdate.inc)
add_executable(BotMovementDispatchTest BotMovementDispatchTest.cpp)
target_compile_features(BotMovementDispatchTest PRIVATE cxx_std_17)
target_compile_definitions(BotMovementDispatchTest PRIVATE MANGOSBOT_ZERO)
target_include_directories(BotMovementDispatchTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(BotMovementDispatchTest PRIVATE /EHsc)
endif()
add_test(NAME BotMovementDispatchTest COMMAND BotMovementDispatchTest)
set_tests_properties(BotMovementDispatchTest PROPERTIES TIMEOUT 20)
add_executable(RouteOrderJoinTest RouteOrderJoinTest.cpp)
target_compile_features(RouteOrderJoinTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(RouteOrderJoinTest PRIVATE /EHsc)
endif()
add_test(NAME RouteOrderJoinTest COMMAND RouteOrderJoinTest)
set_tests_properties(RouteOrderJoinTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/RandomPlayerbotFactory.cpp"
    "    std::vector<std::future<void>> account_creations;" "    //LoginDatabase.PExecute" BotAccountCreation.inc)
extract_native_fragment("${TRAVEL_ROOT}/RandomPlayerbotFactory.cpp"
    "    std::vector<std::future<void>> bot_creations;" "    std::vector<Player*> players;" BotCreationSaves.inc)
add_executable(BotCreationLifecycleTest BotCreationLifecycleTest.cpp)
target_compile_features(BotCreationLifecycleTest PRIVATE cxx_std_17)
target_compile_definitions(BotCreationLifecycleTest PRIVATE MANGOSBOT_ZERO)
target_include_directories(BotCreationLifecycleTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(BotCreationLifecycleTest PRIVATE /EHsc)
endif()
add_test(NAME BotCreationLifecycleTest COMMAND BotCreationLifecycleTest)
set_tests_properties(BotCreationLifecycleTest PROPERTIES TIMEOUT 60)
add_executable(BotPopulationPolicyTest BotPopulationPolicyTest.cpp)
target_compile_features(BotPopulationPolicyTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(BotPopulationPolicyTest PRIVATE /EHsc)
endif()
add_test(NAME BotPopulationPolicyTest COMMAND BotPopulationPolicyTest)
set_tests_properties(BotPopulationPolicyTest PROPERTIES TIMEOUT 20)
add_executable(TestbotWaveScheduleTest TestbotWaveScheduleTest.cpp)
target_compile_features(TestbotWaveScheduleTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TestbotWaveScheduleTest PRIVATE /EHsc)
endif()
add_test(NAME TestbotWaveScheduleTest COMMAND TestbotWaveScheduleTest)
set_tests_properties(TestbotWaveScheduleTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/WorldPosition.cpp"
    "bool WorldPosition::ClosestCorrectPoint(" "bool WorldPosition::GetReachableRandomPointOnGround(" BotRpgPoint.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/ChooseRpgTargetAction.cpp"
    "std::unordered_map<ObjectGuid, uint32> ChooseRpgTargetAction::GetTargetCounts(" "// RPG_TARGET_REUSE_20261114: one selection" BotRpgCrowd.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/MoveToRpgTargetAction.cpp"
    "    WorldPosition movePos(mapId, x, y, z);" "    if ((ai->HasStrategy(\"debug rpg\"" BotRpgApproach.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/MoveToRpgTargetAction.cpp"
    "bool MoveToRpgTargetAction::isUseful()" "    if(MEM_AI_VALUE" BotRpgUsefulPrefix.inc)
add_executable(BotRpgMovementTest BotRpgMovementTest.cpp)
target_compile_features(BotRpgMovementTest PRIVATE cxx_std_17)
target_include_directories(BotRpgMovementTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(BotRpgMovementTest PRIVATE /EHsc)
endif()
add_test(NAME BotRpgMovementTest COMMAND BotRpgMovementTest)
set_tests_properties(BotRpgMovementTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/ChooseRpgTargetAction.cpp"
    "struct ChooseRpgTargetAction::CandidateDefinitions" "// FACILITY_VISIT_20261030: also remember" BotRpgCandidateDefinitions.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/ChooseRpgTargetAction.cpp"
    "float ChooseRpgTargetAction::getMaxRelevance(" "bool ChooseRpgTargetAction::Execute(" BotRpgCandidateScore.inc)
add_executable(BotRpgTargetReuseTest BotRpgTargetReuseTest.cpp)
target_compile_features(BotRpgTargetReuseTest PRIVATE cxx_std_17)
target_include_directories(BotRpgTargetReuseTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${TRAVEL_ROOT}")
add_test(NAME BotRpgTargetReuseTest COMMAND BotRpgTargetReuseTest)
set_tests_properties(BotRpgTargetReuseTest PROPERTIES TIMEOUT 20)
add_executable(StableTargetPositionTest StableTargetPositionTest.cpp)
target_compile_features(StableTargetPositionTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(StableTargetPositionTest PRIVATE /EHsc)
endif()
add_test(NAME StableTargetPositionTest COMMAND StableTargetPositionTest)
set_tests_properties(StableTargetPositionTest PROPERTIES TIMEOUT 20)
add_executable(DuelWatchdogTest DuelWatchdogTest.cpp)
target_compile_features(DuelWatchdogTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(DuelWatchdogTest PRIVATE /EHsc)
endif()
add_test(NAME DuelWatchdogTest COMMAND DuelWatchdogTest)
set_tests_properties(DuelWatchdogTest PROPERTIES TIMEOUT 20)
add_executable(TravelRoutePolicyTest TravelRoutePolicyTest.cpp)
target_compile_features(TravelRoutePolicyTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TravelRoutePolicyTest PRIVATE /EHsc)
endif()
add_test(NAME TravelRoutePolicyTest COMMAND TravelRoutePolicyTest)
set_tests_properties(TravelRoutePolicyTest PROPERTIES TIMEOUT 20)
add_executable(AmmoRestockPolicyTest AmmoRestockPolicyTest.cpp)
target_compile_features(AmmoRestockPolicyTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(AmmoRestockPolicyTest PRIVATE /EHsc)
endif()
add_test(NAME AmmoRestockPolicyTest COMMAND AmmoRestockPolicyTest)
set_tests_properties(AmmoRestockPolicyTest PROPERTIES TIMEOUT 20)
# HUNTER_AMMO_FIX_C2_20261018
add_executable(TravelReportPurposeTest TravelReportPurposeTest.cpp)
target_compile_features(TravelReportPurposeTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TravelReportPurposeTest PRIVATE /EHsc)
endif()
add_test(NAME TravelReportPurposeTest COMMAND TravelReportPurposeTest)
set_tests_properties(TravelReportPurposeTest PROPERTIES TIMEOUT 20)
add_executable(TravelLevelGuardTest TravelLevelGuardTest.cpp)
target_compile_features(TravelLevelGuardTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TravelLevelGuardTest PRIVATE /EHsc)
endif()
add_test(NAME TravelLevelGuardTest COMMAND TravelLevelGuardTest)
set_tests_properties(TravelLevelGuardTest PROPERTIES TIMEOUT 20)
add_executable(TravelWorkRecoveryTest TravelWorkRecoveryTest.cpp)
target_compile_features(TravelWorkRecoveryTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TravelWorkRecoveryTest PRIVATE /EHsc)
endif()
add_test(NAME TravelWorkRecoveryTest COMMAND TravelWorkRecoveryTest)
set_tests_properties(TravelWorkRecoveryTest PROPERTIES TIMEOUT 20)
add_executable(GroupObjectiveProgressTest GroupObjectiveProgressTest.cpp)
target_compile_features(GroupObjectiveProgressTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(GroupObjectiveProgressTest PRIVATE /EHsc)
endif()
add_test(NAME GroupObjectiveProgressTest COMMAND GroupObjectiveProgressTest)
set_tests_properties(GroupObjectiveProgressTest PROPERTIES TIMEOUT 20)
# QUEST_ITEM_KILL_HANDOFF_20261122: header rules plus no-build source/data regression.
add_executable(QuestItemUseTest "${CORE_ROOT}/modules/mod-playerbots/tests/QuestItemUseTest.cpp")
target_compile_features(QuestItemUseTest PRIVATE cxx_std_17)
target_include_directories(QuestItemUseTest PRIVATE "${CORE_ROOT}/modules/mod-playerbots/src")
if(MSVC)
    target_compile_options(QuestItemUseTest PRIVATE /EHsc)
endif()
add_test(NAME QuestItemUseTest COMMAND QuestItemUseTest)
set_tests_properties(QuestItemUseTest PROPERTIES TIMEOUT 20)
find_program(QUEST_ITEM_NODE_EXECUTABLE NAMES node nodejs)
if(QUEST_ITEM_NODE_EXECUTABLE)
    add_test(NAME QuestItemKillHandoffTest
        COMMAND "${QUEST_ITEM_NODE_EXECUTABLE}" "${CORE_ROOT}/modules/mod-playerbots/tests/QuestItemKillHandoffTest.js")
    set_tests_properties(QuestItemKillHandoffTest PROPERTIES TIMEOUT 20)
endif()
add_executable(QuestTravelSelectionTest QuestTravelSelectionTest.cpp)
target_compile_features(QuestTravelSelectionTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(QuestTravelSelectionTest PRIVATE /EHsc)
endif()
add_test(NAME QuestTravelSelectionTest COMMAND QuestTravelSelectionTest)
set_tests_properties(QuestTravelSelectionTest PROPERTIES TIMEOUT 20)
add_executable(QuestObjectiveUseTest QuestObjectiveUseTest.cpp)
target_compile_features(QuestObjectiveUseTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(QuestObjectiveUseTest PRIVATE /EHsc)
endif()
add_test(NAME QuestObjectiveUseTest COMMAND QuestObjectiveUseTest)
set_tests_properties(QuestObjectiveUseTest PROPERTIES TIMEOUT 20)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "void Engine::UpdateActionFailureCachePeak(" "std::string Engine::GetFailureKey(" BotRetryPeak.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "bool Engine::IsFailureBackedOff(" "bool Engine::AllowBackgroundRetry(" BotRetryCache.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/Engine.cpp"
    "bool Engine::AllowBackgroundRetry(" "Engine::Engine(" BotRetryPolicy.inc)
add_executable(BotRetryIntegrationTest BotRetryIntegrationTest.cpp)
target_compile_features(BotRetryIntegrationTest PRIVATE cxx_std_17)
target_include_directories(BotRetryIntegrationTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME BotRetryIntegrationTest COMMAND BotRetryIntegrationTest)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/MovementActions.cpp"
    "bool MovementAction::UseTaxi(" "bool MovementAction::MoveOnTransport(" BotTaxiUse.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/MovementActions.cpp"
    "    //Taxi handling: Start taxi" "   //Transport handling:" BotTaxiLeg.inc)
add_executable(BotTaxiIntegrationTest BotTaxiIntegrationTest.cpp)
target_compile_features(BotTaxiIntegrationTest PRIVATE cxx_std_17)
target_include_directories(BotTaxiIntegrationTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME BotTaxiIntegrationTest COMMAND BotTaxiIntegrationTest)
set_tests_properties(BotRetryIntegrationTest BotTaxiIntegrationTest PROPERTIES TIMEOUT 20)
if(MSVC)
    target_compile_options(BotRetryIntegrationTest PRIVATE /EHsc)
    target_compile_options(BotTaxiIntegrationTest PRIVATE /EHsc)
endif()
extract_native_fragment("${CORE_ROOT}/src/game/Maps/PathFinder.cpp"
    "bool PathInfo::calculate(float" "bool PathInfo::calculate(Vector3" ForkPathFloat.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Maps/PathFinder.cpp"
    "bool PathInfo::calculate(Vector3" "    TurtleDiagnostics::Scope diagnosticPath" ForkPathVectorPrefix.inc)
extract_native_fragment("${TRAVEL_ROOT}/BroadcastHelper.cpp"
    "bool BroadcastHelper::BroadcastToChannelWithGlobalChance(" "    for (const auto& pair : toChannels)" ForkBroadcastPrefix.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/values/StatsValues.cpp"
    "bool PetIsDeadValue::Calculate()" "bool PetIsHappyValue::Calculate()" ForkPetDead.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/BattleGroundTactics.cpp"
    "        // NOT \"closest game objects static los\":" "        closePlayers =" ForkBannerCandidates.inc)
add_executable(ForkIntegrationTest ForkIntegrationTest.cpp)
target_compile_features(ForkIntegrationTest PRIVATE cxx_std_17)
target_include_directories(ForkIntegrationTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(ForkIntegrationTest PRIVATE /EHsc)
endif()
add_test(NAME ForkIntegrationTest COMMAND ForkIntegrationTest)
extract_native_fragment("${TRAVEL_ROOT}/strategy/values/TravelValues.h"
    "inline bool IsTravelSearchPending(" "    typedef std::set<uint32>" TravelPending.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/UnstuckAction.cpp"
    "    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE ||"
    "    route_safety::Context const safety" TravelUnstuckSearch.inc)
extract_native_fragment("${TRAVEL_ROOT}/PlayerbotAI.cpp"
    "FutureDestinations* future = AI_VALUE(FutureDestinations*, \"future travel destinations\");"
    "        RESET_AI_VALUE2(std::string" TravelReset.inc)
extract_native_fragment("${TRAVEL_ROOT}/TravelMgr.cpp"
    "void TravelMgr::GetPartitionsLock(" "bool TravelMgr::IsLocationLevelValid(" TravelPermit.inc)
extract_native_fragment("${TRAVEL_ROOT}/TravelMgr.cpp"
    "    sTravelMgr.GetPartitionsLock();" "    PartitionedTravelList pointMap;" TravelPermitScope.inc)
extract_native_fragment("${TRAVEL_ROOT}/strategy/actions/ChooseTravelTargetAction.cpp"
    "    PartitionedTravelList destinationList;\n    try" "    ai->TellDebug(ai->GetMaster(), \"Got \"" TravelResult.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Player.h"
    "uint32 GetAIElapsed(" "uint32 BackgroundAIDueAge(" AIClock.inc)
extract_native_fragment("${CORE_ROOT}/modules/mod-playerbots/src/playerbot/PlayerbotScripts.cpp"
    "bool IsAIUpdateDue(" "void OnAIUpdate(" AIDue.inc)
extract_native_fragment("${CORE_ROOT}/modules/mod-playerbots/src/playerbot/PlayerbotAIBase.cpp"
    "void PlayerbotAIBase::AdvanceMinimalUpdateDelay(" "void PlayerbotAIBase::SetAIInternalUpdateDelay(" AIAdvance.inc)
extract_native_fragment("${CORE_ROOT}/modules/mod-playerbots/src/playerbot/PlayerbotAI.cpp"
    "bool PlayerbotAI::HasSpell(uint32 spellid) const" "SpellCastResult PlayerbotAI::CheckSpellTargetAlignment(" AICapability.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Player.cpp"
    "bool Player::HasSpell(uint32 spell) const" "bool Player::HasActiveSpell(" NativeHasSpell.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Player.cpp"
    "void Player::SendQuestUpdateAddItem(" "void Player::SendQuestUpdateAddCreatureOrGo(" QuestItemUpdate.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Player.cpp"
    "void Player::RewardRage(" "void Player::HandleFoodEmotes(" NativeRewardRage.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "float Unit::GetTotalAuraMultiplier(" "int32 Unit::GetMaxPositiveAuraModifier(" NativeAuraMultiplier.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "float Unit::GetTotalAuraMultiplierByMiscMask(" "int32 Unit::GetTotalAuraModifierByMiscValue(" NativeAuraMaskMultiplier.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Object.cpp"
    "// Native periodic-damage bonus:" "// Add pct bonus from spell damage versus" NativePeriodicBonus.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "// Native chain avoidance" "if (damagetype == DOT)" NativeChainSpell.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Objects/Unit.cpp"
    "// Weapon-based chain spells" "if (spellProto && damagetype == DOT)" NativeChainWeapon.inc)
extract_native_fragment("${CORE_ROOT}/src/game/Spells/SpellEntry.cpp"
    "// Native skill-specific cast-time auras" "        }\n    }\n\n    if (Attributes & SPELL_ATTR_RANGED" NativeSkillCastTime.inc)
foreach(test AIClockAccountingTest NativeSpellCapabilityTest QuestItemUpdateTest NativeCustomAuraTest TravelFutureLifecycleTest)
    add_executable(${test} ${test}.cpp)
    target_compile_features(${test} PRIVATE cxx_std_17)
    target_include_directories(${test} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CORE_ROOT}/src/game/Spells")
    if(MSVC)
        target_compile_options(${test} PRIVATE /EHsc)
    endif()
    add_test(NAME ${test} COMMAND ${test})
endforeach()
set_tests_properties(TravelFutureLifecycleTest PROPERTIES TIMEOUT 20)

# Exercise the actual trainer purchase handler with deterministic stand-ins for
# its native services. This tests dispatch/payment, not the Spell engine itself.
set(TRAINER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../src/game/Handlers/NPCHandler.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TRAINER_SOURCE}")
file(READ "${TRAINER_SOURCE}" trainerSource)
string(FIND "${trainerSource}" "void WorldSession::HandleTrainerBuySpellOpcode(" trainerStart)
string(FIND "${trainerSource}" "void WorldSession::HandleGossipHelloOpcode(" trainerEnd)
if(trainerStart LESS 0 OR trainerEnd LESS trainerStart)
    message(FATAL_ERROR "Cannot isolate the native trainer handler for its regression test")
endif()
math(EXPR trainerLength "${trainerEnd} - ${trainerStart}")
string(SUBSTRING "${trainerSource}" ${trainerStart} ${trainerLength} trainerHandler)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/TrainerPurchaseHandler.inc" "${trainerHandler}")
add_executable(TrainerPurchaseTest TrainerPurchaseTest.cpp)
target_compile_features(TrainerPurchaseTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TrainerPurchaseTest PRIVATE /EHsc)
endif()
target_include_directories(TrainerPurchaseTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME TrainerPurchaseTest COMMAND TrainerPurchaseTest)

foreach(test AreaLookupIndexTest IncrementalFilterTest StaticLocationIndexTest TickDiffWindowTest UpstreamIntegrationTest)
    add_executable(${test} ${test}.cpp)
    target_compile_features(${test} PRIVATE cxx_std_17)
    target_include_directories(${test} PRIVATE ../../src/shared)
    if(MSVC)
        target_compile_options(${test} PRIVATE /EHsc /O2)
    endif()
    add_test(NAME ${test} COMMAND ${test})
endforeach()
add_executable(WeightedPermutationTest WeightedPermutationTest.cpp)
target_compile_features(WeightedPermutationTest PRIVATE cxx_std_17)
target_include_directories(WeightedPermutationTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(WeightedPermutationTest PRIVATE /EHsc /O2)
endif()
add_test(NAME WeightedPermutationTest COMMAND WeightedPermutationTest)
set_tests_properties(WeightedPermutationTest PROPERTIES TIMEOUT 60)
add_executable(PopulationSpatialIndexTest PopulationSpatialIndexTest.cpp)
target_compile_features(PopulationSpatialIndexTest PRIVATE cxx_std_17)
target_include_directories(PopulationSpatialIndexTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(PopulationSpatialIndexTest PRIVATE /EHsc /O2)
endif()
add_test(NAME PopulationSpatialIndexTest COMMAND PopulationSpatialIndexTest)
set_tests_properties(PopulationSpatialIndexTest PROPERTIES TIMEOUT 60)
add_executable(WorkSliceTest WorkSliceTest.cpp)
target_compile_features(WorkSliceTest PRIVATE cxx_std_17)
target_include_directories(WorkSliceTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(WorkSliceTest PRIVATE /EHsc)
endif()
add_test(NAME WorkSliceTest COMMAND WorkSliceTest)
set_tests_properties(WorkSliceTest PROPERTIES TIMEOUT 60)
find_package(Threads REQUIRED)
add_subdirectory(../../dep/libdeflate libdeflate)
foreach(test PacketCompressionContextTest MovementViewerSetTest)
    add_executable(${test} ${test}.cpp)
    target_compile_features(${test} PRIVATE cxx_std_17)
    target_include_directories(${test} PRIVATE ../../src/shared)
    target_link_libraries(${test} PRIVATE libdeflate Threads::Threads)
    if(MSVC)
        target_compile_options(${test} PRIVATE /EHsc /O2)
    endif()
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES TIMEOUT 60)
endforeach()
add_executable(ThreadPoolBatchTest ThreadPoolBatchTest.cpp ../../src/shared/ThreadPool.cpp)
target_compile_features(ThreadPoolBatchTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(ThreadPoolBatchTest PRIVATE /EHsc)
endif()
target_compile_definitions(ThreadPoolBatchTest PRIVATE THREADPOOL_STANDALONE_TEST)
target_include_directories(ThreadPoolBatchTest PRIVATE ../../src/shared)
target_link_libraries(ThreadPoolBatchTest PRIVATE Threads::Threads)
add_test(NAME ThreadPoolBatchTest COMMAND ThreadPoolBatchTest)
set_tests_properties(ThreadPoolBatchTest PROPERTIES TIMEOUT 60)
add_test(NAME ContentHookContract COMMAND ${CMAKE_COMMAND}
    -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../.. -P ${CMAKE_CURRENT_SOURCE_DIR}/ContentHookContract.cmake)

add_executable(MapDiscoveryTest MapDiscoveryTest.cpp)
target_compile_features(MapDiscoveryTest PRIVATE cxx_std_17)
target_include_directories(MapDiscoveryTest PRIVATE ../../src/shared)
target_link_libraries(MapDiscoveryTest PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(MapDiscoveryTest PRIVATE /EHsc)
endif()
add_test(NAME MapDiscoveryTest COMMAND MapDiscoveryTest)
set_tests_properties(MapDiscoveryTest PROPERTIES TIMEOUT 60)

add_executable(BackgroundWorldSchedulingTest BackgroundWorldSchedulingTest.cpp)
target_compile_features(BackgroundWorldSchedulingTest PRIVATE cxx_std_17)
target_include_directories(BackgroundWorldSchedulingTest PRIVATE ../../src/shared)
add_executable(IdleAiScheduleTest IdleAiScheduleTest.cpp)
target_compile_features(IdleAiScheduleTest PRIVATE cxx_std_17)
target_include_directories(IdleAiScheduleTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(IdleAiScheduleTest PRIVATE /EHsc)
endif()
add_test(NAME IdleAiScheduleTest COMMAND IdleAiScheduleTest)
set_tests_properties(IdleAiScheduleTest PROPERTIES TIMEOUT 20)
# AI_MAP_SLACK_BUDGET_20261106
add_executable(AiSlackBudgetTest AiSlackBudgetTest.cpp)
target_compile_features(AiSlackBudgetTest PRIVATE cxx_std_17)
target_include_directories(AiSlackBudgetTest PRIVATE ../../src/shared)
if(MSVC)
    target_compile_options(AiSlackBudgetTest PRIVATE /EHsc)
endif()
add_test(NAME AiSlackBudgetTest COMMAND AiSlackBudgetTest)
set_tests_properties(AiSlackBudgetTest PROPERTIES TIMEOUT 20)
# AI_PASS_SPLIT_DIAG_20261107
add_executable(AiPassSplitDiagTest AiPassSplitDiagTest.cpp)
target_compile_features(AiPassSplitDiagTest PRIVATE cxx_std_17)
target_include_directories(AiPassSplitDiagTest PRIVATE ../../src/game/Maps ../../src/shared)
if(MSVC)
    target_compile_options(AiPassSplitDiagTest PRIVATE /EHsc)
endif()
add_test(NAME AiPassSplitDiagTest COMMAND AiPassSplitDiagTest)
set_tests_properties(AiPassSplitDiagTest PROPERTIES TIMEOUT 20)
if(MSVC)
    target_compile_options(BackgroundWorldSchedulingTest PRIVATE /EHsc)
endif()
add_test(NAME BackgroundWorldSchedulingTest COMMAND BackgroundWorldSchedulingTest)
set_tests_properties(BackgroundWorldSchedulingTest PROPERTIES TIMEOUT 60)

set(DETOUR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../dep/recastnavigation/Detour)
add_executable(NavMeshLifetimeTest NavMeshLifetimeTest.cpp
    ${DETOUR_DIR}/Source/DetourAlloc.cpp ${DETOUR_DIR}/Source/DetourAssert.cpp
    ${DETOUR_DIR}/Source/DetourCommon.cpp ${DETOUR_DIR}/Source/DetourNavMesh.cpp
    ${DETOUR_DIR}/Source/DetourNavMeshBuilder.cpp ${DETOUR_DIR}/Source/DetourNavMeshQuery.cpp
    ${DETOUR_DIR}/Source/DetourNode.cpp)
target_compile_features(NavMeshLifetimeTest PRIVATE cxx_std_17)
target_compile_definitions(NavMeshLifetimeTest PRIVATE DT_VIRTUAL_QUERYFILTER=1)
target_include_directories(NavMeshLifetimeTest PRIVATE ${DETOUR_DIR}/Include)
target_link_libraries(NavMeshLifetimeTest PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(NavMeshLifetimeTest PRIVATE /EHsc)
endif()
add_test(NAME NavMeshLifetimeTest COMMAND NavMeshLifetimeTest)
set_tests_properties(NavMeshLifetimeTest PROPERTIES TIMEOUT 90)

# --- AuctionBot / market tests (PR #34, appended to the ManTech suite) ---
set(AHBOT_ROOT "${CORE_ROOT}/modules/mod-playerbots/src/ahbot")
extract_native_fragment("${TRAVEL_ROOT}/PlayerbotAI.cpp"
  "bool ChatHandler::HandleAhBotCommand(char* args)" "float PlayerbotAI::GetRange" NativeAhBotChatDispatch.inc)
extract_native_fragment("${AHBOT_ROOT}/AhBot.cpp"
  "bool AhBot::HandleAhBotCommand(ChatHandler* handler, char const* args)" "uint32 AhBot::auctionIds" NativeAhBotModuleDispatch.inc)
extract_native_fragment("${AHBOT_ROOT}/AhBot.h"
  "namespace ahbot" "#define auctionbot" NativeMarketDeclarations.inc)
extract_native_fragment("${AHBOT_ROOT}/AhBot.cpp"
  "bool ReadNumbers(" "bool QueryIds(" NativeMarketParser.inc)
extract_native_fragment("${AHBOT_ROOT}/AhBot.cpp"
  "bool AhBot::IsBotOwner(" "void AhBot::Status(" NativeMarketWork.inc)
extract_native_fragment("${AHBOT_ROOT}/AhBot.cpp"
  "bool AhBot::HandleCommand(" "// End market command implementation." NativeMarketCommands.inc)
extract_native_fragment("${CORE_ROOT}/src/game/AuctionHouse/AuctionHouseMgr.cpp"
  "void AuctionHouseObject::ExpireAuction(" "void AuctionHouseObject::Update()" NativeMarketExpiry.inc)
extract_native_fragment("${CORE_ROOT}/src/game/AuctionHouse/AuctionHouseMgr.cpp"
  "void AuctionHouseMgr::SendAuctionOutbiddedMail(" "void AuctionHouseObject::BuildListBidderItems(" NativeMarketRefund.inc)
extract_native_fragment("${CORE_ROOT}/src/game/AuctionHouse/AuctionHouseMgr.cpp"
  "std::vector<AuctionSnapshot> AuctionHouseObject::GetAuctionsSnapshotPage(" "AuctionHouseMgr::AuctionHouseMgr()" NativeMarketPage.inc)
foreach(test AhBotChatDispatchTest AhBotMarketTest AuctionSettlementTest)
  add_executable(${test} ${test}.cpp)
  target_compile_features(${test} PRIVATE cxx_std_17)
  target_include_directories(${test} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${AHBOT_ROOT}" "${CORE_ROOT}/src/shared")
  if(MSVC)
    target_compile_options(${test} PRIVATE /EHsc)
  endif()
  add_test(NAME ${test} COMMAND ${test})
  set_tests_properties(${test} PROPERTIES TIMEOUT 30)
endforeach()

# LLM behavior director: the answer parser is the only place model output
# enters the server, so its accept/reject rules are pinned here.
add_executable(LlmBehaviorProtocolTest LlmBehaviorProtocolTest.cpp "${TRAVEL_ROOT}/LlmBehaviorProtocol.cpp")
target_compile_features(LlmBehaviorProtocolTest PRIVATE cxx_std_17)
target_include_directories(LlmBehaviorProtocolTest PRIVATE "${CORE_ROOT}/dep/include")
if(MSVC)
  target_compile_options(LlmBehaviorProtocolTest PRIVATE /EHsc)
endif()
add_test(NAME LlmBehaviorProtocolTest COMMAND LlmBehaviorProtocolTest)
set_tests_properties(LlmBehaviorProtocolTest PROPERTIES TIMEOUT 20)

add_executable(TravelMovePolicyTest TravelMovePolicyTest.cpp)
target_compile_features(TravelMovePolicyTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(TravelMovePolicyTest PRIVATE /EHsc)
endif()
add_test(NAME TravelMovePolicyTest COMMAND TravelMovePolicyTest)
set_tests_properties(TravelMovePolicyTest PROPERTIES TIMEOUT 20)

# SAFE_POCKET_EGRESS_FIX_20261118: closed safe pocket left one way (RouteSafety.h).
add_executable(SafePocketEgressTest SafePocketEgressTest.cpp)
target_compile_features(SafePocketEgressTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(SafePocketEgressTest PRIVATE /EHsc)
endif()
add_test(NAME SafePocketEgressTest COMMAND SafePocketEgressTest)
set_tests_properties(SafePocketEgressTest PROPERTIES TIMEOUT 20)

# HEARTHSTONE_ROUTE_CUT_FIX_20261119: teleport leg cut (TeleportPathCut.h).
add_executable(HearthstoneRouteCutTest HearthstoneRouteCutTest.cpp)
target_compile_features(HearthstoneRouteCutTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(HearthstoneRouteCutTest PRIVATE /EHsc)
endif()
add_test(NAME HearthstoneRouteCutTest COMMAND HearthstoneRouteCutTest)
set_tests_properties(HearthstoneRouteCutTest PROPERTIES TIMEOUT 20)

# GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119 / ZONE_LEVEL_FALLBACK_FIX_20261119:
# group floor for autonomous destinations, copied group targets, zone level fallback.
add_executable(GroupFollowerTravelGuardTest GroupFollowerTravelGuardTest.cpp)
target_compile_features(GroupFollowerTravelGuardTest PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(GroupFollowerTravelGuardTest PRIVATE /EHsc)
endif()
add_test(NAME GroupFollowerTravelGuardTest COMMAND GroupFollowerTravelGuardTest)
set_tests_properties(GroupFollowerTravelGuardTest PROPERTIES TIMEOUT 20)

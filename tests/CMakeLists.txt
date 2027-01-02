# ── Catch2 Test Targets ──────────────────────────────────────────────────────────

# Analyze the same Catch2 registration macros used by compiled tests.
add_compile_definitions(CATCH_CONFIG_NO_EXPERIMENTAL_STATIC_ANALYSIS_SUPPORT)

# Test fixture directory available as compile definition
add_compile_definitions(CACTUS_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Tests behave the same at any optimization level, and -O3 with full debug info on the large
# generated programs runs this machine out of memory. Perf benchmarks set -O3 again below.
set(CACTUS_TEST_OPTIMIZATION "-O1;-g0" CACHE STRING "Compile options for test targets in Release builds")
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT CACTUS_ENABLE_COVERAGE)
    add_compile_options(${CACTUS_TEST_OPTIMIZATION})
endif()

# ── Fake raylib support library (headless behavioral tests only) ───────────────
# Test-only: provides the scripted input/window state and call-log recording
# that cactus::runtime::raylib wrappers (src/backends/cpp-entt/raylib_io.hpp)
# call into when built with CACTUS_RAYLIB_FAKE defined. Never linked into a
# real example executable.
add_library(cactus_raylib_fake STATIC EXCLUDE_FROM_ALL
    fake_raylib/fake_raylib.cpp
)
target_include_directories(cactus_raylib_fake PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(cactus_raylib_fake PUBLIC raylib)
target_compile_features(cactus_raylib_fake PRIVATE cxx_std_20)
set_property(TARGET cactus_raylib_fake PROPERTY CXX_CLANG_TIDY "")

# ── Headless-fake variant of the C++ EnTT runtime ───────────────────────────
# runtime.cpp recompiled with CACTUS_RAYLIB_FAKE defined, since the shared
# cactus_runtime_cpp_entt target (root CMakeLists.txt) is compiled once,
# without the flag, and reused by every real example executable plus
# test_runtime_stdlib. CACTUS_RAYLIB_FAKE is PUBLIC so any headless test
# executable linking this target automatically compiles its own sources
# (including the #include'd generated .cpp) with the flag too. Test-only;
# never linked into a real example.
add_library(cactus_runtime_cpp_entt_headless_fake STATIC EXCLUDE_FROM_ALL
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_all_services.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_lighting.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_meshes.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_models.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_text_3d.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/runtime_voxels.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/rule_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/voxel_surfaces.cpp
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt/persistence_file_adapter.cpp
)
target_include_directories(cactus_runtime_cpp_entt_headless_fake PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/backends/cpp-entt
)
target_compile_definitions(cactus_runtime_cpp_entt_headless_fake PUBLIC
    CACTUS_RAYLIB_FAKE
)
target_link_libraries(cactus_runtime_cpp_entt_headless_fake PUBLIC
    cactus_runtime_common
    EnTT::EnTT
    raylib
    cactus_raylib_fake
)
set_property(TARGET cactus_runtime_cpp_entt_headless_fake PROPERTY CXX_CLANG_TIDY "")
cactus_enable_coverage(cactus_runtime_cpp_entt_headless_fake)

# ── Save/restore round-trip subprocess executables (add-world-snapshot-restore
# tasks 7.1/7.2) ─────────────────────────────────────────────────────────────
# Standalone, headless, argv-mode-selected executables (not Catch2 binaries):
# a generated program driven by a hand-written main() that saves in one
# invocation and restores in another. Launched twice by
# test_persistence_roundtrip_subprocess.cpp as two genuinely separate OS
# processes, so file-static runtime holders cannot leak between save and
# restore the way they would in a second in-process run.
cactus_add_persistence_roundtrip_subprocess(persistence_roundtrip_subprocess
    CACTUS_SOURCE "examples/stdlib-fixtures/world_persistence.cactus"
    BACKEND cpp-entt
    MAIN_SOURCE persistence_roundtrip_subprocess_main.cpp
)

# A second round-trip subprocess executable built from persistence_references_
# runtime.cactus (task 7.2): world_persistence.cactus already proves fields,
# template-evaluated construction, and hierarchy across the process boundary;
# this fixture is the one dedicated to entity_id references (mutual, absent,
# and list-nested) and a canonical asset reference (Badge.icon), so reusing it
# here proves those decode correctly through real file I/O in a fresh process
# too, not just through the in-memory adapter the way test_persistence_
# references_headless_behavior.cpp already does in-process.
cactus_add_persistence_roundtrip_subprocess(persistence_references_roundtrip_subprocess
    CACTUS_SOURCE "tests/fixtures/persistence_references_runtime.cactus"
    BACKEND cpp-entt
    MAIN_SOURCE persistence_references_roundtrip_subprocess_main.cpp
)

add_executable(test_persistence_roundtrip_subprocess test_persistence_roundtrip_subprocess.cpp)
target_include_directories(test_persistence_roundtrip_subprocess PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_persistence_roundtrip_subprocess PRIVATE
    cactus_runtime_common
    EnTT::EnTT
    Catch2::Catch2WithMain
)
target_compile_definitions(test_persistence_roundtrip_subprocess PRIVATE
    CACTUS_ROUNDTRIP_EXE_PATH="$<TARGET_FILE:persistence_roundtrip_subprocess>"
    CACTUS_REFERENCES_ROUNDTRIP_EXE_PATH="$<TARGET_FILE:persistence_references_roundtrip_subprocess>"
)
add_dependencies(test_persistence_roundtrip_subprocess
    persistence_roundtrip_subprocess
    persistence_references_roundtrip_subprocess
)
add_test(NAME PersistenceRoundtripSubprocessTests COMMAND test_persistence_roundtrip_subprocess)

# Each fixture that can save a world built twice: with the construction copies the
# compiler keeps, and with every copy kept. Both play the same frames and must
# write identical saves.
set(construction_equivalence_fixtures
    "world_persistence|examples/stdlib-fixtures/world_persistence.cactus"
    "world_persistence_dynamic|examples/stdlib-fixtures/world_persistence_dynamic.cactus"
    "persistence_references|tests/fixtures/persistence_references_runtime.cactus"
    "persistence_hierarchy|tests/fixtures/persistence_hierarchy_runtime.cactus"
    "ranged_fields_persistence|tests/fixtures/ranged_fields_persistence_runtime.cactus"
    "named_entity_access|examples/named_entity_access.cactus"
    "robot_sandbox|examples/robot-sandbox/small_world.cactus"
)
set(construction_equivalence_pairs)
set(construction_equivalence_targets)
foreach(fixture IN LISTS construction_equivalence_fixtures)
    string(REPLACE "|" ";" parts "${fixture}")
    list(GET parts 0 name)
    list(GET parts 1 source)
    set(definitions)
    if(name STREQUAL "robot_sandbox")
        set(definitions CACTUS_EQUIVALENCE_ROBOT_SANDBOX)
    endif()
    cactus_add_persistence_roundtrip_subprocess(construction_equivalence_${name}_chosen
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE construction_equivalence_main.cpp
        DEFINITIONS ${definitions}
    )
    cactus_add_persistence_roundtrip_subprocess(construction_equivalence_${name}_retained
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE construction_equivalence_main.cpp
        CODEGEN_FLAGS --retain-all-construction
        DEFINITIONS ${definitions}
    )
    list(APPEND construction_equivalence_targets
        construction_equivalence_${name}_chosen construction_equivalence_${name}_retained)
    list(APPEND construction_equivalence_pairs
        "${name}|$<TARGET_FILE:construction_equivalence_${name}_chosen>|$<TARGET_FILE:construction_equivalence_${name}_retained>")
endforeach()
list(JOIN construction_equivalence_pairs "," construction_equivalence_pair_text)
add_executable(test_construction_copy_equivalence EXCLUDE_FROM_ALL test_construction_copy_equivalence.cpp)
target_include_directories(test_construction_copy_equivalence PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_construction_copy_equivalence PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(test_construction_copy_equivalence PRIVATE
    CACTUS_EQUIVALENCE_PAIRS="${construction_equivalence_pair_text}"
)
add_dependencies(test_construction_copy_equivalence ${construction_equivalence_targets})
add_test(NAME ConstructionCopyEquivalenceTests COMMAND test_construction_copy_equivalence)

# Each fixture built without and with --parallel-handlers; both must give the
# same world digest after every frame, on any worker count.
set(parallel_equivalence_fixtures
    "parallel_handlers|tests/fixtures/parallel_handlers_runtime.cactus"
)
set(parallel_equivalence_pairs)
set(parallel_equivalence_targets)
foreach(fixture IN LISTS parallel_equivalence_fixtures)
    string(REPLACE "|" ";" parts "${fixture}")
    list(GET parts 0 name)
    list(GET parts 1 source)
    cactus_add_persistence_roundtrip_subprocess(parallel_equivalence_${name}_sequential
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE parallel_equivalence_main.cpp
        DEFINITIONS CACTUS_WORLD_DIGEST
    )
    cactus_add_persistence_roundtrip_subprocess(parallel_equivalence_${name}_parallel
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE parallel_equivalence_main.cpp
        CODEGEN_FLAGS --parallel-handlers
        DEFINITIONS CACTUS_WORLD_DIGEST
    )
    list(APPEND parallel_equivalence_targets
        parallel_equivalence_${name}_sequential parallel_equivalence_${name}_parallel)
    list(APPEND parallel_equivalence_pairs
        "${name}|$<TARGET_FILE:parallel_equivalence_${name}_sequential>|$<TARGET_FILE:parallel_equivalence_${name}_parallel>")
endforeach()
list(JOIN parallel_equivalence_pairs "," parallel_equivalence_pair_text)
add_executable(test_parallel_equivalence EXCLUDE_FROM_ALL test_parallel_equivalence.cpp)
target_include_directories(test_parallel_equivalence PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_parallel_equivalence PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(test_parallel_equivalence PRIVATE
    CACTUS_PARALLEL_PAIRS="${parallel_equivalence_pair_text}"
)
add_dependencies(test_parallel_equivalence ${parallel_equivalence_targets})
add_test(NAME ParallelEquivalenceTests COMMAND test_parallel_equivalence)

# Each fixture built without and with --trace-rules; tracing must not change the
# world after any frame, and two traced runs must write the same trace.
set(trace_equivalence_fixtures
    "gunfire|tests/fixtures/rule_trace/gunfire.cactus"
    "parallel_handlers|tests/fixtures/parallel_handlers_runtime.cactus"
)
set(trace_equivalence_pairs)
set(trace_equivalence_targets)
foreach(fixture IN LISTS trace_equivalence_fixtures)
    string(REPLACE "|" ";" parts "${fixture}")
    list(GET parts 0 name)
    list(GET parts 1 source)
    cactus_add_persistence_roundtrip_subprocess(trace_equivalence_${name}_untraced
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE trace_equivalence_main.cpp
        DEFINITIONS CACTUS_WORLD_DIGEST
    )
    cactus_add_persistence_roundtrip_subprocess(trace_equivalence_${name}_traced
        CACTUS_SOURCE "${source}"
        BACKEND cpp-entt
        MAIN_SOURCE trace_equivalence_main.cpp
        CODEGEN_FLAGS --trace-rules
        DEFINITIONS CACTUS_WORLD_DIGEST CACTUS_TRACED
    )
    list(APPEND trace_equivalence_targets trace_equivalence_${name}_untraced trace_equivalence_${name}_traced)
    list(APPEND trace_equivalence_pairs
        "${name}|$<TARGET_FILE:trace_equivalence_${name}_untraced>|$<TARGET_FILE:trace_equivalence_${name}_traced>")
endforeach()
list(JOIN trace_equivalence_pairs "," trace_equivalence_pair_text)
add_executable(test_trace_equivalence EXCLUDE_FROM_ALL test_trace_equivalence.cpp)
target_include_directories(test_trace_equivalence PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_trace_equivalence PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(test_trace_equivalence PRIVATE
    CACTUS_TRACE_PAIRS="${trace_equivalence_pair_text}"
)
add_dependencies(test_trace_equivalence ${trace_equivalence_targets})
add_test(NAME TraceEquivalenceTests COMMAND test_trace_equivalence)

# The fixture built with and without projection fusion must draw the same rows and keep the same world.
foreach(fusion_variant IN ITEMS fused stored)
    set(fusion_flags)
    if(fusion_variant STREQUAL "stored")
        set(fusion_flags --no-projection-fusion)
    endif()
    cactus_add_persistence_roundtrip_subprocess(projection_fusion_${fusion_variant}
        CACTUS_SOURCE examples/stdlib-fixtures/projection_fusion.cactus
        BACKEND cpp-entt
        MAIN_SOURCE projection_fusion_main.cpp
        CODEGEN_FLAGS ${fusion_flags}
        DEFINITIONS CACTUS_WORLD_DIGEST
    )
endforeach()
add_executable(test_projection_fusion_headless_behavior EXCLUDE_FROM_ALL test_projection_fusion_headless_behavior.cpp)
target_include_directories(test_projection_fusion_headless_behavior PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_projection_fusion_headless_behavior PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(test_projection_fusion_headless_behavior PRIVATE
    CACTUS_FUSED_EXE="$<TARGET_FILE:projection_fusion_fused>"
    CACTUS_STORED_EXE="$<TARGET_FILE:projection_fusion_stored>"
)
add_dependencies(test_projection_fusion_headless_behavior projection_fusion_fused projection_fusion_stored)
add_test(NAME test_projection_fusion_headless_behavior COMMAND test_projection_fusion_headless_behavior)

# The fixture built to walk storage as creation order and built to sort every pass must draw the same rows.
foreach(order_variant IN ITEMS walked sorted)
    set(order_flags)
    if(order_variant STREQUAL "sorted")
        set(order_flags --always-sort-rows)
    endif()
    cactus_add_persistence_roundtrip_subprocess(storage_order_${order_variant}
        CACTUS_SOURCE examples/stdlib-fixtures/storage_order.cactus
        BACKEND cpp-entt
        MAIN_SOURCE storage_order_main.cpp
        CODEGEN_FLAGS ${order_flags}
        DEFINITIONS CACTUS_WORLD_DIGEST CACTUS_CHECK_STORAGE_ORDER
    )
endforeach()
add_executable(test_storage_order_headless_behavior EXCLUDE_FROM_ALL test_storage_order_headless_behavior.cpp)
target_include_directories(test_storage_order_headless_behavior PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_storage_order_headless_behavior PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(test_storage_order_headless_behavior PRIVATE
    CACTUS_WALKED_EXE="$<TARGET_FILE:storage_order_walked>"
    CACTUS_SORTED_EXE="$<TARGET_FILE:storage_order_sorted>"
)
add_dependencies(test_storage_order_headless_behavior storage_order_walked storage_order_sorted)
add_test(NAME test_storage_order_headless_behavior COMMAND test_storage_order_headless_behavior)

# Coverage gate threshold evaluation (no instrumented build needed)
function(cactus_add_coverage_threshold_case CASE_NAME)
    cmake_parse_arguments(CASE "TESTS_FAILED" "SUMMARY;THRESHOLD;EXPECT;EXPECT_OUTPUT" "" ${ARGN})
    add_test(NAME CoverageThreshold.${CASE_NAME}
        COMMAND "${CMAKE_COMMAND}"
                "-DCHECK_SCRIPT=${CMAKE_SOURCE_DIR}/cmake/CactusCoverageCheck.cmake"
                "-DSUMMARY_JSON=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/coverage/${CASE_SUMMARY}"
                "-DTHRESHOLD=${CASE_THRESHOLD}"
                "-DTESTS_FAILED=${CASE_TESTS_FAILED}"
                "-DEXPECT=${CASE_EXPECT}"
                "-DEXPECT_OUTPUT=${CASE_EXPECT_OUTPUT}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/coverage_threshold_case.cmake"
    )
endfunction()

cactus_add_coverage_threshold_case(below
    SUMMARY summary_below_90.json THRESHOLD 90
    EXPECT fail EXPECT_OUTPUT "89\\.5%.*threshold 90%")
cactus_add_coverage_threshold_case(at
    SUMMARY summary_at_90.json THRESHOLD 90
    EXPECT pass EXPECT_OUTPUT "90%.*threshold 90%")
cactus_add_coverage_threshold_case(above
    SUMMARY summary_above_90.json THRESHOLD 90
    EXPECT pass EXPECT_OUTPUT "91\\.25%.*threshold 90%")
cactus_add_coverage_threshold_case(lowered_threshold
    SUMMARY summary_below_90.json THRESHOLD 85
    EXPECT pass EXPECT_OUTPUT "89\\.5%.*threshold 85%")
cactus_add_coverage_threshold_case(raised_threshold
    SUMMARY summary_above_90.json THRESHOLD 95
    EXPECT fail EXPECT_OUTPUT "91\\.25%.*threshold 95%")
cactus_add_coverage_threshold_case(tests_failed
    SUMMARY summary_above_90.json THRESHOLD 90 TESTS_FAILED
    EXPECT fail EXPECT_OUTPUT "91\\.25%.*threshold 90%.*tests failed")

# Lexer tests
add_executable(test_lexer test_lexer.cpp)
target_link_libraries(test_lexer PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME LexerTests COMMAND test_lexer)

# Parser tests
add_executable(test_parser test_parser.cpp)
target_link_libraries(test_parser PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME ParserTests COMMAND test_parser)

# Error reporter tests
add_executable(test_error_reporter test_error_reporter.cpp)
target_link_libraries(test_error_reporter PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME ErrorReporterTests COMMAND test_error_reporter)

# Semantic analysis tests
add_executable(test_semantic test_semantic.cpp)
target_link_libraries(test_semantic PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticTests COMMAND test_semantic)

add_executable(test_semantic_const test_semantic_const.cpp)
target_link_libraries(test_semantic_const PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_const PRIVATE
    CACTUS_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
add_test(NAME SemanticConstTests COMMAND test_semantic_const)

add_executable(test_semantic_collider_queries test_semantic_collider_queries.cpp)
target_link_libraries(test_semantic_collider_queries PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_collider_queries PRIVATE
    CACTUS_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME SemanticColliderQueryTests COMMAND test_semantic_collider_queries)

add_executable(test_native_result_ordering test_native_result_ordering.cpp)
target_link_libraries(test_native_result_ordering PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_native_result_ordering PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME NativeResultOrderingTests COMMAND test_native_result_ordering)

add_executable(test_semantic_reduce test_semantic_reduce.cpp)
target_link_libraries(test_semantic_reduce PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticReduceTests COMMAND test_semantic_reduce)

add_executable(test_semantic_staging test_semantic_staging.cpp)
target_link_libraries(test_semantic_staging PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticStagingTests COMMAND test_semantic_staging)

add_executable(test_semantic_keep test_semantic_keep.cpp)
target_link_libraries(test_semantic_keep PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticKeepTests COMMAND test_semantic_keep)

add_executable(test_semantic_relations test_semantic_relations.cpp)
target_link_libraries(test_semantic_relations PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticRelationsTests COMMAND test_semantic_relations)

add_executable(test_query_cost_diagnostics test_query_cost_diagnostics.cpp)
target_link_libraries(test_query_cost_diagnostics PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_query_cost_diagnostics PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME QueryCostDiagnosticsTests COMMAND test_query_cost_diagnostics)

add_executable(test_blend_weight_diagnostics test_blend_weight_diagnostics.cpp)
target_link_libraries(test_blend_weight_diagnostics PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_blend_weight_diagnostics PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME BlendWeightDiagnosticsTests COMMAND test_blend_weight_diagnostics)

add_executable(test_drawing_rules test_drawing_rules.cpp)
target_link_libraries(test_drawing_rules PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_drawing_rules PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME DrawingRuleTests COMMAND test_drawing_rules)

add_executable(test_encoding_diagnostics test_encoding_diagnostics.cpp)
target_link_libraries(test_encoding_diagnostics PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_encoding_diagnostics PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME EncodingDiagnosticsTests COMMAND test_encoding_diagnostics)

add_executable(test_pair_plans test_pair_plans.cpp)
target_link_libraries(test_pair_plans PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME PairPlanTests COMMAND test_pair_plans)

add_executable(test_tree_walks test_tree_walks.cpp)
target_link_libraries(test_tree_walks PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_tree_walks PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME TreeWalkTests COMMAND test_tree_walks)

add_executable(test_ui_measurements test_ui_measurements.cpp)
target_link_libraries(test_ui_measurements PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_ui_measurements PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME UiMeasurementTests COMMAND test_ui_measurements)

add_executable(test_semantic_trait_parameters test_semantic_trait_parameters.cpp)
target_link_libraries(test_semantic_trait_parameters PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_trait_parameters PRIVATE
    CACTUS_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
add_test(NAME SemanticTraitParametersTests COMMAND test_semantic_trait_parameters)

add_executable(test_semantic_command_targets test_semantic_command_targets.cpp)
target_link_libraries(test_semantic_command_targets PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticCommandTargetsTests COMMAND test_semantic_command_targets)

add_executable(test_archetype_reachability test_archetype_reachability.cpp)
target_link_libraries(test_archetype_reachability PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME ArchetypeReachabilityTests COMMAND test_archetype_reachability)

add_executable(test_keep_inputs test_keep_inputs.cpp)
target_link_libraries(test_keep_inputs PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_keep_inputs PRIVATE CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME KeepInputsTests COMMAND test_keep_inputs)

add_executable(test_field_folds test_field_folds.cpp)
target_link_libraries(test_field_folds PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME FieldFoldsTests COMMAND test_field_folds)

add_executable(test_hierarchy_forest test_hierarchy_forest.cpp)
target_link_libraries(test_hierarchy_forest PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_hierarchy_forest PRIVATE
    CACTUS_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME HierarchyForestTests COMMAND test_hierarchy_forest)

add_executable(test_delivery_cycles test_delivery_cycles.cpp)
target_link_libraries(test_delivery_cycles PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME DeliveryCyclesTests COMMAND test_delivery_cycles)

add_executable(test_parallel_batches test_parallel_batches.cpp)
target_link_libraries(test_parallel_batches PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_parallel_batches PRIVATE CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME ParallelBatchesTests COMMAND test_parallel_batches)

add_executable(test_semantic_states test_semantic_states.cpp)
target_link_libraries(test_semantic_states PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticStatesTests COMMAND test_semantic_states)

add_executable(test_semantic_single_traits test_semantic_single_traits.cpp)
target_link_libraries(test_semantic_single_traits PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticSingleTraitsTests COMMAND test_semantic_single_traits)

add_executable(test_semantic_rule_repeat test_semantic_rule_repeat.cpp)
target_link_libraries(test_semantic_rule_repeat PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticRuleRepeatTests COMMAND test_semantic_rule_repeat)

add_executable(test_semantic_trait_dimensions test_semantic_trait_dimensions.cpp)
target_link_libraries(test_semantic_trait_dimensions PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticTraitDimensionsTests COMMAND test_semantic_trait_dimensions)

add_executable(test_semantic_duration test_semantic_duration.cpp)
target_link_libraries(test_semantic_duration PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticDurationTests COMMAND test_semantic_duration)

add_executable(test_semantic_pair_without test_semantic_pair_without.cpp)
target_link_libraries(test_semantic_pair_without PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticPairWithoutTests COMMAND test_semantic_pair_without)

add_executable(test_projection_fusion test_projection_fusion.cpp)
target_link_libraries(test_projection_fusion PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_projection_fusion PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME ProjectionFusionTests COMMAND test_projection_fusion)

add_executable(test_pass_plans test_pass_plans.cpp)
target_link_libraries(test_pass_plans PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_pass_plans PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME PassPlanTests COMMAND test_pass_plans)

add_executable(test_projection_rules test_projection_rules.cpp)
target_link_libraries(test_projection_rules PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_projection_rules PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME ProjectionRulesTests COMMAND test_projection_rules)

add_executable(test_walked_storage test_walked_storage.cpp)
target_link_libraries(test_walked_storage PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_walked_storage PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME WalkedStorageTests COMMAND test_walked_storage)

add_executable(test_semantic_disjoint_domains test_semantic_disjoint_domains.cpp)
target_link_libraries(test_semantic_disjoint_domains PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticDisjointDomainsTests COMMAND test_semantic_disjoint_domains)

add_executable(test_semantic_commit_order test_semantic_commit_order.cpp)
target_link_libraries(test_semantic_commit_order PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_commit_order PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME SemanticCommitOrderTests COMMAND test_semantic_commit_order)

add_executable(test_semantic_input_calls test_semantic_input_calls.cpp)
target_link_libraries(test_semantic_input_calls PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_input_calls PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME SemanticInputCallsTests COMMAND test_semantic_input_calls)

add_executable(test_semantic_self_command_order test_semantic_self_command_order.cpp)
target_link_libraries(test_semantic_self_command_order PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticSelfCommandOrderTests COMMAND test_semantic_self_command_order)

add_executable(test_semantic_required_links test_semantic_required_links.cpp)
target_link_libraries(test_semantic_required_links PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticRequiredLinksTests COMMAND test_semantic_required_links)

add_executable(test_semantic_let_fields test_semantic_let_fields.cpp)
target_link_libraries(test_semantic_let_fields PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticLetFieldsTests COMMAND test_semantic_let_fields)

add_executable(test_semantic_clamped_fields test_semantic_clamped_fields.cpp)
target_link_libraries(test_semantic_clamped_fields PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticClampedFieldsTests COMMAND test_semantic_clamped_fields)

add_executable(test_semantic_phase_rate test_semantic_phase_rate.cpp)
target_link_libraries(test_semantic_phase_rate PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticPhaseRateTests COMMAND test_semantic_phase_rate)

add_executable(test_semantic_time_spans test_semantic_time_spans.cpp)
target_link_libraries(test_semantic_time_spans PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_semantic_time_spans PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME SemanticTimeSpansTests COMMAND test_semantic_time_spans)

add_executable(test_semantic_ranged_fields test_semantic_ranged_fields.cpp)
target_link_libraries(test_semantic_ranged_fields PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticRangedFieldsTests COMMAND test_semantic_ranged_fields)

add_executable(test_semantic_function_loops test_semantic_function_loops.cpp)
target_link_libraries(test_semantic_function_loops PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticFunctionLoopsTests COMMAND test_semantic_function_loops)

# Unified name resolution tests (unified-name-resolution change)
add_executable(test_name_resolution test_name_resolution.cpp)
target_link_libraries(test_name_resolution PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME NameResolutionTests COMMAND test_name_resolution)

# EnTT codegen tests
add_executable(test_codegen_entt test_codegen_entt.cpp)
target_link_libraries(test_codegen_entt PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_codegen_entt PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME CodegenEnttTests COMMAND test_codegen_entt)

add_executable(test_codegen_reachable_rendering test_codegen_reachable_rendering.cpp)
target_link_libraries(test_codegen_reachable_rendering PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_codegen_reachable_rendering PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME CodegenReachableRenderingTests COMMAND test_codegen_reachable_rendering)

add_executable(test_render_services test_render_services.cpp)
target_link_libraries(test_render_services PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_render_services PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME RenderServicesTests COMMAND test_render_services)

add_executable(test_codegen_parallel test_codegen_parallel.cpp)
target_link_libraries(test_codegen_parallel PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
add_test(NAME CodegenParallelTests COMMAND test_codegen_parallel)

add_executable(test_codegen_const test_codegen_const.cpp)
target_link_libraries(test_codegen_const PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
add_test(NAME CodegenConstTests COMMAND test_codegen_const)

# Module resolver tests
add_executable(test_module_resolver test_module_resolver.cpp)
target_link_libraries(test_module_resolver PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_module_resolver PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME ModuleResolverTests COMMAND test_module_resolver)

# Decorated persistence metadata tests (add-world-save-restore change)
add_executable(test_persistence_metadata test_persistence_metadata.cpp)
target_link_libraries(test_persistence_metadata PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME PersistenceMetadataTests COMMAND test_persistence_metadata)

# World snapshot document tests (add-world-save-restore change)
add_executable(test_persistence_document test_persistence_document.cpp)
target_link_libraries(test_persistence_document PRIVATE cactus_runtime_common Catch2::Catch2WithMain)
add_test(NAME PersistenceDocumentTests COMMAND test_persistence_document)

add_executable(test_persistence_validation test_persistence_validation.cpp)
target_link_libraries(test_persistence_validation PRIVATE cactus_runtime_common Catch2::Catch2WithMain)
add_test(NAME PersistenceValidationTests COMMAND test_persistence_validation)

# Creation/structural provenance codegen tests (add-world-save-restore change)
add_executable(test_persistence_provenance_codegen test_persistence_provenance_codegen.cpp)
target_link_libraries(test_persistence_provenance_codegen PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_persistence_provenance_codegen PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME PersistenceProvenanceCodegenTests COMMAND test_persistence_provenance_codegen)

add_executable(test_construction_retention test_construction_retention.cpp)
target_link_libraries(test_construction_retention PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
add_test(NAME ConstructionRetentionTests COMMAND test_construction_retention)

add_executable(test_persistence_restore_codegen test_persistence_restore_codegen.cpp)
target_link_libraries(test_persistence_restore_codegen PRIVATE cactus_backend_cpp_entt Catch2::Catch2WithMain)
add_test(NAME PersistenceRestoreCodegenTests COMMAND test_persistence_restore_codegen)

# Module artifact tests
add_executable(test_module_artifact test_module_artifact.cpp)
target_link_libraries(test_module_artifact PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME ModuleArtifactTests COMMAND test_module_artifact)

# Semantic analyzer multi-module tests
add_executable(test_semantic_modules test_semantic_modules.cpp)
target_link_libraries(test_semantic_modules PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticModulesTests COMMAND test_semantic_modules)

# Symbol identity tests
add_executable(test_symbol_identity test_symbol_identity.cpp)
target_link_libraries(test_symbol_identity PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_symbol_identity PRIVATE CACTUS_RAYLIB_HEADER="${raylib_SOURCE_DIR}/src/raylib.h")
add_test(NAME SymbolIdentityTests COMMAND test_symbol_identity)

# Program linker tests
add_executable(test_program_linker test_program_linker.cpp)
target_link_libraries(test_program_linker PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME ProgramLinkerTests COMMAND test_program_linker)

add_executable(test_reference_interpreter test_reference_interpreter.cpp)
target_link_libraries(test_reference_interpreter PRIVATE cactus_interp Catch2::Catch2WithMain)
target_compile_definitions(test_reference_interpreter PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME ReferenceInterpreterTests COMMAND test_reference_interpreter)

add_executable(test_reference_diff_host test_reference_diff_host.cpp)
target_link_libraries(test_reference_diff_host PRIVATE cactus_interp Catch2::Catch2WithMain)
target_compile_definitions(test_reference_diff_host PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
add_test(NAME ReferenceDiffHostTests COMMAND test_reference_diff_host)

# Multi-module integration tests
add_executable(test_multi_module_integration test_multi_module_integration.cpp)
target_link_libraries(test_multi_module_integration PRIVATE cactus_frontend cactus_backend_cpp_entt Catch2::Catch2WithMain)
add_test(NAME MultiModuleIntegrationTests COMMAND test_multi_module_integration)

# Dynamic ECS semantic tests (dynamic-ecs-language change)
add_executable(test_semantic_dynamic test_semantic_dynamic.cpp)
target_link_libraries(test_semantic_dynamic PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME SemanticDynamicTests COMMAND test_semantic_dynamic)

# Data file writer/reader tests (dynamic-ecs-language change)
add_executable(test_data_file test_data_file.cpp)
target_link_libraries(test_data_file PRIVATE cactus_frontend Catch2::Catch2WithMain)
add_test(NAME DataFileTests COMMAND test_data_file)

# Shared/backend runtime stdlib tests
add_executable(test_runtime_stdlib test_runtime_stdlib.cpp)
target_link_libraries(test_runtime_stdlib PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
target_compile_definitions(test_runtime_stdlib PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME RuntimeStdlibTests COMMAND test_runtime_stdlib)

# Sweep-and-prune broad phase tests (add-sap-broadphase change)
add_executable(test_runtime_sap_broadphase test_runtime_sap_broadphase.cpp)
target_link_libraries(test_runtime_sap_broadphase PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeSapBroadphaseTests COMMAND test_runtime_sap_broadphase)

add_executable(test_runtime_voxel_surfaces test_runtime_voxel_surfaces.cpp)
target_link_libraries(test_runtime_voxel_surfaces PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeVoxelSurfacesTests COMMAND test_runtime_voxel_surfaces)

add_executable(test_runtime_binding_index test_runtime_binding_index.cpp)
target_link_libraries(test_runtime_binding_index PRIVATE cactus_runtime_common cactus_runtime_cpp_entt_headless_fake Catch2::Catch2WithMain)
add_test(NAME RuntimeBindingIndexTests COMMAND test_runtime_binding_index)

add_executable(test_change_feeds test_change_feeds.cpp)
target_link_libraries(test_change_feeds PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME ChangeFeedsTests COMMAND test_change_feeds)

add_executable(test_keep_witnesses test_keep_witnesses.cpp)
target_link_libraries(test_keep_witnesses PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME KeepWitnessesTests COMMAND test_keep_witnesses)

add_executable(test_held_rows test_held_rows.cpp)
target_link_libraries(test_held_rows PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME HeldRowsTests COMMAND test_held_rows)

add_executable(test_row_order test_row_order.cpp)
target_link_libraries(test_row_order PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RowOrderTests COMMAND test_row_order)

add_executable(test_runtime_cell_tables test_runtime_cell_tables.cpp)
target_link_libraries(test_runtime_cell_tables PRIVATE cactus_runtime_common Catch2::Catch2WithMain)
add_test(NAME RuntimeCellTablesTests COMMAND test_runtime_cell_tables)

add_executable(test_runtime_collider_physics test_runtime_collider_physics.cpp)
target_link_libraries(test_runtime_collider_physics PRIVATE cactus_runtime_common Catch2::Catch2WithMain)
add_test(NAME RuntimeColliderPhysicsTests COMMAND test_runtime_collider_physics)

# Activation/event-scheduler runtime tests (extract-codegen-runtime-scaffolding change)
add_executable(test_runtime_activation_scheduler test_runtime_activation_scheduler.cpp)
target_link_libraries(test_runtime_activation_scheduler PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeActivationSchedulerTests COMMAND test_runtime_activation_scheduler)

add_executable(test_rule_trace_runtime test_rule_trace_runtime.cpp)
target_link_libraries(test_rule_trace_runtime PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuleTraceRuntimeTests COMMAND test_rule_trace_runtime)

add_executable(test_linearization_harness test_linearization_harness.cpp)
target_include_directories(test_linearization_harness PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test_linearization_harness PRIVATE raylib EnTT::EnTT Catch2::Catch2WithMain)
add_test(NAME LinearizationHarnessTests COMMAND test_linearization_harness)

add_executable(test_runtime_entity_allocator test_runtime_entity_allocator.cpp)
target_link_libraries(test_runtime_entity_allocator PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeEntityAllocatorTests COMMAND test_runtime_entity_allocator)

add_executable(test_runtime_hierarchy test_runtime_hierarchy.cpp)
target_link_libraries(test_runtime_hierarchy PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeHierarchyTests COMMAND test_runtime_hierarchy)

add_executable(test_relation_store test_relation_store.cpp)
target_link_libraries(test_relation_store PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RelationStoreTests COMMAND test_relation_store)

add_executable(test_derived_relations test_derived_relations.cpp)
target_link_libraries(test_derived_relations PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME DerivedRelationsTests COMMAND test_derived_relations)

add_executable(test_runtime_named_slots test_runtime_named_slots.cpp)
target_link_libraries(test_runtime_named_slots PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeNamedSlotsTests COMMAND test_runtime_named_slots)

add_executable(test_runtime_range_faults test_runtime_range_faults.cpp)
target_link_libraries(test_runtime_range_faults PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeRangeFaultsTests COMMAND test_runtime_range_faults)

# Projected-trait tracker runtime tests (extract-codegen-runtime-scaffolding change)
add_executable(test_runtime_projected_trait_tracker test_runtime_projected_trait_tracker.cpp)
# The headless runtime, so the tracker counts its work.
target_link_libraries(test_runtime_projected_trait_tracker PRIVATE cactus_runtime_common cactus_runtime_cpp_entt_headless_fake Catch2::Catch2WithMain)
add_test(NAME RuntimeProjectedTraitTrackerTests COMMAND test_runtime_projected_trait_tracker)

# DocumentIdMap runtime tests (add-world-save-restore change)
add_executable(test_runtime_document_id_map test_runtime_document_id_map.cpp)
target_link_libraries(test_runtime_document_id_map PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimeDocumentIdMapTests COMMAND test_runtime_document_id_map)

# Persistence request scheduling runtime tests (add-world-save-restore change)
add_executable(test_runtime_persistence_scheduling test_runtime_persistence_scheduling.cpp)
target_link_libraries(test_runtime_persistence_scheduling PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimePersistenceSchedulingTests COMMAND test_runtime_persistence_scheduling)

# Persistence adapter contract runtime tests (add-world-save-restore change)
add_executable(test_runtime_persistence_adapter test_runtime_persistence_adapter.cpp)
target_link_libraries(test_runtime_persistence_adapter PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimePersistenceAdapterTests COMMAND test_runtime_persistence_adapter)

# Example file adapter runtime tests (add-world-save-restore change)
add_executable(test_runtime_persistence_file_adapter test_runtime_persistence_file_adapter.cpp)
target_link_libraries(test_runtime_persistence_file_adapter PRIVATE cactus_runtime_common cactus_runtime_cpp_entt Catch2::Catch2WithMain)
add_test(NAME RuntimePersistenceFileAdapterTests COMMAND test_runtime_persistence_file_adapter)

# Default generated-main() adapter registration (add-world-save-restore task 5.4): a
# golden-text check against the real compiler output for a std.persistence-using
# fixture. Reads the generated .cpp as plain text rather than compiling/running it,
# since generated main() opens a real window (see cactus_add_headless_behavior_test's
# CACTUS_GENERATED_NO_MAIN, used by every other persistence test instead).
set(persistence_default_main_source "${CMAKE_SOURCE_DIR}/examples/stdlib-fixtures/persistence_save_events.cactus")
set(persistence_default_main_generated
    "${CACTUS_GENERATED_EXAMPLES_DIR}/test_persistence_default_main_registration.generated.cpp")
add_custom_command(
    OUTPUT "${persistence_default_main_generated}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
    COMMAND $<TARGET_FILE:cactus>
            "$<SHELL_PATH:${persistence_default_main_source}>"
            --backend cpp-entt
            --output "$<SHELL_PATH:${persistence_default_main_generated}>"
    DEPENDS cactus "${persistence_default_main_source}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Generating golden-text fixture for default persistence adapter registration"
    VERBATIM
)
add_custom_target(generate_persistence_default_main_fixture DEPENDS "${persistence_default_main_generated}")

add_executable(test_persistence_default_main_registration EXCLUDE_FROM_ALL test_persistence_default_main_registration.cpp)
add_dependencies(test_persistence_default_main_registration generate_persistence_default_main_fixture)
target_compile_definitions(test_persistence_default_main_registration PRIVATE
    CACTUS_GENERATED_CPP_PATH="${persistence_default_main_generated}"
)
target_link_libraries(test_persistence_default_main_registration PRIVATE Catch2::Catch2WithMain)
add_test(NAME PersistenceDefaultMainRegistrationTests COMMAND test_persistence_default_main_registration)

# Headless behavioral tests (example-behavior-tests capability)
cactus_add_headless_behavior_test(test_turing_machine_headless_behavior
    CACTUS_SOURCE examples/turing-machine/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_turing_machine_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_blue_square_headless_behavior
    CACTUS_SOURCE examples/blue-square/square.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_blue_square_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_passenger_boarding_headless_behavior
    CACTUS_SOURCE examples/passenger-boarding/boarding.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_passenger_boarding_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_mesh_renderer_headless_behavior
    CACTUS_SOURCE examples/mesh-renderer/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_mesh_renderer_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_model_animation_headless_behavior
    CACTUS_SOURCE examples/model-animation/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_model_animation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_model_tint_headless_behavior
    CACTUS_SOURCE tests/fixtures/model_tint_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_model_tint_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_unbound_color_channels_headless_behavior
    CACTUS_SOURCE examples/unbound_color_channels.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_unbound_color_channels_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_out_of_range_colors_headless_behavior
    CACTUS_SOURCE tests/fixtures/out_of_range_colors_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_out_of_range_colors_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_mixed_dimension_headless_behavior
    CACTUS_SOURCE tests/fixtures/mixed_dimension_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_mixed_dimension_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_color_persistence_headless_behavior
    CACTUS_SOURCE tests/fixtures/color_persistence_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_color_persistence_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_model_animation_events_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/model_animation_events.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_model_animation_events_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_animation_event_order_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/animation_event_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_animation_event_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_editor_flat_headless_behavior
    CACTUS_SOURCE tests/fixtures/editor/flat_session.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_flat_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_editor_flat_closed_headless_behavior
    CACTUS_SOURCE tests/fixtures/editor/flat_closed.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_flat_closed_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_editor_volume_headless_behavior
    CACTUS_SOURCE tests/fixtures/editor/volume_session.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_volume_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_editor_volume_closed_headless_behavior
    CACTUS_SOURCE tests/fixtures/editor/volume_closed.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_volume_closed_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_spawn_by_name_headless_behavior
    CACTUS_SOURCE tests/fixtures/editor/spawn_by_name.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_spawn_by_name_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_cursor_capture_headless_behavior
    CACTUS_SOURCE tests/fixtures/cursor_capture_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cursor_capture_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_first_person_arena_headless_behavior
    CACTUS_SOURCE examples/first-person-arena/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_first_person_arena_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_split_screen_forest_bombs_headless_behavior
    CACTUS_SOURCE examples/split-screen-forest-bombs/forest_bombs.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_split_screen_forest_bombs_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_parameterized_templates_headless_behavior
    CACTUS_SOURCE examples/parameterized_templates.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_parameterized_templates_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_deferred_field_evaluation_headless_behavior
    CACTUS_SOURCE examples/deferred_field_evaluation.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_deferred_field_evaluation_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_deferred_set_headless_behavior
    CACTUS_SOURCE examples/deferred_set.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_deferred_set_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_const_tables_headless_behavior
    CACTUS_SOURCE examples/const_tables.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_const_tables_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_rule_groups_headless_behavior
    CACTUS_SOURCE examples/rule_groups.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_rule_groups_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_named_entity_access_headless_behavior
    CACTUS_SOURCE examples/named_entity_access.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_named_entity_access_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_bracketed_trait_access_headless_behavior
    CACTUS_SOURCE examples/bracketed_trait_access.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_bracketed_trait_access_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_named_entity_headless_behavior
    CACTUS_SOURCE examples/named_entity_access.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_named_entity_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_hierarchy_query_headless_behavior
    CACTUS_SOURCE tests/fixtures/hierarchy_query_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_hierarchy_query_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_lexical_local_mutation_headless_behavior
    CACTUS_SOURCE tests/fixtures/lexical_local_mutation_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_lexical_local_mutation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_function_loops_headless_behavior
    CACTUS_SOURCE tests/fixtures/function_loops_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_function_loops_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_layout_headless_behavior
    CACTUS_SOURCE tests/fixtures/standard_ui_layout_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_layout_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_random_layout_headless_behavior
    CACTUS_SOURCE tests/fixtures/standard_ui_layout_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_random_layout_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_allocation_headless_behavior
    CACTUS_SOURCE tests/fixtures/standard_ui_layout_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_allocation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_projection_lifetime_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_lifetime_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_lifetime_headless_behavior.cpp
)
target_compile_definitions(test_projection_lifetime_headless_behavior PRIVATE CACTUS_WORLD_DIGEST)

cactus_add_headless_behavior_test(test_hierarchy_child_loop_headless_behavior
    CACTUS_SOURCE tests/fixtures/hierarchy_child_loop_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_hierarchy_child_loop_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_ui_layout_group_headless_behavior
    CACTUS_SOURCE tests/fixtures/ui_layout_group_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_ui_layout_group_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_render_headless_behavior
    CACTUS_SOURCE tests/fixtures/standard_ui_layout_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_render_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pointer_candidates_headless_behavior
    CACTUS_SOURCE tests/fixtures/pointer_candidates_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pointer_candidates_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_animation_headless_behavior
    CACTUS_SOURCE tests/fixtures/standard_ui_layout_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_animation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_standard_ui_example_headless_behavior
    CACTUS_SOURCE examples/standard-ui/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_standard_ui_example_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pair_handler_return_headless_behavior
    CACTUS_SOURCE tests/fixtures/pair_handler_return_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pair_handler_return_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_spatial_join_tuples_headless_behavior
    CACTUS_SOURCE tests/fixtures/spatial_join_tuples_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_spatial_join_tuples_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_cross_domain_spatial_join_headless_behavior
    CACTUS_SOURCE tests/fixtures/cross_domain_spatial_join_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cross_domain_spatial_join_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pairs_order_by_headless_behavior
    CACTUS_SOURCE tests/fixtures/pairs_order_by_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pairs_order_by_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_staged_predicates_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/staged_predicates.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_staged_predicates_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_staged_predicates_row_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/staged_predicates.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_staged_predicates_headless_behavior.cpp
    FORCE_ROW_STAGE
)

cactus_add_headless_behavior_test(test_commit_notify_loop_headless_behavior
    CACTUS_SOURCE tests/fixtures/commit_notify_loop_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_commit_notify_loop_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_entity_handle_reuse_headless_behavior
    CACTUS_SOURCE examples/entity_handle_reuse.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_entity_handle_reuse_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_delivery_clocks_headless_behavior
    CACTUS_SOURCE tests/fixtures/delivery_clocks_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_delivery_clocks_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_generations_headless_behavior
    CACTUS_SOURCE tests/fixtures/generations_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_generations_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_flat_query_ties_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/flat_query_ties.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_flat_query_ties_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_event_payload_reads_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/event_payload_reads.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_event_payload_reads_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_trait_parameters_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/trait_parameters.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_parameters_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_camera_view_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/camera_view.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_camera_view_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_follow_cameras_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/follow_cameras.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_follow_cameras_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_camera_projection_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/camera_projection.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_camera_projection_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_trait_lifecycle_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/trait_lifecycle.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_lifecycle_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_ranged_fields_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/ranged_fields.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_ranged_fields_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pairs_limit_headless_behavior
    CACTUS_SOURCE tests/fixtures/pairs_limit_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pairs_limit_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_rule_reductions_headless_behavior
    CACTUS_SOURCE examples/rule_reductions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_rule_reductions_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_product_and_color_reducers_headless_behavior
    CACTUS_SOURCE examples/product_and_color_reducers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_product_and_color_reducers_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_rule_keep_headless_behavior
    CACTUS_SOURCE examples/rule_keep.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_rule_keep_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_keep_chains_headless_behavior
    CACTUS_SOURCE examples/keep_chains.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_chains_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_generalized_keep_headless_behavior
    CACTUS_SOURCE examples/generalized_keep.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_generalized_keep_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_keep_order_headless_behavior
    CACTUS_SOURCE tests/fixtures/keep_order_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_host_edits_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/host_edits.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_host_edits_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_host_edit_states_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/host_edit_states.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_host_edit_states_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_sums_and_places_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/sums_and_places.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_sums_and_places_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_state_churn_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/state_churn.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_state_churn_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_range_churn_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/range_churn.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_range_churn_headless_behavior.cpp
)

# Every keep run is also evaluated fully and compared (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_range_keeps_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/range_keeps.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_range_keeps_headless_behavior.cpp
)
target_compile_definitions(test_range_keeps_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

# Every keep run is also evaluated fully and compared (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_clamped_keeps_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/clamped_keeps.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_clamped_keeps_headless_behavior.cpp
)
target_compile_definitions(test_clamped_keeps_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

cactus_add_headless_behavior_test(test_keep_churn_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/keep_churn.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_churn_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_relation_churn_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/relation_churn.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_churn_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_route_churn_headless_behavior
    CACTUS_SOURCE tests/fixtures/interp/route_churn.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_route_churn_headless_behavior.cpp
)

# Every keep run is also evaluated fully and compared (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_incremental_keep_headless_behavior
    CACTUS_SOURCE tests/fixtures/incremental_keep_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_incremental_keep_headless_behavior.cpp
)
target_compile_definitions(test_incremental_keep_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

# Every keep that relations join runs by changes and is compared with a full run (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_relation_keeps_headless_behavior
    CACTUS_SOURCE tests/fixtures/relation_keeps_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_keeps_headless_behavior.cpp
)
target_compile_definitions(test_relation_keeps_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

# Every skipped or narrowed phase handler also runs whole and is compared (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_incremental_phase_handlers_headless_behavior
    CACTUS_SOURCE examples/incremental_phase_handlers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_incremental_phase_handlers_headless_behavior.cpp
)
target_compile_definitions(test_incremental_phase_handlers_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

# Every skipped or narrowed reader of a state also runs whole and is compared (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_storage_writes_headless_behavior
    CACTUS_SOURCE tests/fixtures/storage_writes.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_storage_writes_headless_behavior.cpp
)
target_compile_definitions(test_storage_writes_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

# Every held row list is compared with a fresh one on each run (CACTUS_INCREMENTAL_CHECK).
cactus_add_headless_behavior_test(test_maintained_rows_headless_behavior
    CACTUS_SOURCE tests/fixtures/maintained_rows_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_maintained_rows_headless_behavior.cpp
)
target_compile_definitions(test_maintained_rows_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

cactus_add_headless_behavior_test(test_field_folds_headless_behavior
    CACTUS_SOURCE tests/fixtures/field_folds.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_field_folds_headless_behavior.cpp
)
target_compile_definitions(test_field_folds_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

cactus_add_headless_behavior_test(test_reduced_relation_keep_headless_behavior
    CACTUS_SOURCE tests/fixtures/reduced_relation_keep.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_reduced_relation_keep_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_relations_headless_behavior
    CACTUS_SOURCE examples/relations.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relations_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_derived_relations_headless_behavior
    CACTUS_SOURCE examples/derived_relations.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_derived_relations_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_relation_row_joins_headless_behavior
    CACTUS_SOURCE examples/relation_row_joins.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_row_joins_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_relation_end_reads_headless_behavior
    CACTUS_SOURCE examples/relation_end_reads.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_end_reads_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_grid_region_joins_headless_behavior
    CACTUS_SOURCE examples/grid_region_joins.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_grid_region_joins_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_mixed_number_pairs_headless_behavior
    CACTUS_SOURCE tests/fixtures/mixed_number_pairs_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_mixed_number_pairs_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_relation_row_projection_headless_behavior
    CACTUS_SOURCE examples/relation_row_projection.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_row_projection_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_relation_endpoint_limits_headless_behavior
    CACTUS_SOURCE examples/relation_endpoint_limits.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_relation_endpoint_limits_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_neighbor_joins_headless_behavior
    CACTUS_SOURCE examples/neighbor_joins.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_neighbor_joins_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_collider_sweep_queries_headless_behavior
    CACTUS_SOURCE examples/collider_sweep_queries.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_collider_sweep_queries_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_character_jumping_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/character_jumping.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_character_jumping_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_character_body_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/character_body.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_character_body_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_app_quit_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/app_quit.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_app_quit_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_voxel_volume_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/voxel_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_voxel_volume_headless_behavior.cpp
)

# The same fixtures with every pair pass rebuilt from full snapshots: the
# persistent binding indexes must not change any observable result.
cactus_add_headless_behavior_test(test_voxel_volume_unindexed_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/voxel_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_voxel_volume_headless_behavior.cpp
    NO_INDEXED_JOINS
)

cactus_add_headless_behavior_test(test_neighbor_joins_unindexed_headless_behavior
    CACTUS_SOURCE examples/neighbor_joins.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_neighbor_joins_headless_behavior.cpp
    NO_INDEXED_JOINS
)

cactus_add_headless_behavior_test(test_character_body_unindexed_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/character_body.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_character_body_headless_behavior.cpp
    NO_INDEXED_JOINS
)

# The same fixtures with every index structure the compiler would not choose:
# hashed keys, one static store per index, and a grid cell far smaller than
# any member. Results must match the chosen structures exactly.
foreach(fixture IN ITEMS
        "voxel_volume|examples/stdlib-fixtures/voxel_volume.cactus"
        "neighbor_joins|examples/neighbor_joins.cactus"
        "character_body|examples/stdlib-fixtures/character_body.cactus"
        "collider_sweep_queries|examples/collider_sweep_queries.cactus"
        "collision_predicates|tests/fixtures/collision_predicates_runtime.cactus"
        "cross_domain_spatial_join|tests/fixtures/cross_domain_spatial_join_runtime.cactus"
        "first_person_arena|examples/first-person-arena/main.cactus")
    string(REPLACE "|" ";" fixture_parts "${fixture}")
    list(GET fixture_parts 0 fixture_name)
    list(GET fixture_parts 1 fixture_source)
    cactus_add_headless_behavior_test(test_${fixture_name}_forced_indexes_headless_behavior
        CACTUS_SOURCE ${fixture_source}
        BACKEND cpp-entt
        TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_${fixture_name}_headless_behavior.cpp
        CODEGEN_FLAGS --force-hashed-keys --no-shared-stores --grid-cell-size=0.37
    )
endforeach()

cactus_add_headless_behavior_test(test_texture_assets_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/texture_assets.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_texture_assets_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_voxel_rendering_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/voxel_rendering.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_voxel_rendering_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_texture_flipbook_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/texture_flipbook.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_texture_flipbook_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_per_view_visibility_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/per_view_visibility.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_per_view_visibility_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_viewport_surfaces_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/viewport_selection.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_viewport_surfaces_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_viewport_selection_volume_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/viewport_selection_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_viewport_selection_volume_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_minimap_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/minimap.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_minimap_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_smooth_volume_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/smooth_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_smooth_volume_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_robot_sandbox_headless_behavior
    CACTUS_SOURCE examples/robot-sandbox/small_world.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_robot_sandbox_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_parallel_handlers_headless_behavior
    CACTUS_SOURCE tests/fixtures/parallel_handlers_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_parallel_handlers_headless_behavior.cpp
    CODEGEN_FLAGS --parallel-handlers
)

# The same with every skipped or narrowed handler run whole and compared: changes
# that parallel handlers buffer must reach their readers at the level's barrier.
cactus_add_headless_behavior_test(test_parallel_handlers_check_headless_behavior
    CACTUS_SOURCE tests/fixtures/parallel_handlers_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_parallel_handlers_headless_behavior.cpp
    CODEGEN_FLAGS --parallel-handlers
)
target_compile_definitions(test_parallel_handlers_check_headless_behavior PRIVATE CACTUS_INCREMENTAL_CHECK)

cactus_add_headless_behavior_test(test_rule_trace_headless_behavior
    CACTUS_SOURCE tests/fixtures/rule_trace/gunfire.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_rule_trace_headless_behavior.cpp
    CODEGEN_FLAGS --trace-rules
)

cactus_add_headless_behavior_test(test_cactus_dungeon_headless_behavior
    CACTUS_SOURCE examples/cactus-dungeon/small_map.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cactus_dungeon_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_trait_dimensions_headless_behavior
    CACTUS_SOURCE examples/trait_dimensions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_dimensions_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_trait_dimensions_audit_headless_behavior
    CACTUS_SOURCE examples/trait_dimensions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_dimensions_audit_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_trait_dimensions_linearization_headless_behavior
    CACTUS_SOURCE examples/trait_dimensions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_dimensions_linearization_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_carriers_and_cells_headless_behavior
    CACTUS_SOURCE examples/carriers_and_cells.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_carriers_and_cells_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_bare_creation_headless_behavior
    CACTUS_SOURCE tests/fixtures/bare_creation/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_bare_creation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_trait_dimension_lifetime_headless_behavior
    CACTUS_SOURCE tests/fixtures/trait_dimension_lifetime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_trait_dimension_lifetime_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_grid_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/grid.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_grid_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_color_helpers_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/color_helpers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_color_helpers_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_easing_curves_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/easing_curves.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_easing_curves_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_drawn_picture_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_picture.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_picture_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_drawn_picture_volume_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_picture_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_picture_volume_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_drawn_scale_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_scale.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_scale_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_effect_channels_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/effect_channels.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_effect_channels_headless_behavior.cpp
    # Tests the picture layer itself, so every projection is stored.
    CODEGEN_FLAGS --no-projection-fusion
)

cactus_add_headless_behavior_test(test_effect_channels_volume_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/effect_channels_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_effect_channels_volume_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_effect_channels_example_headless_behavior
    CACTUS_SOURCE examples/effect-channels/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_effect_channels_example_headless_behavior.cpp
    # Tests the picture layer itself, so every projection is stored.
    CODEGEN_FLAGS --no-projection-fusion
)

cactus_add_headless_behavior_test(test_noise_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/noise.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_noise_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_transform_hierarchy_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/transform_hierarchy.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_transform_hierarchy_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_hierarchy_order_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/hierarchy_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_hierarchy_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_input_actions_headless_behavior
    CACTUS_SOURCE tests/fixtures/input_actions/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_input_actions_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_commit_order_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/commit_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_commit_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_merged_delivery_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/merged_delivery.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_merged_delivery_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_spawn_query_order_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/spawn_query_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_spawn_query_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_entity_age_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/entity_age.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_entity_age_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_entity_age_persistence_headless_behavior
    CACTUS_SOURCE tests/fixtures/entity_age_persistence_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_entity_age_persistence_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_tree_walks_headless_behavior
    CACTUS_SOURCE tests/fixtures/tree_walks_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_tree_walks_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_tree_walk_stale_parent_headless_behavior
    CACTUS_SOURCE tests/fixtures/tree_walk_stale_parent_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_tree_walk_stale_parent_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_tree_walk_strategies_headless_behavior
    CACTUS_SOURCE tests/fixtures/perf/perf_tree_walk.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_tree_walk_strategies_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_ui_measurements_headless_behavior
    CACTUS_SOURCE tests/fixtures/ui_measurements_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_ui_measurements_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pair_matches_headless_behavior
    CACTUS_SOURCE tests/fixtures/pair_matches_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pair_matches_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_sibling_folds_headless_behavior
    CACTUS_SOURCE tests/fixtures/sibling_folds_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_sibling_folds_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_prefix_folds_headless_behavior
    CACTUS_SOURCE tests/fixtures/prefix_folds_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_prefix_folds_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pair_spawn_order_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/pair_spawn_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pair_spawn_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_hierarchy_links_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/hierarchy_links.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_hierarchy_links_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_hierarchy_reparent_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/hierarchy_reparent.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_hierarchy_reparent_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_team_score_reduce_headless_behavior
    CACTUS_SOURCE tests/fixtures/team_score_reduce_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_team_score_reduce_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_total_arithmetic_headless_behavior
    CACTUS_SOURCE examples/total_arithmetic.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_total_arithmetic_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_exact_duration_headless_behavior
    CACTUS_SOURCE examples/exact_duration.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_exact_duration_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_frame_step_headless_behavior
    CACTUS_SOURCE tests/fixtures/frame_step_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_frame_step_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_order_by_total_headless_behavior
    CACTUS_SOURCE tests/fixtures/order_by_total_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_order_by_total_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_creation_order_iteration_headless_behavior
    CACTUS_SOURCE tests/fixtures/creation_order_iteration_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_creation_order_iteration_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_spawn_order_headless_behavior
    CACTUS_SOURCE tests/fixtures/spawn_order_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_spawn_order_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_linearization_sample_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_sample_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_sample_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_linearization_commuting_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_commuting_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_commuting_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_linearization_disjoint_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_disjoint_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_disjoint_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_linearization_hierarchy_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_hierarchy_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_hierarchy_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_linearization_commit_order_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_commit_order_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_commit_order_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_linearization_pruned_renderer_headless_behavior
    CACTUS_SOURCE tests/fixtures/linearization_pruned_renderer.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_pruned_renderer_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_exact_accumulation_headless_behavior
    CACTUS_SOURCE examples/exact_accumulation.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_exact_accumulation_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_exact_accumulation_swapped_headless_behavior
    CACTUS_SOURCE tests/fixtures/exact_accumulation_swapped/exact_accumulation.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_exact_accumulation_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_native_field_reads_headless_behavior
    CACTUS_SOURCE examples/native_field_reads.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_native_field_reads_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_native_field_reads_swapped_headless_behavior
    CACTUS_SOURCE tests/fixtures/native_field_reads_swapped/native_field_reads.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_native_field_reads_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_accumulation_commit_round_headless_behavior
    CACTUS_SOURCE tests/fixtures/accumulation_commit_round.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_accumulation_commit_round_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_accumulation_per_cell_headless_behavior
    CACTUS_SOURCE tests/fixtures/accumulation_per_cell/accumulation_per_cell.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_accumulation_per_cell_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_reference_dump_headless_behavior
    CACTUS_SOURCE tests/fixtures/reference_dump.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_reference_dump_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_reference_dump_assets_headless_behavior
    CACTUS_SOURCE tests/fixtures/reference_dump_assets.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_reference_dump_assets_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_propagation_reparent_headless_behavior
    CACTUS_SOURCE tests/fixtures/propagation_reparent.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_propagation_reparent_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_projection_patches_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_patches.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_patches_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_projection_change_readers_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_change_readers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_change_readers_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_projection_field_orders_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_field_orders.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_field_orders_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_linearization_projections_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_field_orders.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_linearization_projections_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_fused_projection_changes_headless_behavior
    CACTUS_SOURCE tests/fixtures/fused_projection_changes.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_fused_projection_changes_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_lifecycle_without_delay_headless_behavior
    CACTUS_SOURCE tests/fixtures/lifecycle_without_delay_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_lifecycle_without_delay_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_lifecycle_route_ping_first_headless_behavior
    CACTUS_SOURCE tests/fixtures/lifecycle_route/ping_first/lifecycle_route.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_lifecycle_route_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_lifecycle_route_pong_first_headless_behavior
    CACTUS_SOURCE tests/fixtures/lifecycle_route/pong_first/lifecycle_route.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_lifecycle_route_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_projection_observers_projector_first_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_observers/projector_first/projection_observers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_observers_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_projection_observers_observer_first_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_observers/observer_first/projection_observers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_observers_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_projection_rows_headless_behavior
    CACTUS_SOURCE tests/fixtures/projection_rows/projection_rows.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_projection_rows_headless_behavior.cpp
    CONTRACT_AUDIT
)

cactus_add_headless_behavior_test(test_accumulation_storage_move_headless_behavior
    CACTUS_SOURCE tests/fixtures/accumulation_storage_move/accumulation_storage_move.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_accumulation_storage_move_headless_behavior.cpp
    CONTRACT_AUDIT
)

# Checks each access a handler makes against its contract.
cactus_add_headless_behavior_test(test_contract_audit_headless_behavior
    CACTUS_SOURCE tests/fixtures/contract_audit/contract_audit.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_contract_audit_headless_behavior.cpp
    CONTRACT_AUDIT
)

# Runs after every audited test; fails when a summarized native was never audited.
add_executable(test_contract_audit_native_coverage test_contract_audit_native_coverage.cpp)
target_link_libraries(test_contract_audit_native_coverage PRIVATE cactus_frontend Catch2::Catch2WithMain)
target_compile_definitions(test_contract_audit_native_coverage PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_CONTRACT_AUDIT_DIR="${CACTUS_CONTRACT_AUDIT_DIR}"
)
add_test(NAME ContractAuditNativeCoverageTests COMMAND test_contract_audit_native_coverage)
set_tests_properties(ContractAuditNativeCoverageTests PROPERTIES FIXTURES_REQUIRED contract_audit)
add_test(NAME ContractAuditUntakenFailureTests
    COMMAND test_contract_audit_headless_behavior "[.contract-audit-untaken]"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(ContractAuditUntakenFailureTests PROPERTIES WILL_FAIL TRUE)

cactus_add_headless_behavior_test(test_deterministic_target_selection_headless_behavior
    CACTUS_SOURCE examples/deterministic_target_selection.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_deterministic_target_selection_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_collision_predicates_headless_behavior
    CACTUS_SOURCE tests/fixtures/collision_predicates_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_collision_predicates_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_bouncy_balls_3d_headless_behavior
    CACTUS_SOURCE examples/bouncy-balls-3d/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_bouncy_balls_3d_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_bouncy_bubbles_headless_behavior
    CACTUS_SOURCE examples/bouncy-bubbles/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_bouncy_bubbles_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_gameplay_timers_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/gameplay_timers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_gameplay_timers_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_time_spans_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/time_spans.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_time_spans_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_world_persistence_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/world_persistence.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_world_persistence_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_world_persistence_dynamic_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/world_persistence_dynamic.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_world_persistence_dynamic_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_save_events_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/persistence_save_events.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_save_events_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_validation_headless_behavior
    CACTUS_SOURCE tests/fixtures/persistence_references_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_validation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_capture_scaling_headless_behavior
    CACTUS_SOURCE tests/fixtures/persistence_capture_scaling_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_capture_scaling_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_clamped_fields_headless_behavior
    CACTUS_SOURCE examples/clamped_fields.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_clamped_fields_headless_behavior.cpp
    LINEARIZATION_HARNESS
)

cactus_add_headless_behavior_test(test_clamped_fields_persistence_headless_behavior
    CACTUS_SOURCE tests/fixtures/clamped_fields_persistence_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_clamped_fields_persistence_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_phase_rate_headless_behavior
    CACTUS_SOURCE examples/phase_rate.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_phase_rate_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_game_pace_headless_behavior
    CACTUS_SOURCE tests/fixtures/game_pace_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_game_pace_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_ranged_fields_persistence_headless_behavior
    CACTUS_SOURCE tests/fixtures/ranged_fields_persistence_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_ranged_fields_persistence_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_hierarchy_headless_behavior
    CACTUS_SOURCE tests/fixtures/persistence_hierarchy_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_hierarchy_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_references_headless_behavior
    CACTUS_SOURCE tests/fixtures/persistence_references_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_references_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_persistence_save_on_load_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/persistence_save_on_load.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_persistence_save_on_load_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_particle_burst_headless_behavior
    CACTUS_SOURCE examples/particle-burst/particle_burst.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_particle_burst_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_conditional_expressions_headless_behavior
    CACTUS_SOURCE examples/conditional_expressions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_conditional_expressions_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_exclusive_states_headless_behavior
    CACTUS_SOURCE examples/exclusive_states.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_exclusive_states_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_disjoint_rule_domains_headless_behavior
    CACTUS_SOURCE examples/disjoint_rule_domains.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_disjoint_rule_domains_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_required_links_headless_behavior
    CACTUS_SOURCE examples/required_links.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_required_links_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_required_link_faults_headless_behavior
    CACTUS_SOURCE tests/fixtures/required_link_faults.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_required_link_faults_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_state_transitions_headless_behavior
    CACTUS_SOURCE examples/state_transitions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_state_transitions_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_rule_repeat_headless_behavior
    CACTUS_SOURCE tests/fixtures/rule_repeat.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_rule_repeat_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_pair_binding_without_headless_behavior
    CACTUS_SOURCE examples/pair_binding_without.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pair_binding_without_headless_behavior.cpp
)
cactus_add_headless_behavior_test(test_pair_binding_without_unindexed_headless_behavior
    CACTUS_SOURCE examples/pair_binding_without.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pair_binding_without_headless_behavior.cpp
    NO_INDEXED_JOINS
)

cactus_add_headless_behavior_test(test_singleton_traits_headless_behavior
    CACTUS_SOURCE examples/singleton_traits.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_singleton_traits_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_singleton_departure_headless_behavior
    CACTUS_SOURCE tests/fixtures/singleton_departure.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_singleton_departure_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_singleton_extern_headless_behavior
    CACTUS_SOURCE tests/fixtures/singleton_extern.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_singleton_extern_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_singleton_traits_immediate_headless_behavior
    CACTUS_SOURCE tests/fixtures/singleton_traits_immediate.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_singleton_traits_immediate_headless_behavior.cpp
)

# Real-GL visual test: proves per-row drawing actually holds on a real GPU,
# which CACTUS_RAYLIB_FAKE structurally cannot exercise (see
# cactus_add_visual_test above).
cactus_add_visual_test(test_particle_burst_visual
    CACTUS_SOURCE examples/particle-burst/particle_burst.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_particle_burst_visual.cpp
)

# Real-GL visual tests: scripted editor sessions in both dimensions.
cactus_add_visual_test(test_editor_flat_visual
    CACTUS_SOURCE examples/editor-test/editor-test.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_flat_visual.cpp
)

cactus_add_visual_test(test_editor_volume_visual
    CACTUS_SOURCE examples/editor-3d/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_editor_volume_visual.cpp
)

# Real-GL visual test: a drawing rule draws exactly its domain, in order.
cactus_add_visual_test(test_drawing_rule_domain_visual
    CACTUS_SOURCE examples/drawing-rule-domain/drawing_rule_domain.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawing_rule_domain_visual.cpp
)

# Real-GL visual test: drawing rules in layers, world and screen space, named and link reads.
cactus_add_visual_test(test_drawing_rules_visual
    CACTUS_SOURCE examples/drawing_rules.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawing_rules_visual.cpp
)

# Real-GL visual test: a shader computes std.math, std.noise, easing and total integer
# arithmetic as the CPU does.
cactus_add_visual_test(test_stage_functions_visual
    CACTUS_SOURCE examples/stdlib-fixtures/stage_functions.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_stage_functions_visual.cpp
)

# Real-GL visual test: cover and light outputs compose as specified; a fragment handler samples textures.
cactus_add_visual_test(test_cover_and_light_visual
    CACTUS_SOURCE examples/stdlib-fixtures/cover_and_light.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cover_and_light_visual.cpp
)

cactus_add_headless_behavior_test(test_cover_and_light_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/cover_and_light.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cover_and_light_headless_behavior.cpp
)

# Real-GL visual test: a batched drawing rule keeps draw order, row values and texture runs.
cactus_add_visual_test(test_drawing_rule_batching_visual
    CACTUS_SOURCE examples/stdlib-fixtures/drawing_rule_batching.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawing_rule_batching_visual.cpp
)

cactus_add_headless_behavior_test(test_drawing_rule_batching_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/drawing_rule_batching.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawing_rule_batching_headless_behavior.cpp
)

# Real-GL visual tests: surfaces draw in depth order, a viewport may read its own surface,
# and the example's light mask and water look.
cactus_add_visual_test(test_surface_order_visual
    CACTUS_SOURCE examples/stdlib-fixtures/surface_order.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_surface_order_visual.cpp
)

cactus_add_visual_test(test_viewport_surfaces_visual
    CACTUS_SOURCE examples/viewport-surfaces/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_viewport_surfaces_visual.cpp
)

# Real-GL visual tests: renderers draw the projected picture, not the simulation's pose and color.
cactus_add_visual_test(test_drawn_picture_visual
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_picture.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_picture_visual.cpp
)

cactus_add_visual_test(test_drawn_picture_volume_visual
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_picture_volume.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_picture_volume_visual.cpp
)

# Real-GL visual test: flat renderers draw the pose's scale.
cactus_add_visual_test(test_drawn_scale_visual
    CACTUS_SOURCE examples/stdlib-fixtures/drawn_scale.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_drawn_scale_visual.cpp
)

# Real-GL visual test: sprites, shapes and lines drawn by the stdlib drawing rules.
cactus_add_visual_test(test_flat_renderers_visual
    CACTUS_SOURCE examples/stdlib-fixtures/flat_renderers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_flat_renderers_visual.cpp
)

cactus_add_headless_behavior_test(test_late_lines_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/late_lines.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_late_lines_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_flat_renderers_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/flat_renderers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_flat_renderers_headless_behavior.cpp
)
# The picture layer itself, with every projection stored.
cactus_add_headless_behavior_test(test_flat_renderers_stored_headless_behavior
    CACTUS_SOURCE examples/stdlib-fixtures/flat_renderers.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_flat_renderers_headless_behavior.cpp
    CODEGEN_FLAGS --no-projection-fusion
)
target_compile_definitions(test_flat_renderers_stored_headless_behavior PRIVATE CACTUS_NO_PROJECTION_FUSION)

# Real-GL visual test: sprites and shapes keep the reference points of the extern renderers.
cactus_add_visual_test(test_flat_anchors_visual
    CACTUS_SOURCE examples/stdlib-fixtures/flat_anchors.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_flat_anchors_visual.cpp
)

# Real-GL visual test (stdlib-render-models capability): proves a
# ModelRenderer.color alpha below 255 actually renders dimmer/more
# transparent, which CACTUS_RAYLIB_FAKE structurally cannot exercise.
cactus_add_visual_test(test_model_alpha_visual
    CACTUS_SOURCE tests/fixtures/model_tint_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_model_alpha_visual.cpp
)

add_executable(test_example_cpp_compilation test_example_cpp_compilation.cpp)
target_link_libraries(test_example_cpp_compilation PRIVATE Catch2::Catch2WithMain)
add_dependencies(test_example_cpp_compilation cactus)
set_property(TARGET test_example_cpp_compilation PROPERTY CXX_CLANG_TIDY "")


target_compile_definitions(test_example_cpp_compilation PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
    CACTUS_COMPILER_PATH="$<TARGET_FILE:cactus>"
    CACTUS_CMAKE_COMMAND="${CMAKE_COMMAND}"
    CACTUS_BUILD_CONFIG="${CMAKE_BUILD_TYPE}"
    CACTUS_CLANG_FORMAT_PATH="${CLANG_FORMAT_EXE}"
    CACTUS_CLANG_TIDY_PATH="${CLANG_TIDY_EXE}"

    CACTUS_EXAMPLE_BLUE_SQUARE_SOURCE="examples/blue-square/square.cactus"
    CACTUS_EXAMPLE_BLUE_SQUARE_GENERATED_CPP="${BLUE_SQUARE_GENERATED_CPP}"
    CACTUS_EXAMPLE_BLUE_SQUARE_TARGET="example_blue_square_generated"

    CACTUS_EXAMPLE_STDLIB_EXTERN_SOURCE="examples/stdlib-fixtures/stdlib_extern_coverage.cactus"
    CACTUS_EXAMPLE_STDLIB_EXTERN_ENTT_GENERATED_CPP="${STDLIB_EXTERN_ENTT_GENERATED_CPP}"
    CACTUS_EXAMPLE_STDLIB_EXTERN_ENTT_TARGET="example_stdlib_extern_entt_generated"

    CACTUS_EXAMPLE_MESH_RENDERER_SOURCE="examples/mesh-renderer/main.cactus"
    CACTUS_EXAMPLE_MESH_RENDERER_GENERATED_CPP="${MESH_RENDERER_GENERATED_CPP}"
    CACTUS_EXAMPLE_MESH_RENDERER_TARGET="example_mesh_renderer_generated"

    CACTUS_EXAMPLE_MODEL_RENDERER_SOURCE="examples/model-renderer/main.cactus"
    CACTUS_EXAMPLE_MODEL_RENDERER_GENERATED_CPP="${MODEL_RENDERER_GENERATED_CPP}"
    CACTUS_EXAMPLE_MODEL_RENDERER_TARGET="example_model_renderer_generated"

    CACTUS_EXAMPLE_FIRST_PERSON_ARENA_SOURCE="examples/first-person-arena/main.cactus"
    CACTUS_EXAMPLE_FIRST_PERSON_ARENA_GENERATED_CPP="${FIRST_PERSON_ARENA_GENERATED_CPP}"
    CACTUS_EXAMPLE_FIRST_PERSON_ARENA_TARGET="example_first_person_arena_generated"

    CACTUS_EXAMPLE_ROBOT_SANDBOX_SOURCE="examples/robot-sandbox/main.cactus"
    CACTUS_EXAMPLE_ROBOT_SANDBOX_GENERATED_CPP="${ROBOT_SANDBOX_GENERATED_CPP}"
    CACTUS_EXAMPLE_ROBOT_SANDBOX_TARGET="example_robot_sandbox_generated"

    CACTUS_EXAMPLE_PAIR_CONTACT_SOURCE="examples/pair-contact/main.cactus"
    CACTUS_EXAMPLE_PAIR_CONTACT_GENERATED_CPP="${PAIR_CONTACT_GENERATED_CPP}"
    CACTUS_EXAMPLE_PAIR_CONTACT_TARGET="example_pair_contact_generated"

    CACTUS_EXAMPLE_BOUNCY_BUBBLES_SOURCE="examples/bouncy-bubbles/main.cactus"
    CACTUS_EXAMPLE_BOUNCY_BUBBLES_GENERATED_CPP="${BOUNCY_BUBBLES_GENERATED_CPP}"
    CACTUS_EXAMPLE_BOUNCY_BUBBLES_TARGET="example_bouncy_bubbles_generated"

    CACTUS_EXAMPLE_PLATFORMER_SOURCE="examples/platformer/platformer.cactus"
    CACTUS_EXAMPLE_PLATFORMER_GENERATED_CPP="${PLATFORMER_GENERATED_CPP}"
    CACTUS_EXAMPLE_PLATFORMER_TARGET="example_platformer_generated"

    CACTUS_EXAMPLE_WAVING_LABEL_2D_SOURCE="examples/waving-label-2d/waving_label_2d.cactus"
    CACTUS_EXAMPLE_WAVING_LABEL_2D_GENERATED_CPP="${WAVING_LABEL_2D_GENERATED_CPP}"
    CACTUS_EXAMPLE_WAVING_LABEL_2D_TARGET="example_waving_label_2d_generated"

    CACTUS_EXAMPLE_WAVING_LABEL_3D_SOURCE="examples/waving-label-3d/waving_label_3d.cactus"
    CACTUS_EXAMPLE_WAVING_LABEL_3D_GENERATED_CPP="${WAVING_LABEL_3D_GENERATED_CPP}"
    CACTUS_EXAMPLE_WAVING_LABEL_3D_TARGET="example_waving_label_3d_generated"

    CACTUS_EXAMPLE_EDITOR_TEST_SOURCE="examples/editor-test/editor-test.cactus"
    CACTUS_EXAMPLE_EDITOR_TEST_GENERATED_CPP="${EDITOR_TEST_GENERATED_CPP}"
    CACTUS_EXAMPLE_EDITOR_TEST_TARGET="example_editor_test_generated"

    CACTUS_EXAMPLE_EDITOR_3D_SOURCE="examples/editor-3d/main.cactus"
    CACTUS_EXAMPLE_EDITOR_3D_GENERATED_CPP="${EDITOR_3D_GENERATED_CPP}"
    CACTUS_EXAMPLE_EDITOR_3D_TARGET="example_editor_3d_generated"

    CACTUS_EXAMPLE_SPLIT_SCREEN_SOURCE="examples/split-screen/split_screen.cactus"
    CACTUS_EXAMPLE_SPLIT_SCREEN_GENERATED_CPP="${SPLIT_SCREEN_GENERATED_CPP}"
    CACTUS_EXAMPLE_SPLIT_SCREEN_TARGET="example_split_screen_generated"

    CACTUS_EXAMPLE_SPLIT_SCREEN_FOREST_BOMBS_SOURCE="examples/split-screen-forest-bombs/forest_bombs.cactus"
    CACTUS_EXAMPLE_SPLIT_SCREEN_FOREST_BOMBS_GENERATED_CPP="${SPLIT_SCREEN_FOREST_BOMBS_GENERATED_CPP}"
    CACTUS_EXAMPLE_SPLIT_SCREEN_FOREST_BOMBS_TARGET="example_split_screen_forest_bombs_generated"

    CACTUS_EXAMPLE_STANDARD_UI_SOURCE="examples/standard-ui/main.cactus"
    CACTUS_EXAMPLE_STANDARD_UI_GENERATED_CPP="${STANDARD_UI_GENERATED_CPP}"
    CACTUS_EXAMPLE_STANDARD_UI_TARGET="example_standard_ui_generated"

    CACTUS_EXAMPLE_PARTICLE_BURST_SOURCE="examples/particle-burst/particle_burst.cactus"
    CACTUS_EXAMPLE_PARTICLE_BURST_GENERATED_CPP="${PARTICLE_BURST_GENERATED_CPP}"
    CACTUS_EXAMPLE_PARTICLE_BURST_TARGET="example_particle_burst_generated"

    CACTUS_EXAMPLE_GRADIENT_SQUARE_SOURCE="examples/gradient-square/gradient_square.cactus"
    CACTUS_EXAMPLE_GRADIENT_SQUARE_GENERATED_CPP="${GRADIENT_SQUARE_GENERATED_CPP}"
    CACTUS_EXAMPLE_GRADIENT_SQUARE_TARGET="example_gradient_square_generated"

    CACTUS_EXAMPLE_DRAWING_RULE_DOMAIN_SOURCE="examples/drawing-rule-domain/drawing_rule_domain.cactus"
    CACTUS_EXAMPLE_DRAWING_RULE_DOMAIN_GENERATED_CPP="${DRAWING_RULE_DOMAIN_GENERATED_CPP}"
    CACTUS_EXAMPLE_DRAWING_RULE_DOMAIN_TARGET="example_drawing_rule_domain_generated"

    CACTUS_EXAMPLE_DRAWING_RULES_SOURCE="examples/drawing_rules.cactus"
    CACTUS_EXAMPLE_DRAWING_RULES_GENERATED_CPP="${DRAWING_RULES_GENERATED_CPP}"
    CACTUS_EXAMPLE_DRAWING_RULES_TARGET="example_drawing_rules_generated"

    CACTUS_EXAMPLE_VIEWPORT_SURFACES_SOURCE="examples/viewport-surfaces/main.cactus"
    CACTUS_EXAMPLE_VIEWPORT_SURFACES_GENERATED_CPP="${VIEWPORT_SURFACES_GENERATED_CPP}"
    CACTUS_EXAMPLE_VIEWPORT_SURFACES_TARGET="example_viewport_surfaces_generated"

    CACTUS_EXTERNAL_HANDLER_LINK_TARGET="example_external_handler_user_library"
    CACTUS_EXTERNAL_HANDLER_MISSING_TARGET="example_external_handler_missing_implementations"
    CACTUS_EXTERNAL_HANDLER_PARTIAL_TARGET="example_external_handler_partial_implementations"
    CACTUS_EXTERNAL_HANDLER_DISALLOWED_SET_TARGET="example_external_handler_disallowed_set"
)

add_test(NAME ExampleCppCompilationTests COMMAND test_example_cpp_compilation)

add_executable(test_cli_diagnostics test_cli_diagnostics.cpp)
target_link_libraries(test_cli_diagnostics PRIVATE Catch2::Catch2WithMain)
add_dependencies(test_cli_diagnostics cactus)
target_compile_definitions(test_cli_diagnostics PRIVATE
    CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
    CACTUS_COMPILER_PATH="$<TARGET_FILE:cactus>"
)
add_test(NAME CliDiagnosticsTests COMMAND test_cli_diagnostics)

# add_custom_command(
#     TARGET test_example_cpp_compilation POST_BUILD
#     COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -R "^ExampleCppCompilationTests$" -C $<CONFIG>
#     WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
#     COMMENT "Running focused example C++ compilation integration check"
# )


cactus_add_headless_behavior_test(test_concise_rule_notation_headless_behavior
    CACTUS_SOURCE examples/concise_rule_notation.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_concise_rule_notation_headless_behavior.cpp
)

cactus_add_headless_behavior_test(test_generated_names_headless_behavior
    CACTUS_SOURCE tests/fixtures/generated_names/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_generated_names_headless_behavior.cpp
)

# The unindexed and row-stage variants must give the same results as the planned build.
cactus_add_headless_behavior_test(test_keep_evaluation_headless_behavior
    CACTUS_SOURCE tests/fixtures/keep_evaluation_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_evaluation_headless_behavior.cpp
)
cactus_add_headless_behavior_test(test_keep_evaluation_unindexed_headless_behavior
    CACTUS_SOURCE tests/fixtures/keep_evaluation_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_evaluation_headless_behavior.cpp
    NO_INDEXED_JOINS
)
target_compile_definitions(test_keep_evaluation_unindexed_headless_behavior PRIVATE CACTUS_NO_INDEXED_JOINS)
cactus_add_headless_behavior_test(test_keep_evaluation_row_stage_headless_behavior
    CACTUS_SOURCE tests/fixtures/keep_evaluation_runtime.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_keep_evaluation_headless_behavior.cpp
    FORCE_ROW_STAGE
)

# These programs check every incremental reader against a full computation
# (keeps, handlers, indexes, derived relations, voxel surfaces) and fail on any difference.
foreach(incremental_check_target IN ITEMS
        test_rule_keep_headless_behavior test_keep_chains_headless_behavior
        test_generalized_keep_headless_behavior test_reduced_relation_keep_headless_behavior
        test_keep_order_headless_behavior
        test_keep_churn_headless_behavior test_relation_churn_headless_behavior
        test_route_churn_headless_behavior
        test_relations_headless_behavior test_derived_relations_headless_behavior
        test_relation_row_joins_headless_behavior test_relation_row_projection_headless_behavior
        test_neighbor_joins_headless_behavior test_neighbor_joins_unindexed_headless_behavior
        test_keep_evaluation_headless_behavior test_keep_evaluation_unindexed_headless_behavior
        test_keep_evaluation_row_stage_headless_behavior test_concise_rule_notation_headless_behavior
        test_camera_projection_headless_behavior test_character_body_headless_behavior
        test_character_body_unindexed_headless_behavior test_minimap_headless_behavior
        test_per_view_visibility_headless_behavior test_staged_predicates_headless_behavior
        test_staged_predicates_row_headless_behavior test_cactus_dungeon_headless_behavior
        test_robot_sandbox_headless_behavior test_first_person_arena_headless_behavior
        test_trait_dimensions_headless_behavior test_voxel_rendering_headless_behavior)
    target_compile_definitions(${incremental_check_target} PRIVATE CACTUS_INCREMENTAL_CHECK)
endforeach()

# Generated-code performance benchmarks: one rule shape per fixture, each in
# its own executable because generated programs share global names. Work
# limits run in every build; time limits only in optimized builds
# (`ctest --preset clang-o3-release -L perf`).
add_custom_target(test_generated_performance_benchmarks)
add_dependencies(test_generated_performance_benchmarks test_hierarchy_order_headless_behavior)
add_test(NAME test_perf_hierarchy_order COMMAND test_hierarchy_order_headless_behavior "[.hierarchy-perf]")
set_tests_properties(test_perf_hierarchy_order PROPERTIES LABELS perf)
cactus_add_headless_behavior_test(test_perf_turing_machine_benchmark
    CACTUS_SOURCE examples/turing-machine/main.cactus
    BACKEND cpp-entt
    TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_perf_turing_machine_benchmark.cpp
)
set_tests_properties(test_perf_turing_machine_benchmark PROPERTIES LABELS perf)
target_compile_options(test_perf_turing_machine_benchmark PRIVATE -O3)
add_dependencies(test_generated_performance_benchmarks test_perf_turing_machine_benchmark)
foreach(shape IN ITEMS static_keep union_fold equality_reduce grid_region row_join baseline own_projection
        single_commit plain_commit sweep wide_level reduced_keep required_links keep_chain
        incremental_keep drawing_rule dimension_spread timers clamped sum_encodings color_fade
        unused_transform_kind effect_folds effect_channels sprite_rows viewport_selection viewport_plain
        shape_rectangles shape_lines projected_read earlier_reader ui_frame semi_join route_repair still_transforms state_transitions field_folds origin_widening
        incremental_tick spawn_waves every_frame relation_keep_delta maintained_rows relation_keeps full_keeps
        ranged_keep editor blast_forest prefix_fold projected_fold tree_walk)
    set(perf_target test_perf_${shape}_benchmark)
    set(perf_codegen_flags)
    if(shape STREQUAL "wide_level")
        set(perf_codegen_flags --parallel-handlers)
    endif()
    cactus_add_headless_behavior_test(${perf_target}
        CACTUS_SOURCE tests/fixtures/perf/perf_${shape}.cactus
        BACKEND cpp-entt
        TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/${perf_target}.cpp
        CODEGEN_FLAGS ${perf_codegen_flags}
    )
    if(CACTUS_ENABLE_COVERAGE)
        target_compile_definitions(${perf_target} PRIVATE CACTUS_PERF_COVERAGE)
    endif()
    set_tests_properties(${perf_target} PROPERTIES LABELS perf)
    target_compile_options(${perf_target} PRIVATE -O3)
    add_dependencies(test_generated_performance_benchmarks ${perf_target})
endforeach()

# Generated programs checked for schedule independence: every pair of handlers
# a schedule leaves unordered must give the same world in both orders.
# tools/fuzz/run.py checks longer seed ranges through fuzz_schedule_slot.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(cactus_fuzz_generator "${CMAKE_SOURCE_DIR}/tools/fuzz/generate_program.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cactus_fuzz_generator}")
    add_test(NAME FuzzToolTests COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/tools/fuzz/test_fuzz.py")
    set_tests_properties(FuzzToolTests PROPERTIES ENVIRONMENT "CACTUS_BUILD_DIR=${CMAKE_BINARY_DIR}")
    foreach(cactus_fuzz_seed IN ITEMS 1 6 18 26)
        set(cactus_fuzz_program "${CMAKE_BINARY_DIR}/fuzz/seed_${cactus_fuzz_seed}/fuzz_seed_${cactus_fuzz_seed}.cactus")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" "${cactus_fuzz_generator}" ${cactus_fuzz_seed}
                    --output "${cactus_fuzz_program}"
            COMMAND_ERROR_IS_FATAL ANY
        )
        cactus_add_headless_behavior_test(test_fuzz_schedule_seed_${cactus_fuzz_seed}
            CACTUS_SOURCE "${cactus_fuzz_program}"
            BACKEND cpp-entt
            TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/linearization_survey_main.cpp
            LINEARIZATION_HARNESS
            TEST_ARGS "[linearization-pairs]"
        )
    endforeach()
    set(cactus_fuzz_slot "${CMAKE_BINARY_DIR}/fuzz/slot/fuzz_slot.cactus")
    if(NOT EXISTS "${cactus_fuzz_slot}")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" "${cactus_fuzz_generator}" 1 --module fuzz_slot
                    --output "${cactus_fuzz_slot}"
            COMMAND_ERROR_IS_FATAL ANY
        )
    endif()
    cactus_add_headless_behavior_test(fuzz_schedule_slot
        CACTUS_SOURCE "${cactus_fuzz_slot}"
        BACKEND cpp-entt
        TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/linearization_survey_main.cpp
        LINEARIZATION_HARNESS
        NO_CTEST
    )
    # Long runs rebuild this once per program; optimizing it costs more than it saves.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(fuzz_schedule_slot PRIVATE -O0 -g0)
    endif()
    # A backend refactor must not change one byte of generated C++: record a reference with
    # `generated_cpp_reference.py record` before it, then point this at that directory.
    set(CACTUS_GENERATED_CPP_REFERENCE "" CACHE PATH "Recorded generated C++ to compare every program against")
    if(CACTUS_GENERATED_CPP_REFERENCE)
        add_test(NAME GeneratedCppReference
                 COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/generated_cpp_reference.py" compare
                         "${CACTUS_GENERATED_CPP_REFERENCE}" --cactus $<TARGET_FILE:cactus>
                         --build-dir "${CMAKE_BINARY_DIR}")
        set_tests_properties(GeneratedCppReference PROPERTIES LABELS reference TIMEOUT 3600)
    endif()
endif()

add_test(NAME RenderServiceLinkTests
    COMMAND "${CMAKE_COMMAND}" -DMAP_DIR=${CACTUS_LINK_MAP_DIR} -P "${CMAKE_CURRENT_SOURCE_DIR}/check_render_service_links.cmake"
)

# Lean decides whether linked plans and contracts match their sources (formal/README.md). Optional: without Lean
# these tests are not registered.
find_program(LAKE_EXE NAMES lake HINTS "$ENV{USERPROFILE}/.elan/bin" "$ENV{HOME}/.elan/bin")
if(LAKE_EXE)
    add_executable(plan_probe EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/formal/checks/plan.cpp")
    target_link_libraries(plan_probe PRIVATE cactus_frontend)
    add_executable(footprint_probe EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/formal/checks/footprint.cpp")
    target_link_libraries(footprint_probe PRIVATE cactus_backend_cpp_entt cactus_interp)
    # The harness mode leaves out the comparison with the interpreter, which needs Catch2's main.
    cactus_add_headless_behavior_test(rows_probe
        CACTUS_SOURCE formal/checks/rows.cactus
        BACKEND cpp-entt
        TEST_SOURCE "${CMAKE_SOURCE_DIR}/formal/checks/rows.cpp"
        LINEARIZATION_HARNESS
        NO_CTEST
    )
    # It also measures the cost of row order.
    target_compile_options(rows_probe PRIVATE -O3)
    add_test(NAME SemanticProofs COMMAND "${LAKE_EXE}" build WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME LinkedPlanCheck
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckPlans.lean $<TARGET_FILE:plan_probe>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME LinkedPlanCheck.cactus-dungeon
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckPlans.lean $<TARGET_FILE:plan_probe>
                     ../examples/cactus-dungeon/main.cactus ../examples/cactus-dungeon
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME FootprintCheck
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckFootprints.lean $<TARGET_FILE:footprint_probe>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME FootprintCheck.cactus-dungeon
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckFootprints.lean $<TARGET_FILE:footprint_probe>
                     ../examples/cactus-dungeon/main.cactus ../examples/cactus-dungeon
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME RowVisitCheck
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckFootprints.lean $<TARGET_FILE:footprint_probe>
                     --rows $<TARGET_FILE:rows_probe>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME SkippedRowCheck
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckFootprints.lean $<TARGET_FILE:footprint_probe>
                     --steps $<TARGET_FILE:rows_probe>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    add_test(NAME TreeWalkCheck
             COMMAND "${LAKE_EXE}" env lean --run checks/CheckWalks.lean $<TARGET_FILE:cactus>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/formal")
    set(formal_checks TreeWalkCheck LinkedPlanCheck LinkedPlanCheck.cactus-dungeon FootprintCheck FootprintCheck.cactus-dungeon
        RowVisitCheck SkippedRowCheck)
    set_tests_properties(SemanticProofs PROPERTIES FIXTURES_SETUP semantic_proofs)
    set_tests_properties(${formal_checks} PROPERTIES FIXTURES_REQUIRED semantic_proofs)
    set_tests_properties(SemanticProofs ${formal_checks} PROPERTIES LABELS formal)
else()
    message(STATUS "Lean not found — the semantic proofs and the checks that use them are not in ctest")
endif()

# Every executable defined in this directory is a test or a test subprocess, so
# collecting them here keeps cactus_tests and coverage_check in step with new tests.
get_directory_property(cactus_test_dir_targets BUILDSYSTEM_TARGETS)
# Most test executables are EXCLUDE_FROM_ALL; build this before ctest so it never runs stale binaries.
add_custom_target(cactus_tests)
foreach(target_name IN LISTS cactus_test_dir_targets)
    get_target_property(target_type ${target_name} TYPE)
    # The fuzz slot holds whatever program the last fuzz run left there.
    if(target_type STREQUAL "EXECUTABLE" AND NOT target_name STREQUAL "fuzz_schedule_slot")
        cactus_enable_coverage(${target_name})
        set_property(GLOBAL APPEND PROPERTY CACTUS_TEST_EXECUTABLES ${target_name})
        add_dependencies(cactus_tests ${target_name})
    endif()
endforeach()
add_dependencies(cactus_tests ${CACTUS_LINK_MAP_EXAMPLES})

# One linearization-harness runner per headless fixture, for surveying which
# fixtures depend on an order their schedule does not fix. Off by default.
option(CACTUS_LINEARIZATION_SURVEY "Build a linearization-harness runner for every headless fixture" OFF)
if(CACTUS_LINEARIZATION_SURVEY)
    get_property(cactus_survey_fixtures GLOBAL PROPERTY CACTUS_HEADLESS_FIXTURES)
    foreach(cactus_survey_entry IN LISTS cactus_survey_fixtures)
        string(REPLACE "|" ";" cactus_survey_parts "${cactus_survey_entry}")
        list(GET cactus_survey_parts 0 cactus_survey_name)
        list(GET cactus_survey_parts 1 cactus_survey_source)
        cactus_add_headless_behavior_test(survey_${cactus_survey_name}
            CACTUS_SOURCE ${cactus_survey_source}
            BACKEND cpp-entt
            TEST_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/linearization_survey_main.cpp
            LINEARIZATION_HARNESS
        )
    endforeach()
endif()

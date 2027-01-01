cmake_minimum_required(VERSION 3.20)
project(cactus-compiler
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Cactus DSL Compiler — kid-friendly game language"
)

# ── C++23 Standard ──────────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ── Coverage (opt-in, Clang source-based) ──────────────────────────────────────
option(CACTUS_ENABLE_COVERAGE "Instrument project targets for Clang source-based coverage" OFF)
set(CACTUS_COVERAGE_THRESHOLD "90" CACHE STRING "Minimum gated line coverage percent for coverage_check")

if(CACTUS_ENABLE_COVERAGE AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "CACTUS_ENABLE_COVERAGE requires Clang (found '${CMAKE_CXX_COMPILER_ID}'); use the clang-coverage preset")
endif()

set(CACTUS_COVERAGE_PROFRAW_DIR "${CMAKE_BINARY_DIR}/coverage/profraw")

# The =path form must be on the compile step: on the MSVC target a link-only
# path is ignored and profiles fall back to default.profraw in the cwd.
function(cactus_enable_coverage TARGET_NAME)
    if(NOT CACTUS_ENABLE_COVERAGE)
        return()
    endif()
    target_compile_options(${TARGET_NAME} PRIVATE
        "-fprofile-instr-generate=${CACTUS_COVERAGE_PROFRAW_DIR}/%p-%m.profraw"
        -fcoverage-mapping
    )
    target_link_options(${TARGET_NAME} PRIVATE -fprofile-instr-generate)
endfunction()

# ── FetchContent Dependencies ───────────────────────────────────────────────────
include(FetchContent)

# Catch2 — Testing framework
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.2
    GIT_SHALLOW    TRUE
)

# EnTT — ECS library (header-only, for EnTT backend)
FetchContent_Declare(
    EnTT
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v3.16.0
    GIT_SHALLOW    TRUE
)

# Raylib — Presentation API (for generated code validation)
FetchContent_Declare(
    raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG        6.0
    GIT_SHALLOW    TRUE
)

# CORE-MATH — correctly rounded binary32 sin/cos/atan2/pow, so float results match on every platform
FetchContent_Declare(
    core_math
    GIT_REPOSITORY https://gitlab.inria.fr/core-math/core-math.git
    GIT_TAG        0ad8451c76003f617b1ad2b0bdfe10822619bdc3
    SOURCE_SUBDIR  no-cmake-project
)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Minimum CMake policy version" FORCE)
FetchContent_MakeAvailable(Catch2 EnTT raylib core_math)

# Declared before the project warning flags: this is third-party code.
add_library(cactus_core_math STATIC
    ${core_math_SOURCE_DIR}/src/binary32/sin/sinf.c
    ${core_math_SOURCE_DIR}/src/binary32/cos/cosf.c
    ${core_math_SOURCE_DIR}/src/binary32/atan2/atan2f.c
    ${core_math_SOURCE_DIR}/src/binary32/pow/powf.c
)
set_property(TARGET cactus_core_math PROPERTY C_STANDARD 11)
target_compile_options(cactus_core_math PRIVATE -ffp-contract=off)
set_property(TARGET cactus_core_math PROPERTY C_CLANG_TIDY "")

# GPU skinning for skeletal animation (dsl-model-animation): loaders skip the
# CPU-side animVertices buffers, so UpdateModelAnimation reduces to bone-matrix
# math and DrawMesh binds bone VBOs. Static model/mesh paths are unaffected.
target_compile_definitions(raylib PRIVATE SUPPORT_GPU_SKINNING=1)

# ── Compiler Warnings (after FetchContent so they don't apply to deps) ──────────
if(MSVC)
    add_compile_options(/W4 /WX /permissive- /bigobj)
else()
    add_compile_options(
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
        -Wno-c2y-extensions
        #-Wno-deprecated-literal-operator
        #-Wno-incompatible-pointer-types
        #-Wno-tautological-compare
    )
endif()

# ── Optional clang-tidy during build ───────────────────────────────────────────
option(CACTUS_ENABLE_BUILD_CLANG_TIDY "Run clang-tidy during normal project builds" OFF)
find_program(CLANG_FORMAT_EXE
    NAMES clang-format 
)

find_program(CLANG_TIDY_EXE
    NAMES clang-tidy
)

if(CLANG_TIDY_EXE AND CACTUS_ENABLE_BUILD_CLANG_TIDY)
    set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXE};--fix;--fix-errors;--fix-notes")
    message(STATUS "clang-tidy found: ${CLANG_TIDY_EXE} — enabled for normal build targets")
elseif(CLANG_TIDY_EXE)
    message(STATUS "clang-tidy found: ${CLANG_TIDY_EXE} — normal build integration disabled")
else()
    message(STATUS "clang-tidy not found — normal build integration disabled")
endif()

# ── Common Library ──────────────────────────────────────────────────────────────
add_library(cactus_common STATIC
    src/common/duration.cpp
    src/common/error_reporter.cpp
    src/common/string_pool.cpp
    src/common/vector_binary_ops.cpp
)
target_include_directories(cactus_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ── Reusable C++ Runtime Libraries ─────────────────────────────────────────────
add_library(cactus_runtime_common STATIC
    src/common/cactus_runtime.cpp
    src/common/value_text.cpp
    src/common/collider_physics.cpp
    src/common/persistence_document.cpp
    src/common/persistence_validation.cpp
)
target_include_directories(cactus_runtime_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cactus_runtime_common PUBLIC cactus_common raylib PRIVATE cactus_core_math)
# Public, so generated code and every runtime header user never fuse a*b+c.
target_compile_options(cactus_runtime_common PUBLIC -ffp-contract=off)

add_library(cactus_runtime_cpp_entt STATIC
    src/backends/cpp-entt/runtime.cpp
    src/backends/cpp-entt/runtime_all_services.cpp
    src/backends/cpp-entt/runtime_lighting.cpp
    src/backends/cpp-entt/runtime_meshes.cpp
    src/backends/cpp-entt/runtime_models.cpp
    src/backends/cpp-entt/runtime_text_3d.cpp
    src/backends/cpp-entt/runtime_voxels.cpp
    src/backends/cpp-entt/rule_trace.cpp
    src/backends/cpp-entt/voxel_surfaces.cpp
    src/backends/cpp-entt/persistence_file_adapter.cpp
)
target_include_directories(cactus_runtime_cpp_entt PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/backends/cpp-entt
)
target_link_libraries(cactus_runtime_cpp_entt PUBLIC cactus_runtime_common EnTT::EnTT raylib)

# ── Frontend Library ────────────────────────────────────────────────────────────
add_library(cactus_frontend STATIC
    src/common/persistence_metadata.cpp
    src/frontend/lexer.cpp
    src/frontend/parser.cpp
    src/frontend/semantic_analyzer.cpp
    src/frontend/module_resolver.cpp
    src/frontend/module_artifact.cpp
    src/frontend/program_linker.cpp
    src/frontend/data_file.cpp
    src/frontend/execution_graph_scheduler.cpp
    src/frontend/archetype_reachability.cpp
    src/frontend/pair_plans.cpp
    src/frontend/tree_walks.cpp
    src/frontend/query_costs.cpp
    src/frontend/blend_weights.cpp
    src/frontend/encoding_diagnostics.cpp
    src/frontend/hierarchy_forest.cpp
    src/frontend/commit_checks.cpp
    src/frontend/keep_inputs.cpp
    src/frontend/limit_own_writes.cpp
    src/frontend/field_folds.cpp
    src/frontend/cost_report.cpp
    src/frontend/delivery_cycles.cpp
    src/frontend/native_result_ordering.cpp
    src/frontend/native_field_reads.cpp
    src/frontend/ranged_fields.cpp
    src/frontend/required_links.cpp
    src/frontend/single_traits.cpp
    src/frontend/stage_translation.cpp
    src/frontend/self_command_order.cpp
    src/frontend/state_transitions.cpp
    src/frontend/relations.cpp
    src/frontend/rule_repeat.cpp
    src/frontend/trait_dimensions.cpp
    src/frontend/rest_law.cpp
    src/frontend/parallel_batches.cpp
    src/frontend/projection_fusion.cpp
    src/frontend/trait_writers.cpp
    src/frontend/projection_rules.cpp
)
target_include_directories(cactus_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cactus_frontend PUBLIC cactus_common)

# ── Backend: C++ EnTT ───────────────────────────────────────────────────────────
add_library(cactus_backend_cpp_entt STATIC
    src/backends/cpp-entt/drawing_rule_glsl_helpers.cpp
    src/backends/cpp-entt/accumulation_plan.cpp
    src/backends/cpp-entt/clamped_fields.cpp
    src/backends/cpp-entt/keep_slots.cpp
    src/backends/cpp-entt/pass_plan.cpp
    src/backends/cpp-entt/component_emitter.cpp
    src/backends/cpp-entt/cell_codegen.cpp
    src/backends/cpp-entt/contract_audit_emitter.cpp
    src/backends/cpp-entt/rule_trace_emitter.cpp
    src/backends/cpp-entt/type_utils.cpp
    src/backends/cpp-entt/system_emitter.cpp
    src/backends/cpp-entt/construction_retention.cpp
    src/backends/cpp-entt/index_cell_size.cpp
    src/backends/cpp-entt/range_checks.cpp
    src/backends/cpp-entt/event_emitter.cpp
    src/backends/cpp-entt/drawing_rule_emitter.cpp
    src/backends/cpp-entt/render_services.cpp
    src/backends/cpp-entt/persistence_emitter.cpp
    src/backends/cpp-entt/persistence_restore_emitter.cpp
    src/backends/cpp-entt/relation_emitter.cpp
    src/backends/cpp-entt/cpp_entt_codegen.cpp
)
target_include_directories(cactus_backend_cpp_entt PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/backends/cpp-entt
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(cactus_backend_cpp_entt 
    PUBLIC 
        cactus_frontend 
        cactus_runtime_cpp_entt
        EnTT::EnTT)

# ── Reference interpreter ───────────────────────────────────────────────────────
add_library(cactus_interp STATIC
    src/backends/interp/value.cpp
    src/backends/interp/world.cpp
    src/backends/interp/program_index.cpp
    src/backends/interp/fragment_check.cpp
    src/backends/interp/natives.cpp
    src/backends/interp/evaluator.cpp
    src/backends/interp/passes.cpp
    src/backends/interp/relations.cpp
    src/backends/interp/reference_externs.cpp
    src/backends/interp/interpreter.cpp
)
target_include_directories(cactus_interp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cactus_interp PUBLIC cactus_frontend cactus_runtime_common)

# ── CLI Executable ──────────────────────────────────────────────────────────────
add_executable(cactus src/main.cpp)
target_link_libraries(cactus PRIVATE
    cactus_frontend
    cactus_backend_cpp_entt
)
# Stdlib directory is baked in at compile time so the compiler can always find std.core
target_compile_definitions(cactus PRIVATE
    CACTUS_STDLIB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/stdlib"
    CACTUS_CLANG_FORMAT_EXE_PATH="${CACTUS_CLANG_FORMAT_EXE}"
)

foreach(target_name IN ITEMS
        cactus_common
        cactus_runtime_common
        cactus_runtime_cpp_entt
        cactus_frontend
        cactus_backend_cpp_entt
        cactus)
    cactus_enable_coverage(${target_name})
endforeach()

# ── Generated Example Executables ─────────────────────────────────────────────
set(CACTUS_GENERATED_EXAMPLES_DIR "${CMAKE_BINARY_DIR}/generated_examples")
file(MAKE_DIRECTORY "${CACTUS_GENERATED_EXAMPLES_DIR}")
# Audited headless tests write the natives they called here.
set(CACTUS_CONTRACT_AUDIT_DIR "${CMAKE_BINARY_DIR}/contract_audit")
file(MAKE_DIRECTORY "${CACTUS_CONTRACT_AUDIT_DIR}")

# The .cactus files a generated program reads: the entry's sibling modules and
# the whole stdlib.
file(GLOB_RECURSE CACTUS_STDLIB_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/stdlib/*.cactus")
function(cactus_dsl_inputs OUT_VAR ENTRY_SOURCE)
    get_filename_component(entry_dir "${ENTRY_SOURCE}" DIRECTORY)
    file(GLOB sibling_sources CONFIGURE_DEPENDS "${entry_dir}/*.cactus")
    list(SORT sibling_sources)
    set(${OUT_VAR} ${sibling_sources} ${CACTUS_STDLIB_SOURCES} PARENT_SCOPE)
endfunction()

add_custom_target(cactus_examples)

function(cactus_add_example TARGET_NAME)
    set(options EXCLUDE_FROM_ALL)
    set(oneValueArgs SOURCE BACKEND OUTPUT)
    set(multiValueArgs EXTRA_SOURCES COMPILE_DEFINITIONS)
    cmake_parse_arguments(CACTUS_EXAMPLE
        "${options}"
        "${oneValueArgs}"
        "${multiValueArgs}"
        ${ARGN}
    )

    if(NOT CACTUS_EXAMPLE_SOURCE)
        message(FATAL_ERROR "cactus_add_example(${TARGET_NAME}) requires SOURCE")
    endif()
    if(NOT CACTUS_EXAMPLE_BACKEND)
        message(FATAL_ERROR "cactus_add_example(${TARGET_NAME}) requires BACKEND")
    endif()
    if(NOT CACTUS_EXAMPLE_OUTPUT)
        message(FATAL_ERROR "cactus_add_example(${TARGET_NAME}) requires OUTPUT")
    endif()

    set(example_source "${CMAKE_CURRENT_SOURCE_DIR}/${CACTUS_EXAMPLE_SOURCE}")
    cactus_dsl_inputs(cactus_example_cactus_sources "${example_source}")
    set(generated_output "${CACTUS_EXAMPLE_OUTPUT}")

    add_custom_command(
        OUTPUT "${generated_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
        COMMAND $<TARGET_FILE:cactus>
                "$<SHELL_PATH:${example_source}>"
                --backend "${CACTUS_EXAMPLE_BACKEND}"
                --output "$<SHELL_PATH:${generated_output}>"
        DEPENDS cactus ${cactus_example_cactus_sources}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generating ${TARGET_NAME} from ${CACTUS_EXAMPLE_SOURCE} (${CACTUS_EXAMPLE_BACKEND})"
        VERBATIM
    )

    set_source_files_properties(${cactus_example_cactus_sources} PROPERTIES HEADER_FILE_ONLY TRUE)

    if(CACTUS_EXAMPLE_EXCLUDE_FROM_ALL)
        set(cactus_example_exclude_from_all EXCLUDE_FROM_ALL)
    else()
        set(cactus_example_exclude_from_all)
    endif()

    add_executable(${TARGET_NAME} ${cactus_example_exclude_from_all}
        "${generated_output}"
        ${cactus_example_cactus_sources}
        ${CACTUS_EXAMPLE_EXTRA_SOURCES}
    )
    add_dependencies(cactus_examples ${TARGET_NAME})
    set_source_files_properties("${generated_output}" PROPERTIES GENERATED TRUE)
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_STANDARD 23)
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)
    target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_CLANG_TIDY "")

    if(CACTUS_EXAMPLE_COMPILE_DEFINITIONS)
        target_compile_definitions(${TARGET_NAME} PRIVATE ${CACTUS_EXAMPLE_COMPILE_DEFINITIONS})
    endif()

    if(CACTUS_EXAMPLE_BACKEND STREQUAL "cpp-entt")
        target_link_libraries(${TARGET_NAME} PRIVATE cactus_runtime_cpp_entt raylib EnTT::EnTT)
    else()
        message(FATAL_ERROR "Unsupported Cactus example backend '${CACTUS_EXAMPLE_BACKEND}' for target ${TARGET_NAME}")
    endif()

    set(CACTUS_EXAMPLE_${TARGET_NAME}_SOURCE "${CACTUS_EXAMPLE_SOURCE}" PARENT_SCOPE)
    set(CACTUS_EXAMPLE_${TARGET_NAME}_BACKEND "${CACTUS_EXAMPLE_BACKEND}" PARENT_SCOPE)
    set(CACTUS_EXAMPLE_${TARGET_NAME}_GENERATED_CPP "${generated_output}" PARENT_SCOPE)
    set(CACTUS_EXAMPLE_${TARGET_NAME}_TARGET "${TARGET_NAME}" PARENT_SCOPE)
endfunction()

# ── Headless Behavioral Test Executables ──────────────────────────────────────
# Parallel to cactus_add_example, but compiles a curated example's generated
# .cpp with CACTUS_GENERATED_NO_MAIN defined, drives it directly from a
# hand-written Catch2 test file (TEST_SOURCE), and links the CACTUS_RAYLIB_FAKE
# variant of the C++ EnTT runtime + cactus_raylib_fake instead of a real
# window. Test-only: excluded from ALL, registered with ctest.
#
# TEST_SOURCE must #include the generated file via the
# CACTUS_HEADLESS_GENERATED_CPP macro this function defines, e.g.:
#   #define CACTUS_GENERATED_NO_MAIN
#   #include CACTUS_HEADLESS_GENERATED_CPP
# (mirroring tests/example_manual_generated_main.cpp's existing pattern) so
# the generated translation unit is compiled once, together with the test's
# TEST_CASE bodies, rather than as a second, separately-linked object file.
function(cactus_add_headless_behavior_test TARGET_NAME)
    set(oneValueArgs CACTUS_SOURCE BACKEND TEST_SOURCE)
    cmake_parse_arguments(CACTUS_HEADLESS_TEST
        "LINEARIZATION_HARNESS;FORCE_ROW_STAGE;NO_INDEXED_JOINS;CONTRACT_AUDIT;NO_CTEST"
        "${oneValueArgs}"
        "CODEGEN_FLAGS;TEST_ARGS"
        ${ARGN}
    )

    if(NOT CACTUS_HEADLESS_TEST_CACTUS_SOURCE)
        message(FATAL_ERROR "cactus_add_headless_behavior_test(${TARGET_NAME}) requires CACTUS_SOURCE")
    endif()
    if(NOT CACTUS_HEADLESS_TEST_BACKEND)
        message(FATAL_ERROR "cactus_add_headless_behavior_test(${TARGET_NAME}) requires BACKEND")
    endif()
    if(NOT CACTUS_HEADLESS_TEST_TEST_SOURCE)
        message(FATAL_ERROR "cactus_add_headless_behavior_test(${TARGET_NAME}) requires TEST_SOURCE")
    endif()

    if(NOT CACTUS_HEADLESS_TEST_LINEARIZATION_HARNESS)
        set_property(GLOBAL APPEND PROPERTY CACTUS_HEADLESS_FIXTURES "${TARGET_NAME}|${CACTUS_HEADLESS_TEST_CACTUS_SOURCE}")
    endif()
    if(IS_ABSOLUTE "${CACTUS_HEADLESS_TEST_CACTUS_SOURCE}")
        set(cactus_source "${CACTUS_HEADLESS_TEST_CACTUS_SOURCE}")
    else()
        set(cactus_source "${CMAKE_SOURCE_DIR}/${CACTUS_HEADLESS_TEST_CACTUS_SOURCE}")
    endif()
    cactus_dsl_inputs(cactus_inputs "${cactus_source}")
    set(generated_output "${CACTUS_GENERATED_EXAMPLES_DIR}/${TARGET_NAME}.headless.generated.cpp")
    set(codegen_flags)
    if(CACTUS_HEADLESS_TEST_FORCE_ROW_STAGE)
        list(APPEND codegen_flags --force-row-stage)
    endif()
    if(CACTUS_HEADLESS_TEST_NO_INDEXED_JOINS)
        list(APPEND codegen_flags --no-indexed-joins)
    endif()
    if(CACTUS_HEADLESS_TEST_CONTRACT_AUDIT)
        list(APPEND codegen_flags --contract-audit)
    endif()
    list(APPEND codegen_flags ${CACTUS_HEADLESS_TEST_CODEGEN_FLAGS})

    add_custom_command(
        OUTPUT "${generated_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
        COMMAND $<TARGET_FILE:cactus>
                "$<SHELL_PATH:${cactus_source}>"
                --backend "${CACTUS_HEADLESS_TEST_BACKEND}"
                --output "$<SHELL_PATH:${generated_output}>"
                ${codegen_flags}
        DEPENDS cactus ${cactus_inputs}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Generating headless behavioral test fixture for ${TARGET_NAME} (${CACTUS_HEADLESS_TEST_BACKEND})"
        VERBATIM
    )
    set_source_files_properties("${generated_output}" PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)

    add_executable(${TARGET_NAME} EXCLUDE_FROM_ALL
        "${CACTUS_HEADLESS_TEST_TEST_SOURCE}"
        "${generated_output}"
    )
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_STANDARD 23)
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)
    target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_compile_definitions(${TARGET_NAME} PRIVATE
        CACTUS_HEADLESS_GENERATED_CPP="${generated_output}"
    )
    if(CACTUS_HEADLESS_TEST_LINEARIZATION_HARNESS)
        target_compile_definitions(${TARGET_NAME} PRIVATE CACTUS_LINEARIZATION_HARNESS)
    endif()
    if(CACTUS_HEADLESS_TEST_CONTRACT_AUDIT)
        target_compile_definitions(${TARGET_NAME} PRIVATE
            CACTUS_CONTRACT_AUDIT
            CACTUS_CONTRACT_AUDIT_NATIVES_FILE="${CACTUS_CONTRACT_AUDIT_DIR}/${TARGET_NAME}.natives"
        )
    endif()
    if(CACTUS_HEADLESS_TEST_FORCE_ROW_STAGE)
        target_compile_definitions(${TARGET_NAME} PRIVATE CACTUS_FORCE_ROW_STAGE)
    endif()
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_CLANG_TIDY "")

    if(CACTUS_HEADLESS_TEST_BACKEND STREQUAL "cpp-entt")
        target_link_libraries(${TARGET_NAME} PRIVATE
            cactus_runtime_cpp_entt_headless_fake
            cactus_raylib_fake
            raylib
            EnTT::EnTT
            Catch2::Catch2WithMain
        )
    else()
        message(FATAL_ERROR
            "Unsupported Cactus headless behavior test backend '${CACTUS_HEADLESS_TEST_BACKEND}' for target ${TARGET_NAME}")
    endif()

    # Every headless fixture is also compared with the reference interpreter.
    if(NOT CACTUS_HEADLESS_TEST_LINEARIZATION_HARNESS)
        target_sources(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/tests/reference_diff_test.cpp")
        target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/tests")
        target_compile_definitions(${TARGET_NAME} PRIVATE
            CACTUS_REFERENCE_DIFF
            CACTUS_REFERENCE_DIFF_SOURCE="${cactus_source}"
            CACTUS_REFERENCE_DIFF_TARGET="${TARGET_NAME}"
            CACTUS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
            CACTUS_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
        )
        target_link_libraries(${TARGET_NAME} PRIVATE cactus_interp)
    endif()

    # Registered asset paths (e.g. model assets) are relative to the repo
    # root, not ctest's default per-test working directory (the binary dir
    # where add_test was called, i.e. build/tests) — run from the source
    # root so any example needing real file-backed assets resolves them.
    if(CACTUS_HEADLESS_TEST_NO_CTEST)
        return()
    endif()
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME} ${CACTUS_HEADLESS_TEST_TEST_ARGS}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    if(CACTUS_HEADLESS_TEST_CONTRACT_AUDIT)
        set_tests_properties(${TARGET_NAME} PROPERTIES FIXTURES_SETUP contract_audit)
    endif()
endfunction()

# ── Save/restore round-trip subprocess executables ─────────────────────────
# Parallel to cactus_add_headless_behavior_test, but for the standalone,
# hand-written-main() executables that a driving Catch2 test launches twice as
# two genuinely separate OS processes (save in one invocation, restore in the
# next) — not a Catch2 binary itself, so no Catch2 link and no add_test.
function(cactus_add_persistence_roundtrip_subprocess TARGET_NAME)
    set(oneValueArgs CACTUS_SOURCE BACKEND MAIN_SOURCE)
    cmake_parse_arguments(CACTUS_ROUNDTRIP
        ""
        "${oneValueArgs}"
        "CODEGEN_FLAGS;DEFINITIONS"
        ${ARGN}
    )

    if(NOT CACTUS_ROUNDTRIP_CACTUS_SOURCE)
        message(FATAL_ERROR "cactus_add_persistence_roundtrip_subprocess(${TARGET_NAME}) requires CACTUS_SOURCE")
    endif()
    if(NOT CACTUS_ROUNDTRIP_BACKEND)
        message(FATAL_ERROR "cactus_add_persistence_roundtrip_subprocess(${TARGET_NAME}) requires BACKEND")
    endif()
    if(NOT CACTUS_ROUNDTRIP_MAIN_SOURCE)
        message(FATAL_ERROR "cactus_add_persistence_roundtrip_subprocess(${TARGET_NAME}) requires MAIN_SOURCE")
    endif()

    set(cactus_source "${CMAKE_SOURCE_DIR}/${CACTUS_ROUNDTRIP_CACTUS_SOURCE}")
    cactus_dsl_inputs(cactus_inputs "${cactus_source}")
    set(generated_output "${CACTUS_GENERATED_EXAMPLES_DIR}/${TARGET_NAME}.headless.generated.cpp")

    add_custom_command(
        OUTPUT "${generated_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
        COMMAND $<TARGET_FILE:cactus>
                "$<SHELL_PATH:${cactus_source}>"
                --backend "${CACTUS_ROUNDTRIP_BACKEND}"
                --output "$<SHELL_PATH:${generated_output}>"
                ${CACTUS_ROUNDTRIP_CODEGEN_FLAGS}
        DEPENDS cactus ${cactus_inputs}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Generating headless fixture for ${TARGET_NAME} (${CACTUS_ROUNDTRIP_BACKEND})"
        VERBATIM
    )
    set_source_files_properties("${generated_output}" PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)

    add_executable(${TARGET_NAME} EXCLUDE_FROM_ALL
        "${CACTUS_ROUNDTRIP_MAIN_SOURCE}"
        "${generated_output}"
    )
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_STANDARD 23)
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)
    target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_compile_definitions(${TARGET_NAME} PRIVATE
        CACTUS_HEADLESS_GENERATED_CPP="${generated_output}"
        ${CACTUS_ROUNDTRIP_DEFINITIONS}
    )
    target_link_libraries(${TARGET_NAME} PRIVATE
        cactus_runtime_cpp_entt_headless_fake
        cactus_raylib_fake
        raylib
        EnTT::EnTT
    )
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_CLANG_TIDY "")
endfunction()

# ── Real-GL Visual Test Executables ─────────────────────────────────────────
# Parallel to cactus_add_headless_behavior_test, but links the REAL raylib
# backend (no CACTUS_RAYLIB_FAKE) so LoadShaderFromMemory/BeginShaderMode
# actually run against a live GL context — needed to catch drawing bugs
# (rlgl batching semantics, GLSL compile errors) that CACTUS_RAYLIB_FAKE
# structurally can't reach: under the fake, ensure_drawing_rule_shader()
# (runtime.cpp) returns a stand-in shader and never calls
# LoadShaderFromMemory. Needs a live display session to create a GL context;
# on headless Linux CI that means wrapping the test invocation in e.g.
# xvfb-run — a CI-runner concern, not something this function models.
#
# TEST_SOURCE must #include the generated file via the
# CACTUS_VISUAL_GENERATED_CPP macro this function defines, mirroring
# cactus_add_headless_behavior_test's CACTUS_HEADLESS_GENERATED_CPP.
function(cactus_add_visual_test TARGET_NAME)
    set(oneValueArgs CACTUS_SOURCE BACKEND TEST_SOURCE)
    cmake_parse_arguments(CACTUS_VISUAL_TEST
        ""
        "${oneValueArgs}"
        ""
        ${ARGN}
    )

    if(NOT CACTUS_VISUAL_TEST_CACTUS_SOURCE)
        message(FATAL_ERROR "cactus_add_visual_test(${TARGET_NAME}) requires CACTUS_SOURCE")
    endif()
    if(NOT CACTUS_VISUAL_TEST_BACKEND)
        message(FATAL_ERROR "cactus_add_visual_test(${TARGET_NAME}) requires BACKEND")
    endif()
    if(NOT CACTUS_VISUAL_TEST_TEST_SOURCE)
        message(FATAL_ERROR "cactus_add_visual_test(${TARGET_NAME}) requires TEST_SOURCE")
    endif()

    set(cactus_source "${CMAKE_SOURCE_DIR}/${CACTUS_VISUAL_TEST_CACTUS_SOURCE}")
    cactus_dsl_inputs(cactus_inputs "${cactus_source}")
    set(generated_output "${CACTUS_GENERATED_EXAMPLES_DIR}/${TARGET_NAME}.visual.generated.cpp")

    add_custom_command(
        OUTPUT "${generated_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
        COMMAND $<TARGET_FILE:cactus>
                "$<SHELL_PATH:${cactus_source}>"
                --backend "${CACTUS_VISUAL_TEST_BACKEND}"
                --output "$<SHELL_PATH:${generated_output}>"
        DEPENDS cactus ${cactus_inputs}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Generating visual test fixture for ${TARGET_NAME} (${CACTUS_VISUAL_TEST_BACKEND})"
        VERBATIM
    )
    set_source_files_properties("${generated_output}" PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)

    add_executable(${TARGET_NAME} EXCLUDE_FROM_ALL
        "${CACTUS_VISUAL_TEST_TEST_SOURCE}"
        "${generated_output}"
    )
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_STANDARD 23)
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)
    target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")

    # TakeScreenshot()/ExportImage save relative to raylib's own
    # CORE.Storage.basePath, which InitWindow sets to the process's working
    # directory — ctest runs this target with WORKING_DIRECTORY
    # CMAKE_SOURCE_DIR below, so the screenshot path must be relative to
    # CMAKE_SOURCE_DIR too (an absolute path here would get double-prefixed
    # into a broken path by raylib's own "basePath/fileName" concatenation).
    file(RELATIVE_PATH cactus_visual_test_binary_dir_rel "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}")
    target_compile_definitions(${TARGET_NAME} PRIVATE
        CACTUS_VISUAL_GENERATED_CPP="${generated_output}"
        CACTUS_VISUAL_TEST_OUTPUT_DIR="${cactus_visual_test_binary_dir_rel}"
    )
    set_property(TARGET ${TARGET_NAME} PROPERTY CXX_CLANG_TIDY "")

    if(CACTUS_VISUAL_TEST_BACKEND STREQUAL "cpp-entt")
        target_link_libraries(${TARGET_NAME} PRIVATE
            cactus_runtime_cpp_entt
            raylib
            EnTT::EnTT
            Catch2::Catch2WithMain
        )
    else()
        message(FATAL_ERROR
            "Unsupported Cactus visual test backend '${CACTUS_VISUAL_TEST_BACKEND}' for target ${TARGET_NAME}")
    endif()

    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME} WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endfunction()

set(BLUE_SQUARE_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/blue-square.generated.cpp")
set(PAIR_CONTACT_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/pair-contact.generated.cpp")
set(BOUNCY_BUBBLES_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/bouncy-bubbles.generated.cpp")
set(BOUNCY_BALLS_3D_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/bouncy-balls-3d.generated.cpp")
set(STDLIB_EXTERN_ENTT_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/stdlib-extern-entt.generated.cpp")
set(MESH_RENDERER_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/mesh-renderer.generated.cpp")
set(MODEL_RENDERER_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/model-renderer.generated.cpp")
set(MODEL_ANIMATION_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/model-animation.generated.cpp")
set(FIRST_PERSON_ARENA_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/first-person-arena.generated.cpp")
set(ROBOT_SANDBOX_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/robot-sandbox.generated.cpp")
set(CACTUS_DUNGEON_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/cactus-dungeon.generated.cpp")
set(PLATFORMER_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/platformer.generated.cpp")
set(WAVING_LABEL_2D_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/waving-label-2d.generated.cpp")
set(WAVING_LABEL_3D_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/waving-label-3d.generated.cpp")
set(EDITOR_TEST_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/editor-test.generated.cpp")
set(EDITOR_3D_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/editor-3d.generated.cpp")
set(SPLIT_SCREEN_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/split-screen.generated.cpp")
set(SPLIT_SCREEN_FOREST_BOMBS_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/split-screen-forest-bombs.generated.cpp")
set(STANDARD_UI_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/standard-ui.generated.cpp")
set(EXTERNAL_HANDLER_LINK_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/external-handler-link.generated.cpp")
set(PARTICLE_BURST_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/particle-burst.generated.cpp")
set(EFFECT_CHANNELS_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/effect-channels.generated.cpp")
set(GRADIENT_SQUARE_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/gradient-square.generated.cpp")
set(DRAWING_RULE_DOMAIN_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/drawing-rule-domain.generated.cpp")
set(DRAWING_RULES_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/drawing-rules.generated.cpp")
set(VIEWPORT_SURFACES_GENERATED_CPP "${CACTUS_GENERATED_EXAMPLES_DIR}/viewport-surfaces.generated.cpp")

add_custom_command(
    OUTPUT "${EXTERNAL_HANDLER_LINK_GENERATED_CPP}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${CACTUS_GENERATED_EXAMPLES_DIR}>"
    COMMAND $<TARGET_FILE:cactus>
            "$<SHELL_PATH:${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/external_handler_linking.cactus>"
            --backend cpp-entt
            --output "$<SHELL_PATH:${EXTERNAL_HANDLER_LINK_GENERATED_CPP}>"
    DEPENDS cactus "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/external_handler_linking.cactus"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Generating per-handler user-library ABI fixture"
    VERBATIM
)
set_source_files_properties("${EXTERNAL_HANDLER_LINK_GENERATED_CPP}" PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)

foreach(target_name IN ITEMS
        example_external_handler_user_library
        example_external_handler_missing_implementations
        example_external_handler_partial_implementations
        example_external_handler_disallowed_set)
    add_executable(${target_name} EXCLUDE_FROM_ALL
        tests/example_manual_generated_main.cpp
        "${EXTERNAL_HANDLER_LINK_GENERATED_CPP}"
    )
    set_property(TARGET ${target_name} PROPERTY CXX_STANDARD 23)
    target_compile_features(${target_name} PRIVATE cxx_std_23)
    target_include_directories(${target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(${target_name} PRIVATE
        CACTUS_EXTERNAL_HANDLER_GENERATED_CPP="${EXTERNAL_HANDLER_LINK_GENERATED_CPP}"
    )
    target_link_libraries(${target_name} PRIVATE cactus_runtime_cpp_entt raylib EnTT::EnTT)
    set_property(TARGET ${target_name} PROPERTY CXX_CLANG_TIDY "")
endforeach()
target_compile_definitions(example_external_handler_missing_implementations PRIVATE
    CACTUS_EXTERNAL_HANDLER_MISSING_IMPLEMENTATIONS
)
target_compile_definitions(example_external_handler_partial_implementations PRIVATE
    CACTUS_EXTERNAL_HANDLER_PARTIAL_IMPLEMENTATIONS
)
target_compile_definitions(example_external_handler_disallowed_set PRIVATE
    CACTUS_EXTERNAL_HANDLER_DISALLOWED_SET
)

cactus_add_example(example_turing_machine_generated
    SOURCE "examples/turing-machine/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${CACTUS_GENERATED_EXAMPLES_DIR}/turing_machine.generated.cpp"
)

cactus_add_example(example_blue_square_generated
    SOURCE "examples/blue-square/square.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${BLUE_SQUARE_GENERATED_CPP}"
)

cactus_add_example(example_passenger_boarding_generated
    SOURCE "examples/passenger-boarding/boarding.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${CACTUS_GENERATED_EXAMPLES_DIR}/passenger-boarding.generated.cpp"
)

cactus_add_example(example_pair_contact_generated
    SOURCE "examples/pair-contact/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${PAIR_CONTACT_GENERATED_CPP}"
)

cactus_add_example(example_bouncy_bubbles_generated
    SOURCE "examples/bouncy-bubbles/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${BOUNCY_BUBBLES_GENERATED_CPP}"
)

cactus_add_example(example_bouncy_balls_3d_generated
    SOURCE "examples/bouncy-balls-3d/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${BOUNCY_BALLS_3D_GENERATED_CPP}"
)

cactus_add_example(example_stdlib_extern_entt_generated
    SOURCE "examples/stdlib-fixtures/stdlib_extern_coverage.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${STDLIB_EXTERN_ENTT_GENERATED_CPP}"
)

cactus_add_example(example_mesh_renderer_generated
    SOURCE "examples/mesh-renderer/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${MESH_RENDERER_GENERATED_CPP}"
)

cactus_add_example(example_model_renderer_generated
    SOURCE "examples/model-renderer/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${MODEL_RENDERER_GENERATED_CPP}"
)

cactus_add_example(example_model_animation_generated
    SOURCE "examples/model-animation/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${MODEL_ANIMATION_GENERATED_CPP}"
)

cactus_add_example(example_first_person_arena_generated
    SOURCE "examples/first-person-arena/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${FIRST_PERSON_ARENA_GENERATED_CPP}"
)

cactus_add_example(example_robot_sandbox_generated
    SOURCE "examples/robot-sandbox/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${ROBOT_SANDBOX_GENERATED_CPP}"
)

cactus_add_example(example_cactus_dungeon_generated
    SOURCE "examples/cactus-dungeon/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${CACTUS_DUNGEON_GENERATED_CPP}"
)

cactus_add_example(example_platformer_generated
    SOURCE "examples/platformer/platformer.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${PLATFORMER_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_waving_label_2d_generated
    SOURCE "examples/waving-label-2d/waving_label_2d.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${WAVING_LABEL_2D_GENERATED_CPP}"
)

cactus_add_example(example_waving_label_3d_generated
    SOURCE "examples/waving-label-3d/waving_label_3d.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${WAVING_LABEL_3D_GENERATED_CPP}"
)

cactus_add_example(example_editor_test_generated
    SOURCE "examples/editor-test/editor-test.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${EDITOR_TEST_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_editor_3d_generated
    SOURCE "examples/editor-3d/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${EDITOR_3D_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_split_screen_generated
    SOURCE "examples/split-screen/split_screen.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${SPLIT_SCREEN_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_split_screen_forest_bombs_generated
    SOURCE "examples/split-screen-forest-bombs/forest_bombs.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${SPLIT_SCREEN_FOREST_BOMBS_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_standard_ui_generated
    SOURCE "examples/standard-ui/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${STANDARD_UI_GENERATED_CPP}"
    EXCLUDE_FROM_ALL
)

cactus_add_example(example_particle_burst_generated
    SOURCE "examples/particle-burst/particle_burst.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${PARTICLE_BURST_GENERATED_CPP}"
)

cactus_add_example(example_effect_channels_generated
    SOURCE "examples/effect-channels/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${EFFECT_CHANNELS_GENERATED_CPP}"
)

cactus_add_example(example_gradient_square_generated
    SOURCE "examples/gradient-square/gradient_square.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${GRADIENT_SQUARE_GENERATED_CPP}"
)

cactus_add_example(example_drawing_rule_domain_generated
    SOURCE "examples/drawing-rule-domain/drawing_rule_domain.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${DRAWING_RULE_DOMAIN_GENERATED_CPP}"
)

cactus_add_example(example_drawing_rules_generated
    SOURCE "examples/drawing_rules.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${DRAWING_RULES_GENERATED_CPP}"
)

cactus_add_example(example_viewport_surfaces_generated
    SOURCE "examples/viewport-surfaces/main.cactus"
    BACKEND "cpp-entt"
    OUTPUT "${VIEWPORT_SURFACES_GENERATED_CPP}"
)

# A flat example and two 3D controls write link maps, so a test can check which
# optional render service objects each one keeps.
set(CACTUS_LINK_MAP_DIR "${CMAKE_BINARY_DIR}/link-maps")
file(MAKE_DIRECTORY "${CACTUS_LINK_MAP_DIR}")
set(CACTUS_LINK_MAP_EXAMPLES
    example_blue_square_generated
    example_model_renderer_generated
    example_robot_sandbox_generated
)
foreach(target IN LISTS CACTUS_LINK_MAP_EXAMPLES)
    if(WIN32)
        target_link_options(${target} PRIVATE "LINKER:/MAP:${CACTUS_LINK_MAP_DIR}/${target}.map")
    else()
        target_link_options(${target} PRIVATE "LINKER:-Map=${CACTUS_LINK_MAP_DIR}/${target}.map")
    endif()
endforeach()

# ── Tests ───────────────────────────────────────────────────────────────────────
enable_testing()
add_subdirectory(tests)

# ── Coverage gate ──────────────────────────────────────────────────────────────
if(CACTUS_ENABLE_COVERAGE)
    get_filename_component(cactus_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(LLVM_PROFDATA_EXE NAMES llvm-profdata HINTS "${cactus_compiler_dir}" REQUIRED)
    find_program(LLVM_COV_EXE NAMES llvm-cov HINTS "${cactus_compiler_dir}" REQUIRED)

    get_property(cactus_test_executables GLOBAL PROPERTY CACTUS_TEST_EXECUTABLES)
    set(cactus_coverage_objects "$<TARGET_FILE:cactus>")
    foreach(target_name IN LISTS cactus_test_executables)
        string(APPEND cactus_coverage_objects "\n$<TARGET_FILE:${target_name}>")
    endforeach()
    set(cactus_coverage_objects_file "${CMAKE_BINARY_DIR}/coverage/objects.txt")
    file(GENERATE OUTPUT "${cactus_coverage_objects_file}" CONTENT "${cactus_coverage_objects}\n")

    add_custom_target(coverage_check
        COMMAND "${CMAKE_COMMAND}"
                "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
                "-DBINARY_DIR=${CMAKE_BINARY_DIR}"
                "-DPROFRAW_DIR=${CACTUS_COVERAGE_PROFRAW_DIR}"
                "-DCTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
                "-DLLVM_PROFDATA=${LLVM_PROFDATA_EXE}"
                "-DLLVM_COV=${LLVM_COV_EXE}"
                "-DOBJECTS_FILE=${cactus_coverage_objects_file}"
                "-DTHRESHOLD=${CACTUS_COVERAGE_THRESHOLD}"
                -P "${CMAKE_SOURCE_DIR}/cmake/CactusCoverageCheck.cmake"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        USES_TERMINAL
        VERBATIM
    )
    add_dependencies(coverage_check cactus cactus_tests)
endif()


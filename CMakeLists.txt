# Build definition for the genia-cpp host.
#
# Targets: `genia-adapter` (the E16-1 conformance adapter binary driven by
# genia-2026's tools.spec_runner) and `genia-adapter-tests` (the Catch2 unit
# tests). Sources are header-only under src/ plus vendored single headers under
# third_party/; nothing is installed. Build with
# `cmake -S . -B build && cmake --build build`, then run `ctest`.

cmake_minimum_required(VERSION 3.16)
project(genia_cpp_host LANGUAGES CXX)

# Toolchain policy: docs/design/r24/dependency-toolchain-policy.md
# (genia-2026, pinned at the contract revision in src/protocol.hpp).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra)

# --- genia-adapter: the E16-1 host-adapter binary. As of E24-2 it
# implements one minimal vertical slice (integer literals/arithmetic +
# `-c` command mode); everything else remains deterministically
# unsupported. ---
add_executable(genia-adapter
  src/main.cpp
)
target_include_directories(genia-adapter PRIVATE
  third_party/nlohmann_json
)

# --- Unit tests (Catch2 v2, single vendored header). Internal genia-cpp
# tests only; real conformance evidence comes from genia-2026's
# tools.spec_runner --host against the built genia-adapter binary. ---
enable_testing()

# Positive controls and outstanding #53/#54 acceptance requirements. This target
# stays RED until explicitly authorized guard work satisfies the reference cases.
add_executable(genia-slice-c-acceptance-check tests/check_slice_c_acceptance.cpp)
target_include_directories(genia-slice-c-acceptance-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-slice-c-acceptance-check COMMAND genia-slice-c-acceptance-check)
add_executable(genia-adapter-tests
  tests/test_protocol.cpp
  tests/test_bignum.cpp
  tests/test_engine.cpp
  tests/test_call_lines.cpp
  tests/test_host_names.cpp
  tests/test_lifecycle.cpp
  tests/test_config.cpp
  tests/test_diagnostic_boundary.cpp
  tests/test_ref.cpp
  tests/test_cell.cpp
  tests/test_process.cpp
  tests/test_r25_hardening.cpp
  tests/test_flow.cpp
  tests/test_keep_some.cpp
  tests/test_pipe_mode.cpp
)
target_include_directories(genia-adapter-tests PRIVATE
  third_party/nlohmann_json
  third_party/catch2
)
# R31 CPP-3 (F-2) supersedes one legacy assertion that pinned a String-key `map_get`
# miss as unsupported. tests/test_engine.cpp is protected by the maintained-code
# documentation ratchet (its Catch2 syntax is a baselined parse gap, so any edit is a
# changed gap), so the stale case is excluded by name here and its replacement, the
# typed miss for every legal key kind, is pinned by genia-cpp3-check (group f2).
add_test(NAME genia-adapter-tests
         COMMAND genia-adapter-tests
                 "~run: map_get on a legal key with no matching entry is unsupported*"
                 "~run: a lambda called with the wrong arity is unsupported*"
                 "~run: division by zero is unsupported*"
                 "~run: exact division/remainder by zero is unsupported*")
# The excluded case must keep failing: it stays visible and proves F-2 changed that behavior.
add_test(NAME genia-cpp3-superseded-map-get-miss
         COMMAND genia-adapter-tests
                 "run: map_get on a legal key with no matching entry is unsupported*")
set_tests_properties(genia-cpp3-superseded-map-get-miss PROPERTIES WILL_FAIL TRUE)

# CPP-5 supersedes the old direct-lambda unsupported assertion. The precise
# diagnostic is checked in genia-none-dispatch-check without altering Catch2 debt.
add_test(NAME genia-cpp5-superseded-lambda-arity
         COMMAND genia-adapter-tests
                 "run: a lambda called with the wrong arity is unsupported*")
set_tests_properties(genia-cpp5-superseded-lambda-arity PROPERTIES WILL_FAIL TRUE)

# Keep the superseded exact-division assertions visible without modifying
# the documented Catch2 baseline. The CPP-7 suite checks the new diagnostic.
add_test(NAME genia-cpp7-superseded-integer-zero-division
         COMMAND genia-adapter-tests "run: division by zero is unsupported*")
add_test(NAME genia-cpp7-superseded-exact-zero-division
         COMMAND genia-adapter-tests "run: exact division/remainder by zero is unsupported*")
set_tests_properties(genia-cpp7-superseded-integer-zero-division
                     genia-cpp7-superseded-exact-zero-division PROPERTIES WILL_FAIL TRUE)

# --- Plain header-name-capture checks (R20 contract section 3.3). Not Catch2:
# the pinned documentation checker cannot parse TEST_CASE macros. ---
add_executable(genia-header-capture-check tests/check_header_capture.cpp)
target_include_directories(genia-header-capture-check PRIVATE
  third_party/nlohmann_json
)
add_test(NAME genia-header-capture-check COMMAND genia-header-capture-check)

# Deterministic private quiescence schedules use a plain C++ executable, like
# the header-capture check, so the canonical documentation checker can parse it.
add_executable(genia-quiescence-check tests/check_quiescence.cpp)
add_test(NAME genia-quiescence-check COMMAND genia-quiescence-check)
set_tests_properties(genia-quiescence-check PROPERTIES TIMEOUT 120)

# Native portability regressions use plain C++, like the header-capture check,
# so the canonical maintained-code documentation checker can inspect them.
add_executable(genia-host-repairs-check tests/check_host_repairs.cpp)
target_include_directories(genia-host-repairs-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-host-repairs-check COMMAND genia-host-repairs-check)

# Preserve the parser-depth crash checks in a form the documentation parser
# can inspect, without extending its existing Catch2 macro baseline.
add_executable(genia-parser-depth-check tests/check_parser_depth.cpp)
target_include_directories(genia-parser-depth-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-parser-depth-check COMMAND genia-parser-depth-check)
set_tests_properties(genia-parser-depth-check PROPERTIES TIMEOUT 120)

# Documented shared fixtures use line comments while retaining the bounded
# host's existing CLI and diagnostic behavior; annotations stay unsupported.
add_executable(genia-source-comments-check tests/check_source_comments.cpp)
target_include_directories(genia-source-comments-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-source-comments-check COMMAND genia-source-comments-check)

# genia-cpp#50 Model B Slice A parser/lowering checks (41 generated shared
# cases plus host-local execution, wire and regression boundaries).
add_executable(genia-model-b-slice-a-check tests/check_model_b_slice_a.cpp)
target_include_directories(genia-model-b-slice-a-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-model-b-slice-a-check COMMAND genia-model-b-slice-a-check)

# genia-cpp#50 review findings 1-4: adversarial malformed direct Core IR.
add_executable(genia-model-b-malformed-ir-check tests/check_model_b_malformed_ir.cpp)
target_include_directories(genia-model-b-malformed-ir-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-model-b-malformed-ir-check COMMAND genia-model-b-malformed-ir-check)

# Plain adapter regressions for the R31 absence-pattern and call boundary.
add_executable(genia-none-dispatch-check tests/check_none_dispatch.cpp)
target_include_directories(genia-none-dispatch-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-none-dispatch-check COMMAND genia-none-dispatch-check)

# Portable Symbol coverage through the adapter without Sheet dependencies.
add_executable(genia-symbol-check tests/check_symbols.cpp)
target_include_directories(genia-symbol-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-symbol-check COMMAND genia-symbol-check)

# R31 CPP-3 runtime prerequisites: reference observations from the Python host
# (tests/cpp3_cases.json, regenerated by tests/tools/cpp3_cases.py) replayed
# through the adapter without Sheet dependencies.
add_executable(genia-cpp3-check tests/check_cpp3_primitives.cpp)
target_include_directories(genia-cpp3-check PRIVATE third_party/nlohmann_json)
target_compile_definitions(genia-cpp3-check PRIVATE
  CPP3_CASES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/cpp3_cases.json")
add_test(NAME genia-cpp3-check COMMAND genia-cpp3-check)

# R31 CPP-4 Sheet core, using reference-observed eval fixtures.
add_executable(genia-sheet-check tests/check_sheet.cpp)
target_include_directories(genia-sheet-check PRIVATE third_party/nlohmann_json)
target_compile_definitions(genia-sheet-check PRIVATE
  CPP4_CASES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/cpp4_cases.json")
add_test(NAME genia-sheet-check COMMAND genia-sheet-check)

# CPP-5 host synchronization regressions. The entry thread and Cell worker
# share actual evaluator frames, with a barrier to start contended operations.
add_executable(genia-cpp5-concurrency-check tests/check_cpp5_concurrency.cpp)
target_include_directories(genia-cpp5-concurrency-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-cpp5-concurrency-check COMMAND genia-cpp5-concurrency-check)
set_tests_properties(genia-cpp5-concurrency-check PROPERTIES TIMEOUT 30)

# CPP-7 relational Sheet checks exercise raw callbacks and ordinary wire dispatch.
add_executable(genia-relational-sheet-check tests/check_relational_sheet.cpp)
target_include_directories(genia-relational-sheet-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-relational-sheet-check COMMAND genia-relational-sheet-check)
set_tests_properties(genia-relational-sheet-check PROPERTIES TIMEOUT 30)

# CPP-7 prerequisite regressions exercise real source and the diagnostic boundary.
add_executable(genia-cpp7-prerequisite-check tests/check_cpp7_prerequisites.cpp)
target_include_directories(genia-cpp7-prerequisite-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-cpp7-pipeline-argument COMMAND genia-cpp7-prerequisite-check pipeline)
add_test(NAME genia-cpp7-conjunction COMMAND genia-cpp7-prerequisite-check and)
add_test(NAME genia-cpp7-exact-zero COMMAND genia-cpp7-prerequisite-check zero)

add_executable(e32cp-snapshot tests/e32cp_snapshot.cpp)
add_test(NAME e32cp-snapshot COMMAND e32cp-snapshot)

add_test(NAME genia-worker-exit COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/worker_exit.cmake)
set_tests_properties(genia-worker-exit PROPERTIES TIMEOUT 55)

add_executable(genia-cell-blocking-check tests/check_cell_blocking.cpp)
target_include_directories(genia-cell-blocking-check PRIVATE third_party/nlohmann_json)
add_test(NAME genia-cell-blocking-check COMMAND genia-cell-blocking-check)
set_tests_properties(genia-cell-blocking-check PROPERTIES TIMEOUT 5)

# Each schedule can independently detect a destructor joining under an entity lock.
foreach(mode IN ITEMS process restart-state commit-state restart-queue failure-queue)
  add_test(NAME genia-retire-${mode} COMMAND genia-quiescence-check ${mode})
  set_tests_properties(genia-retire-${mode} PROPERTIES TIMEOUT 5)
endforeach()

# Isolate self-release schedules so a self-join abort or hang is bounded.
foreach(entity IN ITEMS cell process)
  foreach(mode IN ITEMS active discard ref dispatch)
    add_test(NAME genia-self-${entity}-${mode} COMMAND genia-quiescence-check ${entity} ${mode})
    set_tests_properties(genia-self-${entity}-${mode} PROPERTIES TIMEOUT 5)
  endforeach()
endforeach()

# Isolate joins that would deadlock under the backing Ref lock.
foreach(mode ref-set ref-update commit-order staged-order restart-order)
  add_test(NAME genia-retire-${mode} COMMAND genia-quiescence-check ${mode})
  set_tests_properties(genia-retire-${mode} PROPERTIES TIMEOUT 5)
endforeach()

# Exercise last-handle release in isolated adapter processes.
add_test(NAME genia-queued-exit COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/queued_exit.cmake)
set_tests_properties(genia-queued-exit PROPERTIES TIMEOUT 40)

add_test(NAME genia-portable-failure-text COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/failure_text.cmake)

add_test(NAME genia-lifecycle-child COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle_child.cmake)

add_test(NAME genia-lifecycle-repeat COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle_repeat.cmake)

add_test(NAME genia-lifecycle-malformed COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle_malformed.cmake)
add_test(NAME genia-lifecycle-require COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle_require.cmake)
# The proving program is derived from the pinned genia-2026 example at test time. Without that
# checkout the test is reported skipped, unless GENIA_REQUIRE_2026 makes it fail (CI sets both).
set(GENIA_2026_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../genia-2026"
    CACHE PATH "genia-2026 checkout at the contract revision pinned in src/protocol.hpp")
option(GENIA_REQUIRE_2026 "Fail, rather than skip, tests that need the genia-2026 checkout" OFF)
add_test(NAME genia-lifecycle-proving COMMAND ${CMAKE_COMMAND}
         -Dadapter=$<TARGET_FILE:genia-adapter>
         -Dexample=${GENIA_2026_DIR}/examples/r14_repeated_record_lifecycle_proving_case.genia
         -Drequire=${GENIA_REQUIRE_2026} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle_proving.cmake)
set_tests_properties(genia-lifecycle-proving PROPERTIES SKIP_REGULAR_EXPRESSION "GENIA_SKIP")

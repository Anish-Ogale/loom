# Loom Phase 1+2 — consolidated build (ticket T-301a, updated T-401 2026-12-25)
#
# Builds the monolithic Loom frontend driver: all checker TUs of lanes
# A (subset/effects/opaque), B (alias/ownership), C (metadata) plus the
# consolidated driver, linked into ONE binary against the monolithic
# libclang-cpp / libLLVM shared objects (T-102 smoke-test pattern).
#
# AGENTS.md §5 serialization:
#   - One shared ccache (CMAKE_CXX_COMPILER_LAUNCHER below;
#     CCACHE_DIR=$HOME/.cache/ccache by default).
#   - Every LLVM/Clang link step runs under ONE flock semaphore
#     (/tmp/loom-link-semaphore.lock). CMake has no per-link hook, so the
#     supported build entry point is scripts/build.sh, which wraps the build
#     in `flock` and exports LOOM_LINK_FLOCK_HELD=1; this file warns when
#     the semaphore is not held. The holder/status is recorded in
#     artifacts/orchestration/LEASES.md by the operator.
#   - Build directories: build-w1/, build-w2/, ... (never share output trees).

cmake_minimum_required(VERSION 3.20)
project(loom C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# One shared ccache for all build directories (AGENTS.md §5).
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
  set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
  message(STATUS "ccache launcher: ${CCACHE_PROGRAM}")
endif()

find_package(LLVM REQUIRED CONFIG)
find_package(Clang REQUIRED CONFIG)
message(STATUS "LLVM version: ${LLVM_PACKAGE_VERSION}")
message(STATUS "Clang version: ${Clang_PACKAGE_VERSION}")

include_directories(SYSTEM ${LLVM_INCLUDE_DIRS})
include_directories(SYSTEM ${CLANG_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

if(NOT DEFINED ENV{LOOM_LINK_FLOCK_HELD})
  message(WARNING
    "Loom link semaphore NOT held. Build via scripts/build.sh, which wraps "
    "the build in `flock /tmp/loom-link-semaphore.lock` (AGENTS.md §5).")
endif()

# --- Monolithic frontend driver -------------------------------------------
# Lane build order encodes the C->A dependency (re-review item R2-7):
# metadata/AllowlistEffectOracle.cpp includes effects/ + opaque/ headers, so
# lane A TUs are listed first; CMake compiles in listed order for a single
# target and the monolithic link resolves all symbols in one step.
set(LOOM_FRONTEND_SOURCES
  ${CMAKE_SOURCE_DIR}/src/frontend/subset/SubsetChecker.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/effects/EffectAnalyzer.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/opaque/OpaqueAllowlist.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/opaque/OpaqueBoundaryChecker.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/ownership/OwnershipChecker.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/ownership/OwnershipState.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/alias/AccessPath.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/alias/AliasChecker.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/TypeClassification.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/metadata/MetadataBuilder.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/metadata/SideTable.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/metadata/AllowlistEffectOracle.cpp
)

add_executable(loom-driver
  ${LOOM_FRONTEND_SOURCES}
  ${CMAKE_SOURCE_DIR}/src/driver/loom_driver.cpp
)
target_include_directories(loom-driver PRIVATE
  ${CMAKE_SOURCE_DIR}/src/frontend
  ${CMAKE_SOURCE_DIR}/include
)
# Loom public headers are passed to input TUs as -I (NOT -isystem) per the
# T-301a decision record; see artifacts/phase-1/T-301a/ISYSTEM-DIFF.md.
target_compile_definitions(loom-driver PRIVATE
  LOOM_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
)
target_compile_options(loom-driver PRIVATE -fno-exceptions -fno-rtti)
target_link_libraries(loom-driver PRIVATE clang-cpp LLVM)

# --- Full-corpus compilation database for clangd (spec §8 item 5) ----------
# Every corpus file gets a compile_commands.json entry via an
# EXCLUDE_FROM_ALL object target: `cmake --build` never tries to compile the
# intentionally-invalid negative tests, while clangd can parse the valid
# corpus and the public headers as C++20 from the generated database.
# Host standard library stays -isystem (driver default); Loom headers are
# reached via -Iinclude (same decision record as above).
file(GLOB LOOM_CORPUS_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/tests/frontend_reject/*.cpp"
  "${CMAKE_SOURCE_DIR}/tests/ir_lowering/*.cpp"
)
add_library(loom-corpus OBJECT EXCLUDE_FROM_ALL ${LOOM_CORPUS_SOURCES})
target_include_directories(loom-corpus PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_options(loom-corpus PRIVATE -fno-exceptions -fno-rtti)

# --- inet-name drift check (T-301a): hardcoded inet:: strings in the
# frontend must match the declarations in include/inet/*.hpp.
enable_testing()
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(
  NAME inet-drift
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_inet_drift.py
)

# --- IR binding-contract fixtures (T-301b): side-table <-> .ll binding.
# Positive fixtures must bind (exit 0); negative (corrupted) fixtures must be
# rejected (exit non-zero -> WILL_FAIL). See tests/ir_lowering/binding/README.md.
set(BINDING_DIR ${CMAKE_SOURCE_DIR}/tests/ir_lowering/binding)
set(BINDING_CHECK ${CMAKE_SOURCE_DIR}/scripts/check_ir_binding.py)
add_test(NAME binding-pos-references COMMAND ${Python3_EXECUTABLE} ${BINDING_CHECK}
  ${BINDING_DIR}/positive_references_exclusive.ll
  ${BINDING_DIR}/positive_references_exclusive.sidetable
  ${CMAKE_SOURCE_DIR}/tests/ir_lowering/references_exclusive.cpp)
add_test(NAME binding-pos-templates COMMAND ${Python3_EXECUTABLE} ${BINDING_CHECK}
  ${BINDING_DIR}/positive_templates_concepts.ll
  ${BINDING_DIR}/positive_templates_concepts.sidetable
  ${CMAKE_SOURCE_DIR}/tests/ir_lowering/templates_concepts.cpp)
foreach(neg IN ITEMS neg_renamed_mangled neg_shifted_index neg_shape neg_deleted_define)
  add_test(NAME binding-${neg} COMMAND ${Python3_EXECUTABLE} ${BINDING_CHECK}
    ${BINDING_DIR}/${neg}.ll ${BINDING_DIR}/${neg}.sidetable
    ${CMAKE_SOURCE_DIR}/tests/ir_lowering/references_exclusive.cpp)
  set_tests_properties(binding-${neg} PROPERTIES WILL_FAIL TRUE)
endforeach()

# === Phase 2 middle-end (T-401 gate ticket, 2026-12-25) ===================
#
# Backend-independent linear net IR + curated pipeline configuration +
# allowed-IR contract. NetIR/CuratedPipeline/AllowedIRContract/NetIRVerifier
# are pure C++20 (no Clang/LLVM includes). MiddleEndPipeline is the
# LLVM-dependent orchestrator (T-402/T-403/T-406).

set(LOOM_MIDDLEEND_PURE_SOURCES
  ${CMAKE_SOURCE_DIR}/src/middleend/NetIR.cpp
  ${CMAKE_SOURCE_DIR}/src/middleend/CuratedPipeline.cpp
  ${CMAKE_SOURCE_DIR}/src/middleend/AllowedIRContract.cpp
  ${CMAKE_SOURCE_DIR}/src/middleend/NetIRVerifier.cpp
)

add_library(loom-middleend STATIC ${LOOM_MIDDLEEND_PURE_SOURCES})
target_include_directories(loom-middleend PUBLIC
  ${CMAKE_SOURCE_DIR}/src/middleend
  ${CMAKE_SOURCE_DIR}/src/frontend
)
target_compile_options(loom-middleend PRIVATE -fno-exceptions -fno-rtti)

# LLVM-dependent middle-end pipeline (T-402/T-403/T-406).
# Includes SideTable.cpp (pure C++20 frontend metadata) since the pipeline
# consumes loom-side-table v1 records.
add_library(loom-middleend-llvm STATIC
  ${CMAKE_SOURCE_DIR}/src/middleend/MiddleEndPipeline.cpp
  ${CMAKE_SOURCE_DIR}/src/middleend/RefToWirePair.cpp
  ${CMAKE_SOURCE_DIR}/src/frontend/metadata/SideTable.cpp
)
target_include_directories(loom-middleend-llvm PUBLIC
  ${CMAKE_SOURCE_DIR}/src/middleend
  ${CMAKE_SOURCE_DIR}/src/frontend
)
target_compile_options(loom-middleend-llvm PRIVATE -fno-exceptions -fno-rtti)
target_link_libraries(loom-middleend-llvm PUBLIC loom-middleend LLVM)
# Stage A closeout 2026-12-28 (Watchdog N-1): the middle-end's Loom public
# header exemption canonicalizes debug paths against this directory
# (real_path + directory-prefix compare), mirroring the frontend convention
# in src/frontend/LoomNamespaceUtils.h.
target_compile_definitions(loom-middleend-llvm PRIVATE
  LOOM_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
)

# NetIR serialization round-trip + classification unit test (T-401).
add_executable(netir-roundtrip-test
  ${CMAKE_SOURCE_DIR}/src/middleend/netir_roundtrip_test.cpp
)
target_link_libraries(netir-roundtrip-test PRIVATE loom-middleend)
target_compile_options(netir-roundtrip-test PRIVATE -fno-exceptions -fno-rtti)
add_test(NAME netir-roundtrip COMMAND netir-roundtrip-test)

# Independent net IR verifier tests incl. corrupted-IR fixtures (T-404/T-405).
add_executable(netir-verifier-test
  ${CMAKE_SOURCE_DIR}/src/middleend/netir_verifier_test.cpp
)
target_link_libraries(netir-verifier-test PRIVATE loom-middleend)
target_compile_options(netir-verifier-test PRIVATE -fno-exceptions -fno-rtti)
add_test(NAME netir-verifier COMMAND netir-verifier-test)

# Net IR verifier CLI (T-404): reads .netir text, exit 0=valid 1=invalid.
add_executable(netir-verify
  ${CMAKE_SOURCE_DIR}/src/middleend/netir_verify_main.cpp
)
target_link_libraries(netir-verify PRIVATE loom-middleend)
target_compile_options(netir-verify PRIVATE -fno-exceptions -fno-rtti)

# Curated pipeline + allowed-IR contract audit record (T-401): writes the
# configuration audit to stdout; ctest verifies exit 0. The full audit text
# is captured to artifacts/phase-2/T-401/ by the verifier.
add_executable(middleend-config-audit
  ${CMAKE_SOURCE_DIR}/src/middleend/config_audit_main.cpp
)
target_link_libraries(middleend-config-audit PRIVATE loom-middleend)
target_compile_options(middleend-config-audit PRIVATE -fno-exceptions -fno-rtti)
add_test(NAME middleend-config-audit COMMAND middleend-config-audit)

# Loom Phase 2 middle-end CLI driver (T-406): runs the full pipeline
# (curated cleanup -> allowed-IR check -> single-IO-root -> RefToWirePair ->
# LinearizeSSA) + independent verifier on a .ll + .sidetable pair.
add_executable(loom-middleend-driver
  ${CMAKE_SOURCE_DIR}/src/middleend/loom_middleend_main.cpp
)
target_link_libraries(loom-middleend-driver PRIVATE loom-middleend-llvm loom-middleend LLVM)
target_compile_options(loom-middleend-driver PRIVATE -fno-exceptions -fno-rtti)

# === Phase 3 backend (Stage B, 2026-12-27) ===
# IvyEmitter: verified loom-net-ir v1 -> deterministic Ivy text for the
# pinned VineLang/vine commit cf0c325834d5bf4c8d43aa36f7fb76faf2496988.
# Pure C++20 (consumes NetIR only; no LLVM dependency).
add_library(loom-backend STATIC
  ${CMAKE_SOURCE_DIR}/src/backend/IvyEmitter.cpp
)
target_include_directories(loom-backend PUBLIC
  ${CMAKE_SOURCE_DIR}/src/backend
  ${CMAKE_SOURCE_DIR}/src/middleend
)
target_compile_options(loom-backend PRIVATE -fno-exceptions -fno-rtti)
target_link_libraries(loom-backend PUBLIC loom-middleend)

# Ivy emitter CLI: loom-ivy-emitter <file.netir> -o <out.iv>
#   [--entry <mangled>] [--entry-args v1,v2,...]
add_executable(loom-ivy-emitter
  ${CMAKE_SOURCE_DIR}/src/backend/ivy_emitter_main.cpp
)
target_link_libraries(loom-ivy-emitter PRIVATE loom-backend)
target_compile_options(loom-ivy-emitter PRIVATE -fno-exceptions -fno-rtti)

# === Stage A (2026-12-28): corpus runners as deterministic ctest gates ===
# phase2-corpus: expectation-gated against
# tests/ir_lowering/phase2-expectations.json (documented Phase 2B steady
# state: 13 pass / 16 clean-reject; any deviation fails the gate).
# phase3-corpus: full differential vs native clang++ -O3 -ffp-contract=off
# on the pinned IVM (cf0c3258); requires the pinned debug ivm binary and its
# provenance stamp — see scripts/run_phase3_corpus.py docstring.
# Covers the Phase 2B checks and the Phase 3 differential tests
# (io_ordering, io_start_unevaluated, io_effect_summary via phase2-corpus;
# signed_narrow, f64_drop, f64_args, etc. via phase3-corpus).
set(LOOM_CTEST_CORPUS_OUT ${CMAKE_CURRENT_BINARY_DIR}/ctest-corpora)
add_test(NAME phase2-corpus
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_SOURCE_DIR}/scripts/run_phase2_corpus.py
          ${LOOM_CTEST_CORPUS_OUT}/phase2)
set_tests_properties(phase2-corpus PROPERTIES TIMEOUT 1800)
add_test(NAME phase3-corpus
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_SOURCE_DIR}/scripts/run_phase3_corpus.py
          ${LOOM_CTEST_CORPUS_OUT}/phase3)
set_tests_properties(phase3-corpus PROPERTIES TIMEOUT 1800)
# phase3-negative: fail-closed clean-reject gate for the Phase 3 NEGATIVE
# tests (deliberately absent from manifest.json) — Watchdog Core 2 Inc 3
# Finding 4. Each must exit exactly 1 with its expected LOOM-MID-*
# diagnostic and write no .netir artifact; see
# scripts/run_phase3_negative.py docstring.
add_test(NAME phase3-negative
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_SOURCE_DIR}/scripts/run_phase3_negative.py
          ${LOOM_CTEST_CORPUS_OUT}/phase3-negative)
set_tests_properties(phase3-negative PROPERTIES TIMEOUT 600)

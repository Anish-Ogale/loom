# Loom Phase 1 — consolidated build (ticket T-301a, 2026-12-25)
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

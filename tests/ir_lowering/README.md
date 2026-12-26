# tests/ir_lowering/ — Loom positive conformance corpus

Ticket **T-204** (Lane D, test_author). Derived **solely** from
`docs/00_LANGUAGE_SPEC.md` and `docs/03_TESTING_AND_BENCHMARKS.md` §3.1, §3.4;
authored blind to all `src/` drafts (Lanes A/B/C). Base commit
`44b106671e960c4938acb831b545afe3ebd62ad4`.

Every `.cpp` file in this directory is a **valid** Loom translation unit that
MUST be accepted: zero Loom diagnostics (spec §8.4), reach LLVM IR generation,
and parse as clean C++20 under `clangd` with the generated compilation
database (testing doc §3.4 — this directory doubles as the clangd corpus; see
`CLANGD.md`). Several files additionally prove the Opaque-Builtin Boundary:
valid `std::unique_ptr` / `std::variant` / `std::array` usage must not fail
merely because the host libstdc++/libc++ implementation uses banned constructs
internally (spec §2.1).

Test execution is deferred until the build system exists (T-204 deterministic
pass command). `manifest.json` records, per test, the spec citations, the
accept assertion, and the **later-phase obligations** (`later_phase_checks`):
Phase 2 LLVM FileCheck expectations and Phase 3 native-vs-IVM differential
expectations (with timeouts where required). Those annotations are the
bridge to `docs/03_TESTING_AND_BENCHMARKS.md` §4–§5; they are not executable
yet.

## Contents

- `manifest.json` — normative per-test metadata (25 tests).
- `*.cpp` — positive tests. No `main()`: compiled as translation units.
- `CLANGD.md` — clangd corpus contract (testing doc §3.4).
- `PENDING.md` — accepted-feature scenarios blocked on the intrinsics API /
  public headers (I/O ordering, effect tokens, `inet/*.hpp` includes).
- `../frontend_reject/TRACEABILITY.md` — requirement-to-test matrix.

## Coverage map (testing doc §3.1 positive matrix)

| Required positive case | Test file(s) |
|---|---|
| Every approved scalar type and conversion | `scalars_basic.cpp`, `scalars_conversions.cpp` |
| Aggregates, `std::array`, nested variants, recursive owned trees | `aggregates.cpp`, `std_array.cpp`, `variants_nested.cpp`, `recursive_tree.cpp` |
| Valid allowlisted `unique_ptr`/`variant`/`array` under the host library (no false positives from library internals) | `unique_ptr_ops.cpp`, `variants_nested.cpp`, `std_array.cpp`, `recursive_tree.cpp`, `scope_exit.cpp`, `member_functions.cpp` |
| Copyable aggregates vs non-copyable owned types | `copy_vs_move.cpp`, `member_functions.cpp` (Box), `unique_ptr_ops.cpp` |
| Move, reinitialization after move (rejected use-after-move is in `frontend_reject/`) | `copy_vs_move.cpp`, `unique_ptr_ops.cpp`, `recursive_tree.cpp` |
| Exclusive references, read-only references to copyable types, const member functions on copyable classes, non-const member functions on supported classes, disjoint fields | `references_exclusive.cpp`, `references_readonly.cpp`, `member_functions.cpp`, `alias_disjoint_fields.cpp` |
| Multiple returns, structured branches, all supported loops, `break`, `continue` | `control_flow.cpp`, `loops_ownership.cpp`, `references_exclusive.cpp` |
| `std::visit`, active variant cases, approved unique-pointer operations, scope exit | `variants_nested.cpp`, `recursive_tree.cpp`, `guarded_dead_branch.cpp`, `unique_ptr_ops.cpp`, `scope_exit.cpp` |
| User templates, concepts, `constexpr`/`consteval` after instantiation | `templates_concepts.cpp` |
| Explicit I/O ordering | `io_ordering.cpp`, `io_read_ops.cpp` (authored against the delivered `include/intrinsics.hpp` API) |
| Guarded arms containing effect tokens (spec §6.8 / arch §5.8) | `io_guarded_arms.cpp` |
| Effectful summaries propagate bottom-up | `io_effect_summary.cpp` |
| Pure function summaries | `pure_functions.cpp` |
| Guarded evaluation of untaken arms (spec §6.8) | `guarded_dead_branch.cpp`, `loops_ownership.cpp` |
| Zero-use erasable values accepted and erased | `zero_use_erasable.cpp` |
| Immutable globals / stateless static member functions (allowed counterparts of §3.2 bans) | `immutable_globals.cpp`, `member_functions.cpp` |

## PD-1 constraint

No test in this corpus uses `[[inet::extrinsic]]`, native-code regions,
`runtime_ffi`, or outlining — pure interaction nets only (decision PD-1,
2026-12-25). There are deliberately **no** tests for those mechanisms.

## Allowlist assumptions (spec §7 inventory status)

- `#include <cstdint>`, `<memory>`, `<variant>`, `<array>`, `<utility>` and
  the approved symbols (`std::unique_ptr` default-deleter form,
  `std::variant`, `std::array`, `std::get`, `std::visit`, `std::move`) are
  assumed allowlisted. **`std::make_unique` is APPROVED as the construction
  spelling (user decision 2026-12-25)** — resolves review finding 3.
- **`include/inet/intrinsics.hpp` is delivered (Lane C, T-203)**; its public
  inventory (`inet::IoToken` + 7 I/O operations) is assumed allowlisted per
  the header's proposed spec §7 inventory. The `io_*.cpp` tests are authored
  against this actual API. Open points still pending: the null state of
  `unique_ptr` after `reset()` (`unique_ptr_ops.cpp`) and visitor parameter
  binding semantics (`recursive_tree.cpp`).
- Range-based `for` is deliberately unused (iterator protocol allowlist
  status unrecorded — see `PENDING.md`).

## Verification performed at authoring time (T-204, fix attempt 1)

- `clang++ 23.1.5 -std=c++20 -fno-exceptions -fno-rtti -fsyntax-only -Iinclude`:
  **25/25 positive tests parse clean** (exit 0), including the recursive
  owned-tree shape (`recursive_tree.cpp`) and all four `io_*.cpp` tests
  against the delivered `include/inet/intrinsics.hpp`.
  Raw log: `artifacts/phase-1/T-204/native-parse.log`.
- Loom acceptance itself is **not** verifiable yet (no driver binary) —
  deferred per the T-204 pass command.

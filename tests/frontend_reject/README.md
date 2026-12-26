# tests/frontend_reject/ — Loom frontend rejection corpus

> **Status update (2026-12-25, T-302/T-303):** the spec §8.3 catalog has landed (normative); TYPE-050, REF-007 (pinned 10:12) and the discarded-temporary zero-use check (OWN-003) are implemented and proposed; corpus status: 69 PASS + 3 PASS-NATIVE / 0 FAIL / 1 SKIP (io_double_start, detection gap) negative, 27/27 positive, 0 crashes (evidence: `artifacts/phase-1/T-303/logs-02-corpus-expanded.log`). Line-level descriptions below are the original T-204 record.

Ticket **T-204** (Lane D, test_author). Derived **solely** from
`docs/00_LANGUAGE_SPEC.md` and `docs/03_TESTING_AND_BENCHMARKS.md` §3;
authored blind to all `src/` drafts (Lanes A/B/C). Base commit
`44b106671e960c4938acb831b545afe3ebd62ad4`.

Every `.cpp` file in this directory is an **invalid** Loom translation unit
that MUST be rejected with a source-located, stable, machine-readable
diagnostic (spec §1, §8). Test execution is deferred until the build system
exists (T-204 deterministic pass command); this file defines the format and
the runner contract so the verifier can execute the corpus deterministically
later.

## Contents

- `manifest.json` — **normative** machine-readable expectations for all 71
  tests: expected diagnostic codes, exact primary file/line/column, secondary
  locations, spec citations, per-test notes, and runner semantics.
- `*.cpp` — one focused rejection test per forbidden construct (65 construct
  tests + 6 effect-token/intrinsics tests). Required
  diagnostics are marked inline with `// @expect CODE primary L:C` /
  `// @expect CODE secondary L:C` comments that mirror `manifest.json`.
- `PENDING.md` — spec rules that cannot be tested yet (effect tokens / I/O
  intrinsics API, official diagnostic catalog) with precise scenarios.
- `TRACEABILITY.md` — requirement-to-test matrix for the whole corpus.

Tests have no `main()`: they are compiled as translation units
(`-fsyntax-only` / `-c`), never linked.

## Expectation format

`manifest.json` → `tests[]` entries:

| Field | Meaning |
|---|---|
| `file`, `title` | Test file and human-readable name |
| `spec` | Normative citations (spec/testing-doc sections) |
| `focus` | The diagnostic code this test primarily targets |
| `status` | `proposed` (default), `provisional` (interpretation pending catalog — **runners MUST skip**), or `provisional-skip` (skip unconditionally; `skip_reason` records why; file kept for future use) |
| `acceptable_native_rejection` | `true` permits rejection by the mandated Clang flags (`-fno-exceptions`/`-fno-rtti`) or deleted special members instead of a Loom diagnostic |
| `alternative_codes` | Codes accepted as the required code at the marked primary location |
| `skip_reason` | Present when `status` is `provisional-skip`; records why the test is skipped |
| `diagnostics[]` | `{code, primary:{line,column}, secondary:[{line,column}]}` — 1-based line/column of the first character of the marked token in the generated file |
| `notes` | Rationale, interpretation flags, allowlist dependencies |

Runner semantics (from `manifest.json` → `runner_defaults`, implementing
testing doc §3.3):

1. **Stable machine-readable code**, not a regex over prose.
2. **Exact primary file, line, column** for every listed diagnostic.
3. **Secondary locations** where listed — both sides of alias and ownership
   conflicts (spec §8.1).
4. **No crash, assertion failure, hang, or generic unhandled LLVM error**
   (spec §8.2).
5. **No output artifact represented as a successful compilation** (spec §8.2,
   architecture §9 transactional compilation).
6. Listed diagnostics are the **required minimum**; additional diagnostics for
   the same forbidden construct are permitted and must be recorded.
7. `status: provisional-skip` tests are skipped unconditionally (the
   `skip_reason` field records why; the file is kept for future use).
8. Diagnostic wording may improve without weakening these checks. Removing or
   rewriting a test to make an implementation pass requires a specification
   review (testing doc §3.3).

## Catalog reconciliation log

- **2026-12-25 (fix attempt 1)**: `LOOM-CAT-NNN` format confirmed as the
  standard (user decision); ALIAS-004/005 un-swap and primary=first-participant
  convention confirmed (user decision); `std::make_unique` APPROVED (user
  decision).
- **2026-12-25 (fix attempt 2, orchestrator decision)**: `LOOM-OWN-002` and
  `LOOM-OWN-004` are **reserved/unassigned** — no lane emits them. Lane B's
  ownership emitter is the ground truth: multiple uses of an effect token →
  `LOOM-OWN-001` (error at the second use + note at the first);
  unconsumed-at-scope-exit → `LOOM-OWN-003` (error pinned at the scope exit +
  note at the declaration). Manifest and this README updated to match;
  verified by independently running Lane B's current binary
  (`artifacts/phase-1/T-202/build/loom-t202`) on the regenerated files —
  output identical to Lane B's `runs/effect-token-confirmation.log`; raw copy
  in `artifacts/phase-1/T-204/laneB-ground-truth-fix2.log`.

## Location conventions (confirmed 2026-12-25)

- **Alias diagnostics (`LOOM-ALIAS-*`)**: the **primary** location is the
  **first** participant/argument of the conflicting call; **secondary**
  locations are the later conflicting participants. Verified consistent
  across all 7 `alias_*.cpp` tests (primary column < secondary column on the
  call line). Lane B's `AliasDiagnosticCodes.h` is aligning to this
  convention.
- **Ownership diagnostics (`LOOM-OWN-001/002/005`)**: the **primary**
  location is the **offending (later) use** of the linear-only value; the
  **secondary** is the earlier use. (These are not symmetric conflicts like
  alias pairs; the offending use is the diagnostically useful site.)
- **Scope-exit diagnostics (`LOOM-OWN-003`)**: the **primary** location is
  the **scope exit** (pinned by Lane B's emitter at the function opening
  brace); the **secondary** is the value's declaration. Verified against
  Lane B's emitter output (see Catalog reconciliation below).
- **Catalog-pinned locations** may refine individual primaries (noted per
  test in `manifest.json` `notes`); the required assertion is always the
  code plus the listed location(s).

## Proposed diagnostic code catalog

> **STATUS: PROPOSED.** Spec §8.3 requires the Phase 1 diagnostic catalog to
> be appended to `docs/00_LANGUAGE_SPEC.md` (a consolidated serialized-file
> ticket; workers may not edit `docs/`). The codes below are stable
> identifiers proposed by this corpus so Lanes A/B can implement against them
> and the catalog ticket can reconcile them. Renaming requires a spec review;
> it must not be done silently to make an implementation pass.

| Code | Meaning | Spec citation | Test(s) |
|---|---|---|---|
| `LOOM-TYPE-001` | Raw pointer type | §3.2 | raw_pointer_variable, raw_pointer_arithmetic, opaque_*, variant_pointer_alternative, unique_ptr_unsupported_pointee, unique_ptr_custom_deleter, reinterpret_cast, const_cast |
| `LOOM-TYPE-002` | Pointer arithmetic | §3.2 | raw_pointer_arithmetic |
| `LOOM-TYPE-003` | `nullptr` as a user value | §3.2 | nullptr_value |
| `LOOM-TYPE-004` | `void*` | §3.2 | void_pointer |
| `LOOM-TYPE-005` | `reinterpret_cast` | §3.2 | reinterpret_cast |
| `LOOM-TYPE-006` | `const_cast` | §3.2 | const_cast |
| `LOOM-TYPE-007` | Allocation function (`malloc`/`calloc`/`realloc`/`free`) | §3.2 | allocation_functions |
| `LOOM-TYPE-008` | Union | §3.2 | union_type |
| `LOOM-TYPE-010` | `unique_ptr` custom deleter | §3.2 | unique_ptr_custom_deleter |
| `LOOM-TYPE-011` | `unique_ptr` array form | §3.2 | unique_ptr_array_form |
| `LOOM-TYPE-012` | `unique_ptr::get` | §3.2 | unique_ptr_get |
| `LOOM-TYPE-013` | `unique_ptr::release` | §3.2 | unique_ptr_release |
| `LOOM-TYPE-014` | `std::variant` with forbidden alternative | §3.1 | variant_pointer_alternative |
| `LOOM-TYPE-015` | `unique_ptr` with unsupported pointee | §3.1 | unique_ptr_unsupported_pointee |
| `LOOM-TYPE-020` | Mutable global / namespace-scope variable | §3.2 | mutable_global |
| `LOOM-TYPE-021` | `static` local variable | §3.2 | static_local |
| `LOOM-TYPE-022` | Mutable static data member | §3.2 | mutable_static_member |
| `LOOM-TYPE-023` | `thread_local` | §3.2 | thread_local_global |
| `LOOM-TYPE-024` | Volatile access | §3.2 | volatile_access |
| `LOOM-TYPE-025` | Atomic | §3.2 | atomics (alt: `LOOM-STD-001`) |
| `LOOM-TYPE-026` | Inline assembly | §3.2 | inline_assembly |
| `LOOM-TYPE-030` | Virtual function | §3.2 | virtual_function |
| `LOOM-TYPE-031` | Virtual inheritance | §3.2 | virtual_inheritance |
| `LOOM-TYPE-032` | RTTI (`typeid`/`dynamic_cast`) | §3.2 | rtti_typeid (native rejection acceptable) |
| `LOOM-TYPE-033` | Exception (`throw`/`try`/`catch`) | §3.2 | exception_throw (native rejection acceptable) |
| `LOOM-TYPE-034` | User-defined destructor | §3.2, §4.4 | user_destructor |
| `LOOM-TYPE-035` | User-provided copy constructor | §3.2 | user_copy_constructor |
| `LOOM-TYPE-036` | User-provided move constructor | §3.2 | user_move_constructor |
| `LOOM-TYPE-037` | User-provided copy assignment | §3.2 | user_copy_assignment |
| `LOOM-TYPE-038` | User-provided move assignment | §3.2 | user_move_assignment |
| `LOOM-TYPE-050` | Bit-field (interpretation provisional) | §3.1 | aggregate_bitfield (**provisional**) |
| `LOOM-REF-001` | Reference as aggregate field | §3.1, §3.2 | reference_field |
| `LOOM-REF-002` | Reference semantics as element/alternative | §3.2 | reference_wrapper_element |
| `LOOM-REF-003` | Reference return value | §3.2 | reference_return |
| `LOOM-REF-004` | User-declared rvalue-reference parameter | §3.2 | rvalue_ref_parameter |
| `LOOM-REF-005` | Read-only reference to linear-only type | §3.2, §5.1 | const_ref_linear_only |
| `LOOM-REF-006` | Const member function on linear-only class | §3.2, §5.1 | const_member_on_linear_only |
| `LOOM-REF-007` | Escaping reference (return/field/capture/global) | §5.1 | reference_return, escaping_reference_capture (**provisional**) |
| `LOOM-OWN-001` | Multiple uses of a linear-only value | §4.2.5 | linear_multiple_move (alt: `LOOM-OWN-005`) |
| `LOOM-OWN-001` | Multiple uses / second owning use of a linear-only value (never implicit δ) | §4.1, §4.2.5 | linear_multiple_move, effect_token_multiple_uses |
| `LOOM-OWN-002` | **RESERVED — unassigned** (no lane emits; orchestrator decision 2026-12-25). Multiple uses of an effect token is emitted as `LOOM-OWN-001` (effect_token_multiple_uses) | — | — |
| `LOOM-OWN-003` | Non-erasable value reaches scope exit with zero remaining owning uses (unconsumed at scope exit; primary pinned at the scope exit, secondary at the declaration) | §4.2.6, §4.4 | effect_token_unconsumed; effect_token_zero_use is **provisional-skip** (discarded temporaries untracked — known v1 limitation, see PENDING.md) |
| `LOOM-OWN-004` | **RESERVED — unassigned** (no lane emits; orchestrator decision 2026-12-25). Unconsumed-at-scope-exit is emitted as `LOOM-OWN-003` (effect_token_unconsumed). Lane B previously emitted a false `LOOM-OWN-004` on move-assign (review finding 2, since fixed) | — | — |
| `LOOM-OWN-005` | Use-after-move (read of consumed local) | §4.3 | linear_use_after_move |
| `LOOM-OWN-006` | Exclusive-reference output undefined on a normal return | §5.1, arch §5.3 | undefined_reference_output |
| `LOOM-OWN-007` | Copy of a non-copyable (linear-only) type | §4.2.4 | copy_of_linear_only (native rejection acceptable) |
| `LOOM-ALIAS-001` | Two exclusive references to same/overlapping object | §5.2 row 1 | alias_exclusive_exclusive_same, alias_pointee_overlap |
| `LOOM-ALIAS-002` | Exclusive + read-only reference to same object | §5.2 row 2 | alias_exclusive_readonly_same |
| `LOOM-ALIAS-003` | Whole object + field, any exclusive participant | §5.2 row 5 | alias_whole_object_and_field |
| `LOOM-ALIAS-004` | Dynamic array indices without disjointness proof | §5.2 row 7 | alias_dynamic_array_indices |
| `LOOM-ALIAS-005` | Variant alternative overlap | §5.2 | alias_variant_overlap |
| `LOOM-ALIAS-006` | Reference whose object cannot be identified conservatively | §5.2 row 8 | alias_unidentifiable_object |
| `LOOM-EFF-001` | Effect token stored in a general aggregate | §3.1 | effect_token_in_aggregate |
| `LOOM-EFF-002` | Effect token consumed outside its approved intrinsic contract | §4.2.6, §6.3 | effect_token_outside_contract |
| `LOOM-EFF-003` | Observable side effect bypassing the effect-token contract | §6.3 | effect_token_bypass (alt: `LOOM-STD-001`) |
| `LOOM-EFF-005` | Multiple `io_start()` entry tokens: a second call in the same function body, or any call inside a loop body (single entry-token rule, T-304) | §6.3 | io_double_start, io_start_in_loop |
| `LOOM-STD-001` | Non-allowlisted `std::` symbol | §2.1, §3.2 | std_vector, std_streams, std_thread, reference_wrapper_element |
| `LOOM-STD-002` | `std::tuple` / `std::pair` (deferred) | §3.2 | std_tuple_pair |
| `LOOM-STD-003` | Unapproved smart pointer | §3.2 | std_shared_ptr |
| `LOOM-STD-010` | Invalid user type argument/alternative/element at an allowlisted boundary (fails at the user location) | §2.1 | opaque_invalid_template_arg, opaque_invalid_variant_alternative, opaque_invalid_array_element |
| `LOOM-STD-011` | Invalid user lambda/capture/callback/visitor at an allowlisted boundary | §2.1, §6.5 | opaque_visitor_impure, opaque_visitor_inconsistent_result (native rejection acceptable) |
| `LOOM-STD-012` | User-written declaration/specialization in namespace `std`/`inet` (an allowlisted root name in a user file grants no opacity, T-304) | §2.1, §7.2 | opaque_user_specialization, opaque_user_inet_root |
| `LOOM-CTRL-001` | `goto` | §3.2, §6.4 | goto_statement |
| `LOOM-SCALAR-001` | Unsupported scalar width/encoding | §3.1, scalar-mapping §2 | scalar_uint64, scalar_int64, scalar_int128, scalar_long_double |

## Allowlist assumptions (spec §7 inventory status)

- `#include <cstdint>`, `<memory>`, `<variant>`, `<array>`, `<utility>` and
  the approved symbols (`std::unique_ptr` with default deleter,
  `std::variant`, `std::array`, `std::get`, `std::visit`, `std::move`) are
  assumed allowlisted. **`std::make_unique` is APPROVED as the construction
  spelling (user decision 2026-12-25)** — resolves review finding 3.
- **`include/inet/intrinsics.hpp` is delivered (Lane C, T-203)** and its
  public symbol inventory is assumed allowlisted per the header's proposed
  spec §7 inventory: `inet::IoToken`, `inet::io_start`, `inet::io_print_char`,
  `inet::io_print_byte`, `inet::io_flush`, `inet::io_read_byte`,
  `inet::io_read_char`, `inet::io_finish`. `inet::detail::*` is
  header-internal and NOT in the inventory (see `effect_token_bypass.cpp`).
  The effect-token tests (`effect_token_*.cpp`) are authored against this
  actual API.
- Negative tests intentionally reference non-allowlisted symbols
  (`<vector>`, `<iostream>`, `<atomic>`, `<thread>`, `<tuple>`, `<functional>`,
  `<cstdlib>` allocation functions, `inet::detail::*`); inclusion of a header
  is not itself asserted conformant.
- User-supplied template arguments, fields, lambdas, captures, callbacks,
  and specializations remain fully checked and must fail **at the user
  source location** (the `opaque_*` tests).
- Valid uses of allowlisted facilities must **not** fail because the host
  libstdc++/libc++ implementation uses banned constructs internally
  (spec §2.1 boundary checking) — see the positive corpus in
  `tests/ir_lowering/`.

## Verification performed at authoring time (T-204, fix attempt 1)

- `clang++ 23.1.5 -std=c++20 -fno-exceptions -fno-rtti -fsyntax-only -Iinclude`
  over the whole corpus (raw log: `artifacts/phase-1/T-204/native-parse.log`):
  - 67/71 negative tests parse natively → the Loom diagnostic is genuinely
    required (these test Loom-specific rejections, not Clang errors).
  - 4/71 fail natively and are exactly the tests flagged
    `acceptable_native_rejection: true` (`rtti_typeid`, `exception_throw`,
    `copy_of_linear_only`, `opaque_visitor_inconsistent_result`).
  - All 6 new `effect_token_*.cpp` tests parse natively against the delivered
    `include/inet/intrinsics.hpp`.
- Manifest/file consistency script (`artifacts/phase-1/T-204/check_consistency.py`):
  all asserted diagnostic locations verified against file content; inline
  `@expect` mirrors present; focus codes present; native-failure set equals
  the `acceptable_native_rejection` set.
- Cross-lane alignment checks (fix attempt 1): README `LOOM-ALIAS-004/005`
  and `LOOM-OWN-*` rows verified consistent with `manifest.json` and test
  contents; primary=first-participant convention verified across all alias
  tests.
- Catalog reconciliation (fix attempt 2, orchestrator decision): manifest
  codes/locations for `effect_token_multiple_uses.cpp` (now `LOOM-OWN-001`
  @18:19 + secondary @17:19) and `effect_token_unconsumed.cpp` (now
  `LOOM-OWN-003` @16:10 scope exit + secondary @17:3) updated to match Lane
  B's emitter exactly; `effect_token_zero_use.cpp` marked
  `provisional-skip` (no lane emits for discarded temporaries). Verified by
  independently running Lane B's current binary on the regenerated files —
  emitted codes/locations match the manifest exactly (raw log:
  `artifacts/phase-1/T-204/laneB-ground-truth-fix2.log`).
- Loom execution itself is **not** possible yet (no driver binary) — this is
  the deferred part of the T-204 pass command.

# Requirement-to-test traceability matrix

Ticket **T-204** (Lane D, test_author). Maps every rule of
`docs/00_LANGUAGE_SPEC.md` (and the §3 matrices of
`docs/03_TESTING_AND_BENCHMARKS.md`) to at least one test in
`tests/frontend_reject/` (reject) or `tests/ir_lowering/` (accept), or to an
explicitly documented reason why the rule is not yet testable (roadmap
Phase 1 exit criterion allows this). Base commit
`44b106671e960c4938acb831b545afe3ebd62ad4`.

Abbreviations: **FR/** = `tests/frontend_reject/`, **IR/** = `tests/ir_lowering/`,
**PEND** = documented in `FR/PENDING.md` or `IR/PENDING.md`.

## spec §1 — Conformance and terminology

| Rule | Test(s) |
|---|---|
| Unsupported constructs MUST produce a source-located diagnostic; MUST NOT be silently accepted | Entire `FR/` corpus (65 tests) + runner checks (no-crash, no-success-artifact) in `FR/manifest.json` |
| Copyable vs linear-only type distinction | IR/`copy_vs_move.cpp`, IR/`member_functions.cpp`; FR/`linear_multiple_move.cpp`, FR/`copy_of_linear_only.cpp`, FR/`const_ref_linear_only.cpp` |
| Erasable type definition; erasure follows the type | IR/`zero_use_erasable.cpp` (erasable zero-use accepted); FR/`effect_token_unconsumed.cpp` (non-erasable at scope exit rejected, `LOOM-OWN-003`); FR/`effect_token_zero_use.cpp` (discarded temporary — **provisional-skip**, known v1 limitation: temporaries untracked) |
| Exclusive vs read-only reference definitions | IR/`references_exclusive.cpp`, IR/`references_readonly.cpp` |
| Pure function definition | IR/`pure_functions.cpp` |
| Defined Loom behavior = subset conformance + defined native C++20 | `FR/manifest.json` runner defaults; Phase 3 differential obligations in `IR/manifest.json` `later_phase_checks` |

## spec §2 — Source and compilation model

| Rule | Test(s) |
|---|---|
| §2.1 Input is C++20 with `-fno-exceptions -fno-rtti` | Corpus-wide (all files are single-TU C++20); FR/`exception_throw.cpp`, FR/`rtti_typeid.cpp` (native rejection acceptable) |
| §2.2 One TU + headers; multi-TU linking deferred | All tests are single-TU. Multi-TU: **not testable yet** — deferred backlog item (documented reason) |
| §2.3 Templates/concepts/`constexpr`/`consteval` checked after instantiation | IR/`templates_concepts.cpp`; FR/`opaque_invalid_template_arg.cpp`, FR/`opaque_user_specialization.cpp` |
| §2.4 Approved headers valid C++20 for Clang and clangd | `intrinsics.hpp`/`tree.hpp` delivered (Lane C) — inclusion exercised by IR/`io_*.cpp`; `core.hpp` **PEND** (serialized ticket); contract in IR/`CLANGD.md` |
| §2.5 No fast-math / strengthened FP assumptions | **Not source-testable** — driver-configuration contract; verify via recorded driver flags in later phases (documented reason) |
| §2.6 No termination proof | IR/`guarded_dead_branch.cpp` (`diverge()` accepted) |
| §2.7/§2.1 Opaque-Builtin Boundary: allowlist validated at call-site/type-contract boundary; library bodies not recursively diagnosed | IR/`unique_ptr_ops.cpp`, IR/`variants_nested.cpp`, IR/`std_array.cpp`, IR/`recursive_tree.cpp`, IR/`scope_exit.cpp` (host-library positive tests) |
| §2.1 User code remains checked; invalid user arguments fail at the user source location | FR/`opaque_invalid_template_arg.cpp`, FR/`opaque_invalid_variant_alternative.cpp`, FR/`opaque_invalid_array_element.cpp`, FR/`opaque_visitor_impure.cpp`, FR/`opaque_user_specialization.cpp`, FR/`unique_ptr_custom_deleter.cpp` |
| §2.1 No blanket standard-library exemption | FR/`std_vector.cpp`, FR/`std_streams.cpp`, FR/`std_thread.cpp`, FR/`std_shared_ptr.cpp`, FR/`std_tuple_pair.cpp` |
| §2.1/OD-3 exact allowlist appended to spec §7 before checkers | **PEND** — process deliverable (serialized ticket); tests flag their allowlist assumptions in `FR/README.md` and `IR/README.md` |

## spec §3.1 — Initial types

| Rule | Test(s) |
|---|---|
| Scalars (approved widths/encodings; unsupported widths rejected) | IR/`scalars_basic.cpp`, IR/`scalars_conversions.cpp`; FR/`scalar_uint64.cpp`, FR/`scalar_int64.cpp`, FR/`scalar_int128.cpp`, FR/`scalar_long_double.cpp` |
| Enumerations (scoped/unscoped, fixed representable underlying; no RTTI) | IR/`enums.cpp`; FR/`rtti_typeid.cpp` |
| Aggregates (supported value fields; no reference fields, mutable statics, bit-field layout dependence) | IR/`aggregates.cpp`; FR/`reference_field.cpp`, FR/`mutable_static_member.cpp`, FR/`aggregate_bitfield.cpp` (provisional) |
| Fixed arrays (`std::array`) | IR/`std_array.cpp`; FR/`alias_dynamic_array_indices.cpp` |
| Tagged unions (`std::variant`; no reference/pointer/unsupported alternatives) | IR/`variants_nested.cpp`, IR/`recursive_tree.cpp`; FR/`variant_pointer_alternative.cpp`, FR/`reference_wrapper_element.cpp` |
| Owned nodes (`unique_ptr<T>` default deleter; approved ops only) | IR/`unique_ptr_ops.cpp`, IR/`scope_exit.cpp`; FR/`unique_ptr_custom_deleter.cpp`, FR/`unique_ptr_array_form.cpp`, FR/`unique_ptr_get.cpp`, FR/`unique_ptr_release.cpp`, FR/`unique_ptr_unsupported_pointee.cpp` |
| Effect tokens (linear-only; not in general aggregates) | FR/`effect_token_multiple_uses.cpp`, FR/`effect_token_zero_use.cpp`, FR/`effect_token_unconsumed.cpp`, FR/`effect_token_in_aggregate.cpp`, FR/`effect_token_outside_contract.cpp`, FR/`effect_token_bypass.cpp`; IR/`io_ordering.cpp`, IR/`io_read_ops.cpp`, IR/`io_guarded_arms.cpp`, IR/`io_effect_summary.cpp` (authored against delivered `include/inet/intrinsics.hpp`) |
| Recursive trees expressible from aggregates + variant + unique_ptr | IR/`recursive_tree.cpp` |

## spec §3.2 — Deferred or forbidden types and operations

| Forbidden construct | Test(s) |
|---|---|
| Raw pointer types | FR/`raw_pointer_variable.cpp` |
| Pointer arithmetic | FR/`raw_pointer_arithmetic.cpp` |
| `nullptr` as a user value | FR/`nullptr_value.cpp` |
| `void*` | FR/`void_pointer.cpp` |
| `reinterpret_cast` | FR/`reinterpret_cast.cpp` |
| `const_cast` | FR/`const_cast.cpp` |
| `malloc`/`calloc`/`realloc`/`free` | FR/`allocation_functions.cpp` |
| `unique_ptr` custom deleters / array form / `get` / `release` | FR/`unique_ptr_custom_deleter.cpp`, FR/`unique_ptr_array_form.cpp`, FR/`unique_ptr_get.cpp`, FR/`unique_ptr_release.cpp` |
| References as fields / container elements / return values | FR/`reference_field.cpp`, FR/`reference_wrapper_element.cpp`, FR/`reference_return.cpp` |
| Rvalue-reference parameters (non-approved) | FR/`rvalue_ref_parameter.cpp` |
| Read-only reference parameters to linear-only types | FR/`const_ref_linear_only.cpp` |
| Const member functions on linear-only classes | FR/`const_member_on_linear_only.cpp` |
| Unions | FR/`union_type.cpp` |
| Volatile accesses | FR/`volatile_access.cpp` |
| Inline assembly | FR/`inline_assembly.cpp` |
| Atomics | FR/`atomics.cpp` |
| `thread_local` | FR/`thread_local_global.cpp` |
| Mutable global / namespace-scope variables | FR/`mutable_global.cpp` (allowed counterpart: IR/`immutable_globals.cpp`) |
| `static` local variables | FR/`static_local.cpp` |
| Mutable `static` data members | FR/`mutable_static_member.cpp` (allowed counterpart: IR/`member_functions.cpp` stateless static) |
| Virtual functions / virtual inheritance | FR/`virtual_function.cpp`, FR/`virtual_inheritance.cpp` |
| RTTI | FR/`rtti_typeid.cpp` |
| Exceptions | FR/`exception_throw.cpp` |
| `goto` | FR/`goto_statement.cpp` |
| User-defined destructors | FR/`user_destructor.cpp` |
| User-provided copy/move constructors and assignments | FR/`user_copy_constructor.cpp`, FR/`user_move_constructor.cpp`, FR/`user_copy_assignment.cpp`, FR/`user_move_assignment.cpp` |
| Unapproved std containers / smart pointers / concurrency / streams / allocation APIs | FR/`std_vector.cpp`, FR/`std_shared_ptr.cpp`, FR/`std_thread.cpp`, FR/`std_streams.cpp`, FR/`allocation_functions.cpp` |
| `std::tuple` / `std::pair` | FR/`std_tuple_pair.cpp` |
| User-provided ordinary constructors/member functions allowed iff conforming and pure | IR/`member_functions.cpp`, IR/`templates_concepts.cpp`, IR/`pure_functions.cpp` (positive side) |
| User-visible `new`/`delete` | **PEND** — catalog decision needed (`FR/PENDING.md` Blocker 2) |

## spec §4 — Ownership, copy, move, and destruction

| Rule | Test(s) |
|---|---|
| §4.1 Exactly one owning use on every path | IR/`copy_vs_move.cpp`, IR/`loops_ownership.cpp`, IR/`control_flow.cpp`, IR/`scope_exit.cpp`; FR/`linear_use_after_move.cpp`, FR/`undefined_reference_output.cpp` |
| §4.1 Path-sensitive ownership (branches, loop iterations, phi inputs, early returns) | IR/`loops_ownership.cpp`, IR/`control_flow.cpp`, IR/`guarded_dead_branch.cpp`; FR/`undefined_reference_output.cpp` |
| §4.2.1 Every copy made explicit before lowering | IR/`copy_vs_move.cpp` (+ Phase 2 FileCheck obligation in manifest) |
| §4.2.2 Scalar copies → approved duplication | IR/`scalars_basic.cpp`, IR/`copy_vs_move.cpp` (`scalars()`) |
| §4.2.3 Aggregate/array/variant copies duplicate field-wise / active alternative | IR/`aggregates.cpp`, IR/`std_array.cpp`, IR/`variants_nested.cpp`, IR/`copy_vs_move.cpp` |
| §4.2.4 Linear-only fields make the containing type non-copyable | FR/`copy_of_linear_only.cpp`; IR/`member_functions.cpp` (Box is linear-only) |
| §4.2.5 Multiple use of a linear-only value is an error, never implicit δ | FR/`linear_multiple_move.cpp`; FR/`effect_token_multiple_uses.cpp` (effect tokens) |
| §4.2.6 Zero-use non-erasable rejected; effect token never connected to ε | FR/`effect_token_unconsumed.cpp` (`LOOM-OWN-003`, primary at scope exit); FR/`effect_token_zero_use.cpp` (**provisional-skip** — discarded temporaries untracked, known v1 limitation); erasable counterpart IR/`zero_use_erasable.cpp` |
| §4.3 Move = ownership transfer (wire transfer, no δ); moved-from local not read; reinitialization allowed | IR/`copy_vs_move.cpp`, IR/`unique_ptr_ops.cpp`, IR/`recursive_tree.cpp`; FR/`linear_use_after_move.cpp` |
| §4.4 Scope exit erases owned structure recursively; effect tokens follow intrinsic contract; no user destructors / hidden refcounting | IR/`scope_exit.cpp`, IR/`recursive_tree.cpp`, IR/`io_ordering.cpp` (token chain ends in `io_finish`); FR/`user_destructor.cpp`, FR/`std_shared_ptr.cpp`, FR/`effect_token_unconsumed.cpp` |

## spec §5 — References and alias freedom

| Rule | Test(s) |
|---|---|
| §5.1 Exclusive `T&` = initialized input + output on every normal return; pure `(in, out)` wire pair | IR/`references_exclusive.cpp`; FR/`undefined_reference_output.cpp` |
| §5.1 `const T&` = read-only borrow, copyable `T` only, no output wire, caller keeps ownership via §4.2 duplication | IR/`references_readonly.cpp`; FR/`const_ref_linear_only.cpp` |
| §5.1 Reference parameters may not escape via returns / fields / captures / globals | FR/`reference_return.cpp`, FR/`reference_field.cpp`, FR/`escaping_reference_capture.cpp` (provisional) |
| §5.1 `this` borrow rules; const member functions on linear-only classes rejected; non-const allowed | FR/`const_member_on_linear_only.cpp`; IR/`member_functions.cpp` |
| §5.2 row 1: two exclusive refs to same/overlapping object — Reject | FR/`alias_exclusive_exclusive_same.cpp`, FR/`alias_pointee_overlap.cpp` |
| §5.2 row 2: exclusive + read-only to same object — Reject | FR/`alias_exclusive_readonly_same.cpp` |
| §5.2 row 3: two read-only refs to overlapping copyable objects — Allow | IR/`references_readonly.cpp` (`both(x, x)`) |
| §5.2 row 4: exclusive refs to proven-disjoint direct fields — Allow | IR/`alias_disjoint_fields.cpp` |
| §5.2 row 5: whole object + any field, any exclusive participant — Reject | FR/`alias_whole_object_and_field.cpp` |
| §5.2 row 6: array elements with distinct constant indices — Allow | IR/`alias_disjoint_fields.cpp` |
| §5.2 row 7: dynamic array indices — Allow only with disjointness proof | FR/`alias_dynamic_array_indices.cpp` |
| §5.2 row 8: escaping / unidentifiable reference object — Reject | FR/`alias_unidentifiable_object.cpp`, FR/`reference_return.cpp` |
| §5.2 Variant alternative overlap — Reject | FR/`alias_variant_overlap.cpp` |
| §5.2 Checker MUST be conservative when access paths are obscured | FR/`alias_unidentifiable_object.cpp` (conditional operator), FR/`alias_variant_overlap.cpp` |
| §5.2 Mutation only via owned local or exclusive borrow; read-only sharing permits no mutation | IR/`aggregates.cpp`, IR/`references_exclusive.cpp` (positive); FR/`const_cast.cpp` (mutation path via cast rejected) |

## spec §6 — Functions, effects, and control flow

| Rule | Test(s) |
|---|---|
| §6.1 Value params/returns; multiple returns merged into output wires | IR/`control_flow.cpp`, IR/`references_exclusive.cpp` |
| §6.2 Purity computed bottom-up; missing summaries ≠ proof of purity | IR/`pure_functions.cpp` (positive); the missing-summary checker property is a Phase 1 exit criterion, not source-testable (documented in test notes) |
| §6.3 Observable I/O only via approved intrinsics with explicit linear effect token | FR/`std_streams.cpp` (non-intrinsic I/O rejected), FR/`effect_token_bypass.cpp` (token-contract bypass rejected), FR/`effect_token_outside_contract.cpp`; IR/`io_ordering.cpp`, IR/`io_read_ops.cpp`, IR/`io_guarded_arms.cpp`, IR/`io_effect_summary.cpp` |
| §6.4 Structured `if`/`switch`/`for`/`while`/`do`/`return`/`break`/`continue` | IR/`control_flow.cpp`, IR/`loops_ownership.cpp`; FR/`goto_statement.cpp` |
| §6.5 Variant access → tagged cases; `std::visit` requires pure callables + consistent result; inactive `get` outside defined behavior | IR/`variants_nested.cpp`, IR/`recursive_tree.cpp`; FR/`opaque_visitor_impure.cpp`, FR/`opaque_visitor_inconsistent_result.cpp` |
| §6.6 `unique_ptr` dereference = exclusive borrow of pointee; alias rules apply to pointee | IR/`unique_ptr_ops.cpp`; FR/`alias_pointee_overlap.cpp` |
| §6.7 Recursion allowed, not guaranteed to terminate | IR/`control_flow.cpp` (factorial), IR/`recursive_tree.cpp`, IR/`guarded_dead_branch.cpp` (`diverge`) |
| §6.8 Guarded evaluation: `?:`, `if`/`else`, `switch`, `std::visit`, `&&`, `||` preserve non-evaluation of untaken arms | IR/`guarded_dead_branch.cpp`, IR/`loops_ownership.cpp` (guarded division), IR/`io_guarded_arms.cpp` (arms containing effect tokens); negative IR guardrails are Phase 2 FileCheck obligations (annotated in `IR/manifest.json`) |

## spec §7 — Approved headers and intrinsics

| Rule | Test(s) |
|---|---|
| `core.hpp` / `tree.hpp` / `intrinsics.hpp` roles and contracts | `intrinsics.hpp` delivered — exercised by IR/`io_*.cpp` and FR/`effect_token_*.cpp`; `tree.hpp` delivered — dedicated convenience tests **PEND** (follow-up, see `IR/PENDING.md`); `core.hpp` **PEND** (serialized ticket) |
| No public operation conformant until spec records its contract; `@inet.erase`/`@inet.dup` are compiler-level, not user permission | **PEND** (same); note: no corpus test uses `@inet.dup`/`@inet.erase` or any extrinsic — PD-1 |

## spec §8 — Diagnostics and tooling

| Rule | Test(s) |
|---|---|
| §8.1 Every rejection: stable machine-readable code + primary location + concise explanation; secondary locations for both sides of conflicts | `FR/manifest.json` schema; all 65 FR tests; alias/ownership tests carry secondary locations |
| §8.2 Invalid input MUST NOT crash / emit partial success / generic LLVM failure | `FR/manifest.json` runner checks (no-crash, no-hang, no-success-artifact) |
| §8.3 Phase 1 diagnostic catalog appended to spec and used by `tests/frontend_reject/` | **PEND** — consolidated serialized-file ticket; `FR/README.md` proposes the code catalog for reconciliation |
| §8.4 Valid programs SHOULD produce no Loom diagnostic; Clang warnings distinct | `IR/manifest.json` accept assertions (zero Loom diagnostics) for all 21 IR tests |
| §8.5 Compilation database allows clangd to parse valid sources/headers as C++20; lack of custom clangd integration documented | IR/`CLANGD.md` + entire IR corpus as the clangd source corpus; **PEND** on driver deliverable |

## spec §9 — Source-to-net semantic contract

| C++20 construct | Test(s) |
|---|---|
| By-value movement / `std::move` → wire transfer, no duplication | IR/`copy_vs_move.cpp`, IR/`unique_ptr_ops.cpp` (+ Phase 2 FileCheck obligations) |
| Zero remaining uses of erasable value → explicit erasure | IR/`zero_use_erasable.cpp` |
| Multiple uses of copyable value → explicit balanced δ tree | IR/`copy_vs_move.cpp` (`scalars()`, n=3) |
| Multiple uses of linear-only value → diagnostic, never implicit δ | FR/`linear_multiple_move.cpp` |
| Exclusive `T&` → `(in, out)` wires, one output per return path | IR/`references_exclusive.cpp`; FR/`undefined_reference_output.cpp` |
| `const T&` → read-only borrow of copyable `T`, no output wire | IR/`references_readonly.cpp` |
| Scope exit for approved owned types → type-directed erasure | IR/`scope_exit.cpp` |
| `std::variant` → tagged constructor/case structure; visit evaluates only active alternative | IR/`variants_nested.cpp`, IR/`recursive_tree.cpp`, IR/`guarded_dead_branch.cpp` |
| `std::unique_ptr<T>` → unique owned node; move transfers; destruction erases | IR/`unique_ptr_ops.cpp`, IR/`scope_exit.cpp`, IR/`recursive_tree.cpp` |
| Structured control flow → guarded branches, non-evaluation of untaken arms, path-correct ownership | IR/`control_flow.cpp`, IR/`loops_ownership.cpp`, IR/`guarded_dead_branch.cpp` |
| All code regions → net lowering only (PD-1); no native-code regions | Corpus-wide design constraint: **no** extrinsic/native-region/outlining/`runtime_ffi` tests exist anywhere in the corpus (PD-1) |

## spec §10 — Extensions

| Rule | Test(s) |
|---|---|
| Extensions require a spec change defining rules + tests; roadmap presence ≠ acceptance | Process rule — **not source-testable** (documented reason). Deferred-backlog features have no tests by design; FR tests assert they stay rejected (e.g. `std_tuple_pair.cpp`) |

## testing doc §3.2 — Negative matrix (cross-check)

| Required negative case | Test(s) |
|---|---|
| Raw pointers/arithmetic, `void*`, `reinterpret_cast`, `const_cast`, allocation functions, escaping references | FR/`raw_pointer_*.cpp`, FR/`void_pointer.cpp`, FR/`reinterpret_cast.cpp`, FR/`const_cast.cpp`, FR/`allocation_functions.cpp`, FR/`reference_return.cpp`, FR/`reference_field.cpp`, FR/`escaping_reference_capture.cpp` |
| Mutable globals, `static` locals, mutable static data, `thread_local`, volatile, atomics, inline assembly | FR/`mutable_global.cpp`, FR/`static_local.cpp`, FR/`mutable_static_member.cpp`, FR/`thread_local_global.cpp`, FR/`volatile_access.cpp`, FR/`atomics.cpp`, FR/`inline_assembly.cpp` |
| Virtual functions, RTTI, exceptions, `goto`, user destructors, unapproved special members | FR/`virtual_function.cpp`, FR/`virtual_inheritance.cpp`, FR/`rtti_typeid.cpp`, FR/`exception_throw.cpp`, FR/`goto_statement.cpp`, FR/`user_destructor.cpp`, FR/`user_*.cpp` (4) |
| Unsupported std types; `unique_ptr` `get`/`release`/custom deleters/array form | FR/`std_*.cpp` (5), FR/`unique_ptr_*.cpp` (4) |
| Non-allowlisted `std::` symbols; invalid user template args/fields/lambdas/captures/callbacks/specializations failing at the user location | FR/`std_vector.cpp` etc.; FR/`opaque_*.cpp` (6), FR/`unique_ptr_custom_deleter.cpp` |
| Every alias case incl. whole-object/field and variant overlap | FR/`alias_*.cpp` (7) + IR allow-row counterparts |
| Dynamic array indices without disjointness proof | FR/`alias_dynamic_array_indices.cpp` |
| Read-only refs and const member functions on linear-only types; multiple uses of linear-only values or effect tokens | FR/`const_ref_linear_only.cpp`, FR/`const_member_on_linear_only.cpp`, FR/`linear_multiple_move.cpp`, FR/`effect_token_multiple_uses.cpp` |
| Zero-use non-erasable values; unconsumed effect tokens | FR/`effect_token_unconsumed.cpp` (`LOOM-OWN-003`); FR/`effect_token_zero_use.cpp` (**provisional-skip** — no lane emits for discarded temporaries; deferred to consolidated ticket) |
| Undefined reference outputs on any normal return | FR/`undefined_reference_output.cpp` |

## testing doc §3.3/§3.4 — Diagnostic assertions and clangd

| Requirement | Where satisfied |
|---|---|
| §3.3.1 stable machine-readable code | `FR/manifest.json` `diagnostics[].code` |
| §3.3.2 correct primary file/line/column | `FR/manifest.json` `primary` + inline `@expect` mirrors (verified at authoring time) |
| §3.3.3 both locations for alias/ownership conflicts | `secondary` arrays in alias/ownership tests |
| §3.3.4 no crash/hang/generic LLVM error | `FR/manifest.json` runner checks |
| §3.3.5 no success artifact | `FR/manifest.json` runner checks |
| §3.4 clangd parses valid corpus as C++20 via compilation database | IR/`CLANGD.md`; **PEND** on driver deliverable (authoring-time proxy: 25/25 clean under pinned clang++ — `artifacts/phase-1/T-204/native-parse.log`) |

## Roadmap Phase 1 exit criteria (cross-check)

| Exit criterion | Coverage |
|---|---|
| Every spec rule has a positive or negative test, or a documented reason | This matrix |
| Full alias matrix passes (reject rows fail; allow rows succeed; linear-only read-only/const-member rejected) | FR/`alias_*.cpp` + IR/`references_readonly.cpp`, IR/`alias_disjoint_fields.cpp` + FR/`const_ref_linear_only.cpp`, FR/`const_member_on_linear_only.cpp` |
| Moves, copies, scope exit, variant access, unique ownership, loops, multiple returns have path-sensitive ownership tests | IR/`copy_vs_move.cpp`, IR/`scope_exit.cpp`, IR/`variants_nested.cpp`, IR/`unique_ptr_ops.cpp`, IR/`loops_ownership.cpp`, IR/`references_exclusive.cpp`; FR/`undefined_reference_output.cpp`, FR/`linear_use_after_move.cpp` |
| Every negative test has a stable code + correct primary location; secondaries cover both alias participants | `FR/manifest.json` (77 asserted diagnostics) |
| Invalid inputs never crash and never produce a success artifact | Runner checks in `FR/manifest.json` (executable when the driver exists) |
| Valid template/`constexpr` cases checked after specialization; opaque facilities follow §2.1 | IR/`templates_concepts.cpp`; FR/`opaque_*.cpp`; IR host-library positives |
| Valid `unique_ptr`/`variant`/`array` pass with host stdlib; invalid user arguments and non-allowlisted symbols fail at the user location | IR/`unique_ptr_ops.cpp`, IR/`variants_nested.cpp`, IR/`std_array.cpp`, IR/`recursive_tree.cpp`; FR/`opaque_*.cpp`, FR/`std_*.cpp` |
| clangd parses the valid corpus and public headers; lack of custom integration explicit | IR/`CLANGD.md`; `intrinsics.hpp`/`tree.hpp` delivered (inclusion exercised by IR/`io_*.cpp`); `core.hpp` **PEND** (serialized ticket) |
| Unsupported raw pointers, mutable globals, `static` locals, virtual calls, RTTI, exceptions, `goto`, unapproved library operations rejected | FR corpus (mapped above) |

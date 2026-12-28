# Loom Roadmap

**Baseline:** 0.1 (planning)  
**Evidence standard:** [03_TESTING_AND_BENCHMARKS.md](03_TESTING_AND_BENCHMARKS.md)

This roadmap is dependency-based rather than date-based. A phase is complete only when every exit criterion has recorded, reproducible evidence and the user has accepted the phase review. “Tests pass” without the specified artifact or runtime check is insufficient.

## Session and review rules

1. **User-owned commits:** The user alone creates or amends Git commits. Agents must not run `git commit`, amend, rebase, or rewrite history. All agent work remains uncommitted for user review.
2. **One phase at a time:** Each phase is a review checkpoint and the default session boundary. Do not begin the next phase until the user accepts the current phase's review and explicitly requests it.
3. **Session startup:** Read `AGENTS.md`, this roadmap, the latest user-approved handoff, and the current uncommitted diff. Record the user-approved starting commit in the handoff; never assume an uncommitted change was accepted.
4. **Review checkpoint:** Stop at the end of the phase and supply the handoff template below. The user reviews the uncommitted diff and verification evidence, then creates any commit personally.
5. **Completion:** Exit criteria require both reproducible evidence and user acceptance. An agent must not mark a phase complete solely because it finished the implementation.
6. **Remote operations:** No push, force-push, or remote history operation is part of a phase handoff; any such operation requires a separate explicit user request.

## OD decision record (pre-Phase-0 execution gate)

This section is the authoritative OD decision record. Each decision below was presented to the user in the Orchestrator startup review on 2026-12-25 and approved explicitly; the approvals are recorded here before any Phase 0 execution work begins.

- **OD-1 — Runtime-counted terminating loop outlining: DECIDED (target after proofs) — SUPERSEDED by PD-1 (2026-12-25).** This decision concerned outlining loops to native code; with the pure-nets decision there is no outlining, so the question is moot. All loops lower to interaction nets under the language rules.
- **OD-2 — Evidence storage layout: DECIDED (confirm split as-is).** Raw/generated artifacts live in gitignored `artifacts/phase-N/`; concise accepted summaries and reproducibility records live in tracked `docs/evidence/phase-N/`. Reconciliation: the earlier `artifacts/` bootstrap and `.gitignore` entries were created under the user's scoped authorization before this approval, superseding the older wait-for-approval wording formerly in the evidence-convention section; `docs/evidence/` is created only when accepted Phase 0 evidence exists. The control plane (`artifacts/orchestration/` STATE/BOARD/LEASES, reviews, patches) remains gitignored and host-local — no tracked control-plane exception was requested; patch review is direct via patch file, `git apply --check`, and verifier evidence.
- **OD-3 — Opaque-builtin implementation: DECIDED (pure LibTooling allowlisting).** Opaque `std::` and public-header symbols are handled through an exact LibTooling symbol allowlist with semantic metadata (ownership, aliasing, effects, approved template arguments) validated at call sites and type contracts; no thin Loom wrapper headers are required for std facilities. User code, template arguments, fields, lambdas, callbacks, and specializations remain fully checked; non-allowlisted `std::` symbols are rejected.
- **PD-1 — Pure interaction nets only: DECIDED (user, 2026-12-25).** Loom lowers programs to pure interaction nets only, like Vine: no Loom-defined native code regions, no outlining pass (`ExtrinsicOutliner` removed), no `runtime_ffi` C ABI bridge, no custom-extrinsic integration path. Emitted Ivy uses only the pinned IVM's built-in primitives (scalar arithmetic, I/O), exactly as Vine does. This supersedes the hybrid design and moots OD-1; the Phase 0 custom-extrinsic feasibility report and the earlier runner-crate approval are retained as reference knowledge but their integration path is withdrawn. The objective of maximum speedup vs idiomatic Vine remains a **Phase 4 measurement objective, not a claim** — pure nets may or may not win, and negative results must be reported honestly. Any future change to this policy requires a specification and roadmap change with explicit user approval. **AMENDED (user, 2026-12-28, campaign kickoff):** stages A–C remain strictly pure nets on the pinned IVM; starting with the Phase 5 AOT stage (campaign Stage D), compiling verified net IR directly to native code is authorized subject to a separate design record and differential verification, reviewed at that stage's gate (recorded in `docs/00_LANGUAGE_SPEC.md` §1/§9 and `docs/01_ARCHITECTURE.md` §8).

No associated implementation, toolchain build, runtime spike, or evidence-directory creation may begin under an unapproved policy; with these decisions recorded, the pre-Phase-0 execution gate is satisfied **once the user creates the personal commit** accepting this baseline. Phase 0 is complete (accepted 2026-12-25); PD-1 governs all subsequent phases.

## Status summary

| Phase | Scope | Current status | Required review handoff |
|---|---|---|---|
| 0 | Specification, toolchain pin, upstream feasibility | **Complete — accepted by user 2026-12-25** (with scalar clarifications recorded in `docs/evidence/phase-0/`); pending user's personal Phase 0 commit; Phase 1 not started (requires separate explicit approval) | Toolchain package/build budget, scalar/upstream pins, Ivy spike log, and feasibility report (custom-extrinsic study retained as reference; integration path superseded by PD-1) |
| 1 | C++20 frontend and public headers | **Implemented 2026-12-25 (T-301a/b, T-302, T-303, closeout T-304) — verification complete, UNCOMMITTED and pending user review/personal commit**; exit-criteria checkboxes below left unchecked pending user sign-off | Diagnostic catalog, opaque-builtin allowlist, API inventory, host-standard-library tests, and `clangd` result |
| 2 | LLVM middle-end and linear net IR | **Phase 2A implemented 2026-12-25 (T-401..T-407); Phase 2B bounded subset implemented 2026-12-27 — verification complete, UNCOMMITTED and pending user review/personal commit**; exit-criteria checkboxes below left unchecked pending user sign-off. Phase 2B delivered: multi-BB soundness rejection, exact shift/bitwise/swapped-cmp lowerings, cast + narrow-width legalization, verifier arity fixes. Corpus 13 PASS / 16 clean-reject (documented blockers). Remaining Stage A scope (full RefToWirePair, aggregates, control-flow structuring) clean-rejects with recorded blockers — see `docs/evidence/phase-3/phase-3-summary.md` | Curated-pass/IR-contract FileCheck, guarded-evaluation, linearity, and field-selection reports; Phase 2B addendum in `docs/evidence/phase-2/phase-2-summary.md` |
| 3 | Sequential Ivy/IVM vertical slice | **Vertical slice implemented and executed-verified 2026-12-27 (IvyEmitter + pinned IVM differential harness), Stage A Watchdog closeout + Stage B BE-014 2026-12-28, Stage A closeout (campaign kickoff) 2026-12-28 — committed by user as `5d9caa2`; Stage A closeout work UNCOMMITTED pending user review**; exit-criteria checkboxes below left unchecked pending user sign-off. 9/9 differential tests byte-exact vs native clang++ -O3 -ffp-contract=off on the pinned IVM (balanced memory, deterministic; 5 original + `signed_narrow` + `f64_drop` + `f64_args` + `fcmp_unordered` from the Stage A closeout); straight-line scalar subset with calls, δ/ε, f64 fork/drop, narrow legalization, unordered/ord fcmp De Morgan chains, ordered I/O, f64 entry args. Full roadmap scope (dead-branch differentials, aggregate/control-flow corpus) blocked as recorded | Deterministic Ivy, parser/IVM logs, and native C++20 differential report: `docs/evidence/phase-3/phase-3-summary.md`, `artifacts/phase-3/final/` |
| 4 | Parallel IVM and measured optimization | Not started | Parallel correctness evidence and frozen idiomatic-Vine benchmark/ablation report |
| 5 | Dedicated AOT net runtime | Future; requires a separate design review | AOT decision record, differential/sanitizer evidence, and progress/reclamation argument |

## Cross-phase definition of done

Every phase must satisfy all applicable items:

1. The implementation matches the language and architecture contracts, or those documents were updated in the same reviewed change.
2. Positive and negative tests required by the phase pass with recorded commands and toolchain versions.
3. Invalid inputs fail cleanly; no checker crash or partial success artifact is accepted.
4. New behavior has both a focused test and an integration test where applicable.
5. The diff contains no unrelated refactor, raw/generated artifact, debug output, or unrecorded dependency. Raw artifacts belong under gitignored `artifacts/phase-N/`; concise accepted summaries and reproducibility records under tracked `docs/evidence/phase-N/` are explicitly exempt from the generated-artifact ban per the approved OD-2 decision.
6. Performance statements include the required baseline, ablation, variability, and hardware context.
7. Deferred features remain rejected unless their specification and tests were explicitly added.
8. The user has accepted the phase review and created any desired commit personally; the handoff records that user-approved starting point for the next session.

### Evidence storage convention (OD-2, approved 2026-12-25)

- **Raw/generated artifacts:** Test logs, emitted `.iv` dumps, timing CSVs, sanitizer outputs, build products, and other large or regenerable outputs live under `artifacts/phase-N/`, are gitignored, and stay out of diffs.
- **Accepted review records:** Concise summaries, exact commands, toolchain versions, source and `VineLang/vine` commit hashes, spike/feasibility reports, and reviewed benchmark reports live under `docs/evidence/phase-N/` and are tracked. These curated records are explicitly exempt from Rule #5's raw/generated-artifact ban; raw dumps do not become tracked merely because they are evidence.
- **Reproducibility:** Every accepted record references its raw artifact paths and enough configuration information to reproduce them. Reviewers approve the concise record, not an unexamined log dump.

This convention is approved (OD-2, 2026-12-25). `artifacts/` and the `.gitignore` entries already exist under the user's scoped bootstrap authorization, which supersedes the earlier wait-for-approval wording; `docs/evidence/` is created only when accepted Phase 0 evidence exists. The orchestration control plane under `artifacts/orchestration/` remains gitignored and host-local by user decision; no tracked control-plane exception was requested.

---

## Phase 0 — Specification and feasibility

### Objectives

- Establish the planning-document and project working-agreement baseline.
- Pin the compiler and runtime targets.
- Resolve assumptions that could invalidate later architecture.

### Deliverables

- `README.md`, `AGENTS.md`, and all four planning documents under `docs/`.
- A recorded Clang/LLVM 23.1 toolchain identity and supported host targets.
- A toolchain availability report stating whether prebuilt Clang/LLVM 23.1 development packages, including Clang LibTooling headers and libraries, are available on the target host. If a source build is required, record approximate disk, RAM, and build-time budgets **before** compilation starts.
- The approved scalar widths and their Ivy/IVM encodings, including rejected widths and the treatment of `i1`, odd widths, `undef`/`poison`, and `freeze` in the post-cleanup IR contract.
- A full `VineLang/vine` commit hash and corresponding Ivy/IVM documentation.
- A minimal upstream Ivy parse/execute spike using that commit.
- A written custom-native-extrinsic feasibility report, including the actual extension mechanism or the blocker and all of the following for the exact pinned commit: *(delivered and accepted 2026-12-25; the integration path is **superseded by PD-1** (pure nets only) — retained as reference knowledge in `docs/evidence/phase-0/extrinsic-feasibility.md`)*
  - Supported extrinsic port arities, physical shapes, value types, and Loom scalar mappings.
  - Calling convention, concurrent-call thread-safety requirements, marshaling-storage ownership, and synchronization constraints.
  - Multi-input/multi-return packing, unpacking, and marshaling overhead for the outliner profit model.
  - Whether an existing hook suffices or upstream IVM modifications, a maintained Loom patch, or a Loom-controlled runner is required.
- An initial diagnostic-category and public-API inventory plan for Phase 1.

### Exit criteria

- [x] All five planning documents and `AGENTS.md` exist and cross-link correctly; the planning documents agree on phase numbering and pass order.
- [x] Clang/LLVM 23.1, the Ivy/IVM commit, and the approved scalar widths/encodings are reproducibly identified; no backend targets a moving branch or an unrecorded scalar mapping. *(Clang/LLVM 23.1.5; `VineLang/vine` @ `cf0c325834d5bf4c8d43aa36f7fb76faf2496988` approved and locked 2026-12-25; scalar mapping approved with clarifications — see `docs/evidence/phase-0/scalar-mapping.md`.)*
- [x] The toolchain report states whether prebuilt Clang/LLVM 23.1 development packages, including LibTooling headers and libraries, are available on the target host; any required source build has approximate disk, RAM, and build-time budgets recorded before compilation. *(Prebuilt 23.1.5 dev packages incl. LibTooling confirmed installed; no source build required — `docs/evidence/phase-0/toolchain-and-pins.md`.)*
- [x] The minimal Ivy spike is parsed and executed by the pinned IVM, and its invocation is recorded. *(Upstream `hi.iv` at `cf0c325…`: exit 0, output `Hi`, balanced 112 B/112 B, workers 0/2/4 — `docs/evidence/phase-0/toolchain-and-pins.md` §3, raw log `artifacts/phase-0/T-002/09-spike-run.log`.)*
- [x] The custom-extrinsic report distinguishes built-in extrinsics from Loom-defined native calls and records pinned-commit port arities/shapes, calling convention and thread safety, multi-input/multi-return marshaling overhead, and whether an existing hook or upstream IVM modifications are required. *(Delivered and accepted 2026-12-25 — `docs/evidence/phase-0/extrinsic-feasibility.md`; integration path superseded by PD-1.)*
- [x] The language specification has an initial public API inventory process and the frontend diagnostic catalog has an assigned Phase 1 deliverable.
- [x] No performance claim is made without execution evidence.

**Current note:** Phase 0 execution ran on 2026-12-25 under tickets T-001/T-002 and was **accepted by the user on 2026-12-25** with scalar clarifications. Accepted concise records live in `docs/evidence/phase-0/` (OD-2); raw evidence remains in gitignored `artifacts/phase-0/` (host-local). Approved pins: Clang/LLVM 23.1.5 (prebuilt, incl. LibTooling — no source build required) and `VineLang/vine` @ `cf0c325834d5bf4c8d43aa36f7fb76faf2496988`; the minimal upstream Ivy spike parsed and executed at the pin (exit 0, balanced memory, workers 0/2/4). The scalar mapping is approved with clarifications (f64 boxed-linear representation with explicit `vi:f64:fork`/`vi:f64:drop` copy rules, n32 wrap/masking/sign-extension rules, u64/i64 software-pair Phase 4 note) to be folded into `docs/00_LANGUAGE_SPEC.md` §3.1 at Phase 1 via the consolidated serialized-file ticket. **PD-1 (2026-12-25): pure interaction nets only** — the custom-extrinsic feasibility report and runner-crate path are superseded and retained as reference only; the speedup-vs-Vine objective is a Phase 4 measurement, not a claim. The `third_party/vine` submodule decision is deferred to Phase 3 entry. Phase 0 is complete upon the user's personal commit of this review diff; **Phase 1 requires separate explicit user approval** (prerequisite: user installs ccache/sccache per AGENTS.md §5; a CMake `ClangConfig.cmake`/`LLVMConfig.cmake` link smoke test is drafted as the first Phase 1 task, ticket T-003 draft).

### Review checkpoint

Review the pre-Phase-0 execution OD approval record, documentation diff, toolchain package availability/build budget, toolchain/scalar/upstream pins, minimal Ivy log, and feasibility report (reference only under PD-1). **Stop here for user acceptance before Phase 1.**

---

## Phase 1 — Frontend and public C++20 surface

### Objectives

Accept exactly the specified C++20 subset, reject everything else cleanly, and preserve metadata required by LLVM passes.

### Deliverables

- LibTooling subset, type-class, ownership, effect, and alias checkers.
- An exact Opaque-Builtin Boundary allowlist for approved `std::` and Loom public-header symbols, with call-site/type-contract validation and continued checking of user template arguments, fields, lambdas, callbacks, and specializations. Implementation follows the approved OD-3 decision: pure LibTooling symbol allowlisting with semantic metadata.
- Stable diagnostic catalog appended to the language specification.
- Initial `core.hpp`, `tree.hpp`, and `intrinsics.hpp` API inventory with native C++20 reference behavior and the corresponding opaque-boundary metadata.
- Clang IR generation with original reference and type metadata.
- Positive lowering inputs in `tests/ir_lowering/` and negative tests in `tests/frontend_reject/`.
- A compilation database sufficient for `clangd` to parse valid sources and headers.

### Exit criteria

- [ ] Every rule in the language specification has at least one positive or negative conformance test, or an explicitly documented reason why it is not yet testable.
- [ ] The full alias matrix passes: overlapping exclusive/exclusive and exclusive/read-only calls fail; read-only/read-only calls on copyable types and proven-disjoint fields succeed; read-only references and const member functions on linear-only types are rejected.
- [ ] Moves, copies, scope exit, variant access, unique ownership, loops, and multiple returns have path-sensitive ownership tests.
- [ ] Every negative test has a stable diagnostic code and correct primary source location; secondary locations cover both alias participants where applicable.
- [ ] Invalid inputs never crash and never produce an artifact presented as successful.
- [ ] Valid template instantiations and `constexpr`/`consteval` cases are checked after specialization/evaluation, while allowlisted opaque facilities follow Section 2.1 rather than recursively rejecting host-library implementation bodies.
- [ ] Valid `std::unique_ptr`, `std::variant`, and `std::array` usages pass with the host C++ standard library without false positives from internal headers; invalid user template arguments, fields, lambdas, callbacks, specializations, and non-allowlisted `std::` symbols still fail cleanly at the user source location.
- [ ] `clangd` parses the valid corpus and all public headers as C++20 using the generated compilation database; any lack of custom Loom diagnostics in `clangd` is explicit.
- [ ] Unsupported raw pointers, mutable globals, `static` locals, virtual calls, RTTI, exceptions, `goto`, and unapproved library operations are rejected.

**Current note (2026-12-25, closeout T-304):** Phase 1 is implemented and executed-verified — consolidated driver with six lanes, public headers (`include/inet/{core,tree,intrinsics}.hpp`), diagnostic catalog (spec §8.3), 75 negative + 29 positive corpus files, IR emission + side-table binding contract, and clangd 23.1.5 clean-parse evidence. All work is **uncommitted and unaccepted** pending user review and personal commit; the checkboxes above are intentionally left unchecked until user sign-off. Closeout T-304 resolved the phase-checkpoint open items: (1) `-I` kept as the driver default for `include/inet/` (the 10× LOOM-STD-012 false positives on `core.hpp`-including TUs are eliminated by allowlist completion + canonical-path opacity gating; `-isystem` evaluated and not needed); (2) `inet/core.hpp` symbols added to the Opaque-Builtin Boundary allowlist with a positive regression test (`tests/ir_lowering/core_scalars.cpp`) and reverse declared→allowlist coverage in `scripts/check_inet_drift.py`; (3) the rule-3c opacity residual is closed in code (opacity trust gated on the canonical `include/inet/` path AND symbol identity; user-file `namespace std`/`inet` declarations are diagnosed LOOM-STD-012 and fully checked — regression test `tests/frontend_reject/opaque_user_inet_root.cpp`); (4) the spec §5.2 row-7 allow-side (dynamic-index disjointness proofs) is explicitly deferred (see Deferred backlog; conservative rejection remains sound for v1); (5) double `io_start()` is now diagnosed LOOM-EFF-005 per function body / inside loop bodies (spec §6.3 item 3), with dynamic single-IO-root enforcement across calls assigned as a mandatory Phase 2/3 verification check. Known limitations carried honestly: libstdc++ verified, **libc++ untested** (R2-8c); duplicate LOOM-STD-001 emissions on some negative files (zero extras on positives); `inet::IoToken` carries an opaque `std::uint32_t` payload so the token survives Clang CodeGen in IR signatures (empty classes lose value parameters under the Itanium ABI — measured). Concise accepted records: `docs/evidence/phase-1/`; raw logs: gitignored `artifacts/phase-1/`.

### Review checkpoint

Review the diagnostic catalog, Opaque-Builtin Boundary allowlist and OD-3 decision, public API inventory, host-standard-library positive/negative tests, and `clangd` result. **Stop here for user acceptance before Phase 2.**

### Dependency

The pre-Phase-0 execution OD-3 decision, the PD-1 pure-nets decision, and all Phase 0 exit criteria, including toolchain/runtime identification and the minimal Ivy spike. Phase 1 cannot start until the Phase 0 gates are recorded, the user accepts the Phase 0 review, and the user explicitly approves Phase 1.

---

## Phase 2 — LLVM middle-end and verified linear net IR

### Objectives

Run curated LLVM cleanup, enforce the allowed post-cleanup IR and guarded-evaluation contracts, transform exclusive references, enforce linearity, and expose a backend-independent net IR. All code lowers to nets (PD-1); there are no native regions to identify.

### Deliverables

- A recorded **curated** `-O3` cleanup configuration for Clang/LLVM 23.1, including guards or disabling for loop/SLP vectorization, `LoopIdiomRecognize`, and CFG-changing speculation.
- **Mandatory single-IO-root verification (deferred from Phase 1 closeout T-304):** dynamic enforcement of the spec §6.3 item 3 single entry-token rule across function calls (entry-path/call-graph analysis) — Phase 1 enforces the rule per function body and inside loop bodies only (LOOM-EFF-005).
- An allowed post-cleanup LLVM IR contract covering approved opcodes and scalar widths, `i1` packing, odd widths, vectors, raw-pointer memory intrinsics, CFG reducibility, `undef`/`poison`/`freeze`, and guarded `select`.
- `RefToWirePair`, including call sites, multiple returns, and metadata for references optimized away.
- Field-level read sets (SROA) followed by `LinearizeSSA` and its independent verifier.
- Deterministic balanced `δ` trees and type-directed `ε` insertion.
- LLVM FileCheck tests and independent net IR verifier tests in `tests/ir_lowering/`.

### Exit criteria

- [ ] FileCheck tests demonstrate the curated `-O3` cleanup + post-cleanup contract check → `RefToWirePair` → `LinearizeSSA` + independent net IR verifier order and stable output for identical IR.
- [ ] The allowed post-cleanup IR contract has positive coverage and rejects unapproved opcodes, vector types, odd/unapproved integer widths and `i1` packing, raw-pointer memory intrinsics, irreducible CFGs, and unlegalized `undef`/`poison`/`freeze` before net lowering.
- [ ] `T&` becomes `(in, out)` at every surviving boundary and every call; each normal return defines every output. Read-only `const T&` borrows of copyable types preserve caller ownership through explicit duplication and gain no output wire.
- [ ] Zero-use, one-use, two-use, and greater-than-two-use cases produce the specified erase/direct/balanced-dup behavior; zero-use non-erasable values and effect tokens are rejected rather than erased.
- [ ] Branch, phi, loop-carried, early-return, and aggregate-field tests prove exactly-once ownership on every path.
- [ ] Multiple uses of `std::unique_ptr`, effect tokens, and other linear-only values are rejected rather than duplicated.
- [ ] The independent net IR verifier rejects deliberately corrupted IR, disallowed opcodes, unapproved vector/integer widths, `llvm.memcpy`/`llvm.memset` and other raw-pointer intrinsics, irreducible CFGs, and guarded-evaluation violations; tests do not rely solely on the pass that produced the IR.
- [ ] Negative guardrail tests prove cleanup and lowering do not convert potentially trapping or diverging branches into eager `select`, hoist them past guards, or eagerly evaluate short-circuit operands or inactive `switch`/`std::visit` arms.
- [ ] No Ivy support claim is inferred from middle-end tests alone.

**Current note (2026-12-25, T-401..T-407):** Phase 2 is implemented and executed-verified — backend-independent Linear Net IR (`loom-net-ir v1` with constant value preservation), curated LLVM 23.1.5 -O3 cleanup (loop/SLP vectorization + LoopIdiomRecognize disabled), allowed post-cleanup IR contract (30 rules), dynamic single-IO-root check (deferred from T-304), RefToWirePair (v1: metadata + cleanup-eliminated references), LinearizeSSA (δ/ε insertion + net construction with constant values), independent NetIRVerifier (15 test cases incl. corrupted-IR fixtures), CLI driver (`loom-middleend-driver`), and end-to-end corpus runner with determinism checking. Verification: build exit 0, ctest 10/10, corpus **11/29 PASS end-to-end + 18 cleanly rejected with LOOM-MID-* diagnostics / 0 crashes** *(Phase 2A state, 2026-12-25; superseded 2026-12-27 by the Phase 2B addendum in the status row above: 13 PASS / 16 clean-reject — Watchdog F-12 staleness note)*, all PASS files byte-identical across repeated runs with constant values preserved. Two Watchdog audit rounds completed (12 + 8 findings, all critical/high findings fixed: use-after-free, substring-matching bypass, mis-lowered comparisons/shifts/casts, placeholder wrong-code, select guard bypass, empty-module acceptance, undef/poison gaps, constant value loss, signed div/rem mis-lowering, unordered fcmp mis-lowering). All work is **uncommitted and unaccepted** pending user review and personal commit; the checkboxes above are intentionally left unchecked until user sign-off. Known v1 limitations (documented in `docs/evidence/phase-2/phase-2-summary.md`): full IR-level RefToWirePair transformation of surviving pointer parameters, aggregate lowering (unique_ptr/variant/array), llvm.memcpy scalarization, balanced δ trees, path-sensitive phi/loop ownership, width-legalization casts, shift/bitwise operators. Concise accepted records: `docs/evidence/phase-2/`; raw logs: gitignored `artifacts/phase-2/`.

### Review checkpoint

Review the curated-pass and allowed-IR FileCheck output, independent verifier rejection tests, guarded-evaluation guards, and field-selection evidence. **Stop here for user acceptance before Phase 3.**

### Dependency

Phase 1 exit criteria, user acceptance of the Phase 1 review, and a stable Clang IR metadata contract.

---

## Phase 3 — Sequential Ivy/IVM vertical slice

### Objectives

Execute representative Loom programs end to end through `IvyEmitter` and the pinned IVM.

### Deliverables

- Verified net IR to deterministic `.iv` emission.
- Mappings for approved scalars, aggregates, variants, owned nodes, control flow, `δ`/`ε`, and explicit I/O.
- `::main` and `IO` integration for the pinned IVM.
- Upstream parser and IVM execution in the test suite.
- Native C++20 versus Loom/IVM differential tests in `tests/ir_lowering/`; benchmark harness skeletons may begin in `tests/benchmarks/`.

### Exit criteria

- [ ] Every emitted test file is parsed by the pinned upstream Ivy parser; golden text is never the only check.
- [ ] A representative corpus covering every Phase 1 type and control-flow form executes to the same observable result as native C++20.
- [ ] Sequential runs pass using the curated Loom `-O3` pipeline and produce deterministic emitted Ivy for identical inputs/options.
- [ ] Non-evaluating dead-branch differentials match native C++20 termination and observable output for at least: (a) `cond ? safe : infinite_recursion()` with the recursive arm guarded, (b) guarded division or modulo by zero, and (c) short-circuit `&&` and `||`; inactive `switch` and `std::visit` arms also remain unevaluated.
- [ ] Move-heavy tests show wire transfer without unnecessary `δ`; scope-exit tests show the required erasure behavior.
- [ ] IVM runs reach valid normal form and report balanced allocated/freed memory; failures and vicious circles are distinguished from compiler diagnostics.
- [ ] Explicit I/O tests preserve specified ordering.
- [ ] Parallel speedup is not claimed unless Phase 4 evidence exists.

### Review checkpoint

Review the deterministic Ivy artifacts, pinned parser/IVM logs, guarded dead-branch/short-circuit differential results, and native C++ differential results. **Stop here for user acceptance before the Phase 4 entry gate.**

### Dependency

Phase 2 exit criteria, user acceptance of the Phase 2 review, the pinned Ivy/IVM spike, and a verified net IR contract.

---

## Phase 4 — Parallel IVM and measured optimization

### Entry gate

Phase 3 correctness and user acceptance of the Phase 3 review are required before Phase 4 starts.

### Objectives

Complete the initial Ivy backend, validate parallel correctness, and test the project's performance hypotheses — pure interaction nets only (PD-1).

### Deliverables

- Parallel IVM execution across several worker counts.
- Shared algorithmic C++20/Vine benchmarks and a Loom ablation for curated LLVM cleanup, with any Vine-native strength showcase reported separately under the fairness rules.
- A frozen, equivalence-reviewed Vine baseline using the **exact same `VineLang/vine` commit** as the Loom IVM runtime, idiomatic Vine implementations, shared algorithmic workloads, and at least one Vine-native strength workload such as difference lists or `~T` inverse-wire patterns.
- A benchmark report following the pre-registered methodology, with baseline equivalence approved before any timing is examined.

### Exit criteria

- [ ] The sequential Phase 3 corpus also passes in parallel at 1, 2, 4, and the maximum supported worker count, subject to documented resource limits.
- [ ] Pure programs produce deterministic observable results; effectful programs preserve their specified order.
- [ ] Concurrent-worker stress tests and applicable address/undefined-behavior/thread sanitizers report no errors.
- [ ] The report includes full Loom and no-curated-cleanup ablations where technically supported, plus native Clang `-O3` and equivalent Vine/IVM baselines.
- [ ] The Vine baseline uses the exact same `VineLang/vine` commit as Loom's IVM runtime, idiomatic Vine rather than artificially crippled translations, shared algorithmic workloads, and at least one Vine-native strength workload; baseline equivalence was frozen and reviewed before timings were examined.
- [ ] Any claim that curated LLVM cleanup helps is supported by its ablation and variability analysis, not by a single timing.
- [ ] Any claim of being faster than Vine satisfies the pre-registered suite and claim rules; mixed or inconclusive results are reported as such.
- [ ] Valid benchmark C++ requires no manual net wiring, `δ`, or `ε` management and parses cleanly with `clangd`.

### Review checkpoint

Review the parallel correctness matrix, sanitizer evidence, frozen idiomatic-Vine equivalence record, and pre-registered benchmark/ablation report. **Stop here; Phase 5 requires separate design approval.**

### Dependency and target status

The entry gate above, user acceptance of the Phase 3 review, and an approved benchmark protocol before results are examined are mandatory. The **1.10× geometric-mean speedup over Vine/IVM is a reported objective, not a Phase 4 completion gate** — under PD-1 (pure nets) this objective is measured, not assumed, and may come out inconclusive or negative. Phase 4 may complete with an inconclusive or negative performance result when all correctness criteria pass; any performance claim must still satisfy the testing plan's claim rules.

---

## Phase 5 — Future dedicated AOT net runtime

### Objectives

Evaluate and potentially build a dedicated lock-free AOT C or Rust runtime using the same verified net IR.

### Entry gate

Phase 4 must provide correctness and performance evidence, user acceptance of the Phase 4 review, a written runtime requirements document, a C-versus-Rust decision record, and a memory-reclamation and work-distribution design. This phase is not authorized merely by the existence of this roadmap.

### Exit criteria

- [ ] The AOT runtime passes the same source-level and net-IR differential corpus as pinned IVM.
- [ ] Sequential and parallel results match IVM for defined programs, including explicit effect ordering.
- [ ] The lock-free claim has a documented progress argument for work distribution and a safe reclamation argument for concurrent readers and workers.
- [ ] Stress tests, model checking where applicable, and address/undefined-behavior/thread sanitizers support the design.
- [ ] Allocated/freed accounting or an equivalent leak check passes across sequential and parallel runs.
- [ ] Benchmarks compare AOT, IVM, Vine/IVM, and native Clang `-O3` using the same methodology and report scaling and overhead.
- [ ] No regression is hidden by averaging; per-benchmark results and regressions are disclosed.

### Review checkpoint

Review the C/Rust decision record, IVM differential results, sanitizer/stress evidence, lock-free progress and reclamation arguments, and benchmarks. **Stop for project review before any further phase is defined.**

---

## Session handoff template

Use this template at every phase boundary so a different session can resume without guessing what was accepted:

- **Phase and user-approved starting commit:**
- **Work completed and uncommitted files:**
- **Verification commands and results, including checks not run:**
- **Exit-criteria evidence and criteria still open:**
- **Decisions, risks, and specification changes:**
- **User review result and commit created personally by the user:**
- **Next phase explicitly requested by the user and its first task:**

A new session must not treat uncommitted work as accepted. If work continues before the user commits, the handoff must describe that uncommitted state explicitly.

---

## Deferred backlog (not accepted language features)

The following require explicit specification and roadmap changes before work begins:

- Multi-translation-unit compilation and linking.
- User-provided copy/move special members and arbitrary RAII destructors.
- General raw-pointer interop, custom deleters, `unique_ptr<T[]>`, and escaping references.
- `std::tuple`, `std::pair`, read-only references and const member functions on linear-only types, and zero-copy borrow lowering.
- Dynamic containers. All loops lower to interaction nets under the language rules (PD-1); there is no outlining, so loop-termination proofs are not an outlining eligibility question — Loom does not prove termination for arbitrary programs.
- **Dynamic-index disjointness proofs (spec §5.2 row-7 allow-side):** accepting dynamic array indices *with* a proof of disjointness is explicitly deferred (closeout decision 2026-12-25, T-304); the Phase 1 alias checker attempts no proofs and conservatively rejects (LOOM-ALIAS-004). Implementing a proof mechanism requires a specification change per spec §10.
- Custom Loom diagnostics directly inside `clangd`.
- Any Loom-defined native code path (native regions, outlining, custom extrinsics, `runtime_ffi`): excluded by PD-1 (2026-12-25); re-adding one requires a specification and roadmap change with explicit user approval.
- Additional standard-library types and public tree conveniences beyond the approved inventory.

Deferring an item is not permission to implement it partially or accept it silently.

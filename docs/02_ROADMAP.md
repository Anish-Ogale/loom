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

- **OD-1 — Runtime-counted terminating loop outlining: DECIDED (target after proofs).** Loops with a runtime bound, an explicit bound invariant, and a pure scalar body are targeted in Phase 2/4 after termination and bound proofs. Until those proofs exist, only compile-time-bounded loops are eligible for outlining; potentially non-terminating or data-dependent loops without a proven bound remain rejected.
- **OD-2 — Evidence storage layout: DECIDED (confirm split as-is).** Raw/generated artifacts live in gitignored `artifacts/phase-N/`; concise accepted summaries and reproducibility records live in tracked `docs/evidence/phase-N/`. Reconciliation: the earlier `artifacts/` bootstrap and `.gitignore` entries were created under the user's scoped authorization before this approval, superseding the older wait-for-approval wording formerly in the evidence-convention section; `docs/evidence/` is created only when accepted Phase 0 evidence exists. The control plane (`artifacts/orchestration/` STATE/BOARD/LEASES, reviews, patches) remains gitignored and host-local — no tracked control-plane exception was requested; patch review is direct via patch file, `git apply --check`, and verifier evidence.
- **OD-3 — Opaque-builtin implementation: DECIDED (pure LibTooling allowlisting).** Opaque `std::` and public-header symbols are handled through an exact LibTooling symbol allowlist with semantic metadata (ownership, aliasing, effects, approved template arguments) validated at call sites and type contracts; no thin Loom wrapper headers are required for std facilities. User code, template arguments, fields, lambdas, callbacks, and specializations remain fully checked; non-allowlisted `std::` symbols are rejected.

No associated implementation, toolchain build, runtime spike, or evidence-directory creation may begin under an unapproved policy; with these decisions recorded, the pre-Phase-0 execution gate is satisfied **once the user creates the personal commit** accepting this baseline. The physical extrinsic hook, port shapes, and marshaling mechanism remain Phase 0 investigations and must not be preselected without the pinned-commit report.

## Status summary

| Phase | Scope | Current status | Required review handoff |
|---|---|---|---|
| 0 | Specification, toolchain pin, upstream feasibility | Documentation baseline written; OD-1/2/3 decided 2026-12-25; pins and spikes pending user's personal commit and Phase 0 execution approval | Toolchain package/build budget, scalar/upstream pins, Ivy spike log, and port-arity/marshaling feasibility report |
| 1 | C++20 frontend and public headers | Not started; intentionally no implementation in this change | Diagnostic catalog, opaque-builtin allowlist, API inventory, host-standard-library tests, and `clangd` result |
| 2 | LLVM middle-end and linear net IR | Not started | Curated-pass/IR-contract FileCheck, guarded-evaluation, linearity, field-selection, loop-taxonomy, and outliner reports |
| 3 | Sequential Ivy/IVM vertical slice | Not started | Deterministic Ivy, parser/IVM logs, dead-branch differentials, and native differential report |
| 4 | Parallel IVM, custom native extrinsics, optimization validation | Not started | Parallel/FFI/marshaling evidence and frozen idiomatic-Vine benchmark/ablation report |
| 5 | Dedicated AOT native runtime | Future; requires a separate design review | AOT decision record, differential/sanitizer evidence, and progress/reclamation argument |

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
- A written custom-native-extrinsic feasibility report, including the actual extension mechanism or the blocker and all of the following for the exact pinned commit:
  - Supported extrinsic port arities, physical shapes, value types, and Loom scalar mappings.
  - Calling convention, concurrent-call thread-safety requirements, marshaling-storage ownership, and synchronization constraints.
  - Multi-input/multi-return packing, unpacking, and marshaling overhead for the outliner profit model.
  - Whether an existing hook suffices or upstream IVM modifications, a maintained Loom patch, or a Loom-controlled runner is required.
- An initial diagnostic-category and public-API inventory plan for Phase 1.

### Exit criteria

- [x] All five planning documents and `AGENTS.md` exist and cross-link correctly; the planning documents agree on phase numbering and pass order.
- [ ] Clang/LLVM 23.1, the Ivy/IVM commit, and the approved scalar widths/encodings are reproducibly identified; no backend targets a moving branch or an unrecorded scalar mapping.
- [ ] The toolchain report states whether prebuilt Clang/LLVM 23.1 development packages, including LibTooling headers and libraries, are available on the target host; any required source build has approximate disk, RAM, and build-time budgets recorded before compilation.
- [ ] The minimal Ivy spike is parsed and executed by the pinned IVM, and its invocation is recorded.
- [ ] The custom-extrinsic report distinguishes built-in extrinsics from Loom-defined native calls and records pinned-commit port arities/shapes, calling convention and thread safety, multi-input/multi-return marshaling overhead, and whether an existing hook or upstream IVM modifications are required.
- [x] The language specification has an initial public API inventory process and the frontend diagnostic catalog has an assigned Phase 1 deliverable.
- [x] No performance or custom-extrinsic support claim is made without execution evidence.

**Current note:** the pre-Phase-0 execution OD-1/2/3 decisions were approved by the user on 2026-12-25 and recorded in the OD decision record above. Phase 0 execution has not started: it awaits the user's personal commit accepting this baseline, then the Phase 0 toolchain/runtime pins, package availability and build budget, scalar mapping, minimal Ivy spike, and full port-arity/marshaling feasibility report remain to be executed, so Phase 0 is not complete. The documentation-related criteria above retain their prior checked state, and the latest hardening plus OD-record edits are uncommitted and await user review.

### Review checkpoint

Review the pre-Phase-0 execution OD approval record, documentation diff, toolchain package availability/build budget, toolchain/scalar/upstream pins, minimal Ivy log, and port-arity/marshaling feasibility report. **Stop here for user acceptance before Phase 1.**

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

### Review checkpoint

Review the diagnostic catalog, Opaque-Builtin Boundary allowlist and OD-3 decision, public API inventory, host-standard-library positive/negative tests, and `clangd` result. **Stop here for user acceptance before Phase 2.**

### Dependency

The pre-Phase-0 execution OD-3 decision and all Phase 0 exit criteria, including toolchain/runtime identification, the minimal Ivy spike, and the custom-extrinsic feasibility report. Phase 1 does not require a working custom-extrinsic implementation, but it cannot start until the Phase 0 feasibility gates are recorded and the user accepts the Phase 0 review.

---

## Phase 2 — LLVM middle-end and verified linear net IR

### Objectives

Run curated LLVM cleanup, enforce the allowed post-cleanup IR and guarded-evaluation contracts, transform exclusive references, enforce linearity, identify native regions, and expose a backend-independent net IR.

### Deliverables

- A recorded **curated** `-O3` cleanup configuration for Clang/LLVM 23.1, including guards or disabling for loop/SLP vectorization, `LoopIdiomRecognize`, CFG-changing speculation, and native-only vectorization after outlining.
- An allowed post-cleanup LLVM IR contract covering approved opcodes and scalar widths, `i1` packing, odd widths, vectors, raw-pointer memory intrinsics, CFG reducibility, `undef`/`poison`/`freeze`, and guarded `select`.
- `RefToWirePair`, including call sites, multiple returns, and metadata for references optimized away.
- Analysis-only native candidate marking with field-level read sets, followed by `LinearizeSSA` and its independent verifier.
- Deterministic balanced `δ` trees and type-directed `ε` insertion.
- The three-class loop taxonomy and an extrinsic port-arity/marshaling contract linked to the Phase 0 report; runtime-counted loops are Phase 2/4 candidates per the approved OD-1 decision, gated on termination and bound proofs.
- `ExtrinsicOutliner` transformation with native target metadata, field-selection evidence, marshaling costs, and profit-model rejection cases.
- LLVM FileCheck tests and independent net IR verifier tests in `tests/ir_lowering/`.

### Exit criteria

- [ ] FileCheck tests demonstrate the curated `-O3` cleanup + post-cleanup contract check → `RefToWirePair` → native candidate analysis → `LinearizeSSA` + independent net IR verifier → `ExtrinsicOutliner` order and stable output for identical IR.
- [ ] The allowed post-cleanup IR contract has positive coverage and rejects unapproved opcodes, vector types, odd/unapproved integer widths and `i1` packing, raw-pointer memory intrinsics, irreducible CFGs, and unlegalized `undef`/`poison`/`freeze` before net lowering.
- [ ] `T&` becomes `(in, out)` at every surviving boundary and every call; each normal return defines every output. Read-only `const T&` borrows of copyable types preserve caller ownership through explicit duplication and gain no output wire.
- [ ] Zero-use, one-use, two-use, and greater-than-two-use cases produce the specified erase/direct/balanced-dup behavior; zero-use non-erasable values and effect tokens are rejected rather than erased.
- [ ] Branch, phi, loop-carried, early-return, and aggregate-field tests prove exactly-once ownership on every path.
- [ ] Multiple uses of `std::unique_ptr`, effect tokens, and other linear-only values are rejected rather than duplicated.
- [ ] The independent net IR verifier rejects deliberately corrupted IR, disallowed opcodes, unapproved vector/integer widths, `llvm.memcpy`/`llvm.memset` and other raw-pointer intrinsics, irreducible CFGs, and guarded-evaluation violations; tests do not rely solely on the pass that produced the IR.
- [ ] Negative guardrail tests prove cleanup and lowering do not convert potentially trapping or diverging branches into eager `select`, hoist them past guards, or eagerly evaluate short-circuit operands or inactive `switch`/`std::visit` arms.
- [ ] Native candidate analysis prevents net `δ`/`ε` insertion into native-internal SSA while preserving linear region interfaces.
- [ ] A `const T&` read of a single field feeding a native candidate uses scalar field extraction and does not force whole-struct duplication or marshaling when that extraction applies; any conservative fallback records its full cost.
- [ ] Loop tests distinguish compile-time-bounded, runtime-counted terminating, and potentially non-terminating/data-dependent loops. Only the first is eligible initially; the second becomes eligible only after the OD-1 termination and bound proofs exist, and the third is rejected as a native candidate.
- [ ] Outliner positive tests satisfy every purity, port-shape, and safety rule; negative tests cover allocation, I/O, unknown calls, pointers, unsupported arity/marshaling, potentially non-terminating loops, and unprofitable regions.
- [ ] Native target metadata includes ordered types, purity, source location, ABI version, actual port arity/shapes, calling-convention and thread-safety requirements, and packing/unpacking/marshaling plans and costs.
- [ ] No Ivy support claim is inferred from middle-end tests alone.

### Review checkpoint

Review the curated-pass and allowed-IR FileCheck output, independent verifier rejection tests, guarded-evaluation guards, field-selection evidence, loop-taxonomy results, and outliner port/marshaling metadata. **Stop here for user acceptance before Phase 3.**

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
- [ ] Custom native extrinsics and parallel speedup are not claimed unless their separate Phase 4 evidence exists.

### Review checkpoint

Review the deterministic Ivy artifacts, pinned parser/IVM logs, guarded dead-branch/short-circuit differential results, and native C++ differential results. **Stop here for user acceptance before the Phase 4 entry gate.**

### Dependency

Phase 2 exit criteria, user acceptance of the Phase 2 review, the pinned Ivy/IVM spike, and a verified net IR contract.

---

## Phase 4 — Parallel IVM, native extrinsics, and measured optimization

### Entry gate

Phase 3 correctness, the Phase 0 feasibility report, and a demonstrated Loom-defined native extrinsic on the pinned runtime are required before Phase 4 starts. Phase 4 integrates and hardens that demonstrated path.

### Objectives

Complete the initial Ivy backend, execute custom native regions, validate parallel correctness, and test the project's performance hypotheses.

### Deliverables

- Parallel IVM execution across several worker counts.
- A working custom-extrinsic path approved by the Phase 0 feasibility report and architecture update, with verified port shapes and an explicit multi-input/multi-return marshaling plan.
- Typed, versioned, concurrency-safe `runtime_ffi` wrappers with accounted marshaling storage and calling-convention metadata.
- Profit-model tuning based on measurements, including packing/unpacking/marshaling and any whole-struct fallback, without weakening purity, guarded evaluation, or linearity checks.
- Shared algorithmic C++20/Vine benchmarks and Loom ablations for curated LLVM cleanup and extrinsic outlining, with any Vine-native strength showcase reported separately under the fairness rules.
- A frozen, equivalence-reviewed Vine baseline using the **exact same `VineLang/vine` commit** as the Loom IVM runtime, idiomatic Vine implementations, shared algorithmic workloads, and at least one Vine-native strength workload such as difference lists or `~T` inverse-wire patterns.
- A benchmark report following the pre-registered methodology, with baseline equivalence approved before any timing is examined and actual marshaling overhead recorded.

### Exit criteria

- [ ] The sequential Phase 3 corpus also passes in parallel at 1, 2, 4, and the maximum supported worker count, subject to documented resource limits.
- [ ] Pure programs produce deterministic observable results; effectful programs preserve their specified order.
- [ ] At least one Loom-defined native extrinsic executes through the approved IVM path with correct scalar inputs/results, the Phase 0 approved port shape and marshaling plan, measured packing/unpacking overhead, and ABI mismatch rejection. This criterion is evidence to be executed later, not a claim of current support.
- [ ] Concurrent extrinsic stress tests and applicable address/undefined-behavior/thread sanitizers report no errors.
- [ ] Native calls do not retain pointers, allocate through unapproved channels, callback into nets, or access mutable globals.
- [ ] The report includes full Loom, no-extrinsic-outlining, and no-curated-cleanup ablations where technically supported, plus native Clang `-O3` and equivalent Vine/IVM baselines.
- [ ] The Vine baseline uses the exact same `VineLang/vine` commit as Loom's IVM runtime, idiomatic Vine rather than artificially crippled translations, shared algorithmic workloads, and at least one Vine-native strength workload; baseline equivalence was frozen and reviewed before timings were examined.
- [ ] Any claim that curated LLVM cleanup or outlining helps is supported by its ablation and variability analysis, not by a single timing.
- [ ] Any claim of being faster than Vine satisfies the pre-registered suite and claim rules; mixed or inconclusive results are reported as such.
- [ ] Valid benchmark C++ requires no manual net wiring, `δ`, or `ε` management and parses cleanly with `clangd`.

### Review checkpoint

Review the parallel correctness matrix, extrinsic port/marshaling and FFI stress/sanitizer evidence, frozen idiomatic-Vine equivalence record, and pre-registered benchmark/ablation report. **Stop here; Phase 5 requires separate design approval.**

### Dependency and target status

The entry gate above, user acceptance of the Phase 3 review, and an approved benchmark protocol before results are examined are mandatory. The **1.10× geometric-mean speedup over Vine/IVM is a reported objective, not a Phase 4 completion gate**. Phase 4 may complete with an inconclusive or negative performance result when all correctness and feasibility criteria pass; any performance claim must still satisfy the testing plan's claim rules.

---

## Phase 5 — Future dedicated AOT native runtime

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
- Dynamic containers and native outlining of potentially non-terminating or data-dependent loops without a proven bound. Runtime-counted terminating loops with an explicit bound invariant and pure scalar body are approved per OD-1 (2026-12-25) as Phase 2/4 candidates after termination and bound proofs; until those proofs exist they are not outlined.
- Custom Loom diagnostics directly inside `clangd`.
- Effectful or allocating native extrinsics.
- Additional standard-library types and public tree conveniences beyond the approved inventory.

Deferring an item is not permission to implement it partially or accept it silently.

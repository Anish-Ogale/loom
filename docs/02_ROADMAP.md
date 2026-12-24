# Loom Roadmap

**Baseline:** 0.1 (planning)  
**Evidence standard:** [03_TESTING_AND_BENCHMARKS.md](03_TESTING_AND_BENCHMARKS.md)

This roadmap is dependency-based rather than date-based. A phase is complete only when every exit criterion has recorded, reproducible evidence. “Tests pass” without the specified artifact or runtime check is insufficient.

## Status summary

| Phase | Scope | Current status |
|---|---|---|
| 0 | Specification, toolchain pin, upstream feasibility | Documentation baseline written; pins and spikes pending |
| 1 | C++20 frontend and public headers | Not started; intentionally no implementation in this change |
| 2 | LLVM middle-end and linear net IR | Not started |
| 3 | Sequential Ivy/IVM vertical slice | Not started |
| 4 | Parallel IVM, custom native extrinsics, optimization validation | Not started |
| 5 | Dedicated AOT native runtime | Future; requires a separate design review |

## Cross-phase definition of done

Every phase must satisfy all applicable items:

1. The implementation matches the language and architecture contracts, or those documents were updated in the same reviewed change.
2. Positive and negative tests required by the phase pass with recorded commands and toolchain versions.
3. Invalid inputs fail cleanly; no checker crash or partial success artifact is accepted.
4. New behavior has both a focused test and an integration test where applicable.
5. The diff contains no unrelated refactor, generated artifact, debug output, or unrecorded dependency.
6. Performance statements include the required baseline, ablation, variability, and hardware context.
7. Deferred features remain rejected unless their specification and tests were explicitly added.

---

## Phase 0 — Specification and feasibility

### Objectives

- Establish the five-document planning baseline.
- Pin the compiler and runtime targets.
- Resolve assumptions that could invalidate later architecture.

### Deliverables

- `README.md` and all four documents under `docs/`.
- A recorded Clang/LLVM 23.1 toolchain identity and supported host targets.
- The approved scalar widths and their Ivy/IVM encodings, including rejected widths.
- A full `VineLang/vine` commit hash and corresponding Ivy/IVM documentation.
- A minimal upstream Ivy parse/execute spike using that commit.
- A written custom-native-extrinsic feasibility report, including the actual extension mechanism or the blocker.
- An initial diagnostic-category and public-API inventory plan for Phase 1.

### Exit criteria

- [x] All five planning documents exist, cross-link correctly, and agree on phase numbering and pass order.
- [ ] Clang/LLVM 23.1, the Ivy/IVM commit, and the approved scalar widths/encodings are reproducibly identified; no backend targets a moving branch or an unrecorded scalar mapping.
- [ ] The minimal Ivy spike is parsed and executed by the pinned IVM, and its invocation is recorded.
- [ ] The custom-extrinsic report distinguishes built-in extrinsics from Loom-defined native calls and identifies the work needed for Phase 4.
- [x] The language specification has an initial public API inventory process and the frontend diagnostic catalog has an assigned Phase 1 deliverable.
- [x] No performance or custom-extrinsic support claim is made without execution evidence.

**Current note:** the documentation-related criteria are satisfied and checked above. Toolchain/runtime pins, the scalar mapping, the minimal Ivy spike, and the full custom-extrinsic feasibility report remain pending, so Phase 0 is not complete.

---

## Phase 1 — Frontend and public C++20 surface

### Objectives

Accept exactly the specified C++20 subset, reject everything else cleanly, and preserve metadata required by LLVM passes.

### Deliverables

- LibTooling subset, type-class, ownership, effect, and alias checkers.
- Stable diagnostic catalog appended to the language specification.
- Initial `core.hpp`, `tree.hpp`, and `intrinsics.hpp` API inventory with native C++20 reference behavior.
- Clang IR generation with original reference and type metadata.
- Positive lowering inputs in `tests/ir_lowering/` and negative tests in `tests/frontend_reject/`.
- A compilation database sufficient for `clangd` to parse valid sources and headers.

### Exit criteria

- [ ] Every rule in the language specification has at least one positive or negative conformance test, or an explicitly documented reason why it is not yet testable.
- [ ] The full alias matrix passes: overlapping exclusive/exclusive and exclusive/read-only calls fail; read-only/read-only calls on copyable types and proven-disjoint fields succeed; read-only references and const member functions on linear-only types are rejected.
- [ ] Moves, copies, scope exit, variant access, unique ownership, loops, and multiple returns have path-sensitive ownership tests.
- [ ] Every negative test has a stable diagnostic code and correct primary source location; secondary locations cover both alias participants where applicable.
- [ ] Invalid inputs never crash and never produce an artifact presented as successful.
- [ ] Valid template instantiations and `constexpr`/`consteval` cases are checked after specialization/evaluation.
- [ ] `clangd` parses the valid corpus and all public headers as C++20 using the generated compilation database; any lack of custom Loom diagnostics in `clangd` is explicit.
- [ ] Unsupported raw pointers, mutable globals, `static` locals, virtual calls, RTTI, exceptions, `goto`, and unapproved library operations are rejected.

### Dependency

All Phase 0 exit criteria, including toolchain/runtime identification, the minimal Ivy spike, and the custom-extrinsic feasibility report. Phase 1 does not require a working custom-extrinsic implementation, but it cannot start until the Phase 0 feasibility gates are recorded.

---

## Phase 2 — LLVM middle-end and verified linear net IR

### Objectives

Run LLVM cleanup, transform exclusive references, enforce linearity, identify native regions, and expose a backend-independent net IR.

### Deliverables

- Recorded standard `-O3` cleanup integration for Clang/LLVM 23.1.
- `RefToWirePair`, including call sites, multiple returns, and metadata for references optimized away.
- Analysis-only native candidate marking followed by `LinearizeSSA` and its independent verifier.
- Deterministic balanced `δ` trees and type-directed `ε` insertion.
- `ExtrinsicOutliner` transformation with native target metadata and profit-model rejection cases.
- LLVM FileCheck tests and net IR verifier tests in `tests/ir_lowering/`.

### Exit criteria

- [ ] FileCheck tests demonstrate the required transformation order and stable output for identical IR.
- [ ] `T&` becomes `(in, out)` at every surviving boundary and every call; each normal return defines every output. Read-only `const T&` borrows of copyable types preserve caller ownership through explicit duplication and gain no output wire.
- [ ] Zero-use, one-use, two-use, and greater-than-two-use cases produce the specified erase/direct/balanced-dup behavior; zero-use non-erasable values and effect tokens are rejected rather than erased.
- [ ] Branch, phi, loop-carried, early-return, and aggregate-field tests prove exactly-once ownership on every path.
- [ ] Multiple uses of `std::unique_ptr`, effect tokens, and other linear-only values are rejected rather than duplicated.
- [ ] The independent verifier rejects deliberately corrupted net IR; tests do not rely solely on the pass that produced it.
- [ ] Native candidate analysis prevents net `δ`/`ε` insertion into native-internal SSA while preserving linear region interfaces.
- [ ] Outliner positive tests satisfy every purity and safety rule; negative tests cover allocation, I/O, unknown calls, pointers, unbounded loops, and unprofitable regions.
- [ ] Native target metadata includes ordered types, purity, source location, and ABI version.
- [ ] No Ivy support claim is inferred from middle-end tests alone.

### Dependency

Phase 1 exit criteria and a stable Clang IR metadata contract.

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
- [ ] Sequential runs pass using the standard `-O3` pipeline and produce deterministic emitted Ivy for identical inputs/options.
- [ ] Move-heavy tests show wire transfer without unnecessary `δ`; scope-exit tests show the required erasure behavior.
- [ ] IVM runs reach valid normal form and report balanced allocated/freed memory; failures and vicious circles are distinguished from compiler diagnostics.
- [ ] Explicit I/O tests preserve specified ordering.
- [ ] Custom native extrinsics and parallel speedup are not claimed unless their separate Phase 4 evidence exists.

### Dependency

Phase 2 exit criteria, the pinned Ivy/IVM spike, and a verified net IR contract.

---

## Phase 4 — Parallel IVM, native extrinsics, and measured optimization

### Entry gate

Phase 3 correctness, the Phase 0 feasibility report, and a demonstrated Loom-defined native extrinsic on the pinned runtime are required before Phase 4 starts. Phase 4 integrates and hardens that demonstrated path.

### Objectives

Complete the initial Ivy backend, execute custom native regions, validate parallel correctness, and test the project's performance hypotheses.

### Deliverables

- Parallel IVM execution across several worker counts.
- A working custom-extrinsic path approved by the Phase 0 feasibility report and architecture update.
- Typed, versioned, concurrency-safe `runtime_ffi` wrappers.
- Profit-model tuning based on measurements, without weakening purity or linearity checks.
- Equivalent C++20/Vine benchmarks and Loom ablations for LLVM cleanup and extrinsic outlining.
- A benchmark report following the pre-registered methodology.

### Exit criteria

- [ ] The sequential Phase 3 corpus also passes in parallel at 1, 2, 4, and the maximum supported worker count, subject to documented resource limits.
- [ ] Pure programs produce deterministic observable results; effectful programs preserve their specified order.
- [ ] At least one Loom-defined native extrinsic executes through the approved IVM path with correct scalar inputs/results and ABI mismatch rejection.
- [ ] Concurrent extrinsic stress tests and applicable address/undefined-behavior/thread sanitizers report no errors.
- [ ] Native calls do not retain pointers, allocate through unapproved channels, callback into nets, or access mutable globals.
- [ ] The report includes full Loom, no-extrinsic-outlining, and no-LLVM-cleanup ablations where technically supported, plus native Clang `-O3` and equivalent Vine/IVM baselines.
- [ ] Any claim that LLVM cleanup or outlining helps is supported by its ablation and variability analysis, not by a single timing.
- [ ] Any claim of being faster than Vine satisfies the pre-registered suite and claim rules; mixed or inconclusive results are reported as such.
- [ ] Valid benchmark C++ requires no manual net wiring, `δ`, or `ε` management and parses cleanly with `clangd`.

### Dependency and target status

The entry gate above and an approved benchmark protocol before results are examined are mandatory. The **1.10× geometric-mean speedup over Vine/IVM is a reported objective, not a Phase 4 completion gate**. Phase 4 may complete with an inconclusive or negative performance result when all correctness and feasibility criteria pass; any performance claim must still satisfy the testing plan's claim rules.

---

## Phase 5 — Future dedicated AOT native runtime

### Objectives

Evaluate and potentially build a dedicated lock-free AOT C or Rust runtime using the same verified net IR.

### Entry gate

Phase 4 must provide correctness and performance evidence, a written runtime requirements document, a C-versus-Rust decision record, and a memory-reclamation and work-distribution design. This phase is not authorized merely by the existence of this roadmap.

### Exit criteria

- [ ] The AOT runtime passes the same source-level and net-IR differential corpus as pinned IVM.
- [ ] Sequential and parallel results match IVM for defined programs, including explicit effect ordering.
- [ ] The lock-free claim has a documented progress argument for work distribution and a safe reclamation argument for concurrent readers and workers.
- [ ] Stress tests, model checking where applicable, and address/undefined-behavior/thread sanitizers support the design.
- [ ] Allocated/freed accounting or an equivalent leak check passes across sequential and parallel runs.
- [ ] Benchmarks compare AOT, IVM, Vine/IVM, and native Clang `-O3` using the same methodology and report scaling and overhead.
- [ ] No regression is hidden by averaging; per-benchmark results and regressions are disclosed.

---

## Deferred backlog (not accepted language features)

The following require explicit specification and roadmap changes before work begins:

- Multi-translation-unit compilation and linking.
- User-provided copy/move special members and arbitrary RAII destructors.
- General raw-pointer interop, custom deleters, `unique_ptr<T[]>`, and escaping references.
- `std::tuple`, `std::pair`, read-only references and const member functions on linear-only types, and zero-copy borrow lowering.
- Dynamic containers and unbounded native-loop outlining.
- Custom Loom diagnostics directly inside `clangd`.
- Effectful or allocating native extrinsics.
- Additional standard-library types and public tree conveniences beyond the approved inventory.

Deferring an item is not permission to implement it partially or accept it silently.

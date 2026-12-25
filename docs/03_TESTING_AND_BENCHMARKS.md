# Loom Testing and Benchmark Plan

**Baseline:** 0.1 (planning)  
**Contracts:** [00_LANGUAGE_SPEC.md](00_LANGUAGE_SPEC.md) and [01_ARCHITECTURE.md](01_ARCHITECTURE.md)  
**Phase gates:** [02_ROADMAP.md](02_ROADMAP.md)

## 1. Evidence policy

No correctness or performance claim is valid until the corresponding command or test runner executes and its output is recorded. This repository currently contains documentation only, so no compiler test has run.

Each phase record must include:

- Toolchain build and Clang/LLVM version.
- Full `VineLang/vine` commit and IVM build configuration.
- Host architecture, OS, CPU, memory, and relevant power/turbo configuration.
- Exact test or benchmark invocation and configuration.
- Number of tests passed, failed, skipped, and expected rejections.
- Raw log and artifact paths under the proposed gitignored `artifacts/phase-N/` convention.
- The tracked, concise accepted summary and reproducibility record under `docs/evidence/phase-N/`, including exact commands and source/toolchain/`VineLang/vine` commit hashes.
- Known failures separated into “introduced by this change” and “pre-existing.”

**Evidence storage follows the approved OD-2 decision (2026-12-25).** Raw/generated logs, emitted `.iv` dumps, timing CSVs, sanitizer outputs, and build products belong under gitignored `artifacts/phase-N/` and stay out of diffs. Concise accepted summaries and reproducibility records belong under tracked `docs/evidence/phase-N/` and are exempt from the roadmap's raw/generated-artifact ban. `artifacts/` and `.gitignore` entries exist under the user's scoped bootstrap authorization; `docs/evidence/` is created only when accepted Phase 0 evidence exists.

A skipped required test blocks the associated exit criterion. A golden file, successful C++ parse, or LLVM IR snapshot alone does not prove runtime correctness.

## 2. Test layout and responsibilities

The initial layout remains the one in `README.md`.

| Directory | Required content |
|---|---|
| `tests/frontend_reject/` | Invalid C++20 inputs, stable expected diagnostic codes, primary and secondary source locations, and no-crash/no-success-artifact checks |
| `tests/ir_lowering/` | Valid frontend inputs, LLVM FileCheck tests, net IR verifier tests, deterministic Ivy golden tests, upstream parser checks, and native-versus-IVM execution tests |
| `tests/benchmarks/` | Functionally equivalent C++20 and Vine programs, input generators, correctness oracles, ablation configurations, and result-recording machinery |

Focused subdirectories may be added within these roots when needed, but the test plan and README must be updated in the same change. Benchmark programs must also pass correctness checks; a fast wrong result is a failure.

## 3. Frontend conformance tests

### 3.1 Positive matrix

Every accepted language feature needs a valid source case that reaches the intended later phase. The initial matrix covers:

- Every approved scalar type and conversion.
- Aggregates, `std::array`, nested variants, and recursive owned trees.
- Valid allowlisted `std::unique_ptr`, `std::variant`, and `std::array` usage under the host libstdc++ or libc++, proving that opaque library implementation bodies do not trigger false-positive rejections while user template arguments and visitor callables are still checked.
- Copyable aggregates versus non-copyable owned types.
- Move, reinitialization after move, and rejected use-after-move.
- Exclusive references, read-only references to copyable types, const member functions on copyable classes, non-const member functions on supported classes, and disjoint fields.
- Multiple returns, structured branches, all supported loops, `break`, and `continue`.
- `std::visit`, active/inactive variant cases, approved unique-pointer operations, and scope exit.
- User-written templates, concepts, `constexpr`, and `consteval` after instantiation/evaluation, with allowlisted opaque facilities handled at their type-contract boundary.
- Explicit I/O ordering and pure function summaries.
- Public headers compiled both by Loom and as native C++20 reference code.

### 3.2 Negative matrix

Every forbidden construct needs a focused rejection test. At minimum:

- Raw pointers and arithmetic, `void*`, `reinterpret_cast`, `const_cast`, allocation functions, and escaping references.
- Mutable globals, `static` locals, mutable static data, `thread_local`, volatile, atomics, and inline assembly.
- Virtual functions, RTTI, exceptions, `goto`, user destructors, and unapproved special members.
- Unsupported standard-library types and unique-pointer operations such as `get`, `release`, custom deleters, and array form.
- Non-allowlisted `std::` symbols and invalid user-supplied template arguments, fields, lambdas, captures, callbacks, or specializations passed to allowlisted facilities; these must fail at the user source location rather than being hidden by library opacity.
- Every alias case in the language specification, including whole-object/field and variant overlap.
- Dynamic array indices without a disjointness proof.
- Read-only references and const member functions on linear-only types, plus multiple uses of linear-only values or effect tokens.
- Zero-use non-erasable values and effect tokens that are not consumed by an approved operation.
- Undefined reference outputs on any normal return.
- Impure, allocating, unknown-call, or otherwise ineligible native regions at the middle-end boundary.

### 3.3 Diagnostic assertions

Each negative test must verify:

1. A stable machine-readable diagnostic code, not only a regular expression over prose.
2. The correct primary file, line, and column.
3. Both relevant locations for alias and ownership conflicts where applicable.
4. No compiler crash, assertion failure, hang, or generic unhandled LLVM error.
5. No output artifact represented as a successful compilation.

Diagnostic wording may improve without weakening these checks. Removing or rewriting a test to make an implementation pass requires a specification review.

### 3.4 `clangd` checks

Using the generated compilation database, `clangd` must parse every valid public-header and source case as C++20 with no unexpected standard-C++ error. The report must distinguish standard `clangd` support from custom Loom diagnostic integration; the latter is deferred unless separately implemented and tested.

## 4. Middle-end and net IR tests

### 4.1 FileCheck coverage

`tests/ir_lowering/` must include focused checks for:

- Curated cleanup occurring before Loom transformations, with the exact order curated `-O3` cleanup + post-cleanup contract check → `RefToWirePair` → native candidate analysis → `LinearizeSSA` + independent net IR verifier → `ExtrinsicOutliner`.
- The post-cleanup allowed-IR contract: approved opcodes and scalar widths, `i1` control-only legalization, rejection of odd/unapproved widths and packing, net-resident vectors, `llvm.memcpy`/`llvm.memset`, other raw-pointer intrinsics, irreducible CFGs, and unlegalized `undef`/`poison`/`freeze`.
- Guard checks proving loop/SLP vectorization and `LoopIdiomRecognize` cannot leak unsupported constructs into net-lowered IR, while verified native-internal bodies may use a separate native pipeline.
- `RefToWirePair` at definitions, call sites, and every normal return.
- References removed by optimization while original metadata remains available.
- Zero uses of erasable values producing one type-correct erasure and zero uses of non-erasable values producing a diagnostic.
- One use producing no `δ` or `ε`.
- Read-only borrows of copyable values preserving caller ownership through explicit duplication without an output wire.
- A `const T&` single-field read feeding a native candidate extracting and duplicating/marshaling only the fields read when scalar extraction applies, with no whole-struct `δ` or marshaling; conservative fallbacks must expose their cost.
- Two uses producing one duplicator and more than two producing the specified deterministic balanced tree.
- Stable use ordering and identical output across repeated runs.
- Rejection of multiple uses of linear-only values.
- Branch, phi, loop-carried, early-return, and aggregate-field ownership.
- Negative guardrails proving potentially trapping or diverging arms are not converted to eager `select`, hoisted past guards, or eagerly evaluated for `&&`, `||`, `switch`, or `std::visit`.
- Analysis-only native candidate marking before linearization and outlining transformation afterward.
- Loop taxonomy checks separating compile-time-bounded loops, runtime-counted terminating loops (OD-1: Phase 2/4 candidates after termination and bound proofs), and rejected potentially non-terminating/data-dependent native candidates.
- Native region inputs, outputs, metadata, ABI version, actual port arity/shapes, marshaling plans and costs, and profit-model rejection.

FileCheck patterns must test semantics and structure, not merely the presence of a pass name. `CHECK-NOT` patterns are required where accidental extra `δ`/`ε` nodes would violate the contract.

### 4.2 Independent verifier tests

Deliberately corrupted IR must be supplied to the verifier independent of the producing pass. Cases include:

- An internal wire with zero, one, or three endpoints, an undeclared free port, or a malformed declared root interface.
- A disallowed opcode, net-resident vector, unapproved integer width or `i1` packing, `llvm.memcpy`/`llvm.memset` or another raw-pointer intrinsic, and an irreducible CFG.
- A live net-resident `undef`/`poison`, an unlegalized `freeze`, an eager `select` with a trapping or diverging operand, or computation hoisted across a guard.
- A non-free port with multiple wires or an agent with incorrect arity.
- A value with zero or multiple owners on a path.
- A duplicated `std::unique_ptr` or effect token.
- An erased non-erasable value or an unconsumed zero-use effect token.
- An undefined exclusive-reference output.
- A native-internal value escaping except through a declared output.
- A native region containing I/O, allocation, an unknown call, or a net operation.

The expected result is a controlled verification failure, not malformed Ivy or a runtime crash.

### 4.3 Metamorphic and fuzz testing

When the relevant phases begin:

- Generate random pure scalar expression trees and compare native Clang, Loom/IVM, and outlined/native execution.
- Apply semantics-preserving transformations such as inlineable function wrapping, redundant temporaries, and reassociation only where C++ semantics permit it; results must remain unchanged.
- Generate structured control flow with owned aggregates and compare every result against native C++20.
- Minimize every failure to a source-level reproducer and add it to the permanent corpus.

Fuzzing supplements rather than replaces the deterministic matrix.

## 5. Ivy/IVM and differential runtime tests

### 5.1 Required execution chain

Every backend test must:

1. Compile valid C++20 to verified net IR.
2. Emit deterministic Ivy.
3. Parse that Ivy with the pinned upstream parser.
4. Execute it with the pinned IVM.
5. Compare observable behavior with the native C++20 reference.

A text-only golden test may additionally detect unintended emitter changes, but cannot replace steps 3–5.

### 5.2 Correctness dimensions

The runtime corpus must cover:

- Scalar arithmetic and comparisons, including floating-point edge cases supported by the target.
- Deep and wide aggregates, nested variants, and recursive trees.
- Copy-versus-move behavior and recursive scope-exit erasure.
- Data-dependent branches, loop-carried state, recursion, and early returns.
- **Dead-branch and short-circuit divergence class:** using native C++20 termination and observable output as the oracle, cover (a) `cond ? safe : infinite_recursion()` with the recursive arm untaken, (b) guarded division or modulo by zero in an untaken arm, and (c) `&&`/`||` whose right operand would diverge, trap, or perform an effect if eagerly evaluated. Include inactive `switch` and `std::visit` arms and enforce timeouts. Verify selected-only evaluation: entirely erasable inactive structures may be removed only through approved type-directed erasure, while arms containing effect tokens or other non-erasable values must never be constructed or connected to an active evaluation path.
- Explicit I/O and effect ordering.
- Native extrinsic calls, argument/result ordering, ABI mismatch, and concurrent invocation in Phase 4.
- Invalid nets and nontermination handled as distinct runtime outcomes with timeouts.

### 5.3 Sequential and parallel comparisons

Run the Phase 3 corpus sequentially. In Phase 4, repeat it with 1, 2, 4, and the maximum supported worker count, documenting any resource-limited exclusion.

For defined pure programs, observable output must be identical across configurations. For effectful programs, output must match the explicit source-level ordering contract. Do not require identical timing, scheduling traces, or parallel memory high-water marks.

Record IVM interaction counts and memory statistics where available. Sequential interaction counts should be reproducible for identical input and runtime configuration. Allocated and freed totals must balance at successful normal form; a mismatch is a failure, not a statistic to ignore.

### 5.4 Native runtime and FFI checks

Phase 4 and Phase 5 must use applicable sanitizers and stress tests:

- Address and undefined-behavior sanitizers for native wrappers and runtime code.
- Thread sanitizer or an equivalent documented race-detection strategy for concurrent workers and extrinsic calls.
- Concurrent calls with varying worker counts and region sizes.
- ABI name, type, arity, and version mismatch tests.
- Pointer-lifetime checks proving wrappers retain no argument or result pointers.
- Leak checks and normal-form accounting across repeated runs.

A future lock-free AOT claim additionally requires design-level progress and reclamation evidence; sanitizer success alone is insufficient.

## 6. Benchmark questions and configurations

The benchmark program must answer separate questions rather than combining them into one unsupported “Loom is faster” claim.

| Question | Required comparison |
|---|---|
| Does curated LLVM cleanup help? | Full Loom versus the same Loom pipeline without the curated cleanup ablation |
| Do native extrinsics help? | Full Loom versus the same pipeline without extrinsic outlining |
| Is the initial runtime competitive? | Full Loom/IVM versus idiomatic, equivalence-reviewed Vine/IVM built from the exact same `VineLang/vine` commit at identical worker counts |
| What does net lowering cost? | Loom versus native Clang `-O3` on the same C++20 source and input |
| Does parallelism scale? | Each Loom/Vine configuration at 1, 2, 4, and other supported worker counts |
| What does a future AOT runtime change? | Phase 5 AOT versus the same nets on pinned IVM |

If an ablation cannot technically be produced without changing semantics, report that limitation and do not claim to have isolated the factor.

## 7. Benchmark suite

Shared algorithmic benchmarks use functionally equivalent implementations with identical inputs and correctness oracles; the separate Vine-native strength showcase follows Section 7.1. The initial suite must include:

1. **Scalar math:** tight arithmetic kernels that exercise native outlining and floating-point/integer semantics.
2. **Tree map/reduce:** recursive owned structures using aggregates, variants, and unique ownership.
3. **Divide-and-conquer:** independent subproblems suitable for coarse-grained net parallelism.
4. **Dataflow:** staged transformations with explicit pure data dependencies.
5. **Control-heavy ownership:** branches and loops that stress `δ`/`ε`, wire pairs, and path-sensitive linearity.
6. **Effect ordering:** a small ordered-I/O workload used for correctness and overhead, not as a pure parallel speedup claim.
7. **Vine-native strength:** at least one idiomatic workload showcasing Vine features such as difference lists or `~T` inverse-wire patterns, alongside the shared algorithmic benchmarks rather than replacing them.

### 7.1 Vine baseline fairness

- Pin the Vine compiler, Ivy emitter, IVM runtime, and Loom's comparison runtime to the **exact same `VineLang/vine` commit**, and record that hash in the accepted evidence record.
- Write Vine baselines idiomatically. Artificially crippled C-style translations, disabled idiomatic optimizations, or intentionally awkward data structures are not valid baselines.
- Freeze and review baseline source, algorithmic equivalence, inputs, outputs, worker counts, and configurations **before examining any timings**. Later baseline changes require a new pre-registration and fresh measurements.
- Report the Vine-native strength workload separately. Include it in any geometric-mean aggregate only if that inclusion and the fairness of the comparison were pre-registered; do not use a showcase to imply a general win.

For every C++20/Vine pair, record algorithmic equivalence, input sizes, output validation, memory constraints, and any unavoidable implementation differences. Do not compare different algorithms and attribute the difference to the compiler.

Report at least small, medium, and large inputs where relevant. Include compilation time separately from execution time and report interaction counts, allocated/freed bytes, heap high-water mark, elapsed time, and IPS when IVM provides them.

## 8. Measurement protocol

The following is the default protocol for Phase 4 and later. Any change must be recorded before examining the affected results.

1. **Pre-register:** freeze benchmark source, idiomatic Vine baseline equivalence, the exact shared `VineLang/vine` commit, inputs, configurations, worker counts, primary metric, aggregate inclusion rules, and claim thresholds before unblinded timing.
2. **Match the environment:** use the same host, power state, background-load policy, input, and worker count for paired Loom and Vine runs.
3. **Warm up:** perform at least 5 warm-up runs per configuration after building; discard them.
4. **Repeat:** collect at least 30 measured runs per configuration and input size. Randomize or interleave configuration order to reduce drift bias.
5. **Pair samples:** where practical, pair repetitions by time block and calculate per-pair speed ratios.
6. **Summarize:** report median and mean runtime, dispersion, minimum/maximum or percentiles, and a 95% bootstrap confidence interval for paired speed ratios.
7. **Aggregate carefully:** use the geometric mean of per-benchmark speed ratios for a suite-level summary and always publish per-benchmark results alongside it. For the suite-level interval, bootstrap the paired observations, recompute the geometric mean for each resample, and report the resulting 95% interval.
8. **Check correctness first:** discard no slow outlier merely because it is slow; investigate crashes, wrong outputs, thermal throttling, and external interference separately and disclose exclusions.
9. **Retain raw data:** keep raw timings, environment details, commands, toolchain identities, and analysis methods under `artifacts/phase-N/`; reference them from the concise accepted report in `docs/evidence/phase-N/`. Any broader publication of raw data is a separate review decision, not a reason to commit generated artifacts.

No fast-math, different algorithm, reduced input, or hidden precomputation is permitted to improve one side unless it is present in all relevant configurations and allowed by the language semantics.

## 9. Performance targets and claim rules

### 9.1 Default Phase 4 target

The planning target for the coarse-grained suite is a **1.10× geometric-mean wall-clock speedup over equivalent Vine/IVM**. This is a target, not a current result.

A public claim that Loom is faster than Vine requires all of the following:

- The pre-registered coarse-grained suite and correctness checks pass.
- The 95% confidence-interval lower bound for the geometric-mean speed ratio is greater than `1.00×`.
- No individual benchmark has a correctness regression.
- Every material regression greater than 10% is disclosed with an explanation; it cannot be hidden by the geometric mean.
- Native Clang `-O3` and ablation results are reported so readers can see where time is spent.

If the result is mixed or the interval includes `1.00×`, the approved statement is “inconclusive” or a description of the individual wins and losses, not an overall win.

### 9.2 Factor-specific claims

- “Curated LLVM cleanup improves performance” requires the cleanup ablation to show a positive speed ratio whose 95% interval excludes `1.00×` on the targeted suite.
- “Native extrinsics improve performance” requires the equivalent outlining ablation result.
- “Parallel execution scales” requires per-worker-count results and overhead analysis; one fast parallel run is insufficient.
- “Native AOT is lock-free” requires the Phase 5 design evidence, not a benchmark.

Scalar-only wins must be labeled scalar-only and must not be generalized to tree or dataflow workloads.

### 9.3 Ease-of-use claims

Valid benchmark C++20 must require no manual net wiring or explicit `δ`/`ε` management and must parse with `clangd`. This demonstrates the intended source-level workflow, not a scientifically proven usability advantage.

A broader claim that Loom is “easier than Vine” requires a controlled user study or must be presented as a design hypothesis. Lines of code alone are not sufficient evidence.

## 10. Requirements traceability

| Contract or vision item | Primary evidence | Phase gate |
|---|---|---|
| Restricted C++20 and clean diagnostics | Positive/negative frontend matrix and diagnostic assertions | 1 |
| Alias-free references and `(in, out)` lowering | Alias matrix plus `RefToWirePair` FileCheck and runtime tests | 1–2 |
| Curated LLVM optimization before nets | Recorded pass order, allowed-IR contract, and cleanup ablation | 2, 4 |
| Opaque-builtin standard-library boundary | Host-library positive tests and invalid-user-argument negative tests | 1 |
| Guarded dead branches and short-circuiting | IR guardrails plus termination/output differential tests | 2–3 |
| Strict linearity with explicit `δ`/`ε` | Independent verifier, corrupted-IR tests, path-sensitive runtime corpus | 2–3 |
| Move as wire transfer and RAII as erasure | Focused IR checks plus ownership/tree execution tests | 2–3 |
| Variant and unique ownership lowering | Nested variant/tree differential tests | 1–3 |
| IvyEmitter targeting IVM | Upstream parse and execute chain on pinned commit | 3 |
| Coarse-grained native extrinsics | Custom IVM execution, FFI safety, concurrency stress, outlining ablation | 4 |
| Automatic parallel execution | Sequential/parallel differential corpus and worker scaling | 4 |
| Faster than Vine | Pre-registered equivalent suite, confidence intervals, full disclosure | 4 |
| Fair Vine baseline | Identical upstream commit, idiomatic source, frozen equivalence review, and Vine-native strength coverage | 4 |
| Future lock-free AOT runtime | Differential parity, progress/reclamation argument, sanitizers, benchmarks | 5 |

## 11. Documentation-only verification for this baseline

For the current planning change, verification is limited to documentation content, cross-reference resolution, phase numbering and curated pass order, allowed-IR and guarded-evaluation consistency, loop-taxonomy and evidence-path consistency, preserved Phase 0 gate status, and inspection of the uncommitted diff and unchanged `HEAD`. No implementation, build, test-harness, script, runtime-spike, artifact-directory, or `.gitignore` files were created. There is no compiler, test runner, or benchmark binary to execute yet.

# Loom Architecture

**Baseline:** 0.1 (planning)  
**Source contract:** [00_LANGUAGE_SPEC.md](00_LANGUAGE_SPEC.md)  
**Completion criteria:** [02_ROADMAP.md](02_ROADMAP.md)

## 1. Architectural goals

Loom translates the specified C++20 subset into a verified, linear interaction-net representation. The first backend emits Ivy for a commit-pinned IVM; a future backend may emit the same net IR to a dedicated AOT runtime.

The architecture MUST provide:

1. **Source safety:** reject unsupported C++ and aliasing before code generation.
2. **Optimization before net construction:** perform a curated LLVM `-O3` scalar and aggregate cleanup, followed by an allowed-IR contract check, before emitting net structure.
3. **Explicit ownership:** make every net value's consumption, duplication, and erasure visible and verifiable.
4. **Coarse-grained parallelism:** use nets for independent work and native code only for eligible scalar regions.
5. **Reproducibility:** pin Clang/LLVM and Ivy/IVM versions and make emitted output deterministic for identical inputs and options.
6. **Differential correctness:** preserve defined native C++20 behavior and support comparison with IVM execution.

Loom does not promise automatic speedup for every function, general C++ compatibility, implicit parallelism for effectful code, or a custom AOT runtime in the initial phases.

## 2. Compilation pipeline

```text
                  ┌─ subset / alias / effect diagnostics
C++20 + headers ──┤
                  └─ Clang AST and semantic metadata
                              │
                              ▼
                    Clang LLVM 23.1 IR generation
                              │
                              ▼
       curated -O3 cleanup + post-cleanup IR contract check
                              │
                              ▼
                      RefToWirePair
                              │
                              ▼
       ExtrinsicOutliner candidate analysis (analysis only)
                              │
                              ▼
          LinearizeSSA + independent net IR verifier
                              │
                              ▼
        ExtrinsicOutliner region transformation (IR change)
                              │
                              ▼
                 verified linear net IR
                    │             │
                    ▼             ▼
              IvyEmitter       future AOT emitter
                    │             │
                    ▼             ▼
               .iv / pinned     native runtime
                 IVM             (Phase 5)
```

The complete order is **curated `-O3` cleanup + post-cleanup contract check** → `RefToWirePair` → native candidate **analysis only** → `LinearizeSSA` + independent net IR verifier → `ExtrinsicOutliner` region transformation. Candidate analysis MUST run before linearization so that native-internal SSA is not incorrectly given net duplicators; it MUST NOT change IR before `LinearizeSSA`. The outlining **transformation** runs afterward and must reverify its region boundaries, port shapes, marshaling plan, and guarded evaluation.

If a required invariant cannot be established, the driver emits a Loom diagnostic and stops. It MUST NOT fall back to unsafe aliasing, implicit duplication, or unverified native execution.

## 3. Component responsibilities

| Component | Owns | Must not own |
|---|---|---|
| `src/driver/` | Toolchain invocation, pass order, diagnostics, output artifacts, compilation database | Language semantics or backend-specific optimization |
| `src/frontend/` | LibTooling AST checks, type classification, access-path alias analysis, purity summaries | Interaction-net encoding |
| `src/middleend/` | Curated LLVM IR cleanup, post-cleanup contract checks, wire-pair transformation, linearization, native region selection | Accepting unverified IR |
| `src/backend/` | Linear net IR verification, deterministic Ivy emission, future AOT lowering | Repairing frontend or middle-end invariant violations |
| `src/runtime_ffi/` | Typed C ABI, extrinsic metadata, native call wrappers, ABI versioning | Unrestricted user pointers or hidden mutable global state |
| `include/inet/` | Approved public C++20 declarations and reference behavior | Unspecified compiler magic |
| `third_party/vine/` | Pinned upstream Ivy parser, IVM, and documentation | A moving or unrecorded target version |

## 4. Frontend contract

The frontend runs on Clang's semantic AST before LLVM code generation and records metadata needed by later passes.

### 4.1 Required analyses

- **Subset validation:** enforce every accepted and forbidden construct in the language specification.
- **Type classification:** identify copyable, linear-only, erasable, scalar-native, aggregate, tagged, and effect-token types.
- **Ownership analysis:** identify copies, moves, consumed locals, scope exits, and path-sensitive ownership requirements.
- **Alias analysis:** compare conservative access paths for all reference arguments and member object expressions.
- **Effect analysis:** compute pure/read-only/effectful summaries bottom-up. Unknown callees are not pure.
- **Native candidate metadata:** identify potentially pure scalar operations without making a final outlining decision.

### 4.2 Frontend output

The frontend output consists of Clang's valid AST/IR plus a side table containing source locations, original reference interfaces, type classes, and effect summaries. There are no general diagnostic suppressions in the initial subset.

The original `T&` interface must be recorded even if `-O3` later removes the reference through inlining or scalar replacement. This prevents optimization from changing the documented source contract or hiding an alias error.

### 4.3 Opaque-Builtin Boundary

The frontend maintains the exact allowlist required by Section 2.1 of the language specification. It validates allowlisted `std::` and Loom public-header operations at the call-site and type-contract boundary, including ownership, aliasing, approved template arguments, copyable/linear-only/erasable classification, and effects. It does not recurse into allowlisted library implementation bodies and reject their internal raw pointers or special members.

User-supplied template arguments, fields, lambdas, captures, callbacks, call expressions, and user-written specializations remain fully checked. Non-allowlisted standard-library symbols are rejected. Phase 1 tests must exercise valid `std::unique_ptr`, `std::variant`, and `std::array` usage with the host standard library while proving that invalid user arguments still fail at the user source location.

**Decision OD-3 (approved 2026-12-25):** Pure LibTooling symbol allowlisting with semantic metadata is selected; thin Loom wrapper headers are not used for std facilities. The decision is recorded in the roadmap's OD decision record. The frontend must not silently expand the opaque set beyond the reviewed inventory.

## 5. LLVM middle-end

### 5.1 Curated cleanup

Clang/LLVM 23.1 runs a **curated** `-O3` configuration before net lowering; blind default `-O3` output is not accepted as the net-lowering input. Applicable `mem2reg`, SROA, GVN, inlining, and Clang constant evaluation are retained only when their results satisfy the contract below.

- Loop vectorization and SLP vectorization are disabled for net-lowered code. `LoopIdiomRecognize` is disabled or guarded so it cannot introduce `llvm.memcpy` or `llvm.memset` into that code. Other passes that form raw-pointer memory intrinsics are likewise guarded or followed by an explicit, documented legalization before contract verification.
- `SimplifyCFG`, `JumpThreading`, hoisting, and related passes must preserve CFG reducibility and guarded evaluation. An irreducible CFG is rejected before net lowering rather than passed to the backend.
- A separate native-target pipeline MAY enable loop or SLP vectorization **after** a region has been outlined and verified as native-internal. It must not vectorize net-resident IR or change the approved extrinsic boundary types.
- The driver records the exact pass pipeline, guards, and toolchain build. Loom passes MUST NOT assume that a reference, temporary, call, or CFG shape survived optimization. Unsupported residual IR receives a source-located diagnostic rather than silent emission.

### 5.2 Post-cleanup allowed LLVM IR contract

A contract check runs immediately after curated cleanup and before `RefToWirePair`. The independent net IR verifier rechecks the same prohibitions after `LinearizeSSA`, the outliner reverifies its transformation, and the backend verifier rechecks the final net IR before `IvyEmitter`. The contract applies to every net-lowered value and region; additional LLVM operations are permitted only inside an already-outlined native-internal body whose boundary still satisfies this contract.

| Category | Required post-cleanup rule |
|---|---|
| Scalar types | Only the Phase 0 approved scalar widths and encodings are allowed. Unapproved widths such as `i33` or `i128` are rejected unless an explicit, semantics-preserving legalization to an approved width has already occurred; implicit truncation is forbidden. |
| `i1` and packing | `i1` is not a general net scalar. It is allowed only as a control condition that is legalized to the approved Boolean representation before net IR construction. Packed `i1` vectors, aggregates, and implicit bit packing are rejected without an explicit legalization rule. |
| Vectors | Net-resident vector types, including examples such as `<4 x i32>`, are rejected. Loop/SLP vectorization is confined to verified native-internal bodies after outlining. |
| Memory and pointers | `llvm.memcpy`, `llvm.memset`, and other raw-pointer intrinsics are rejected in net-lowered IR. Approved aggregate operations must be scalarized or lowered explicitly before the contract check; no raw-pointer fallback is permitted. |
| CFG shape | Every net-lowered function must have a reducible CFG. Irreducible CFGs and unsupported indirect control flow are rejected. Cleanup must not hoist potentially trapping, diverging, or effectful computation across a guard. |
| `undef`, `poison`, and `freeze` | Live net-resident `undef` and `poison` values are rejected; the backend must not choose arbitrary values. `freeze` is rejected unless an approved legalization eliminates it while preserving defined C++20 behavior. These values may remain only in verified native-internal bodies under LLVM semantics. Dead code containing them must be removed before verification. |
| `select` | Keep `select` only when the condition and the computations producing both operands are pure, non-trapping, and guaranteed-terminating, with no effect tokens or potentially divergent computation. Otherwise use a guarded branch; cleanup must not convert such a branch into eager `select`. |
| Calls and effects | Only approved pure operations and explicit effect operations are allowed. Unknown calls, speculative side effects, and unevaluated-arm effects are rejected. |

Failure of this contract is a compilation diagnostic, not permission to emit approximate interaction nets. Any future legalization requires its own semantics, verifier rules, and FileCheck/differential tests.

### 5.3 `RefToWirePair`

For each surviving function boundary with an exclusive `T&` parameter:

1. Replace the reference parameter with an input value and an output value.
2. Replace every normal return with a definition of every reference output.
3. Update each call so the caller supplies the input and resumes with the returned output as the unique new owner.
4. Preserve read-only `const T&` inputs as borrows until their net lowering; they do not gain output wires. The frontend restricts these parameters, including const member-function object parameters, to copyable types so that explicit type-directed duplication can preserve the caller's ownership without implicit sharing. Const member functions on linear-only classes are rejected in the initial subset.
5. Preserve source locations and the original interface metadata.

References already removed by inlining or scalar replacement require no residual transformation, but their frontend checks and metadata remain mandatory. The pass must handle multiple returns and must reject an output that is undefined on any normal path.

### 5.4 SROA, `LinearizeSSA`, and native-boundary field selection

SROA and analysis-only native candidate marking must compute field-level read sets before `LinearizeSSA` inserts duplication. When a `const T&` read of only some fields feeds a native candidate, the boundary **must** pass and duplicate only the fields actually read, recursively scalarizing approved aggregate or variant fields into their required leaf scalar values. It must not materialize, duplicate with `δ`, or marshal an entire copyable struct when approved scalar field extraction applies.

For ordinary net borrows outside native-candidate boundaries, the language specification's Section 4.2 type-directed value and field-wise rules apply. This leaf-only mandate applies only at approved native boundaries.

Unread fields remain owned by the original value and must not be prematurely erased when later control flow uses them. Field extraction must preserve the language specification's aliasing and path-sensitive ownership rules. `LinearizeSSA` operates on the resulting field-level values, and the post-transformation `ExtrinsicOutliner` must reverify the native boundary.

If field-level extraction cannot be proven safe or the approved extrinsic shape requires the whole object, conservative whole-struct duplication is permitted only with its full materialization and marshaling cost included in the profit model. This fallback must be visible in verification evidence rather than silently treated as field scalarization.

### 5.5 `LinearizeSSA`

`LinearizeSSA` audits the use-def chain of **every SSA value** and classifies it as net-resident or native-internal. Native-internal values must be wholly contained within a candidate native region; all values crossing that region boundary are net-resident and subject to the linearity rules.

For each net-resident value on each control-flow path:

| Owning uses | Required result |
|---|---|
| 0, erasable | Insert exactly one type-correct `@inet.erase` (`ε`) or recursive erasure |
| 0, non-erasable | Emit a diagnostic; effect tokens must be consumed by an approved operation or returned under their contract, never erased |
| 1 | Connect the existing wire directly; insert no `δ` or `ε` |
| 2 or more, copyable | Insert a deterministic balanced `@inet.dup` (`δ`) tree and give each use a distinct leaf |
| 2 or more, linear-only | Emit a diagnostic; never insert `δ` |

For `n > 2` uses, the balanced tree splits the ordered use list into `ceil(n/2)` and `floor(n/2)` groups recursively. Use order is the stable IR order recorded by the pass. This makes FileCheck tests and emitted nets reproducible.

The pass must also handle aggregate fields, phi inputs, branch-specific consumers, loop-carried values, and early returns. A static count is sufficient only for straight-line cases; otherwise the pass uses path-sensitive ownership sets. If exactly-once consumption cannot be proven on every path, compilation fails.

### 5.6 Post-linearization verifier

A distinct verification step MUST check:

- The Section 5.2 contract and Section 5.8 guards: reject disallowed opcodes, net-resident vectors, unapproved integer widths or `i1` packing, `llvm.memcpy`/`llvm.memset` and other raw-pointer intrinsics, irreducible CFGs, live net-resident `undef`/`poison` or unlegalized `freeze`, and eager `select` or speculation across guards.
- Every net-resident value has exactly one owner on every path.
- Every `δ` has the correct type permission, arity, and distinct output uses.
- Every `ε` consumes a value that is erasable under its type contract.
- No linear-only value or effect token is duplicated.
- Every exclusive reference has one input and one defined output per normal return.
- No native-internal value escapes its region except through declared outputs.

The verifier is not optional and is not replaced by FileCheck tests.

### 5.7 `ExtrinsicOutliner`

A region is eligible only when all of the following hold:

- It has explicit approved scalar inputs and outputs, a single native call boundary, and a declared port-shape and marshaling plan supported by the Phase 0 feasibility report.
- It is pure, deterministic, non-allocating, and free of I/O, volatile access, exceptions, RTTI, indirect calls, inline assembly, callbacks, and net operations.
- It contains no raw pointer or reference semantics after `RefToWirePair`, except for typed, non-escaping marshaling inside the approved native wrapper.
- Every input and output has a verified linear interface and uses the field-selection rules in Section 5.4.
- Its estimated native execution saving exceeds call-crossing, work-distribution, packing, unpacking, and marshaling overhead under the recorded profit model.

Loop candidates are classified explicitly:

1. **Compile-time-bounded loops:** A constant trip count is proven. These are the only loop class approved for initial outlining consideration, subject to every other eligibility rule.
2. **Runtime-counted terminating loops:** A runtime value such as `n` bounds the loop, with an explicit bound invariant and a pure scalar body containing no recursion, allocation, or effects. **Decision OD-1 (approved 2026-12-25):** these are targeted in Phase 2/4 after termination and bound proofs. Until those proofs exist they are not approved for outlining; analysis may collect evidence but must not transform them.
3. **Potentially non-terminating or data-dependent loops:** General `while` loops and other loops without a proven bound are rejected as native-extrinsic candidates. They may still lower to nets under the language rules; native outlining for this class is deferred.

These local bound or termination proofs do not change the language specification's general statement that Loom does not prove termination for arbitrary source programs.

The outliner emits a native target plus metadata containing the region name, ordered argument and result types, port arity and shapes, marshaling plan and estimated cost, calling-convention and thread-safety requirements, purity contract, ABI version, and source location. Multi-input and multi-return regions must have an explicit packing/unpacking plan; an unsupported physical port shape makes the region ineligible rather than inviting invented Ivy syntax.

The transformation must preserve strict floating-point behavior and guarded evaluation and must not speculate side effects. A separate native-target pipeline may vectorize the verified native body under Section 5.1. Potentially non-terminating loops and long-running atomic calls must not be used to hide load-balancing hazards; later relaxation requires measurements, a specification update, and user approval.

### 5.8 Evaluation-order and guarded-evaluation invariant

C++20 non-evaluation of unselected computation is a lowering invariant, not merely a source-language property:

- `if`/`else`, the conditional operator, and `switch` evaluate only the selected arm. `std::visit` evaluates only the callable for the active alternative.
- `&&` and `||` evaluate the right-hand operand only when the left-hand result requires it. Both sides must not be folded into an eager `select` or parallel active pair.
- An untaken arm containing potential divergence or recursion, division/modulo or another trapping operation, or an effect token must remain dominated by its guard. Cleanup and outlining must not speculate or hoist it across the condition.
- Ivy emission must ensure that only the selected arm receives an active evaluation path. Inactive content that is entirely erasable may be removed through approved type-directed erasure interactions without evaluating its computation. An inactive arm containing an effect token or any other non-erasable value must **never be constructed or connected to an active evaluation path**; creating it and disconnecting or erasing it later would violate the zero-use and erasure contracts. Merely constructing any inactive arm beside the selected arm is insufficient if the runtime can evaluate it eagerly.

The post-cleanup contract check, independent net IR verifier, and emitter tests must check these guards. A violation is rejected rather than preserved as an eager net that can diverge, trap, form a vicious circle, or perform an observable effect where native C++20 would not.

## 6. Linear net IR

The middle-end and backends share a typed net IR. Its normative invariants are:

1. Every non-free port has exactly one wire endpoint and every internal wire connects exactly two ports. Each net declares its free-port interface; an Ivy global net's singular root free port follows the pinned upstream contract.
2. Every agent has a declared label, principal port, auxiliary-port arity, and type signature.
3. Every net-resident value has one owner on every path; duplication and erasure are explicit agents or approved extrinsic interactions.
4. Control flow and effect ordering are explicit in the graph.
5. Native regions are referenced by versioned metadata, not by untyped symbol names.
6. Source locations and deterministic names are retained where the target format permits them.

The IR verifier runs before every backend. Structural validity does not prove termination or absence of all runtime-formed vicious circles; IVM execution must still reach a valid normal form and satisfy memory accounting checks.

`@inet.dup` and `@inet.erase` are compiler-level concepts. Their concrete Ivy encoding MUST follow the pinned upstream interaction rules; the emitter must not invent syntax or assume that a particular combinator label has the desired behavior.

## 7. Ivy emitter and IVM integration

### 7.1 Upstream baseline

Official upstream documentation states that Vine compiles to Ivy and Ivy runs on IVM. Ivy uses symmetric interaction combinators with annihilate, commute, copy, erase, expand, call, and branch interactions. IVM boots `::main` with an `IO` extrinsic value and can distribute active pairs to workers in parallel mode.

Before backend implementation, Loom MUST record:

- The full `VineLang/vine` commit hash in `third_party/vine/` metadata.
- The Ivy grammar and interaction-rule documents for that commit.
- The IVM build and invocation contract, including worker-count selection.
- The supported extrinsic value types and their mappings from Loom scalar types.
- A minimal Ivy program parsed and executed by that exact commit.

References: [Ivy](https://vine.dev/docs/ivy-ivm/ivy), [interactions](https://vine.dev/docs/ivy-ivm/interaction-system), [IVM](https://vine.dev/docs/ivy-ivm/ivm), and [statistics](https://vine.dev/docs/ivy-ivm/statistics).

### 7.2 `IvyEmitter`

`IvyEmitter` consumes only verified net IR and deterministically emits named global nets and their wiring. It is responsible for:

- Mapping Loom type constructors and case structure to valid Ivy agents while preserving Section 5.8: only selected conditional, `switch`, and `std::visit` arms receive an active evaluation path; entirely erasable inactive content uses approved erasure, and arms containing effect tokens or other non-erasable values are never constructed or connected to an active path.
- Encoding explicit `δ`/`ε` operations using the pinned interaction system.
- Connecting `::main` and the `IO` token according to the upstream contract.
- Lowering approved effect intrinsics without reordering observable effects.
- Encoding native calls through the extrinsic adapter when supported.
- Preserving deterministic output for identical IR and options.

Every emitted test program MUST be parsed by the pinned upstream Ivy parser and executed by the pinned IVM. Textual golden files alone are insufficient.

### 7.3 Parallel execution

Parallel IVM execution is a Phase 4 target. Pure independent net reductions may execute concurrently; effectful operations must retain their explicit order. Correctness comparisons must include sequential and parallel runs with several worker counts.

Parallel scheduling may change performance and memory high-water measurements. Tests must not require scheduler-dependent timing or memory traces to be identical. Observable results for defined pure programs must be deterministic, and IVM allocated/freed accounting must balance.

## 8. Native extrinsic and C ABI contract

### 8.1 Feasibility gate

The upstream extrinsic documentation currently describes a **fixed set of built-in IVM extrinsics**, with extensibility listed as future work. Therefore Loom MUST NOT assume that an arbitrary native C function can already be called from Ivy.

Phase 0 produces a written feasibility report; custom support is not assumed. For the exact pinned IVM commit, the report MUST record:

- Supported extrinsic port arities and physical shapes, approved value types, and the mapping of Loom scalar boundaries to those shapes.
- The native calling convention, worker/concurrent-call thread-safety requirements, ownership of marshaling storage, and any synchronization or floating-point-environment constraints.
- Multi-input and multi-return packing, unpacking, and marshaling requirements, including estimated instruction, memory, and latency overhead for the profit model.
- Whether an existing upstream hook is sufficient or upstream IVM modifications, a maintained Loom patch, or a Loom-controlled runner is required. The report must identify the actual mechanism or blocker rather than guessing.

Before Phase 4 starts, a spike must demonstrate one Loom-defined native extrinsic using the pinned runtime; Phase 4 then integrates and hardens that path rather than treating its first demonstration as a Phase 4 deliverable. Acceptable resolutions are an upstream-supported extension mechanism, an explicitly maintained Loom runtime patch, or a Loom-controlled runner with equivalent semantics. Choosing among them requires an architecture update. Using only built-in scalar extrinsics does not satisfy the custom-extrinsic milestone.

### 8.2 Logical call semantics

A Loom native extrinsic is pure, atomic with respect to net reduction, and has explicit linear inputs and outputs. It must not callback into the net, suspend, retain argument pointers, access mutable globals, or allocate through an unapproved channel.

The physical Ivy encoding may require adapters for argument count and result structure. Every adapter must declare its actual port arity and shapes, the ordered mapping of inputs and outputs, and the packing/unpacking and marshaling cost included in the outliner's profit model. That encoding must be verified against the pinned Ivy/IVM version; “single atomic node” is a logical semantics requirement, not permission to emit unsupported syntax or hide whole-struct materialization.

### 8.3 C ABI wrapper requirements

The internal C ABI may use typed pointers where required by the platform ABI, but the wrapper must:

- Copy scalar inputs into native storage and copy results out before returning.
- Use only approved caller-provided or otherwise explicitly accounted marshaling storage; packing must not silently allocate, retain buffers, or omit its cost from the profit model.
- Keep all pointers typed, non-escaping, and valid only for the call.
- Expose argument/result types, purity, symbol version, and ABI version through metadata.
- Be safe for concurrent invocation when the net runtime calls it from multiple workers.
- Avoid hidden allocation, locks around unrelated calls, floating-point environment changes, and observable side effects.
- Reject ABI or type mismatches before execution.

User-facing raw-pointer restrictions do not apply to this internal boundary, but they also must not be weakened by it.

## 9. Error, artifact, and reproducibility contracts

- Compilation is transactional from the user's perspective: failed verification must not leave an output artifact marked as successful.
- Diagnostics retain the original C++ source location through each pass where possible.
- The driver records toolchain versions, upstream commit, pass pipeline, target options, and extrinsic ABI version with build artifacts.
- Identical source, headers, toolchain, upstream commit, and options must produce identical Ivy text.
- Runtime statistics are evidence, not part of the source semantics. Performance claims follow [03_TESTING_AND_BENCHMARKS.md](03_TESTING_AND_BENCHMARKS.md).
- Raw/generated evidence and accepted review records follow the approved OD-2 split in the roadmap (2026-12-25): gitignored `artifacts/phase-N/` for raw outputs and tracked `docs/evidence/phase-N/` for concise accepted records. `artifacts/` and `.gitignore` entries exist under the user's scoped bootstrap authorization; `docs/evidence/` is created only when accepted Phase 0 evidence exists.

## 10. Principal risks and required gates

| Risk | Required response |
|---|---|
| Custom IVM extrinsics are not supported by the pinned commit | Resolve the feasibility gate before Phase 4; do not claim the feature from IR tests alone |
| C++ copies conflict with strict linearity | Make copies explicit and type-directed; reject linear-only multiple uses |
| Static SSA counts miss branch/loop ownership | Require path-sensitive verification and dynamic differential tests |
| Curated `-O3` removes interfaces or exposes unsupported IR | Preserve frontend metadata; enforce Sections 5.2 and 5.8 and diagnose residual unsupported constructs |
| Cleanup or lowering eagerly evaluates dead arms | Require guarded branch/select verification and Phase 3 divergence/trap/short-circuit differential tests |
| Linearization fragments native math regions | Use analysis-only candidate marking before linearization; measure ablations in Phase 4 |
| Whole-struct duplication or marshaling dominates a native call | Prefer Section 5.4 field-read sets and include any conservative fallback cost in the profit model |
| Atomic native calls hurt parallel load balancing | Apply the Section 5.7 loop taxonomy and a profit model including marshaling; report scaling rather than assuming a win |
| Ivy syntax or semantics drift | Pin the submodule and parse/execute every emitted test with that commit |
| Benchmark claims outrun evidence | Require pre-registered comparisons, ablations, variability reporting, and claim rules |

## 11. Future AOT boundary

Phase 5 may add a dedicated C or Rust runtime, but it starts from the same verified net IR and must pass differential tests against pinned IVM. A lock-free claim requires a progress argument for work distribution and a safe memory-reclamation design; replacing mutexes with atomics alone is not sufficient. The implementation language and runtime data structures are selected only after Phase 4 evidence and a separate design review.

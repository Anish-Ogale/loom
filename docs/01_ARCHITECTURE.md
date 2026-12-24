# Loom Architecture

**Baseline:** 0.1 (planning)  
**Source contract:** [00_LANGUAGE_SPEC.md](00_LANGUAGE_SPEC.md)  
**Completion criteria:** [02_ROADMAP.md](02_ROADMAP.md)

## 1. Architectural goals

Loom translates the specified C++20 subset into a verified, linear interaction-net representation. The first backend emits Ivy for a commit-pinned IVM; a future backend may emit the same net IR to a dedicated AOT runtime.

The architecture MUST provide:

1. **Source safety:** reject unsupported C++ and aliasing before code generation.
2. **Optimization before net construction:** perform LLVM scalar and aggregate cleanup before emitting net structure.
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
                 standard -O3 cleanup pipeline
                              │
                              ▼
                      RefToWirePair
                              │
                              ▼
       ExtrinsicOutliner candidate analysis (analysis only)
                              │
                              ▼
               LinearizeSSA + linearity verifier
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

The transformation order is `RefToWirePair` → `LinearizeSSA` → `ExtrinsicOutliner`, as required by the project plan. Extrinsic candidate **analysis** MUST run before linearization so that native-internal SSA is not incorrectly given net duplicators; it MUST NOT change IR before `LinearizeSSA`. The outlining **transformation** runs afterward and must reverify its region boundaries.

If a required invariant cannot be established, the driver emits a Loom diagnostic and stops. It MUST NOT fall back to unsafe aliasing, implicit duplication, or unverified native execution.

## 3. Component responsibilities

| Component | Owns | Must not own |
|---|---|---|
| `src/driver/` | Toolchain invocation, pass order, diagnostics, output artifacts, compilation database | Language semantics or backend-specific optimization |
| `src/frontend/` | LibTooling AST checks, type classification, access-path alias analysis, purity summaries | Interaction-net encoding |
| `src/middleend/` | LLVM IR cleanup integration, wire-pair transformation, linearization, native region selection | Accepting unverified IR |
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

## 5. LLVM middle-end

### 5.1 Standard cleanup

Clang/LLVM 23.1 runs the standard `-O3` scalar and aggregate cleanup before net lowering, including applicable `mem2reg`, SROA, GVN, inlining, and constant evaluation already performed by Clang.

The driver must record the actual pass pipeline and toolchain build. Loom passes MUST NOT assume that a particular reference, temporary, or call survived optimization. Any unsupported IR produced after cleanup is diagnosed rather than silently emitted.

### 5.2 `RefToWirePair`

For each surviving function boundary with an exclusive `T&` parameter:

1. Replace the reference parameter with an input value and an output value.
2. Replace every normal return with a definition of every reference output.
3. Update each call so the caller supplies the input and resumes with the returned output as the unique new owner.
4. Preserve read-only `const T&` inputs as borrows until their net lowering; they do not gain output wires. The frontend restricts these parameters, including const member-function object parameters, to copyable types so that explicit type-directed duplication can preserve the caller's ownership without implicit sharing. Const member functions on linear-only classes are rejected in the initial subset.
5. Preserve source locations and the original interface metadata.

References already removed by inlining or scalar replacement require no residual transformation, but their frontend checks and metadata remain mandatory. The pass must handle multiple returns and must reject an output that is undefined on any normal path.

### 5.3 `LinearizeSSA`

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

### 5.4 Post-linearization verifier

A distinct verification step MUST check:

- Every net-resident value has exactly one owner on every path.
- Every `δ` has the correct type permission, arity, and distinct output uses.
- Every `ε` consumes a value that is erasable under its type contract.
- No linear-only value or effect token is duplicated.
- Every exclusive reference has one input and one defined output per normal return.
- No native-internal value escapes its region except through declared outputs.

The verifier is not optional and is not replaced by FileCheck tests.

### 5.5 `ExtrinsicOutliner`

A region is eligible only when all of the following hold:

- It has explicit scalar inputs and outputs and a single native call boundary.
- It is pure, deterministic, non-allocating, and free of I/O, volatile access, exceptions, RTTI, indirect calls, inline assembly, callbacks, and net operations.
- It contains no raw pointer or reference semantics after `RefToWirePair`.
- It is a scalar leaf region or a tight math loop with a statically bounded trip count in the initial implementation.
- Every input and output has a verified linear interface.
- Its estimated native execution saving exceeds the call-crossing and work-distribution overhead under the recorded profit model.

The outliner emits a native target plus metadata containing the region name, ordered argument and result types, purity contract, ABI version, and source location. It must preserve strict floating-point behavior and must not speculate side effects.

Long-running or unbounded loops are not initial candidates: an extrinsic call is atomic with respect to net reduction and must not silently become a load-balancing hazard. Later relaxation requires measurements and a specification update.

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

- Mapping Loom type constructors and case structure to valid Ivy agents.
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

Phase 0 produces a written feasibility report. Before Phase 4 starts, a spike must demonstrate one Loom-defined native extrinsic using the pinned runtime; Phase 4 then integrates and hardens that path rather than treating its first demonstration as a Phase 4 deliverable. Acceptable resolutions are an upstream-supported extension mechanism, an explicitly maintained Loom runtime patch, or a Loom-controlled runner with equivalent semantics. Choosing among them requires an architecture update. Using only built-in scalar extrinsics does not satisfy the custom-extrinsic milestone.

### 8.2 Logical call semantics

A Loom native extrinsic is pure, atomic with respect to net reduction, and has explicit linear inputs and outputs. It must not callback into the net, suspend, retain argument pointers, access mutable globals, or allocate through an unapproved channel.

The physical Ivy encoding may require adapters for argument count and result structure. That encoding must be verified against the pinned Ivy/IVM version; “single atomic node” is a logical semantics requirement, not permission to emit unsupported syntax.

### 8.3 C ABI wrapper requirements

The internal C ABI may use typed pointers where required by the platform ABI, but the wrapper must:

- Copy scalar inputs into native storage and copy results out before returning.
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

## 10. Principal risks and required gates

| Risk | Required response |
|---|---|
| Custom IVM extrinsics are not supported by the pinned commit | Resolve the feasibility gate before Phase 4; do not claim the feature from IR tests alone |
| C++ copies conflict with strict linearity | Make copies explicit and type-directed; reject linear-only multiple uses |
| Static SSA counts miss branch/loop ownership | Require path-sensitive verification and dynamic differential tests |
| `-O3` removes interfaces or exposes unsupported IR | Preserve frontend metadata and diagnose residual unsupported constructs |
| Linearization fragments native math regions | Use analysis-only candidate marking before linearization; measure ablations in Phase 4 |
| Atomic native calls hurt parallel load balancing | Apply a profit model and static loop bounds; report scaling rather than assuming a win |
| Ivy syntax or semantics drift | Pin the submodule and parse/execute every emitted test with that commit |
| Benchmark claims outrun evidence | Require pre-registered comparisons, ablations, variability reporting, and claim rules |

## 11. Future AOT boundary

Phase 5 may add a dedicated C or Rust runtime, but it starts from the same verified net IR and must pass differential tests against pinned IVM. A lock-free claim requires a progress argument for work distribution and a safe memory-reclamation design; replacing mutexes with atomics alone is not sufficient. The implementation language and runtime data structures are selected only after Phase 4 evidence and a separate design review.

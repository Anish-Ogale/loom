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
4. **Coarse-grained parallelism:** use nets for independent work; all code lowers to nets (pure-nets decision PD-1, 2026-12-25).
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
        Step 0: degenerate-CFG pre-cleanup scan (LOOM-MID-083)
                              │
                              ▼
              Step 1: curated -O3 cleanup
                              │
                              ▼
        Step 2: AllowedIRCheck (post-cleanup IR contract, §5.2)
                              │
                              ▼
        Step 3: SingleIORootCheck (dynamic single-IO-root, §6.3)
                              │
                              ▼
               Step 4: RefToWirePair (§5.3)
                              │
                              ▼
        Step 5: LinearizeSSA + net IR construction (§5.5)
                              │
                              ▼
               Step 6: independent NetIRVerifier (§5.6)
                              │
                              ▼
                 verified linear net IR
                    │             │
                    ▼             ▼
              IvyEmitter       future AOT emitter
                    │             │
                    ▼             ▼
               .iv / pinned     AOT net runtime
                 IVM             (Phase 5)
```

The complete canonical order (locked 2026-12-28, Stage A closeout; identical in
`docs/01_ARCHITECTURE.md` §2/§5.2/§5.3 and in `src/middleend/MiddleEndPipeline.cpp`)
is **degenerate-CFG scan → curated `-O3` cleanup → AllowedIRCheck →
SingleIORootCheck → RefToWirePair → LinearizeSSA → NetIRVerifier → backend**
(`IvyEmitter`, or the Phase 5 AOT compiler once that stage is reached). There is
no outlining pass in stages A–C: all code lowers to interaction nets (PD-1; see
the §8 amendment note for the Phase 5 carve-out).

If a required invariant cannot be established, the driver emits a Loom diagnostic and stops. It MUST NOT fall back to unsafe aliasing, implicit duplication, or unverified output.

## 3. Component responsibilities

| Component | Owns | Must not own |
|---|---|---|
| `src/driver/` | Toolchain invocation, pass order, diagnostics, output artifacts, compilation database | Language semantics or backend-specific optimization |
| `src/frontend/` | LibTooling AST checks, type classification, access-path alias analysis, purity summaries | Interaction-net encoding |
| `src/middleend/` | Curated LLVM IR cleanup, post-cleanup contract checks, wire-pair transformation, linearization | Accepting unverified IR |
| `src/backend/` | Linear net IR verification, deterministic Ivy emission, future AOT lowering | Repairing frontend or middle-end invariant violations |
| `include/inet/` | Approved public C++20 declarations and reference behavior | Unspecified compiler magic |
| `third_party/vine/` | Pinned upstream Ivy parser, IVM, and documentation | A moving or unrecorded target version |

## 4. Frontend contract

The frontend runs on Clang's semantic AST before LLVM code generation and records metadata needed by later passes.

### 4.1 Required analyses

- **Subset validation:** enforce every accepted and forbidden construct in the language specification.
- **Type classification:** identify copyable, linear-only, erasable, scalar, aggregate, tagged, and effect-token types.
- **Ownership analysis:** identify copies, moves, consumed locals, scope exits, and path-sensitive ownership requirements.
- **Alias analysis:** compare conservative access paths for all reference arguments and member object expressions.
- **Effect analysis:** compute pure/read-only/effectful summaries bottom-up. Unknown callees are not pure.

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
- The driver records the exact pass pipeline, guards, and toolchain build. Loom passes MUST NOT assume that a reference, temporary, call, or CFG shape survived optimization. Unsupported residual IR receives a source-located diagnostic rather than silent emission.

### 5.2 Post-cleanup allowed LLVM IR contract

A contract check runs immediately after curated cleanup and before `RefToWirePair`. The independent net IR verifier rechecks the same prohibitions after `LinearizeSSA`, and the backend verifier rechecks the final net IR before `IvyEmitter`. The contract applies to every value and region: all IR is net-lowered (PD-1), so no operation is exempt.

**Ordering reconciliation (locked 2026-12-28, Stage A closeout):** the canonical order is cleanup → AllowedIRCheck (this check) → SingleIORootCheck → RefToWirePair → LinearizeSSA → NetIRVerifier → backend. In v1, AllowedIRCheck clean-rejects any surviving pointer-typed value (LOOM-MID-011/021), so the §5.3 wire-pair transformation currently operates only on references already eliminated by cleanup (metadata-validation role, LOOM-MID-050/051) — surviving exclusive `T&` are rejected downstream (LOOM-MID-060) rather than transformed. When the full §5.3 transformation is implemented (Phase 2B design item), the pointer rejection in this check must be scoped together with RefToWirePair so that approved reference parameters survive to it; the locked order above is the contract both designs must satisfy.

| Category | Required post-cleanup rule |
|---|---|
| Scalar types | Only the Phase 0 approved scalar widths and encodings are allowed. Unapproved widths such as `i33` or `i128` are rejected unless an explicit, semantics-preserving legalization to an approved width has already occurred; implicit truncation is forbidden. |
| `i1` and packing | `i1` is not a general net scalar. It is allowed only as a control condition that is legalized to the approved Boolean representation before net IR construction. Packed `i1` vectors, aggregates, and implicit bit packing are rejected without an explicit legalization rule. |
| Vectors | Net-resident vector types, including examples such as `<4 x i32>`, are rejected. Loop/SLP vectorization is disabled for net-lowered code (Section 5.1). |
| Memory and pointers | `llvm.memcpy`, `llvm.memset`, and other raw-pointer intrinsics are rejected in net-lowered IR. Approved aggregate operations must be scalarized or lowered explicitly before the contract check; no raw-pointer fallback is permitted. |
| CFG shape | Every net-lowered function must have a reducible CFG. Irreducible CFGs and unsupported indirect control flow are rejected. Cleanup must not hoist potentially trapping, diverging, or effectful computation across a guard. |
| `undef`, `poison`, and `freeze` | Live net-resident `undef` and `poison` values are rejected; the backend must not choose arbitrary values. `freeze` is rejected unless an approved legalization eliminates it while preserving defined C++20 behavior. Dead code containing them must be removed before verification. |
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

**v1 status (recorded 2026-12-28):** steps 1–3 are not yet implemented as an IR transformation; `runRefToWirePair` validates side-table consistency and records the wire-pair plan (LOOM-MID-050/051), and surviving exclusive `T&` are clean-rejected downstream (LOOM-MID-060). See the §5.2 ordering reconciliation for the locked pass order this design must fit.

### 5.4 SROA and field-level read sets

SROA computes field-level read sets before `LinearizeSSA` inserts duplication, so that borrows and copies duplicate only what is actually read where the type-directed rules permit it. For `const T&` borrows, the language specification's Section 4.2 type-directed value and field-wise rules apply.

Unread fields remain owned by the original value and must not be prematurely erased when later control flow uses them. Field extraction must preserve the language specification's aliasing and path-sensitive ownership rules. `LinearizeSSA` operates on the resulting field-level values.

### 5.5 `LinearizeSSA`

`LinearizeSSA` audits the use-def chain of **every SSA value**; all values are net-resident (PD-1) and subject to the linearity rules.

For each net-resident value on each control-flow path:

| Owning uses | Required result |
|---|---|
| 0, erasable | Insert exactly one type-correct `@inet.erase` (`ε`) or recursive erasure |
| 0, non-erasable | Emit a diagnostic; effect tokens must be consumed by an approved operation or returned under their contract, never erased |
| 1 | Connect the existing wire directly; insert no `δ` or `ε` |
| 2 or more, copyable | Insert a deterministic balanced `@inet.dup` (`δ`) tree and give each use a distinct leaf |
| 2 or more, linear-only | Emit a diagnostic; never insert `δ` |

For `n > 2` uses, the balanced tree splits the ordered use list into `ceil(n/2)` and `floor(n/2)` groups recursively. Use order is the stable IR order recorded by the pass. This makes FileCheck tests and emitted nets reproducible.

**n-ary δ → balanced binary dup expansion (recorded 2026-12-28, Stage A closeout):** the v1 net IR carries a single n-ary `@inet.dup` node per multi-use value (Phase C inserts one Dup node fanning out to all users); the balanced binary expansion happens at Ivy emission — `IvyEmitter::emitDupTree` recursively splits the output list into `ceil(n/2)`/`floor(n/2)` halves, emitting a balanced binary tree of binary dup nodes (depth `⌈log₂ n⌉`) in the `.iv` text. Pinned upstream contrast (VineLang/vine @ `cf0c325`): Vine builds *linear* dup chains — left-folded binary forks for locals (`vine/src/features/local.rs:192-202`) and right-associated `chain_binary` for n-ary nodes (`vine/src/backend.rs:195`, `ivy/src/translate/common.rs:19-32`), depth `n−1`. Both are semantically equivalent duplications; Loom's balanced tree is deterministic and shallower. Ivy encoding: dup is an ordinary named node (`vi:dup` → `ivm:y`, a binary comb with label 1, `ivm/src/program.rs:221-225`); the runtime y-comb copies the value into both auxiliary ports (`ivm/src/runtime/interact.rs:91,132-137`).

The pass must also handle aggregate fields, phi inputs, branch-specific consumers, loop-carried values, and early returns. A static count is sufficient only for straight-line cases; otherwise the pass uses path-sensitive ownership sets. If exactly-once consumption cannot be proven on every path, compilation fails.

### 5.6 Post-linearization verifier

A distinct verification step MUST check:

- The Section 5.2 contract and Section 5.8 guards: reject disallowed opcodes, net-resident vectors, unapproved integer widths or `i1` packing, `llvm.memcpy`/`llvm.memset` and other raw-pointer intrinsics, irreducible CFGs, live net-resident `undef`/`poison` or unlegalized `freeze`, and eager `select` or speculation across guards.
- Every net-resident value has exactly one owner on every path.
- Every `δ` has the correct type permission, arity, and distinct output uses.
- Every `ε` consumes a value that is erasable under its type contract.
- No linear-only value or effect token is duplicated.
- Every exclusive reference has one input and one defined output per normal return.

The verifier is not optional and is not replaced by FileCheck tests.

### 5.7 No outlining (pure-nets policy PD-1)

Loom has **no outlining pass** and no Loom-defined native code regions (user decision PD-1, 2026-12-25). Every loop and every code region lowers to interaction-net structure under the language rules; Loom does not prove termination for arbitrary source programs, and potentially non-terminating loops simply lower to nets like everything else. Emitted Ivy uses only the pinned IVM's built-in primitives (scalar arithmetic, I/O), exactly as Vine does. The Phase 0 custom-extrinsic feasibility study is retained as reference knowledge in `docs/evidence/phase-0/extrinsic-feasibility.md` but its integration path is superseded by PD-1.

### 5.8 Evaluation-order and guarded-evaluation invariant

C++20 non-evaluation of unselected computation is a lowering invariant, not merely a source-language property:

- `if`/`else`, the conditional operator, and `switch` evaluate only the selected arm. `std::visit` evaluates only the callable for the active alternative.
- `&&` and `||` evaluate the right-hand operand only when the left-hand result requires it. Both sides must not be folded into an eager `select` or parallel active pair.
- An untaken arm containing potential divergence or recursion, division/modulo or another trapping operation, or an effect token must remain dominated by its guard. Cleanup must not speculate or hoist it across the condition.
- Ivy emission must ensure that only the selected arm receives an active evaluation path. Inactive content that is entirely erasable may be removed through approved type-directed erasure interactions without evaluating its computation. An inactive arm containing an effect token or any other non-erasable value must **never be constructed or connected to an active evaluation path**; creating it and disconnecting or erasing it later would violate the zero-use and erasure contracts. Merely constructing any inactive arm beside the selected arm is insufficient if the runtime can evaluate it eagerly.

The post-cleanup contract check, independent net IR verifier, and emitter tests must check these guards. A violation is rejected rather than preserved as an eager net that can diverge, trap, form a vicious circle, or perform an observable effect where native C++20 would not.

## 5.9 Guarded branch lowering target — `ivm:branch` and continuation-passing nets

Recorded 2026-12-28 (Stage A closeout) from the pinned upstream VineLang/vine @ `cf0c3258…`; expanded 2026-12-28 (Stage B Core 2) with the concrete Loom structuring algorithm. This is the mechanism the region-structuring lowering targets to satisfy §5.8. **Status (updated 2026-12-28, Stage B Core 2 Increment 2):** NetIR/verifier/emitter infrastructure for Branch nodes **and** the middle-end S1–S4 structuring producer are implemented and Watchdog-audited — acyclic `if`/`else` diamonds (single-level, nested, else-if chains), phi merges, early returns, asymmetric IO branches, and dead-branch laziness all lower end-to-end. Loops, multi-way `switch`, recursion, and irreducible CFGs remain clean-rejected (LOOM-MID-079) as future increments.

**Pinned `ivm:branch` semantics** (`ivm/src/host/ext/common.rs:57-66`): an extrinsic function taking `(index: u32, branches: Branches)` plus one output wire. It looks up `branches[index]` (out-of-range index routes to the extrinsic error path, `ivm/src/host/ext.rs:474-477`) and links the output wire to a graft of the selected continuation net — i.e. the selected continuation is *executed* at that wire. The `Branches` array is materialized from a nilary `ivm:branch` node whose name-children are net names (`ivm/src/program.rs:256-264`). For a boolean condition, `index` is the bool as u32 (0/1) selecting between two continuation grafts.

**Upstream lowering chain (Vine):** `if`/`match` → VIR stages + `InterfaceKind::Branch(then,else)` / `::Match(enum, stages)` (`vine/src/features/condition.rs:164-173`, `vine/src/structures/vir.rs:90-96`) → `TemplateNode::If`/`::Match` (`vine/src/components/emitter.rs:106-114`) → `vi:bool:if[then,else]` / `vi:enum:match` nets (`vine/src/structures/template.rs:77-87`) → `ivm:branch[else,then]` — note the child **swap** so `index = bool` selects directly (`vine/src/backend.rs:202-204`) — and `ivm:branch[stages...]` indexed by the enum tag for `match` (`vine/src/backend.rs:209-218`). Constant conditions never reach `ivm:branch`: an optimizer rule picks the selected child and links a graft directly (`vine/src/backend.rs:165-174`).

**Continuation-passing pattern:** Vine compiles each function into a graph of *stages* whose exits are *transfers* to *interfaces* (continuations). At emission each stage becomes a separate top-level net, and a transfer becomes a node whose **name-children are the names of the continuation nets** while its ports carry the live variables (the context). `ivm:branch` receives the index plus the array of compiled continuation nets and grafts (executes) the selected one with the captured context (`ivm/src/runtime/graft.rs:127-160`). Control flow is therefore net-selection-plus-grafting — continuation-passing style where continuations are first-class, nameable nets; `match` generalizes the same mechanism to N continuations indexed by the variant tag. Loom's structured-control-flow lowering reproduces this pattern while preserving §5.8: only the selected arm's continuation receives an active evaluation path, and inactive arms containing effect tokens or other non-erasable values are never constructed.

### 5.9.1 Concrete Loom structuring algorithm (Stage B Core 2, 2026-12-28)

> **Implementation status (updated 2026-12-29, Stage B Core 2 Increment 3):**
> The NetIR data model (`SubNets` as qualified-name strings), independent
> verifier rules (LOOM-VER-130..135 for Branch well-formedness, VER-140..142
> for Call well-formedness, VER-150..152 for IoToken/loop/recursion rules),
> Ivy emitter Branch emission (`ivm:ext:merge[ivm:branch]` with `[else, then]`
> Vine swap order, implicit IO threading via the CTX_TREE leading slot), **and**
> the middle-end S1–S4 structuring producer are **implemented and Watchdog-audited**.
> The producer (`FunctionStructurer` in `MiddleEndPipeline.cpp`) handles:
> acyclic if/else diamonds (single-level, nested, else-if chains over bool
> conditions), phi merges as Branch output wires, both-arms-return early
> returns, per-arm δ/ε ownership (dead-on-arm live-ins erased with ε inside
> the arm), asymmetric IO branches (pure sibling promoted to HasIO=true via
> io_start/io_finish marker nodes), IO threading through nested Branch nodes,
> **mixed IO regions** (IO both inside and outside branch arms in one region),
> **natural loops** (for/while/do-while, nested, break/continue, loop-carried
> phi state, narrow i8/i16 and f64 loop-carried values, IO before/inside/after
> loops) via recursive sub-nets with lazy `ivm:graft` self-calls, **direct and
> mutual recursion** via lazy unfolding global net references, **multi-way
> switch** via chained binary branch lowering, **short-circuit &&/|| and
> ternary ?: laziness**, and **safe select** lowering (pure, non-trapping,
> terminating operands only). **Clean-rejected (LOOM-MID-079):** irreducible
> CFGs, switch inside loop bodies, combined break+continue in one loop,
> returns/io_finish inside loop bodies, multi-exit-target loops, exit-less
> infinite loops. Float-typed selects and selects over phi/call/div results
> clean-reject (LOOM-MID-077/024). The algorithm below is the design contract;
> the implementation note at each phase records what landed.

The LLVM CFG → NetIR → `ivm:branch` lowering proceeds in four phases per function:

**Phase S1 — Region extraction (dominator/post-dominator analysis).** Using LLVM `DominatorTree` and `PostDominatorTree` over the post-cleanup CFG:

- **If/else diamond:** a block `H` with a conditional branch to `T` and `E`, where `T` and `E` post-dominate to a common merge block `M` (the immediate post-dominator of `H`). The region is `{H} → {T-arm, E-arm} → {M}`. Nested diamonds are handled recursively: each arm is itself structured. **Implemented.**
- **Multi-way switch:** a block `H` with an `N`-way switch to successors `S_0…S_{N-1}` (including default). **Implemented** via chained binary branch lowering: the switch is rewritten into an equivalent if/else-if chain of `N` binary `CondBr` branches (N icmp+branch pairs), reusing S1–S4 diamond structuring unchanged. Switch inside loop bodies clean-rejects (LOOM-MID-079) — known limitation.
- **Early returns:** a block containing `ret` inside a region arm. The arm's sub-net has the function's return types as its own returns; the merge block is absent for that arm (the arm's continuation is the function exit). **Implemented** for both-arms-return diamonds.
- **Natural loop:** a back-edge `L → H` where `H` dominates `L`. **Implemented** as a recursive sub-net `<parent>.loop<N>`: the loop body becomes a sub-net whose params are loop-carried phi state + loop-invariant live-ins; back edges become recursive `Call` nodes (lazy `ivm:graft` self-calls); exit edges return the live-out slot values. Supports nested loops, break/continue (sequential), narrow i8/i16 and f64 loop-carried values, and IO before/inside/after loops. Combined break+continue in one loop, returns/io_finish inside loop bodies, and multi-exit-target loops clean-reject.
- **Irreducible CFG rejection:** a cycle where no single header dominates all blocks in the cycle (multiple entry points into the loop body). Clean-reject with LOOM-MID-079; do not attempt to lower. (Curated cleanup normalizes most irreducible shapes before the structurer sees them — layered defense.)

**Phase S2 — Sub-net construction.** Each extracted region becomes a separate `NetFunction` (sub-net) in the module:

- The sub-net's `ParamTypes` are the **live-in** values: SSA values defined outside the region and used inside it (computed by standard liveness over the region's blocks).
- The sub-net's `ReturnTypes` are the **live-out** values: SSA values defined inside the region and used outside it (including phi inputs at the merge block — each phi input from an arm becomes a return value of that arm's sub-net).
- The sub-net body is lowered by the existing Phase A/B/C straight-line lowering (`lowerFunctionToNet`), since each region's internal CFG is itself recursively structured or straight-line.
- Sub-net qualified names are deterministic: `<parent>.region<N>` where `N` is a per-function counter assigned in region-build order (else arm before then arm).

**Phase S3 — Branch/Loop node construction in the parent net.**

- **If/else:** a `NetNodeKind::Branch` node in the parent net. Input wires: `[condition, ...live-in wires]`. `SubNets` = `[else_subnet_id, then_subnet_id]` (note the swap matching Vine's `ivm:branch[else,then]` so `index = bool` selects directly). The node's output wires are the live-out values, wired from the merge block's phi nodes. **Implemented.**
- **Switch:** lowered as a chain of binary `Branch` nodes (see S1). No new NetIR node shapes introduced. **Implemented.**
- **Loop:** lowered as a recursive sub-net with `Call` nodes for back-edges (lazy `ivm:graft` self-calls). No dedicated `NetNodeKind::Loop` node is emitted; the recursion is expressed through the existing `Call` node kind. **Implemented.**
- **Phi lowering:** a phi node at merge block `M` with inputs `(v_T from T-arm, v_E from E-arm)` lowers to: the T-arm sub-net returns `v_T` as an output wire; the E-arm sub-net returns `v_E`; the Branch node in the parent has two output wires (one per arm's return); the phi's consumers use the Branch node's corresponding output wire. Phi arity must match the number of predecessor arms. **Implemented.** Loop-carried phis at loop headers become the state threading mechanism for recursive sub-net calls.

**Phase S4 — Per-arm linearity (δ/ε ownership).** Each branch arm sub-net independently satisfies the §5.5 linearity contract:

- Every live-in wire is consumed **exactly once** inside the arm sub-net (either by a real use or by an explicit `ε` erasure node inside that arm for dead-on-arm values).
- Every live-out wire is produced **exactly once** by the arm sub-net.
- The parent net's Branch node consumes each live-in wire exactly once (as a Branch input) and produces each live-out wire exactly once (as a Branch output).
- `IoToken` threading: for IO-bearing functions (`HasIO == true`), the implicit IO context wire is threaded through every branch arm via the emitter's `CurIO` chain (no explicit IoToken wires on Branch nodes — see the IoToken section below). Each arm sub-net of an IO-bearing function carries the IO pair in its interface (matching the parent's `KeepIO`). Pure functions (`HasIO == false`) have no IO wires anywhere.

**Lazy unfolding for recursion (IMPLEMENTED 2026-12-29, Stage B Core 2 Increment 3).** Direct and mutual recursion lower via lazy global references: a recursive call site inside a sub-net emits a `NetNodeKind::Call` to the function's own qualified name (or the mutual partner's). The emitter resolves this as an `ivm:graft` to the global net — the same mechanism as non-recursive calls. The IVM's lazy graft semantics ensure the recursive continuation is only unfolded when the call is actually executed (guarded by the branch condition), satisfying §5.8 dead-branch laziness: an infinite recursion in an untaken arm is never evaluated because the arm's continuation net is never grafted. Natural loops use the same mechanism: the loop body is a recursive sub-net whose back-edges are self-calls. LOOM-MID-043 still rejects recursive/re-entrant `io_start()` paths (verified by the dynamic single-IO-root check upstream in `runSingleIORootCheck`).

**Short-circuit `&&`/`||` and ternary `?:` (IMPLEMENTED).** These lower to nested guarded branches, not eager `select`:

- `a && b` → `Branch(a, then={b}, else={false})`: the RHS `b` is in the then-arm sub-net, only evaluated when `a` is true.
- `a || b` → `Branch(a, then={true}, else={b})`: the RHS `b` is in the else-arm sub-net, only evaluated when `a` is false.
- `c ? a : b` → `Branch(c, then={a}, else={b})`: standard if/else diamond.

Shapes that curated cleanup normalizes to simple diamonds are accepted and semantically correct (Watchdog-verified, including trapping/diverging/effectful RHS laziness). Shapes that survive cleanup as non-diamond CFGs are clean-rejected LOOM-MID-079.

**Safe `select` guard (IMPLEMENTED 2026-12-29, Stage B Core 2 Increment 3).** An LLVM `select` instruction is lowered to an eager net (both operands always evaluated) ONLY when both operands are pure, non-trapping, and terminating — concretely: each operand is a constant, an argument, or the result of a non-trapping pure scalar op (add/sub/mul/and/or/xor/shl/shr, icmp/fcmp, casts). Integer/bool selects lower as bit-select arithmetic `f ^ ((t ^ f) & (0 − c))`. Any operand that is a call, div/rem, load, phi, or another select forces clean-reject (LOOM-MID-024). Float-typed selects clean-reject (LOOM-MID-077, no bit primitives on f32/f64 cells).

**`IoToken` through branches and loops.** For IO-bearing functions, the implicit IO context wire (the `CurIO` chain in the emitter) is threaded through every region. **IO threading is implicit** — no explicit IoToken wires appear on Branch/Loop nodes in the NetIR (consistent with Call nodes per LOOM-VER-123; LOOM-BE-033 rejects IoToken-typed arm params/returns). The emitter mirrors the IO pair slot in the branch CTX_TREE when the arm sub-nets keep the IO pair (`ArmKeepIO = HasIO || is-entry`), exactly as the Call graft path does:

- Each arm sub-net of an IO-bearing parent has `HasIO == true` and carries the IO pair in its interface.
- The Branch CTX_TREE's leading slot is `ivm:x(CurIO, NextIO)` when arms keep IO; the selected arm's IO output becomes the parent's new IO context after the branch (`CurIO = NextIO`).
- Pure entry function as a branch arm: the arm's emitted interface keeps the IO pair slot (entry default), mirrored by an isolated inert pass-through pair in the CTX_TREE (same pattern as the Call path's `CalleeKeepIO` handling).
- Loop bodies thread the IO context through each iteration via the recursive sub-net's interface pair (implemented 2026-12-29; the loop sub-net carries `HasIO == true` and the IO pair flows through each recursive call).
- Pure helper functions called from inside branches/loops keep zero IO ports (Core 1 `HasIO` marking is unchanged; §6.3 pure-function interface rule applies identically inside sub-nets).

## 6. Linear net IR

The middle-end and backends share a typed net IR. Its normative invariants are:

1. Every non-free port has exactly one wire endpoint and every internal wire connects exactly two ports. Each net declares its free-port interface; an Ivy global net's singular root free port follows the pinned upstream contract.
2. Every agent has a declared label, principal port, auxiliary-port arity, and type signature.
3. Every net-resident value has one owner on every path; duplication and erasure are explicit net agents, or the pinned runtime's built-in value operations where the approved scalar mapping requires them (e.g., `vi:f64:fork`/`vi:f64:drop` for boxed `f64`).
4. Control flow and effect ordering are explicit in the graph.
5. Source locations and deterministic names are retained where the target format permits them.

The IR verifier runs before every backend. Structural validity does not prove termination or absence of all runtime-formed vicious circles; IVM execution must still reach a valid normal form and satisfy memory accounting checks.

`@inet.dup` and `@inet.erase` are compiler-level concepts. Their concrete Ivy encoding MUST follow the pinned upstream interaction rules; the emitter must not invent syntax or assume that a particular combinator label has the desired behavior.

## 7. Ivy emitter and IVM integration

### 7.1 Upstream baseline

Official upstream documentation states that Vine compiles to Ivy and Ivy runs on IVM. Ivy uses symmetric interaction combinators with annihilate, commute, copy, erase, expand, call, and branch interactions. IVM boots `::main` with an `IO` extrinsic value and can distribute active pairs to workers in parallel mode.

Before backend implementation, Loom MUST record:

- The full `VineLang/vine` commit hash in `third_party/vine/` metadata.
- The Ivy grammar and interaction-rule documents for that commit.
- The IVM build and invocation contract, including worker-count selection.
- The built-in IVM value types and their mappings from Loom scalar types (see `docs/evidence/phase-0/scalar-mapping.md`).
- A minimal Ivy program parsed and executed by that exact commit.

References: [Ivy](https://vine.dev/docs/ivy-ivm/ivy), [interactions](https://vine.dev/docs/ivy-ivm/interaction-system), [IVM](https://vine.dev/docs/ivy-ivm/ivm), and [statistics](https://vine.dev/docs/ivy-ivm/statistics).

### 7.2 `IvyEmitter`

`IvyEmitter` consumes only verified net IR and deterministically emits named global nets and their wiring. It is responsible for:

- Mapping Loom type constructors and case structure to valid Ivy agents while preserving Section 5.8: only selected conditional, `switch`, and `std::visit` arms receive an active evaluation path; entirely erasable inactive content uses approved erasure, and arms containing effect tokens or other non-erasable values are never constructed or connected to an active path.
- Encoding explicit `δ`/`ε` operations using the pinned interaction system.
- Connecting `::main` and the `IO` token according to the upstream contract.
- Lowering approved effect intrinsics without reordering observable effects.
- Preserving deterministic output for identical IR and options.

Every emitted test program MUST be parsed by the pinned upstream Ivy parser and executed by the pinned IVM. Textual golden files alone are insufficient.

### 7.3 Parallel execution

Parallel IVM execution is a Phase 4 target. Pure independent net reductions may execute concurrently; effectful operations must retain their explicit order. Correctness comparisons must include sequential and parallel runs with several worker counts.

Parallel scheduling may change performance and memory high-water measurements. Tests must not require scheduler-dependent timing or memory traces to be identical. Observable results for defined pure programs must be deterministic, and IVM allocated/freed accounting must balance.

## 8. Pure-nets policy (PD-1)

**Decision PD-1 (user, 2026-12-25):** Loom lowers programs to pure interaction nets only. There are no Loom-defined native code regions, no outlining pass, no `runtime_ffi` C ABI bridge, and no custom-extrinsic integration path. Emitted Ivy uses only the pinned IVM's built-in primitives (scalar arithmetic such as `vi:n32:*`/`vi:f32:*`/`vi:f64:*`, and I/O), exactly as Vine itself does; the approved scalar mapping (including boxed `f64` copy via `vi:f64:fork`/`vi:f64:drop`) is recorded in `docs/evidence/phase-0/scalar-mapping.md`.

The Phase 0 custom-native-extrinsic feasibility study (`docs/evidence/phase-0/extrinsic-feasibility.md`) confirmed that an upstream hook exists, but its integration path is **superseded by PD-1** and retained as reference knowledge only. Any future change to this policy requires a specification and roadmap change with explicit user approval.

**PD-1 amendment (user-approved 2026-12-28, campaign kickoff):** stages A–C (Phase 2B completion, Phase 3 parity, Phase 4 parallel IVM) remain strictly pure interaction nets on the pinned IVM — IVM built-ins only, no `runtime_ffi` islands. Starting with the Phase 5 AOT stage (campaign Stage D), compiling the verified linear `NetIR` directly to native machine code (and collapsing proven-pure regions into native code) is authorized, subject to the Phase 5 design record (language choice, lock-free progress and memory-reclamation arguments) and differential verification against the pinned IVM, all reviewed at that stage's gate. Until then this section's pure-nets letter remains fully in force.

## 9. Error, artifact, and reproducibility contracts

- Compilation is transactional from the user's perspective: failed verification must not leave an output artifact marked as successful.
- Diagnostics retain the original C++ source location through each pass where possible.
- The driver records toolchain versions, upstream commit, pass pipeline, and target options with build artifacts.
- Identical source, headers, toolchain, upstream commit, and options must produce identical Ivy text.
- Runtime statistics are evidence, not part of the source semantics. Performance claims follow [03_TESTING_AND_BENCHMARKS.md](03_TESTING_AND_BENCHMARKS.md).
- Raw/generated evidence and accepted review records follow the approved OD-2 split in the roadmap (2026-12-25): gitignored `artifacts/phase-N/` for raw outputs and tracked `docs/evidence/phase-N/` for concise accepted records. `docs/evidence/phase-0/` exists with the accepted Phase 0 records.

## 10. Principal risks and required gates

| Risk | Required response |
|---|---|
| C++ copies conflict with strict linearity | Make copies explicit and type-directed; reject linear-only multiple uses |
| Static SSA counts miss branch/loop ownership | Require path-sensitive verification and dynamic differential tests |
| Curated `-O3` removes interfaces or exposes unsupported IR | Preserve frontend metadata; enforce Sections 5.2 and 5.8 and diagnose residual unsupported constructs |
| Cleanup or lowering eagerly evaluates dead arms | Require guarded branch/select verification and Phase 3 divergence/trap/short-circuit differential tests |
| Net lowering of math-heavy code is slower than native C++ | Measure in Phase 4 against native Clang `-O3` and idiomatic Vine baselines; report honestly, including negative results |
| Pure nets underutilize parallel hardware | Measure scaling across worker counts in Phase 4; report scaling rather than assuming a win |
| Ivy syntax or semantics drift | Pin the submodule and parse/execute every emitted test with that commit |
| Benchmark claims outrun evidence | Require pre-registered comparisons, ablations, variability reporting, and claim rules |

## 11. Future AOT boundary

Phase 5 may add a dedicated C or Rust **net** runtime, but it starts from the same verified net IR and must pass differential tests against pinned IVM. A lock-free claim requires a progress argument for work distribution and a safe memory-reclamation design; replacing mutexes with atomics alone is not sufficient. The implementation language and runtime data structures are selected only after Phase 4 evidence and a separate design review.

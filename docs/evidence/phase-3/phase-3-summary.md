# Phase 3 evidence summary — Sequential Ivy/IVM vertical slice

> **Status: DRAFT pending user acceptance (2026-12-27).** Phase 3 Stage B is
> implemented and executed-verified but **uncommitted and unaccepted**; this
> record becomes "accepted" only when the user reviews the uncommitted diff
> and creates the personal commit. Raw logs referenced below live in
> gitignored `artifacts/phase-3/` (host-local, OD-2).
>
> **Scope honesty note:** this record documents a **working vertical slice**
> for the straight-line scalar subset, not the full Phase 3 roadmap scope.
> Every clean-reject carries a concrete technical blocker recorded in
> §Blocked scope below; nothing is silently labeled "v1".

- **Base commit:** `2ef39b5ff3b138eada33ecf88bd14e35d3834842` (user commit
  `2ef39b5` "Phase 1: C++20 frontend, public headers, and closeout";
  HEAD unchanged, zero commits created by agents, index clean).
- **Operating mode:** combined Phase 2B + Phase 3 single checkpoint
  (user-authorized 2026-12-27: "dont commit rn, i approve all. Make decisions
  on your own, do not report back till phase 3 is fully finished"). The
  user-approved uncommitted Phase 2A work served as the foundation.
- **Toolchain:** Clang/LLVM 23.1.5; cargo/rustc 1.93.0-nightly; ccache 4.14.1;
  `flock` link semaphore via `scripts/build.sh`; host libstdc++ 16
  (libc++ untested, R2-8c carried from Phase 1).
- **Pinned upstream:** `VineLang/vine` @ `cf0c325834d5bf4c8d43aa36f7fb76faf2496988`
  (verified in-clone by `git rev-parse HEAD` at preflight and again by the
  harness before every corpus run). Checkout location:
  `artifacts/phase-0/T-002/vine` (gitignored, host-local). `ivm` and the
  `vine` compiler rebuilt this session with
  `cargo build -p vine-cli --no-default-features --bin ivm` and
  `cargo build -p vine-cli --bin vine` (CARGO_TARGET_DIR=
  `artifacts/phase-0/T-002/target`).

## Delivered (all uncommitted)

### New files — `src/backend/`

| File | Role |
|---|---|
| `IvyEmitter.h` / `IvyEmitter.cpp` | Deterministic NetIR → Ivy text emitter for the pinned commit. Pure C++20 (no LLVM). Emits `:loom:<mangled>` global nets with right-nested `ivm:x` interface trees over `[IO pair, params..., returns]`; binary primops as `ivm:ext:merge`, 1-in-1-out as `ivm:ext:split` with eraser padding, 1-in-2-out as `ivm:ext:split`; δ as balanced binary `ivm:y` trees (f64: `vi:f64:fork` splits); ε as `ivm:eraser` (f64: `vi:f64:drop` split); IO ops as pinned `root:io:*` calls strictly ordered by the token chain; calls as `ivm:graft` + interface-mirror trees; `iv:main` wrapper mirroring upstream `insert_main_net`. Clean-rejects (LOOM-BE-NNN) everything outside the verified subset — never mis-emits. |
| `ivy_emitter_main.cpp` | CLI `loom-ivy-emitter <file.netir> -o <out.iv> [--entry <mangled>] [--entry-args v1,v2,...]`. Exit 0=emitted, 1=clean-reject, 2=usage/parse. |

### New files — `tests/ir_lowering/phase3/` and `scripts/`

| File | Role |
|---|---|
| `arith.cpp`, `bitwise_narrow.cpp`, `casts_float.cpp`, `calls.cpp`, `io_chain.cpp` | Differential test programs: param-ful (non-foldable) straight-line demos printing computed results via `inet::io_*`. Cover: u32/i32 wrap arithmetic, checked div/rem, swapped-operand comparisons, bitwise/shift ops, narrow-width (u8/i8/u16/i16) wrap/mask/sign-extension, casts and float conversions, f32/f64 arithmetic, **f64 multi-use (boxed-f64 δ via `vi:f64:fork`)**, call chains, multi-use params (δ trees), multi-step I/O ordering with computed values. |
| `manifest.json` | Entry line + native/ivy argument pairs per test. |
| `scripts/run_phase3_corpus.py` | Differential harness: emit_ir → middleend driver → netir-verify → emitter (×2, byte-identical required) → pinned IVM ×2 (identical stdout, exit 0, **balanced Allocated/Freed parsed from IVM stats**) → native clang++ -O3 reference (generated main `#include`s the test file) → **byte-for-byte stdout comparison**. Verifies the vine pin before running. |

### Modified files

| File | Change |
|---|---|
| `CMakeLists.txt` | Added `loom-backend` (pure C++20) and `loom-ivy-emitter` targets. |
| `src/middleend/NetIR.h/.cpp` | New PrimOps (bitwise/shifts, swapped cmps, f32 bit conversions, float conversions); fixed `N32Neq` label `vi:n32:neq`→`vi:n32:ne` (pinned runtime registers `vi:n32:ne`; the old label would panic at IVM encode time). |
| `src/middleend/MiddleEndPipeline.cpp` | Phase 2B: multi-BB clean-reject (LOOM-MID-079, soundness); exact shift/bitwise lowerings; swapped-operand comparisons; cast legalization chains (GetWireFor); narrow binop/cmp legalization chains; void-call placeholder output-wire fix. |
| `src/middleend/NetIRVerifier.cpp` | PrimOp arity table replaced with the exact pinned-runtime arities (1-in-1-out, 1-in-2-out, 2-in-1-out) + output-arity check (LOOM-VER-115/116). |

## Verification (executed 2026-12-27; raw logs in `artifacts/phase-3/final/` and `artifacts/phase-2b/final/`)

| Check | Result | Raw log |
|---|---|---|
| `scripts/build.sh build-w1` | exit 0 (flock + ccache) | `artifacts/phase-2b/final/build.log` |
| `ctest` (build-w1) | **10/10 passed**, exit 0 | `artifacts/phase-2b/final/ctest.log` |
| Phase 2 corpus (`run_phase2_corpus.py`) | **13 PASS / 16 clean-reject / 0 crashes** (29 total); all PASS deterministic. Up from 11/18 at Phase 2A close: `pure_functions` and `templates_concepts` newly pass via the new exact lowerings. All 16 rejections carry concrete LOOM-MID diagnostics (28× MID-021 + 9× MID-011 raw pointers; 5× MID-079 multi-BB; 2× MID-020 memcpy; 1× MID-010 i64). | `artifacts/phase-2b/final/corpus.log` |
| Phase 3 differential corpus (`run_phase3_corpus.py`) | **5/5 PASS, exit 0**: every test's IVM stdout is **byte-identical to native clang++ -O3**, IVM exit 0, Allocated == Freed (parsed from IVM stats), emitter output byte-identical across runs, IVM stdout identical across runs, vine pin verified before running. | `artifacts/phase-3/final/corpus.log`, `artifacts/phase-3/final/results.json` |
| Original corpus IO files through emitter + IVM | `io_ordering` → stdout `Hi!` exit 0 balanced; `io_start_unevaluated` → `A` exit 0; `io_effect_summary` → `A` exit 0 (IO root inside a callee, threaded implicitly through the caller's call interface). | `artifacts/phase-3/emit/*.iv` |
| Pinned parser check | Every executed `.iv` was parsed by the pinned upstream Ivy parser as a precondition of `ivm run` (the runner parses before executing); no parse failures across all runs. | (implicit in every IVM log) |
| Git hygiene | HEAD=`2ef39b5` unchanged; `git diff --cached` empty; no `git add -N` residue; `git worktree list` clean (main checkout only); zero commits created by agents. | this record + `git status` output in session |

### Differential results detail (native clang++ -O3 vs Loom/IVM, byte-exact)

| Test | Coverage | stdout (bytes) |
|---|---|---|
| `arith.cpp` | u32 add/sub/mul/div/rem wrap edges (a=0xFFFFFFFF), i32 add/div, unsigned+signed gt/ge/lt/eq | `01 00 fd ff fe ff ff ff 01 fc ff fe ff 01 00 00 00` |
| `bitwise_narrow.cpp` | and/or/xor/shl/lshr/ashr, u8 wrap (200+200), i8 sext, u16 zext, trunc round trips | `0f 0d ef cf e0 c2 78 6f 6f 5e 9b 57 90 58 9c ff 64 01` |
| `casts_float.cpp` | uint↔float conversions, f32 arith, f64 literal+arith, **f64 multi-use (fork)**, f64→u32, f32→f64→f32 | `00 00 00 40 2a 00 04 06 bd 00 02` |
| `calls.cpp` | 3-level call chains, multi-use params across calls (δ trees), 2-param helpers | `53 00 49 00 34 00` |
| `io_chain.cpp` | computed print_char/print_byte values, mid-chain flush, ordering | `41 44 08 c9 0a` ("AD\x08\xc9\n") |

## Emission contract (verified against the pinned upstream)

The emitter's patterns were derived from the pinned sources
(`ivm/src/system.rs`, `ivm/src/program.rs`, `ivm/src/runtime/interact.rs`,
`ivm/src/host/runner.rs`, `ivm/src/host/ext/common.rs`,
`util/src/arithmetic.rs`, `vine/src/backend.rs` `vi_to_ivm`,
`vine/src/components/emitter.rs` `insert_main_net`) and cross-checked against
Ivy text emitted by the pinned Vine compiler itself for reference programs
(`artifacts/phase-3/vine-ref/*.iv`): arithmetic, if-expressions, f64
fork/drop, io.flush. Key facts relied on:

- `ivm:x`/`ivm:y` are the two symmetric interaction combinators (labels 0/1);
  same-label principal ports annihilate and route aux wires pairwise — this
  is the call/interface mechanism. `vi:dup`→`ivm.y`, `vi:ref/tuple/fn`→`ivm.x`
  upstream.
- Extrinsic arities at the pin: 2-in-1-out → `ivm:ext:merge[fn](in2 out)`
  (pri←in1); 1-in-2-out → `ivm:ext:split[fn](o1 o2)`; 1-in-1-out →
  `ivm:ext:split[fn](out ivm:eraser)`; 1-in-0-out →
  `ivm:ext:split[fn](ivm:eraser ivm:eraser)` (all four verified against
  upstream-emitted nets: `vi:n32:add`, `vi:f64:fork`, `root:io:flush`,
  `vi:f64:drop`).
- The runtime boots `iv:main` by linking its graft to a fresh `ivm:x` node
  whose aux0 carries the IO extrinsic value and aux1 is the result root;
  the root must hold an IO value at normal form (`flags.no_io` otherwise).
- Boxed f64 is non-COPY at the pin: δ must use `vi:f64:fork`, ε must use
  `vi:f64:drop`; `ivm:eraser` on f64 sets the `ext_erase` error flag.
- Copyable n32/f32 extrinsic values are duplicated by the runtime copy rule
  when they meet any combinator principal port; `ivm:y` trees make δ
  explicit and deterministic per architecture §5.5.

## Decisions recorded (minor spec-preserving choices, with rationale)

1. **Zero-extended storage invariant for narrow integers.** scalar-mapping
   §4's letter says "signed types sign-extended"; the implementation stores
   all sub-32-bit integers **zero-extended** and sign-extends at signed
   consumption points (sext chains). Rationale: LLVM integer types carry no
   signedness and the side table covers only parameter types, so
   sign-extended storage is not IR-determined for SSA values; the
   zero-extended invariant is fully determined at IR level. Observable
   semantics are identical (every consumption point legalizes explicitly);
   **differential-tested** against clang++ -O3 (`bitwise_narrow.cpp`).
   **Flagged for user review** as a possible spec-clarification item.
2. **Implicit IO-pair threading.** **(SUPERSEDED 2026-12-28 by Stage B Core 1 — spec §6.3 pure-function interface rule; retained for historical record. Pure non-entry functions now emit zero IO ports; the middle-end IOEffectAnalysis marking (`NetFunction::HasIO`) is the single normative source, independently re-verified as LOOM-VER-121/122; the emitter's local fixpoint is deleted, and the pure-callee pass-through pair survives only as an isolated inert pair for a pure designated entry called as a callee.)** Every emitted function interface starts
   with an IO pair slot `ivm:x(io_in io_out)`; `io_start`'s output wire is
   the io_in portal, `io_finish`'s input wire is the io_out portal. Calls to
   (transitively) IO-containing callees thread the context implicitly (the
   NetIR has no token wires on Call nodes); calls to pure callees receive an
   isolated pass-through pair so the explicit token chain is undisturbed.
   Rationale: the runtime provides exactly one IO value at `iv:main`; the
   NetIR models token flow only within functions.
3. **Entry convention.** No corpus file defines `main`; the emitter takes
   `--entry <mangled>` + `--entry-args` (constants supplied at the wrapper's
   param slots). Param-ful entries keep bodies non-foldable under curated
   -O3, which is what makes the differential tests exercise real lowering
   rather than constant-folded husks.
4. **Return values erased at the `iv:main` boundary** (type-correct
   erasure). The IVM has no return-value channel; process exit codes are not
   propagated (LOOM-BE-064). Differential comparison therefore covers stdout
   + successful normal form + memory balance, not exit codes.
5. **Balanced binary δ trees** (ceil/floor splits per architecture §5.5)
   emitted directly by the IvyEmitter from the NetIR's n-ary dup nodes —
   resolving kickoff Stage A item 5 in favor of documenting n-ary δ in the
   NetIR + mandating balanced expansion in the emitter (this document is
   that documentation; docs/01_ARCHITECTURE.md §5.5 already specifies the
   balanced tree).
6. **Multi-basic-block CFGs clean-rejected (LOOM-MID-079)** rather than
   mislowered. The Phase 2A flat dataflow lowering wires every instruction
   as if straight-line; multi-BB functions would be silently miscompiled
   (latent wrong-code found during Phase 2B review: `core_scalars`/`enums`
   had multi-BB pre-cleanup IR that only passed because -O3 folded them).
   The rejection converts latent wrong-code into an honest, documented
   blocker. No previously-passing file is affected (all 13 passing files are
   single-BB post-cleanup).

## Blocked scope (clean-rejects with concrete technical blockers — escalated, not silent)

| Blocked construct | Diagnostic | Concrete blocker | Recommended resolution |
|---|---|---|---|
| Multi-BB control flow: if/else, loops, switch, early returns, `&&`/`||`, recursion, ternary | LOOM-MID-079 (middle-end), LOOM-BE-040 (emitter) | Region structuring to guarded branch nets not yet implemented; the flat lowering cannot soundly represent CFGs. Emission pattern designed and recorded: `ivm:ext:merge[ivm:branch](ivm:branch[:else,:then] ctx)` with arm sub-nets as global nets — only the selected arm's graft enters the net (verified semantics in `ivm/src/host/ext/common.rs`). | Phase 2B follow-up ticket: region structuring + phi lowering with path-sensitive ownership (architecture §5.5), then emitter arm-net generation. |
| `select` | LOOM-MID-077 | Safe selects need either a Select node kind in the net IR schema or arm sub-net construction in the middle-end — both schema-level changes. | Design review; then emitter arm nets (pattern identical to branches). |
| Surviving `T&`/`const T&` params (references_exclusive, references_readonly, alias_disjoint_fields, member_functions, io_read_ops) | LOOM-MID-011/021 | Full IR-level RefToWirePair (architecture §5.3 steps 1–3) not implemented; references survive cleanup as `ptr` across noinline/opaque boundaries. | Phase 2B follow-up: IR-level wire-pair transformation + out-param legalization for `io_read_*` (also unblocks the emitter's LOOM-BE-022). |
| Aggregates: struct/array/variant/unique_ptr/tree (std_array, variants_nested, unique_ptr_ops, recursive_tree, tree_conveniences, scope_exit, aggregates-with-pointers) | LOOM-MID-011/020/021 | SROA leaves raw pointers / `llvm.memcpy` / residual structs; aggregate net construction (MakeAggregate etc.) not wired. | Phase 2B follow-up: memcpy scalarization + aggregate lowering, or narrowly-scoped rewrites. |
| `range_for` | LOOM-MID-020/021 | Raw-pointer `__begin`/`__end` + memcpy survive cleanup (the T-304 finding); no general raw-pointer loophole permitted. | Narrowly bounded iterator rewrite ticket (kickoff Stage A item 3). |
| `i64`/`u64` (loops_ownership) | LOOM-MID-010 | Approved scalar mapping rejects native 64-bit; software-pair support is a Phase 4 decision (scalar-mapping §5). | None in Phase 3; keep rejected. |
| `llvm.fmuladd.*` (fused FP multiply-add) | LOOM-MID-027 | No exact pinned primitive (`vi:f64:*` has no fma; separate mul+add rounds differently), and spec §2 item 5 forbids strengthening FP assumptions without a spec change. | Spec change: add `-ffp-contract=off` to the mandated clang flags (emit_ir.py), or approve an fma legalization with its own semantics + tests. |
| Unordered/ONE fcmp predicates, f64 bitcasts, ptr casts | LOOM-MID-071/078 | No exact single-primitive lowering (NaN semantics / i64 requirement). | Keep rejected; document if ever needed. |
| Emitter-level: IoToken params/returns/call-args (LOOM-BE-033), multi-result calls (LOOM-BE-034), io_read_* (LOOM-BE-022), exit-code propagation (LOOM-BE-064), names outside the Ivy path alphabet (LOOM-BE-031) | LOOM-BE-NNN | Each records its specific gap (explicit token flow across boundaries needs the RefToWirePair work; NetIR v1 Call nodes carry one output wire at the middle-end production level; out-params blocked upstream; no IVM return channel; lexer alphabet). f64 entry args (LOOM-BE-014) were in this list until resolved in Stage B 2026-12-28 — see the Stage B addendum below. | Follow-ups as listed; each is a bounded ticket. |

## Known limitations (honest record)

- **Vertical slice, not full Phase 3 scope.** The roadmap's Phase 3 row
  mentions dead-branch differentials and the full type/control-flow corpus;
  those remain blocked as recorded above. What is delivered and verified:
  straight-line scalar programs with calls, δ/ε, f64 fork/drop, narrow-width
  legalization, casts/conversions, and ordered I/O — running byte-exactly
  against native clang++ -O3 on the pinned IVM.
- **libc++ untested (R2-8c)** — carried from Phase 1; all evidence is
  libstdc++ 16.
- **Exit codes not propagated** (LOOM-BE-064); differential compares stdout
  + normal form + memory balance.
- **`third_party/vine` submodule promotion still pending** (deferred from
  Phase 0; kickoff instructed not to run `git submodule add` under the
  no-commit rule). Phases 3–4 currently depend on the gitignored
  `artifacts/phase-0/T-002/vine` checkout — **user action required**: promote
  the pinned checkout to `third_party/vine` (submodule or vendored pin) and
  record it, per docs/evidence/phase-0/toolchain-and-pins.md §2.
- **Phase 4 scope not touched**: no parallel workers, no benchmarks, no
  speedup claims (PD-1 preserved throughout; emitted Ivy uses only pinned
  IVM built-ins).
- Optimization opportunities noticed but NOT implemented (logged for future
  review per kickoff §6): redundant `ivm:y`/`ivm:eraser` pairs around
  single-use values, mask-after-mask folding in narrow chains,
  constant-folding of const-operand primops at emission time. Recorded here
  as the proposal note; no `artifacts/proposals/` file was written this
  session.

## Watchdog

No separate reviewer subagent was spawned this session (the user instructed
autonomous execution with a single final report). Self-review performed
against the `review` skill checklist before this record was written: diff
read end-to-end, no debug leftovers, no stray files, all claims above backed
by executed commands whose logs are cited. **A fresh combined-diff Watchdog
audit by the reviewer role remains outstanding** and is requested as part of
the user's Phase 2B+3 review.

---

## Stage A Watchdog closeout addendum (2026-12-28, Stage A/B/C kickoff session)

A fresh reviewer-role Watchdog audit (round 1) was executed on the combined
uncommitted diff. Verdict: **FAIL** — 1 critical, 1 high, 2 medium, 8 low
findings (full report: `artifacts/orchestration/reviews/stageA-watchdog-round1.md`).
All findings were fixed and re-verified; round 2 re-audit results are recorded
in `artifacts/orchestration/reviews/`.

### Findings and fixes

| ID | Sev | Finding | Fix |
|---|---|---|---|
| F-1 | **CRITICAL** | Silent wrong-code: `LegalizeCast` SExt returned the full 32-bit sign-extended value for narrow destinations (sext i8→i16); `GetWireFor` merely retyped the wire, violating the zero-extended storage invariant. Reviewer's adversarial repro: Loom/IVM `9c ff 00 00 f9 ff 9d ff` vs native `9c ff 00 00 f9 0f 9d ff`. | Mask the sext result to the destination width when WD<32 (`MiddleEndPipeline.cpp`, SExt case), mirroring the FPToSI narrow-destination mask. Repro re-run post-fix: **byte-identical**, balanced 784/784 (`artifacts/phase-3/stageA-fixes/repro2/`). |
| F-2 | **HIGH** | No differential coverage for narrow signed consumption chains (no narrow signed cmp, no negative i16, ashr high bits unobservable; instcombine had folded the observing consumptions in `bitwise_narrow.cpp`). | New differential test `tests/ir_lowering/phase3/signed_narrow.cpp`: F-1 regression pattern (sext i8→i16 across a noinline boundary, full 4-byte prints), negative i8/i16 params, narrow `icmp slt/sge i16` (confirmed present post-cleanup), narrow `ashr i16` (deferred narrow binop path), signed sdiv/srem with negative operands, 32-bit ashr with all 4 bytes printed. **Probe finding (honest coverage note):** post-cleanup IR never contains narrow `sdiv`/`srem` instructions from C++ source — instcombine keeps division at i32 on sext'd operands (probe evidence: `artifacts/phase-3/stageA-fixes/probe*.cpp` + driver `--dump-post-cleanup-ir` output), so the deferred narrow-sdiv/srem chain is currently unreachable from source; signed division is exercised via the LegalizeCast SExt chain + `vi:i32:div/rem`. Also discovered: bool-in-integer-arithmetic lowers to `select` post-instcombine (clean-rejected MID-077) — comparison results are printed via plain zext instead. |
| F-3 | MEDIUM | f64 ε (`vi:f64:drop`) claimed but never executed end-to-end (zero `drop` in any emitted .iv). | New differential test `tests/ir_lowering/phase3/f64_drop.cpp`: zero-use f64 param inside a noinline callee (in-function Erase → drop) + f64 entry return (wrapper drop). Both drop paths now appear in the emitted .iv and execute byte-exact with balanced memory. |
| F-4 | MEDIUM | Single-IO-root check (LOOM-MID-040) analyzed reachability from one arbitrarily-chosen entry (module-order dependent; corpus files have no `main`) and counted caller functions, not call sites. | `runSingleIORootCheck` rewritten: every defined function is analyzed as a potential entry; distinct evaluated io_start **call sites** are counted; recursion check (MID-042) retained. (MID-041 subsumed by site counting.) Phase 2 corpus unchanged: 13 PASS / 16 clean-reject. |
| F-5 | LOW | Stale evidence artifact `artifacts/phase-3/emit/pure_functions.iv` (pre-Decision-#2 emission). | All four `artifacts/phase-3/emit/*.iv` regenerated with the current binary; byte-identical to the reviewer's independent re-emissions; IVM re-runs verified (Hi!/A/A, rc=0, balanced). |
| F-6 | LOW | Harness pin check covered the vine checkout, not the IVM binary. | `scripts/run_phase3_corpus.py` now verifies an IVM provenance stamp (`ivm.provenance.json`: vine_head + ivm_sha256 recorded at build time); IVM rebuilt from the pinned checkout and stamped this session. Rebuild/restamp command documented in the script docstring. |
| F-7 | LOW | Degenerate `ivm:x(W W)` interface shape when io_start flows directly to io_finish (empirically benign at the pin, undocumented). | Emitter now emits an explicit pass-through link whenever IOOut == IOIn (both the untouched-context and direct-start-to-finish cases); the io_finish chain validation was reordered to run before the rewrite. |
| F-8 | LOW | `isInLoomPublicHeader` used substring matching (`contains("include/inet/")`) — a user path merely containing that substring would be exempted from checks. | Component-exact trailing-path match (`<dir>/include/inet/{core,tree,intrinsics}.hpp`) using debug-info directory + filename. |
| F-9 | LOW | `--entry-args` values emitted without range checks against param width. | `emitMainWrapper` rejects out-of-range entry args (LOOM-BE-065): n32 params checked against bit width, bool against 0/1, f32 bits against 32 bits. Never masks silently. |
| F-10 | LOW | Dropped diagnostic + silent operand skip in `GetWireFor` (Constant type-check failure); ConstantExpr operands would materialize as const-0. | Diagnostic now pushed with location and `LegalizationFailed` set; non-ConstantInt/ConstantFP constants clean-reject (LOOM-MID-082). |
| F-11 | LOW | Single-BB self-loop (`br label %bb`) bypassed LOOM-MID-079 and produced a `Branch` node the verifier accepted. | Phase A clean-rejects all branch/switch terminators (LOOM-MID-079); verifier gained `checkSupportedNodeKinds` (LOOM-VER-120) rejecting Branch/Loop/aggregate node kinds in v1 net IR. (LLVM 23.1 note: `BranchInst` is deprecated — split into `UncondBrInst`/`CondBrInst`; opcode checks used instead.) |
| F-12 | LOW | Roadmap Phase 2 note cited the stale 11/29 corpus figure. | Dated supersession note added in `docs/02_ROADMAP.md`. |

### Scout corrections to this summary (Stage B feasibility map)

`artifacts/orchestration/reviews/stageB-feasibility-map.md` records: (1) BE-034
"Call nodes carry one output wire" is a middle-end production limit, not a
schema/format limit (schema says N inputs, M outputs); (2) f64 bitcasts do not
require i64 at the pin (`vi:f64:to_bits` returns (u32,u32)) — the blocker is the
approved mapping's i64 rejection; (3) the RefToWirePair "realized during
LinearizeSSA" comment was inaccurate (fixed in source); (4) implicit IO-pair
threading (decision #2) tensions with architecture §6 inv. 4 / spec §6.3's
explicit-token letter and is recorded only here, not in the architecture doc.

### Post-fix verification (all executed 2026-12-28; logs in `artifacts/phase-3/stageA-fixes/`)

| Check | Result | Log |
|---|---|---|
| `scripts/build.sh build-w1` | exit 0, **0 warnings/errors** | `stageA-fixes/build2.log` |
| ctest | 10/10 passed | `stageA-fixes/verify2.log` |
| F-1 adversarial repro (reviewer's `sext_repro.cpp`) | **byte-identical** to native clang++ -O3, balanced 784/784 | `stageA-fixes/repro2/` |
| Phase 2 corpus | 13 PASS / 16 clean-reject / 0 crashes (unchanged) | `stageA-fixes/verify2.log` |
| Phase 3 differential corpus | **7/7 PASS** (5 original + `signed_narrow.cpp` + `f64_drop.cpp`), byte-exact vs native, balanced, deterministic, pin + IVM provenance verified | `stageA-fixes/phase3c/` |
| `artifacts/phase-3/emit/*.iv` regenerated | 4/4 match reviewer re-emissions; IVM rc=0 balanced | this addendum |

The phase-3 corpus coverage claims in the "Differential results detail" table
above are superseded by the 7-test corpus; `signed_narrow.cpp` stdout
`9c ff 00 00 f9 0f 9d ff 85 ff 01 00 af 26 fe ff` includes the exact byte
(`0f`) that the F-1 bug corrupted.

---

## Stage A rounds 2/2b + Stage B addendum (2026-12-28, same kickoff session)

### Watchdog round 2 (independent re-audit, own executions) — verdict PASS

Report: `artifacts/orchestration/reviews/stageA-watchdog-round2.md`. All twelve
round-1 fixes re-verified empirically by the auditor (including its own
adversarial sext/narrow differential suite, all byte-identical to native).
New findings, none critical/high:

| ID | Sev | Finding | Disposition |
|---|---|---|---|
| N-3 | MEDIUM | `loom-middleend-driver` SIGSEGV on degenerate hand-crafted single-BB self-loop .ll, inside upstream LLVM 23.1.5 SimplifyCFG during curated cleanup (no pre-cleanup validation); spec §8.2 concern; not reachable from clang-emitted source | **Fixed**: Step 0 `runDegenerateCFGCheck` (LOOM-MID-083) scans for self-referential blocks BEFORE cleanup and clean-rejects. All 5 crash shapes now rc=1 clean-reject, no artifact. Targeted mitigation for the demonstrated crash class (documented in-code); real-source infinite loops now reject pre-cleanup (MID-083) instead of post-cleanup (MID-079) — same reject outcome. |
| N-1 | LOW | Middle-end header exemption still matches any `<dir>/include/inet/{core,tree,intrinsics}.hpp` (weaker than the frontend's canonical-prefix convention) | Known limitation, documented. Mitigations verified by auditor: Phase 1 driver diagnoses the same poison (canonical matching); called poison fails loudly at LOOM-BE-030; no wrong-code possible. |
| N-2 | LOW | MID-040 counts static sites, not dynamic executions: one io_start site called twice (non-recursive) passes all checks | Known limitation, documented. Runtime-benign under implicit IO threading (auditor verified end-to-end); spec-letter gap vs §6.3 item 3 — needs a dynamic-analysis design decision, not a patch. |
| N-4 | LOW | Verifier does not cross-check node `InputWires` against wire `Consumer` annotations | Known limitation (pre-existing hardening gap); the emitter re-derives from node inputs and catches semantic errors loudly (BE-021). |
| N-5 | LOW | No ctest fixture for the new LOOM-VER-120 rule | **Fixed**: Test 16 added to `netir_verifier_test.cpp` (Branch-node fixture must reject with LOOM-VER-120; auditor confirmed the fixture genuinely regress-protects the rule). |
| N-6 | cosmetic | ROADMAP Phase 3 row still said "5/5" | **Fixed**: row updated to 7/7 (later 8/8, see Stage B below). |

### Watchdog round 2b (focused re-review of N-3/N-5/N-6 fixes) — verdict PASS

Report: `artifacts/orchestration/reviews/stageA-watchdog-round2b.md`. All five
crash shapes clean-reject (LOOM-MID-083, rc=1, no artifact); the auditor ran an
extensive over-rejection hunt (do-while(false), dead loops, cleanup-eliminated
loops positive control, hand-crafted 2-block cycles) and found **no
pass→reject regression**; phase-2 per-file sets AND diagnostic census identical
(28×MID-021, 9×MID-011, 5×MID-079, 2×MID-020, 1×MID-010); phase-3 7/7.

### Stage B — bounded item executed: LOOM-BE-014 (f64 entry args)

The Stage B feasibility map (`artifacts/orchestration/reviews/stageB-feasibility-map.md`)
classified the remaining Phase 2B/3 scope into (a) bounded, (b) architecture-decision,
(c) user-spec-decision, (d) impossible-under-pin. Exactly one item was cleanly
executable this session without an architecture or spec decision:

- **LOOM-BE-014 f64 entry args — IMPLEMENTED.** `emitMainWrapper` now
  materializes a boxed f64 entry arg from its 64-bit IEEE pattern via a
  `vi:f64:from_bits(lo, hi)` merge tree (same pattern as Const-F64 emission;
  mirrors upstream `construct_f64s`). New differential test
  `tests/ir_lowering/phase3/f64_args.cpp` (multi-use f64 entry arg → fork δ on
  an entry arg + f64→u32 conversion). Phase 3 corpus is now **8/8 PASS**.
- **Watchdog round 3 (focused re-review of BE-014) — verdict PASS.**
  Report: `artifacts/orchestration/reviews/stageA-watchdog-round3.md`.
  Auditor verified the from_bits port order against the pinned runtime source
  (`ivm/src/system.rs` construct_f64s, `util/src/arithmetic.rs` registration)
  and ran **14/14 adversarial f64-entry-arg differentials byte-identical to
  native** (sign bit, nonzero low half proving lo placement, denormal, -0.0,
  NaN variants, ±inf, multi-arg slot ordering, f64 arg + f64 return together,
  wire linearity), plus zero regression on all 7 pre-existing wrappers
  (byte-identical emissions) and full 64-bit hex CLI parsing.
- **R3-1 (LOW, found in round 3) — FIXED.** `ivy_emitter_main.cpp` never
  checked `strtoull`'s errno, so >64-bit entry args were silently clamped to
  ULLONG_MAX — loud for n32/bool/f32 params (LOOM-BE-065) but silent for f64
  params (any 64-bit pattern valid by design). Fix: `errno == ERANGE` now
  exits rc=2 with "out of 64-bit range". Verified: clamp probes fail rc=2,
  boundary 0xFFFFFFFFFFFFFFFF emits rc=0, corpus 8/8, ctest 10/10.
  Round-3b confirm: see `artifacts/orchestration/reviews/stageA-watchdog-round3.md`.

### Stage B remainder — escalated per kickoff hard blockers (not silently deferred)

- **(b) architecture-decision** (designs absent from docs/): control-flow
  region structuring + phi + select (LOOM-MID-079/077; est. 800-1500+ lines;
  the `ivm:branch` guarded-branch pattern appears in no doc), full IR-level
  RefToWirePair (LOOM-MID-011/021; architecture §2/§5.2 pointer-reject ordering
  contradicts §5.3), aggregates/unique_ptr/variant/array (LOOM-MID-011/020/021),
  range_for, io_read_* (LOOM-BE-022), IoToken params/returns/call-args
  (LOOM-BE-033; implicit IO threading — decision #2 — tensions with
  architecture §6 inv. 4 / spec §6.3 explicit-token letter), multi-result calls
  (LOOM-BE-034 middle-end production limit). Each needs a design-review ticket
  with user approval before implementation.
- **(c) user spec decisions required**: fmuladd → mandated `-ffp-contract=off`
  flag change (LOOM-MID-027; no fma primitive exists at the pin); i64/u64
  software-pair support (LOOM-MID-010; scalar-mapping §5 "only if separately
  approved"); the zero-extended storage letter vs scalar-mapping §4 (decision
  #1, carried); f64 bitcasts (blocked on the i64 mapping decision — the pin
  HAS `vi:f64:to_bits` returning (u32,u32)).
- **(d) impossible under the pin / PD-1**: exit-code propagation (LOOM-BE-064;
  no IVM return channel), exact fma, pointer casts, native i64.
- **(a) bounded items not executed this session** (ready tickets with
  estimates): LOOM-BE-031 name-alphabet relaxation (~20-40 lines; needs an
  escaping policy for LLVM suffix names), unordered/ONE fcmp De Morgan chains
  (LOOM-MID-071; needs differential validation), LOOM-BE-034 emitter delta
  alone (end-to-end blocked on the (b) items).

### Stage C — Phase 4 assessment (entry gate not met; exploratory evidence only)

The roadmap Phase 4 entry gate requires user acceptance of the Phase 3 review
(pending — this handoff). Exploratory evidence only, **not** Phase 4
completion: parallel smoke `artifacts/phase-3/stageA-fixes/parallel-smoke.log`
— the then-7-test corpus byte-identical stdout at IVM workers 0/1/2/4, rc=0,
balanced memory at every worker count. Not done (Phase 4 scope, blocked on the
entry gate and on Stage B (b) items for a meaningful corpus): benchmarks,
frozen idiomatic-Vine baseline equivalence review, curated-cleanup ablations,
sanitizer stress matrix, pre-registered claim rules.

### Final verification state (2026-12-28, all executed; logs cited)

| Check | Result | Log |
|---|---|---|
| `scripts/build.sh build-w1` | exit 0, 0 warnings | `artifacts/phase-3/stageA-fixes/build5.log` |
| ctest | 10/10 passed (incl. new Test 16) | verify logs + auditor re-runs |
| Phase 2 corpus | 13 PASS / 16 clean-reject / 0 crashes; per-file sets + diagnostic census identical across all post-fix runs | `artifacts/phase-3/stageB-f64args/phase2/`, auditor round-2b re-runs |
| Phase 3 differential corpus | **8/8 PASS, exit 0** — byte-exact vs native clang++ -O3, IVM rc=0, Allocated==Freed, emitter+IVM determinism, vine pin + IVM provenance verified before every run | `artifacts/phase-3/stageB-final/`, `artifacts/phase-3/stageB-f64args/` |
| F-1 adversarial repro | byte-identical post-fix, balanced 784/784 | `artifacts/phase-3/stageA-fixes/repro2/` |
| N-3 crash shapes | 5/5 clean-reject LOOM-MID-083, rc=1, no artifact | auditor round-2b probes |
| R3-1 clamp probes | out-of-range args rc=2; max u64 rc=0 | this addendum + auditor round-3b |
| Git hygiene | HEAD `2ef39b5` unchanged; index clean; single worktree; zero commits by agents | verified repeatedly incl. by auditors |

---

## Stage A closeout addendum (2026-12-28, campaign kickoff session)

Base: user commit `5d9caa2`. Scope: close the remaining Stage A audit items (N-1, N-2, N-4, BE-031, unordered fcmp chains), apply the user-approved spec/doc updates, wire the corpora into ctest. All work UNCOMMITTED pending user review. Raw probe artifacts: `artifacts/phase-3/stageA-closeout/`.

### Closed audit items (each with executed evidence)

| Item | Fix | Evidence |
|---|---|---|
| N-1 header exemption residual | `isInLoomPublicHeader` now canonicalizes debug paths (`real_path`) and prefix-compares against `<LOOM_INCLUDE_DIR>/inet`, mirroring the frontend convention (`LoomNamespaceUtils.h`); `LOOM_INCLUDE_DIR` defined for `loom-middleend-llvm` | poisoned `proj/include/inet/tree.hpp` probe now clean-rejects rc=1 `[LOOM-MID-077]` located inside the poisoned header (was rc=0, zero diagnostics); canonical-header corpus behavior unchanged (phase-2 gate per-file identical) |
| N-2 static-vs-dynamic IO-root counting | `runSingleIORootCheck` Step 2b: per-entry dynamic-execution counting — ≥2 distinct in-graph call sites of an io_start-reachable function, loop-body call sites, and call cycles among io_start-reachable functions all clean-reject **LOOM-MID-043** | the reviewer's round2-f4c2 repro (one static io_start site executed twice via repeated calls) now rejects rc=1 MID-043 — previously it passed the entire pipeline; corpus unaffected (gate identical) |
| N-4 verifier annotation gap | new `checkWireNodeConsistency` rule (**LOOM-VER-070..075**) cross-checks node InputWires/OutputWires against wire Producer/Consumer annotations at node-id level (port-index conventions differ per node kind, so indices are not compared); `checkZeroUseValues` no longer double-counts consistent annotations | Test 17 fixtures (both disagreement directions) in `netir_verifier_test.cpp`; all corpus netir remain VALID — the rule is consistent with real middle-end output |
| BE-031 name alphabet | `validNetName` replaced by `ivySafeName`: pass-through for the pinned lexer alphabet (ASCII subset `[A-Za-z0-9_:]` of the `:`-separated XID_continue segments, `ivy/src/text/lexer.rs:68-80`), deterministic injective `_xHH_` byte-encoding otherwise (`.` is NOT lexable, so LLVM `.llvm.<hash>` suffixes must be encoded, not merely allowed) | dotted-name probe (`_Z12phase3_entryddd.llvm.9f2a1c`) emits sanitized, parses and runs on the pinned IVM rc=0 with output identical to the unsanitized base, balanced 880/880 |
| Unordered fcmp chains | exact De Morgan lowering for ULT/ULE/UGT/UGE/UNE/UNO/ONE/UEQ/ORD over the ordered `vi:f32:*`/`vi:f64:*` primitives, as deferred `GetWireFor` chains (Phase A skips the chain predicates; FCMP_FALSE/TRUE remain clean-rejected) | new `tests/ir_lowering/phase3/fcmp_unordered.cpp` differential test PASSES byte-exact vs native (NaN produced at runtime as `z/z`, z=0.0; pinned `vi:f64:div` is plain IEEE `a/b`); post-cleanup census from this one source: ult×3, ule×1, ugt×1, uge×3, une×3, uno×1, ord×1 (instcombine folds `x==x`→ord, its negation→uno); ONE/UEQ (source-unreachable) validated by a hand-crafted-.ll predicate-swap probe: IVM output `00 01 01 00` = the IEEE truth table, verifier VALID, balanced 1520/1520 |

### Approved spec/doc updates applied (user-approved 2026-12-28)

- spec §2 item 5: `-ffp-contract=off` normative — consolidated driver, `scripts/emit_ir.py`, and the native `clang++ -O3` differential oracle all pass it; explicit `std::fma` remains cleanly rejected (no fma primitive at the pin).
- spec §3.1 + `scalar-mapping.md` §6 addendum: canonical **zero-extended** narrow-integer storage letter (sign-extension mandatory before signed ops, masking after sext to narrow targets), superseding the scalar-mapping §4 letter; matches the implementation (feasibility-map item X drift removed).
- arch §2/§5.2/§5.3: canonical pass order locked everywhere — degenerate-CFG scan → curated cleanup → AllowedIRCheck → SingleIORootCheck → RefToWirePair → LinearizeSSA → NetIRVerifier → backend — plus an honest v1 reachability note for §5.3 (surviving `T&` are clean-rejected MID-060; the full transformation is a Phase 2B design item that must be scoped together with the §5.2 pointer rejection).
- arch §5.5: n-ary δ → balanced binary dup expansion recorded (v1 NetIR carries one n-ary Dup node per multi-use value; `IvyEmitter::emitDupTree` builds the balanced binary tree at emission, depth ⌈log₂ n⌉; contrast with Vine's linear chains, cited to pin source).
- arch §5.9 (new): `ivm:branch` + continuation-passing lowering recorded from the pinned Vine checkout with file:line citations (ext rule `common.rs:57-66`, Branches materialization `program.rs:256-264`, Vine lowering chain `condition.rs`/`emitter.rs`/`template.rs`/`backend.rs:202-218`, runtime grafting `graft.rs:127-160`); marked as the mechanism Phase 2B region structuring MUST use per §5.8.
- spec §1/§9, arch §8, roadmap PD-1 record: **PD-1 amendment** (user-approved 2026-12-28) — stages A–C remain strictly pure nets on the pinned IVM; starting with the Phase 5 AOT stage, native codegen from verified NetIR is authorized subject to a separate design record and differential verification at that stage's gate.
- `scripts/run_phase3_corpus.py`: `LOOM_VINE_DIR` resolution (env override → `third_party/vine` when promoted → `artifacts/phase-0/T-002/vine` fallback; exact pin hash checked every run) + `LOOM_IVM` override; verified empirically in both directions.

### ctest wiring

- **phase2-corpus**: expectation-gated runner — `tests/ir_lowering/phase2-expectations.json` locks the documented steady state (13 pass / 16 clean-reject, with expected diagnostic codes); any deviation (new pass, new reject, changed code, crash, emit failure) fails the gate.
- **phase3-corpus**: the full differential runner (now 9 tests including `fcmp_unordered`).
- ctest total: **12/12 passed** (10 pre-existing + the two corpus gates).

### Final verification state (this session, all executed)

| Check | Result |
|---|---|
| `scripts/build.sh build-w1` | exit 0, **0 warnings** |
| ctest | **12/12 passed** |
| Phase 2 corpus gate | PASS — per-file status + diagnostic codes identical to the recorded pre-change baseline |
| Phase 3 differential corpus | **9/9 PASS**, byte-exact vs native `clang++ -O3 -ffp-contract=off`, IVM rc=0, Allocated==Freed, deterministic, pin + IVM provenance verified before every run |
| N-2 repro (helper called twice) | clean-reject LOOM-MID-043, rc=1 |
| N-1 poisoned-header probe | clean-reject rc=1, diagnostic located inside the poisoned header |
| ONE/UEQ predicate-swap probe | IVM `00 01 01 00` = IEEE truth table, verifier VALID, balanced 1520/1520 |
| BE-031 dotted-name probe | sanitized emission parses + runs on pinned IVM, output identical to base, balanced 880/880 |
| Pinned Release builds (preflight) | `ivm` + `vine` compiler built `--release` from `cf0c3258`, both execute (`ivm 0.0.0` / `vine 0.0.0`) |
| Git hygiene | HEAD `5d9caa2` unchanged; `git diff --cached` empty; single worktree; zero commits by agents |

### Watchdog combined-diff audit, round 1 (2026-12-28) — FAIL → fixes → re-verified

Report: `artifacts/orchestration/reviews/stageA-closeout-watchdog.md` (probes preserved in `artifacts/orchestration/reviews/wd-stageA-probes/`). Verdict FAIL: 1 HIGH, 2 MEDIUM, 6 LOW. Every end-to-end claim reproduced exactly under independent re-execution (build, ctest 12/12, both corpora, fcmp chain semantics three-way vs native and an independent IEEE truth table, ivySafeName injectivity over a 19,166-name model, doc citations exact against the pin). Findings and dispositions:

| Finding | Disposition |
|---|---|
| HIGH-1: Step 2b never examined the io_start site itself — io_start inside a loop body passed (masked today only by MID-079; live hole once Phase 2B lands control flow) | **FIXED**: new check (d) loop-checks every evaluated io_start site (LOOM-MID-043). Reviewer's two reproducers (`n2_loop_helper`, `n2_loop_entry`) now reject MID-043 (verified). Phase 1 LOOM-EFF-005 remains the source-level layer. |
| MEDIUM-1: expectation gate ignored corpus files missing from the JSON (latent; fires when a file is added) | **FIXED**: full-corpus mode is fail-closed both directions (unlisted file, stale JSON entry); explicit-file invocations are probe mode (legacy). Copy-rig repro (unlisted `zz_unlisted.cpp`) now exits 1 `EXPECTATION GATE: FAIL` (verified). |
| MEDIUM-2: N-1 exemption trusts debug-path strings (spoofable by hand-crafted .ll); relative-path verdicts were cwd-dependent | **PARTIALLY FIXED / documented**: relative path claims are now never exempt (fail-closed, cwd-independent — verified identical verdict from two cwds on the reviewer's `n1_relative.ll`); absolute-path spoofing of hand-crafted .ll remains a documented trust-model limitation (narrowed vs the old component match; end-to-end pipeline unaffected; exempt functions still cannot be called, emitter LOOM-BE-030). Comment wording corrected (no longer overclaims). |
| LOW-1: mutually-exclusive call shapes over-rejected by 2b(a) | **Accepted conservatism, documented** in the Step 2b comment (path-sensitive exemption deferred to Phase 2B structuring; spec §6.3 mandates conservative checking). |
| LOW-2: chain NOT results typed n32 instead of boolean (`returns u32` for bool functions) | **FIXED**: NOT results retyped to `NetType::boolean()`; reviewer's `boolret_chain` probe now serializes `returns bool` (verified). |
| LOW-3: VER-070..075 deliberately blind to port indices | **Documented** (deliberate; emitter never reads PortIndex; node-id-level rules catch the real disagreement class). |
| LOW-4: checkZeroUseValues double-count fix changes no outcome | **Kept, recorded honestly** as cosmetic; the real N-4 fix is VER-070..075. |
| LOW-5: spec §2 item 5 cited LOOM-STD-001 for std::fma; observed rejection is LOOM-MID-027 | **FIXED**: spec text corrected to the IR-level LOOM-MID-027 mechanism. |
| LOW-6: "Phase 5" vs "Stage D" labels never equated | **FIXED**: spec §1, arch §8, roadmap now read "Phase 5 AOT stage (campaign Stage D)". |
| INFO (pre-existing, NOT from this diff): i1 bool `&`/`|` + bool return emits netir its own verifier rejects (VER-090 `u1`) | **Escalated, not fixed this session** (out of Stage A scope; fail-closed — the inline verifier catches it, rc=1, no artifact). Recorded in STATE.md for a separate ticket. |

Post-fix re-verification (all executed, logs in `artifacts/phase-3/stageA-closeout/final/`): build exit 0 / 0 warnings (`build2.log`); ctest **12/12** (`ctest2.log`); phase-2 expectation gate PASS with per-file status identical to baseline (`phase2b.log`); phase-3 **9/9** byte-exact (`phase3b.log`); HIGH-1/MEDIUM-1/MEDIUM-2b/LOW-2 reproducers re-run against the fixes (results above). A Watchdog re-audit of the fixes was requested (round 2).

### Watchdog rounds 2–3 (2026-12-28) — PASS, gate satisfied

- **Round 2: PASS** (`artifacts/orchestration/reviews/stageA-closeout-watchdog-round2.md`) — all round-1 findings verified fixed or acceptably disposed by independent re-execution; no new issues from the fixes. Two non-blocking LOWs remained (probe-mode masquerade sharp edge; check-(d) comment overstatement).
- **Hardening applied:** gate now ACTIVE on every invocation whenever the expectations JSON exists (explicit `--probe` flag required to disable it — masquerade closed); check-(d) comment corrected (the LOOM-EFF-005 lane is not in the emit_ir.py path; check (d) is the operative layer for real-source .ll too). Verified: explicit all-29 list without flag gates PASS; explicit list with unlisted file without flag → EXPECT-FAIL exit 1; with `--probe` → probe mode.
- **Round 3: PASS** (`artifacts/orchestration/reviews/stageA-closeout-watchdog-round3.md`) — both LOWs verified closed; diff-of-diffs confirms only the runner flag logic + one comment changed since round 2. **Audit chain: R1 FAIL → fixes → R2 PASS → R3 PASS. Stage A gate satisfied.** Two informational wording nits recorded (non-blocking, not fixed to preserve the audited diff).

Not done this session (honest record): libc++ remains untested (carried R2-8c); N-3/N-5 were already closed before `5d9caa2`; the pre-existing VER-090 `u1` issue and the stale early table in `docs/evidence/phase-2/phase-2-summary.md` (lines ~88-101, pre-existing) are escalated not fixed; Stage B/C/D/E not started (session scope: Stage A gate stop).

---

## Stage B Core 2 Increment 2 addendum (2026-12-29) — S1-S4 structuring producer

Base: user commit `6960fad` + uncommitted Core 2 bounded-infra diff. Scope: hand-crafted `ivm:branch` runtime smoke + middle-end S1-S4 structuring producer (acyclic if/else diamonds → NetIR Branch nodes) + differential tests. All work UNCOMMITTED pending user review. Raw logs: `artifacts/phase-3/core2-inc2/`.

### Delivered

**Step 1 — Hand-crafted smoke tests (ALL PASS):** `artifacts/phase-3/core2-inc2/smoke/run_smoke.py` validates the Branch consumption infrastructure end-to-end: polarity (cond=0→SubNets[0]=else, cond=1→SubNets[1]=then), f64 live-in/live-out across Branch (balanced 304/304, 368/368), print_char inside IO Branch arms (balanced 224/224), and laziness (diverging untaken arm never evaluated, terminates normally, balanced 176/176).

**Step 2 — S1-S4 producer:** `FunctionStructurer` in `src/middleend/MiddleEndPipeline.cpp` (+1916/−520 lines):
- S1: DominatorTree/PostDominatorTree diamond discovery; nested diamonds recurse; both-return diamonds handle early returns
- S2: `<parent>.region<N>` arm sub-nets; ParamTypes=live-in union, ReturnTypes=merge phis or function returns
- S3: Branch nodes with `SubNets=[else,then]` (Vine swap); phi merges as Branch output wires
- S4: Per-arm δ/ε ownership (dead-on-arm live-ins erased with ε inside the arm)
- IO threading: io_start/io_finish marker nodes define arm IO portals; asymmetric promotion (pure arm → HasIO=true); parent drops own io_start/io_finish when IO is inside arms
- Clean rejection (LOOM-MID-079): loops, switch (when it survives cleanup), recursion, irreducible CFGs, mixed IO (IO both inside+outside arms)
- Shared `NetFuncBuilder` refactor: flat single-BB output verified byte-identical

**Step 3 — Differential tests:** 11 new phase3 tests (`diamond_{phi,nested,ioarms,asym,earlyret,elseif,f64,laziness,narrow,nested_io,purecall}.cpp`). Phase 3 corpus: **24/24 PASS** (13 pre-existing + 11 new), byte-exact vs native clang++ -O3 -ffp-contract=off, balanced, deterministic. Phase 2: `io_guarded_arms.cpp` expectation updated reject→pass (legitimate: curated cleanup normalizes its 2-case switch to a diamond; Watchdog mirror-tested all 3 functions at execution level).

### Verification (all executed 2026-12-29; logs in `artifacts/phase-3/core2-inc2/final/`)

| Check | Result |
|---|---|
| `scripts/build.sh build-w1` | exit 0, 0 warnings |
| ctest | 12/12 passed |
| Phase 2 expectation gate | 29/29 PASS |
| Phase 3 differential corpus | 24/24 PASS, byte-exact, balanced, deterministic |
| Smoke tests | ALL PASS (polarity, f64, IO arms, laziness) |
| Watchdog audit | **PASS** — `artifacts/orchestration/reviews/core2-inc2-watchdog.md`; ~70 adversarial differential executions, no CRITICAL/HIGH findings |

### Known limitations (honest record)

1. **IO both inside and outside branch arms in one region** clean-rejects LOOM-MID-079 — the emitter's IO context cannot continue past an IO-arm Branch. IO must be fully inside arms or fully outside.
2. **Phase 3 manifest tests one arg combination per test** — the checked-in gate doesn't exercise every arm. The Watchdog ran the full 36-run cross-product separately (all pass), but multi-arg manifest support is a follow-up.
3. **Loops, multi-way switch, recursion, safe-select lowering** remain clean-rejected — future increments.
4. **`io_guarded_arms.cpp`** pass has no checked-in phase-3 execution oracle (Phase 2 gate verifies pipeline only).

---

## Stage B Core 2 Increment 3 addendum (2026-12-29) — Mixed IO, Loops, Recursion, Switch & Safe-Select

Base: user commit `27fc25c` (Core 2 Inc 2). Scope: close Inc 2 carry-overs (multi-arg manifest, io_guarded_arms promotion, mixed-IO limitation, MID-043 negative test) + implement natural loops, direct/mutual recursion, multi-way switch, safe select, short-circuit laziness, verifier extensions, and comprehensive differential/negative tests. All work UNCOMMITTED pending user review. Raw logs: `artifacts/phase-3/core2-inc3/`.

### Delivered

**Step 1 — Carry-over closeout:**
1. **Multi-argset manifest schema** (Watchdog Finding 2): `args_cpp`/`args_ivy` replaced by `argsets` array; all 24 existing entries migrated; 11 diamond tests got both-arm argsets. Runner iterates all argsets per test.
2. **io_guarded_arms promoted** (Watchdog Finding 3): 3 new phase-3 test files (print/ternary/switch variants) with both-condition argsets. Empty output on unselected arm IS the guarded-evaluation oracle.
3. **Mixed-IO limitation lifted**: IO both inside and outside branch arms in one region now lowers cleanly (e.g. `print('['); if(c) print('1'); else print('0'); print(']')`). Middle-end keeps own io_start/io_finish when IO is both inside+outside arms; emitter uses IOContinuation redirect map for token chain continuity across Branch nodes. 4 new differential tests.
4. **MID-043 negative test**: `io_start_in_arm_reject.cpp` verified firing (LOOM-MID-079). Promoted pure sibling arms stay pass-through only.

**Step 2 — Control flow:**
1. **Natural loops** (`for`/`while`/`do-while`, nested, break/continue, sequential): recursive sub-nets `<parent>.loop<N>` with lazy `ivm:graft` self-calls. Loop-carried phi state, narrow i8/i16 accumulators (zext invariant preserved), f64 loop-carried values (vi:f64:fork/drop), IO before/inside/after loops. MID-083 refined (legitimate loops pass, degenerate crash shapes still reject). 9 new differential tests.
2. **Direct & mutual recursion**: lazy unfolding global net references via `ivm:graft`. fib/fact/GCD/mutual even-odd all byte-exact. Guarded infinite recursion stays lazy. 6 new differential tests.
3. **Multi-way switch**: chained binary branch lowering (N icmp+branch pairs reusing S1-S4 diamond structuring). Dense/sparse/default-only/IO-arms all byte-exact. Switch inside loop bodies clean-rejects (known limitation). 4 new differential tests.
4. **Safe select**: integer/bool selects with pure/non-trapping/terminating operands lower eagerly as bit-select arithmetic. Float selects and selects over phi/call/div clean-reject. 2 new tests.
5. **Short-circuit &&/|| and ternary ?: laziness**: verified with trapping/diverging/effectful RHS. 4 new laziness tests.
6. **Verifier extensions**: VER-140/141/142 (Call well-formedness), VER-150/151/152 (IoToken conservation, Branch-arm-never-callee, no io_start under self-recursion). 10 new corrupted-IR fixtures (tests 30-39).

**Step 3 — Negative tests**: 5 files wired into automated gate (`scripts/run_phase3_negative.py` + ctest target `phase3-negative`): irreducible cycle → MID-079, io_start in loop → MID-043, degenerate self-loops → MID-083, io_start in arm → MID-079, unsafe select → MID-024.

### Watchdog audit chain

- **Round 1** (`core2-inc3-watchdog.md`): NEEDS WORK — 4 findings, all fail-closed, no silent miscompile. F1: token-phi cycle false rejection (real bug). F2: switch-in-loop comment overclaim. F3: IOContinuation hardening gap (hand-crafted .netir only, out of scope). F4: negative tests not gated.
- **Fixes**: F1 fixed (order-independent token-flow dataflow replacing defer-until-classified fixpoint); F2 fixed (comment corrected); F4 fixed (negative gate + ctest target); F3 documented as out-of-scope.
- **Round 2** (`core2-inc3-watchdog-round2.md`): **PASS** — all findings verified fixed by independent re-execution; regression byte-identical across all 55 shared phase-3 tests and 29 phase-2 tests; git hygiene clean.

### Verification (all executed 2026-12-29; logs in `artifacts/phase-3/core2-inc3/`)

| Check | Result |
|---|---|
| `scripts/build.sh build-w1` | exit 0, 0 warnings |
| ctest | **13/13** (12 existing + new phase3-negative) |
| Phase 2 expectation gate | **29/29 PASS** (zero changes to expectations) |
| Phase 3 differential corpus | **56/56 PASS, 120/120 argsets** (24 pre-existing + 32 new) |
| Phase 3 negative gate | **5/5 PASS** (all clean-reject rc=1, correct diagnostic, no artifact) |
| Watchdog | **PASS** (round 2) |

### Known limitations (honest record)

1. **Switch inside loop bodies** clean-rejects LOOM-MID-079 (loop-ctx walk lacks the non-loop path's merge escape).
2. **Combined break+continue in one loop** clean-rejects (asymmetric exit bypassing latch merge).
3. **Returns/io_finish inside loop bodies**, multi-exit-target loops, exit-less infinite loops clean-reject.
4. **Float-typed selects** clean-reject LOOM-MID-077; selects over phi/call/div results clean-reject LOOM-MID-024.
5. **IOContinuation hardening gap** (Watchdog F3): hand-mutated .netir with out-of-order token chain can pass verifier+emitter with declared chain disagreeing with emitted runtime chain. Fail-closed for all real-source paths; runtime linearity preserved by construction. Out of scope for this increment.
6. **IO-callee calls mid-chain in threaded regions** still clean-reject LOOM-BE-021 (pre-existing).

---

## Stage B Core 3 addendum (2026-12-29) — Full RefToWirePair: T& → (in,out) wire pairs

Base: user commit `e0ac33f` (Core 2 Inc 3). Scope: full IR-level RefToWirePair transformation (architecture §5.3 steps 1-3) — surviving exclusive `T&` params become `(in, out)` wire pairs, `const T&` params become read-only borrows with zero output wire, call sites are updated, and ref-passing allocas are promoted to SSA. All work UNCOMMITTED pending user review. Raw logs: `artifacts/phase-3/core3/`.

### Delivered

**New file `src/middleend/RefToWirePair.{h,cpp}`** (~700 lines, modular per the kickoff modularity requirement — NOT in MiddleEndPipeline.cpp):
- `computeRefInterfacePointers`: identifies pointer-typed LLVM values that are part of side-table-declared reference interfaces (ref param Arguments, their loads/stores, caller-side ref-passing allocas). Used to scope AllowedIRCheck's raw-pointer rejection (architecture §5.2: "the pointer rejection in this check must be scoped together with RefToWirePair").
- `runRefToWirePairTransform`: the full LLVM IR transformation. For each function with surviving ref params (identified via side-table RefKind + IR ptr params):
  - **Callee**: ptr param → value param of pointee type (inferred from load/store instructions); loads → param uses; stores → tracked out value; each `ret` returns a struct `{orig_ret, out...}` (or bare out type for single-out void-return).
  - **Caller**: ptr call arg (alloca) → load of current value; call result struct → extractvalue + store-back; mem2reg promotes the alloca to SSA.
  - **const T&**: value param, no output wire; stores clean-reject (LOOM-MID-061).
  - Post-transform: fail-closed pointer-freedom check on affected functions only (LOOM-MID-064); LLVM IR verification.

**Pipeline changes** (`MiddleEndPipeline.cpp`):
- `g_RefInterfacePointers` file-scope set: populated after cleanup, consumed by `checkInstruction` (skips MID-021) and `runAllowedIRCheck` argument loop (skips MID-011) and the final type check in `checkInstruction`. Cleared after the transform.
- `runRefToWirePairTransform` called at Step 4 (locked position, after the existing metadata-validation `runRefToWirePair`).
- Middle-end lowering extended for RefToWirePair output shapes: `isRTWPReturnStruct` (flat scalar struct detection), `phaseANode` handles ExtractValueInst (resolves to Call node output wire via `ExtractValueMap`), InsertValueInst (skipped, traced at ReturnInst), struct-returning CallInst (records field types in `CallStructFieldTypes`); `assignOutputWires` creates N output wires for struct-returning Call nodes; `GetWireFor` resolves ExtractValueInst; `connectOperands` traces insertvalue chains at ReturnInst to wire individual fields.

**Increment 1 scope** (clean-reject diagnostics for future increments):
- Scalar pointee types only (aggregate pointees clean-reject, Core 4)
- Single-BB callee bodies (multi-BB clean-reject LOOM-MID-065)
- At most one store per exclusive ref param (LOOM-MID-062 otherwise)
- Caller ref args must be allocas (reference forwarding clean-reject LOOM-MID-063)
- const T& stores clean-reject (LOOM-MID-061)

### Phase 2 expectation changes (2 files flipped, zero weakened)
- `references_exclusive.cpp`: reject/MID-011 → **pass** (exclusive T& now lowers)
- `references_readonly.cpp`: reject/MID-011 → **pass** (const T& now lowers)
- All other 27 files unchanged (same pass/reject status, same diagnostic codes).

### New Phase 3 differential tests (5 files, corpus 56→61)
- `ref_mutation.cpp`: T& in-place mutation across noinline boundary (i32)
- `ref_swap.cpp`: `void swap(int&, int&)` — multi-ref params, multi-result call
- `ref_const.cpp`: const T& read-only borrows, two borrows of same object, caller-side δ
- `ref_writeonly.cpp`: write-only T& (in wire erased with ε, zero spurious δ) + out param with separate return value
- `ref_chain.cpp`: sequential chained T& calls, narrow i8 ref (zext invariant), f64 ref (vi:f64:fork/drop)

### Verification (all executed 2026-12-29; logs in `artifacts/phase-3/core3/final/`)
| Check | Result |
|---|---|
| `scripts/build.sh build-w1` | exit 0, 0 warnings |
| ctest | **13/13** |
| Phase 2 expectation gate | **29/29 PASS** (2 legitimate flips, 27 unchanged) |
| Phase 3 differential corpus | **61/61 PASS, 131/131 argsets** (was 56/56, 120/120) |
| Phase 3 negative gate | **5/5 PASS** |

### Design decisions
1. **LLVM IR-level transformation** (not net-lowering-level): matches architecture §5.3's description of RefToWirePair as a separate pass. The transformation produces struct returns + extractvalue/insertvalue, which the middle-end lowering handles by "seeing through" them to individual wires.
2. **`inet::out<T>` NOT implemented**: not specified in `docs/00_LANGUAGE_SPEC.md` and not present in `include/inet/`. Per the kickoff's own condition ("only if specified in the spec"), it requires a spec §10 change first. Write-only `T&` IS covered by spec §5.1's exclusive-`T&` `(in,out)` contract — the write-only case naturally erases the `in` wire with ε (zero spurious δ, no dummy value).
3. **AllowedIRCheck scoping preserves existing expectations**: functions whose ref-param analysis fails (aggregate pointees, unused params, reference forwarding) are silently skipped — their pointers are NOT exempted, so AllowedIRCheck rejects them with its original diagnostics. Zero weakened phase-2 entries.
4. **BE-033 (IoToken params) assessed, not implemented**: explicit IoToken params across call boundaries conflict with the Core 1 implicit IO-threading model (VER-123 forbids token wires on Call nodes). Requires a spec-level interface model decision. Keep fail-closed.
5. **BE-034 (multi-result calls) partially delivered**: struct-returning calls from RefToWirePair now lower to multi-output Call nodes end-to-end. The emitter's `buildTree(ResultWires)` and verifier's VER-141/142 already supported N-output calls (loop sub-nets used them).

### Known limitations (honest record)
1. **Multi-BB callees with ref params** clean-reject (LOOM-MID-065) — path-sensitive out-value tracking across BBs is a future increment.
2. **Reference forwarding** (ref param passed directly as ref arg) clean-rejects — cross-function pointee type inference needed.
3. **Multiple stores to one ref param** clean-reject (LOOM-MID-062).
4. **Aggregate pointees** (struct/array/variant/unique_ptr refs) clean-reject — Core 4 scope.
5. **Unused ref params** (no load/store through the pointer) clean-reject (LOOM-MID-066) — pointee type cannot be inferred from IR alone.
6. **Ref params threaded across branch arms/loops/recursion** not yet supported — the structurer's live-in/live-out computation doesn't consult the side table for ref kinds.
7. **BE-033 explicit IoToken params** not implemented (spec-level decision needed).
8. **io_read_* out-params** (BE-022) still blocked — needs both RefToWirePair for the intrinsic's out-param and BE-033 for the IoToken param.

---

## Core 3 Watchdog round 1 + fixes (2026-12-30)

**Round 1 verdict: FAIL** — full report: `artifacts/orchestration/reviews/core3-watchdog-round1.md`. The auditor found 2 CRITICAL silent miscompiles, 1 HIGH, 2 MEDIUM, 6 LOW. All gates were green but insufficient — only differential execution against native C++ caught the miscompiles.

### Findings and fixes

| ID | Sev | Finding | Fix | Verification |
|---|---|---|---|---|
| CRITICAL-1 | CRITICAL | Load-after-store through a ref param silently used the pre-call in-value (every load replaced by VMap[Arg], stores never updated what loads observe). Proven: `f(a,b){a=1;b=2;return a+b;}` → Loom 12 vs native 3. | `CurrentValue[Arg]` map tracks the current value per ref param, updated on each store, read on each load. Loads before any store read the in-value; loads after a store read the stored value. | `ref_storeload.cpp` regression test byte-exact vs native (`03 01 02 0a`); auditor's probe re-run byte-exact |
| CRITICAL-2 | CRITICAL | Aliased exclusive refs `f(v,v)` silently miscompiled (store-backs in param order ≠ callee store order). Proven: `h(v,v,x,y){b=y;a=x;}` → Loom v=9 vs native v=5. The spec §5.2 alias lane exists but is not wired into emit_ir.py. | `transformCallSite` detects multiple ref args stripping to the same alloca with ≥1 exclusive → clean-reject LOOM-MID-067. Two read-only refs remain allowed (spec §5.2 row 3). | `ref_alias_reject.cpp` negative test (wired into run_phase3_negative.py); auditor's probe clean-rejects |
| HIGH-1 | HIGH | All-constant multi-value return structs: IRBuilder's constant folder collapsed the insertvalue chain, ReturnInst tracing found 0 fields → malformed NetIR caught only by verifier (VER-141), false-rejecting in-scope code. | Use `InsertValueInst::Create` directly (no folding) instead of `IRBuilder::CreateInsertValue`. | `ref_constouts.cpp` regression test byte-exact vs native (`01 02 0a`) |
| MEDIUM-1 | MEDIUM | Post-transform IR bypasses AllowedIRCheck (transform at Step 4, after Step 2 per locked order). | By design. Defense: post-transform pointer-freedom check (affected functions), verifyModule, lowering-time type checks, independent NetIRVerifier. Documented. | — |
| MEDIUM-2 | MEDIUM | Reference forwarding rejects with MID-011/021, not the documented MID-063 (analysis fails first: no load/store through the forwarded param). | Header documentation corrected to match reality. Fail-closed either way. | — |
| LOW-1 | LOW | `g_RefInterfacePointers` not cleared on Step-3 error path. | Added clear() to the runSingleIORootCheck error return. | Code reading |
| LOW-2 | LOW | MID-063 diagnostic leaked the internal `.rtwp` temporary name. | Callee name stripped of `.rtwp` suffix in MID-063 and MID-067. | Code reading |
| LOW-3 | LOW | Argument renaming bug: new params named "X.old" (name read after renaming). | Old name saved before renaming. | Code reading |
| LOW-4 | LOW | Dead `TransformedNames` set. | Removed. | Code reading |
| LOW-5 | LOW | Latent invoke/callbr erasure crash (missed call-site kinds → dangling use on erase). | `use_empty()` guard before `OldF->eraseFromParent()` → clean-reject LOOM-MID-068. | Code reading (latent; unreachable with -fno-exceptions) |
| LOW-6 | LOW | Exemption broader than documented (all load/store/call users of ref-passing allocas). | Backstopped by MID-064 post-transform check (empirically verified by auditor). Documented. | — |

### Post-fix gate totals
- Build: exit 0, 0 warnings
- ctest: **13/13**
- Phase 2: **29/29 PASS** (zero expectation changes from round 1)
- Phase 3: **63/63 PASS, 135/135 argsets** (was 61/61; +2 regression tests: ref_storeload, ref_constouts)
- Negative: **6/6 PASS** (was 5/5; +1: ref_alias_reject)
- New diagnostic codes: LOOM-MID-067 (aliased ref args), LOOM-MID-068 (residual uses on erasure)

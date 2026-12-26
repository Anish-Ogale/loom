# Phase 1 evidence summary — C++20 frontend and public headers

> **Status: DRAFT pending user acceptance (2026-12-25).** Phase 1 is implemented
> and executed-verified but **uncommitted and unaccepted**; this record becomes
> "accepted" only when the user reviews the uncommitted diff and creates the
> personal commit. Raw logs referenced below live in gitignored
> `artifacts/phase-1/` (host-local, OD-2).

- **Base commit:** `44b106671e960c4938acb831b545afe3ebd62ad4` (`44b1066
  "second plan commit"`, user-created; HEAD unchanged, zero commits created by
  agents, index clean).
- **Toolchain:** Clang/LLVM 23.1.5 (prebuilt, incl. LibTooling); host
  standard library **libstdc++ 16 verified — libc++ untested (R2-8c)**;
  ccache 4.14.1; build dir `build-w1/` under the `flock` link semaphore.
- **Tickets:** T-101, T-102 (gates), T-201..T-205 (lanes, superseded by the
  consolidated serialized-writer model), T-301a (build integration), T-301b
  (IR emission + side-table binding contract), T-302 (checker fixes), T-303
  (expanded verification + first Watchdog), **T-304 (closeout: open decision
  items, technical checks, re-verification, Watchdog re-audit)**.

## Delivered (all uncommitted)

- Consolidated driver `src/driver/loom_driver.cpp` with six lanes
  (subset / opaque / effects / effects-default / ownership / alias /
  metadata), built by `CMakeLists.txt` via `scripts/build.sh`.
- Checkers: `src/frontend/{subset,opaque,effects,ownership,alias,metadata}/`
  plus shared `TypeClassification.*` and `LoomNamespaceUtils.h`.
- Public headers `include/inet/{core,tree,intrinsics}.hpp` (spec §7.1
  inventory; `inet::IoToken` carries an opaque `std::uint32_t` payload so the
  token survives Clang CodeGen in IR signatures — see Decisions).
- Diagnostic catalog: spec §8.3 (normative from 2026-12-25), incl. LOOM-EFF-005
  added in closeout T-304.
- Corpus: `tests/frontend_reject/` (75 negative files + manifest) and
  `tests/ir_lowering/` (29 positive files + manifest + IR binding fixtures).
- Scripts: `scripts/{build.sh,check_inet_drift.py,emit_ir.py,check_ir_binding.py}`.
- Compilation database `build-w1/compile_commands.json` for clangd (spec §8.5).

## Verification (executed 2026-12-25; raw logs in `artifacts/phase-1/T-304/`)

| Check | Command | Result | Raw log |
|---|---|---|---|
| Build | `scripts/build.sh build-w1` | exit 0 (flock + ccache) | — |
| ctest | `ctest` (build-w1) | 7/7 passed | — |
| Full corpus | `artifacts/phase-1/T-304/run_corpus.py` | negative **72 PASS + 3 PASS-NATIVE / 0 FAIL / 0 SKIP / 0 crashes** (75 counted); positive **29/29 PASS / 0 crashes** | `logs-01-corpus-T304.log`, `results.json` |
| IR emission | `scripts/emit_ir.py` (29 positives) | 29/29 OK | `logs-03-emit.txt` |
| IR binding contract | `scripts/check_ir_binding.py` (29 pairs) | 29/29 exit 0, 0 violations (1 benign by-design NOTE: consteval `csq` record @ templates_concepts.cpp:25, no IR entity emitted — nothing to bind) | `logs-04-binding.txt` |
| clangd 23.1.5 | `clangd --check=<file> --compile-commands-dir=build-w1` | **0 parse diagnostics** on all 29 positives + 3 public headers; control `rtti_typeid.cpp` → 2 (metric validated); custom Loom diagnostics in clangd explicitly absent (spec §8.5) | `clangd/summary.txt` |
| Parity (wired vs default effects lane) | `artifacts/phase-1/T-304/parity_check.py` | 104 files, 0 diagnostic diffs, 0 crashes | `logs-05-parity.log` |
| `-I` probes | 6 lanes × 3 T-301a probes under `-I` | valid probe clean (10× LOOM-STD-012 FPs eliminated); invalid probes identical (no hiding) | `logs-02-isystem-probes-rerun.log` |
| Native differential (IoToken payload) | clang++ + run `io_ordering.cpp` | prints `Hi!`, exit 0 (observable behavior unchanged) | — |

Earlier-phase raw evidence (still valid where not superseded):
`artifacts/phase-1/T-301a/` (incl. `ISYSTEM-DIFF.md` + closeout addendum),
`T-301b/` (incl. the measured empty-class IoToken ABI-drop note), `T-302/`,
`T-303/` (incl. first Watchdog `artifacts/orchestration/reviews/watchdog-phase1.md`),
closeout Watchdog `artifacts/orchestration/reviews/watchdog-phase1-closeout.md`.

## Decisions recorded in this phase (spec/roadmap updated in the same uncommitted change)

1. **`-I` kept** as the driver default for `include/inet/` (T-304): the 10×
   LOOM-STD-012 false positives on `core.hpp`-including TUs were eliminated at
   root cause (allowlist completion + canonical-path opacity gating), so the
   `-isystem` switch was evaluated and not needed; `LOOM_INET_ISYSTEM=1`
   remains for A/B re-verification.
2. **`inet/core.hpp` symbols on the Opaque-Builtin Boundary allowlist**
   (`kApiVersionMajor/Minor`, `i8/u8/i16/u16/i32/u32/f32/f64`), with positive
   regression test `tests/ir_lowering/core_scalars.cpp`;
   `scripts/check_inet_drift.py` now verifies **both** directions
   (src literals → header declarations, and header declarations → allowlist
   coverage).
3. **Rule-3c opacity residual closed in code** (T-304): opaque trust is gated
   on the canonical `include/inet/` path AND symbol identity
   (`isInLoomPublicHeader`); symbol-keyed file learning removed; user-file
   `namespace std`/`inet` declarations are diagnosed LOOM-STD-012 and fully
   checked by the subset/effects lanes. Regression test:
   `tests/frontend_reject/opaque_user_inet_root.cpp`.
4. **Spec §5.2 row-7 allow-side (dynamic-index disjointness proofs) explicitly
   deferred** (spec §5.2 note + roadmap Deferred backlog); conservative
   rejection (LOOM-ALIAS-004) remains sound for v1.
5. **Single entry-token rule for `io_start()`** (spec §6.3 item 3, T-304): at
   most one `io_start()` per function body, none inside loop bodies —
   diagnosed **LOOM-EFF-005** (effects lane). Unevaluated mentions (noexcept/decltype/sizeof-alignof operands, requires-expressions) create no token and are not counted (closeout Watchdog findings 1 and 3, fixed; regression test `tests/ir_lowering/io_start_unevaluated.cpp`). Dynamic single-IO-root
   enforcement across function calls is deferred and assigned as a **mandatory
   Phase 2 verification check** (roadmap Phase 2 deliverables).
6. **`inet::IoToken` opaque `std::uint32_t` payload** (T-304): an empty class
   loses value parameters/returns in Clang CodeGen (Itanium ABI; measured in
   T-301b and re-measured in T-304 `ir-before/` vs `ir-after/`), which would
   hide the token from the IR binding contract; the payload keeps it visible
   at `-O0`/non-inlined boundaries. At raw `-O3` the never-read handle is
   DCE'd but the effect call sequence survives un-reordered; the Phase 2
   contract should be locked at the curated cleanup output.
7. **`range_for` IR finding for Phase 2** (T-304): Clang emits raw-pointer
   `__begin`/`__end` iterators (`ptr` + `getelementptr`) for range-for over
   `std::array`; the Phase 2 allowed post-cleanup IR subset must handle or
   reject them (`artifacts/phase-1/T-304/corpus/range_for.ll`).

## Known limitations (recorded honestly, not claimed as fixed)

- **libc++ untested (R2-8c)** — all host-library evidence is libstdc++ 16.
- Duplicate LOOM-STD-001 emissions on some negative files (two report paths);
  minimum-set manifest semantics permit extras; **zero extras on all 29
  positive files**. One new recorded extra on `opaque_user_specialization.cpp`
  (LOOM-TYPE-001 @17:19) is the intended consequence of the rule-3c fix
  (subset lane now checks user-file `namespace std` bodies).
- `effect_token_zero_use.cpp` re-pin reason: LOOM-OWN-003 primary pinned at
  **25:3** (statement start per spec §8.3 pinning rules) by the T-302 R2-4
  narrow scanner for discarded expression-statement calls returning
  non-erasable linear-only types; general CFG/temporary tracking deferred to
  Phase 2 IR linearity.
- LOOM-OWN-002/OWN-004 reserved/unassigned; R2-8a/R2-8b low items untracked.
- Dynamic single-IO-root enforcement across calls: deferred to Phase 2
  (mandatory check assigned); range_for raw-pointer IR: Phase 2 contract item.

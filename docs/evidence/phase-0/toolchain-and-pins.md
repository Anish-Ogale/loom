# Phase 0 record — toolchain, pins, and Ivy spike

- **Accepted:** 2026-12-25 (user Phase 0 review). Raw evidence: `artifacts/phase-0/T-001/` (logs `00`–`07`), `artifacts/phase-0/T-002/` (logs `00`–`12`).

## 1. Toolchain identity (approved pin)

- **Clang/LLVM 23.1.5** — Arch/CachyOS packages `clang 23.1.5-2`, `llvm 23.1.5-2`, `lld 23.1.5-2`, `llvm-lit 23.1.5-2`; `clang version 23.1.5`, target `x86_64-pc-linux-gnu`; `llvm-config 23.1.5`.
- **LibTooling available:** headers at `/usr/include/clang/Tooling/` (incl. `Tooling.h`); 453 `clang::tooling::` symbols in `/usr/lib/libclang-cpp.so.23.1` (versioned `@@LLVM_23.1`); CMake packages `/usr/lib/cmake/clang/` (`ClangConfig.cmake`, `ClangTargets.cmake`) and `/usr/lib/cmake/llvm/`. Link via the monolithic `libclang-cpp.so` (no static `libclang*.a` — Arch convention; imported CMake targets handle it).
- **clangd 23.1.5** present (Phase 1 requirement).
- **Availability conclusion:** prebuilt Clang/LLVM 23.1 development packages including LibTooling headers and libraries **exist and are installed** on the target host. **No source build is required**; no source-build disk/RAM/time budget was needed. (Roadmap criterion satisfied by "not required".)

## 2. Upstream pin (approved)

- **`VineLang/vine` commit `cf0c325834d5bf4c8d43aa36f7fb76faf2496988`** — approved and locked by the user on 2026-12-25. Verified in-clone by `git rev-parse HEAD` (three times: clone, spike, verifier re-run). Probed via read-only `git ls-remote` (was `main` HEAD at probe time); the emitter must target this commit's grammar, never a moving branch.
- Clone location during Phase 0: `artifacts/phase-0/T-002/vine` (gitignored, host-local). **`third_party/vine` submodule decision deferred to Phase 3 entry** (user decision 2026-12-25): Phases 3–4 must not depend on the gitignored `artifacts/` clone; Phases 1–2 need only Clang/LLVM.

## 3. Minimal upstream Ivy spike (executed, PASS)

- Invocation (exact): `artifacts/phase-0/T-002/target/debug/ivm run artifacts/phase-0/T-002/vine/ivm/examples/hi.iv` — upstream example, unmodified, at the pinned commit.
- Build: `cargo build -p vine-cli --no-default-features --bin ivm` with `CARGO_TARGET_DIR=artifacts/phase-0/T-002/target`; `BUILD_EXIT=0` in 123 s; pre-build budget recorded before compilation (`artifacts/phase-0/T-002/06-pre-build-budget.log`); actuals within budget (rustup 576 MB / ~1.5 min; target 590 MB).
- Results (raw: `artifacts/phase-0/T-002/09-spike-run.log`, `run1-3.*`, re-run `11-verifier-rerun.log`):

| Run | Exit | stdout | Memory |
|---|---|---|---|
| `ivm run hi.iv` (sequential) | 0 | `Hi\n` | Allocated 112 B / Freed 112 B (balanced); 7 interactions (4 Extrinsic) |
| `ivm run --workers 2 hi.iv` | 0 | `Hi\n` | balanced |
| `ivm run --workers 4 hi.iv` | 0 | `Hi\n` | balanced |

- The spike exercises `ivm:n32#` literals, `ivm:ext:merge[root:io:print_char]`, `vi:n32:xor`, graft, and constants — the same extrinsic mechanism analyzed in [extrinsic-feasibility.md](extrinsic-feasibility.md).

## 4. Runner-crate integration path (approved 2026-12-25 — **superseded by PD-1 the same day**)

> **Supersession note (PD-1, 2026-12-25):** the user decided Loom will use **pure interaction nets only**. The runner-crate/custom-extrinsic integration path approved below is **withdrawn** and retained as reference knowledge only. Emitted Ivy uses only the IVM's built-in primitives, as Vine does.

- **Approved 2026-12-25 (superseded):** a Loom-controlled Rust runner crate using `Runner::new(heap, host, extrinsics, table, nets)` with a path dependency on the pinned `ivm` — **no `ivm` fork**. The runner registers `loom:*` extrinsics wrapping pure C++ functions via the planned `src/runtime_ffi/` C ABI bridge, composed with upstream `common::all`.
- Constraints honored by design (from the feasibility study): `Send + Sync + 'ivm` closures; the 45-bit inline `ExtVal` payload limit (larger values via `Boxed` heap pointers); **shared-manifest validation** — a single reviewed registry of `loom:*` names checked against emitted nets before `Program::new` encoding, preventing encode-time panics on unregistered extrinsic names (upstream panics at `ivm/src/program.rs:237-243`).

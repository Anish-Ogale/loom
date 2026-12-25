# Phase 0 accepted evidence — index

- **Phase:** 0 — Specification and feasibility
- **Base commit:** `436a43aff7975a34c9ca5c1ba691075d7f967d18` (user commit `436a43a`)
- **Accepted by:** user, 2026-12-25 (with scalar clarifications recorded in [scalar-mapping.md](scalar-mapping.md))
- **Plan change (PD-1, 2026-12-25):** the user decided **pure interaction nets only** — the custom-extrinsic integration path approved during Phase 0 is superseded (see notes in [toolchain-and-pins.md](toolchain-and-pins.md) §4 and [extrinsic-feasibility.md](extrinsic-feasibility.md)); the toolchain, pin, spike, and scalar records remain in force.
- **Raw evidence (gitignored, host-local):** `artifacts/phase-0/T-001/` (toolchain research, logs `00`–`07`) and `artifacts/phase-0/T-002/` (spike + feasibility, logs `00`–`12`, run outputs, persisted subagent reports). Per OD-2 these raw paths are host-local and not cloned; the concise records below are the tracked, accepted summaries and reference them for reproducibility.
- **Review:** Watchdog combined audit `artifacts/orchestration/reviews/watchdog-phase0.md` (FAIL, 8 findings, all fixed) and re-audit `watchdog-phase0-reaudit.md` (**PASS**); verifier re-run `artifacts/phase-0/T-002/11-verifier-rerun.log` (green).

## Records

| Record | Contents |
|---|---|
| [toolchain-and-pins.md](toolchain-and-pins.md) | Clang/LLVM 23.1.5 identity, prebuilt-package availability (no source build), approved `VineLang/vine` pin `cf0c325…`, minimal Ivy spike record, approved runner-crate integration path |
| [scalar-mapping.md](scalar-mapping.md) | Verified scalar widths/encodings at the pin, approved Loom mapping, and the user's accepted clarifications (f64 representation/copyability, wrap/masking/sign-extension rules, u64/i64 Phase 4 note) |
| [extrinsic-feasibility.md](extrinsic-feasibility.md) | Concise custom-native-extrinsic feasibility summary (reference only under PD-1): port arities/shapes, calling convention, thread safety, marshaling overhead, hook-vs-upstream conclusion |

## Reproducibility

Every claim above is backed by a raw log recording command, version, and exit code under `artifacts/phase-0/`. Key re-run commands (host: CachyOS/Arch, x86_64):

```sh
clang --version                       # clang version 23.1.5
llvm-config --version                 # 23.1.5
git -C artifacts/phase-0/T-002/vine rev-parse HEAD   # cf0c325834d5bf4c8d43aa36f7fb76faf2496988
artifacts/phase-0/T-002/target/debug/ivm run artifacts/phase-0/T-002/vine/ivm/examples/hi.iv
# -> exit 0, stdout "Hi", Allocated 112 B / Freed 112 B (balanced)
```

Rust toolchain used for the spike (user-local, `~/.cargo` + `~/.rustup`): `nightly-2025-11-11` per the repo's `rust-toolchain.toml`; `rustc 1.93.0-nightly (29a69716f 2025-11-10)`. Builds used `RUSTUP_TOOLCHAIN=nightly-2025-11-11` and `CARGO_TARGET_DIR` inside `artifacts/phase-0/T-002/target`.

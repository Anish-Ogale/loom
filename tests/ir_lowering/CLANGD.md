# CLANGD corpus contract (testing doc §3.4)

> **Status update (2026-12-25, T-303):** the compilation database now exists (`build-w1/compile_commands.json`, CMake `loom-corpus` target, 100 corpus entries) and clangd 23.1.5 parses all 27 valid sources + 3 public headers with **0 parse diagnostics** (evidence: `artifacts/phase-1/T-303/clangd/summary-v2.txt`). clangd emits no custom Loom diagnostics (spec §8 item 5) — Loom diagnostics come only from `build-w1/loom-driver`. Sections below are the original T-204 contract record.

Ticket T-204. `docs/03_TESTING_AND_BENCHMARKS.md` §3.4 requires:

> Using the generated compilation database, `clangd` must parse every valid
> public-header and source case as C++20 with no unexpected standard-C++
> error. The report must distinguish standard `clangd` support from custom
> Loom diagnostic integration; the latter is deferred unless separately
> implemented and tested.

## This directory is the clangd source corpus

Every `*.cpp` file in `tests/ir_lowering/` is a valid C++20 translation unit
and doubles as a clangd parse case. The compilation database itself is a
driver deliverable (Phase 1, `src/driver/` — Lane A / serialized
`CMakeLists.txt` ticket); it does not exist yet, so the clangd run is
deferred. When it lands, the verifier should:

1. Generate the compilation database covering every `tests/ir_lowering/*.cpp`
   (and later every `include/inet/*.hpp`) with `-std=c++20 -fno-exceptions
   -fno-rtti`.
2. Run `clangd --check=<file>` (or equivalent) over each corpus file.
3. Assert: no standard-C++ **error** diagnostics. Standard warnings are
   permitted and must be reported separately from errors.
4. Report explicitly that custom Loom diagnostics inside clangd are **not**
   integrated (deferred backlog item) — lack of Loom diagnostics in clangd
   output must be documented, not represented as full custom integration
   (spec §8.5).

## Authoring-time proxy evidence

Until clangd + compilation database exist, the pinned Clang driver
(`clang++ 23.1.5 -std=c++20 -fno-exceptions -fno-rtti -fsyntax-only`, the same
frontend clangd uses) was run over all 21 corpus files: **21/21 exit 0**
(raw log `artifacts/phase-1/T-204/native-parse.log`). This is a proxy for
"parses as clean C++20", not a substitute for the §3.4 clangd run, which
remains an open Phase 1 exit criterion.

## Public headers

`include/inet/core.hpp`, `tree.hpp`, `intrinsics.hpp` do not exist yet
(Lane C, T-203; `core.hpp` is a serialized file). Header parse cases will be
added to this corpus once the headers land — see `PENDING.md`.

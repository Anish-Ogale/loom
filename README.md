# Loom

> **Working name:** Loom, inferred from the repository directory. It can be changed globally before the first implementation phase without affecting the architecture.
>
> **Status:** Phase 0 (specification and feasibility) is complete and user-accepted. No compiler implementation, build system, or tests exist yet. Performance figures below are objectives to be measured, not claims.

Loom is a planned compiler for a **value-semantic, alias-free C++20 subset**. It lowers programs to **interaction nets**, initially emitting **Ivy** for the **IVM** runtime from [`VineLang/vine`](https://github.com/VineLang/vine). A dedicated ahead-of-time net runtime is a later, separate phase.

The goal is to make interaction-net parallelism accessible through idiomatic modern C++ rather than requiring developers to learn Vine. Loom aims to combine standard C++20 editing and `clangd` support with LLVM optimization, explicit ownership lowering, and coarse-grained parallel execution.

## Documentation

The documents are normative in the following order:

1. [`docs/00_LANGUAGE_SPEC.md`](docs/00_LANGUAGE_SPEC.md) — accepted C++20 subset, ownership and aliasing rules, diagnostics, and source-to-net semantics.
2. [`docs/01_ARCHITECTURE.md`](docs/01_ARCHITECTURE.md) — compiler passes, intermediate representations, Ivy/IVM integration, and runtime contracts.
3. [`docs/02_ROADMAP.md`](docs/02_ROADMAP.md) — phase dependencies, deliverables, objective exit criteria, review checkpoints, and session handoffs.
4. [`docs/03_TESTING_AND_BENCHMARKS.md`](docs/03_TESTING_AND_BENCHMARKS.md) — correctness evidence, differential testing, performance methodology, and claim rules.

If these documents disagree, the language specification defines source behavior, the architecture defines compiler contracts, and the roadmap defines phase completion. A change that alters any contract must update all affected documents in the same change.

## Phased work and commit ownership

- Work is divided into Phases 0–5 in the roadmap. Every phase is a **review checkpoint** and the default boundary between work sessions.
- **The user alone creates or amends Git commits.** Agents must leave all changes uncommitted and must not rebase, amend, or rewrite history.
- At each checkpoint, the agent supplies the changed files, verification evidence, open criteria, decisions, and a session-handoff note. The user reviews the diff, creates any commit personally, and explicitly approves the next phase.
- The project-level `AGENTS.md` carries these rules into future sessions.

## Why Loom can differ from a direct Vine implementation

1. **Optimize before net lowering.** A curated Clang and LLVM 23.1 `-O3` cleanup removes dead code, temporary aggregates, redundant scalar work, and inlineable call overhead before interaction-net construction, subject to the post-cleanup allowed-IR contract.
2. **Pure interaction nets only.** Every part of the program lowers to interaction-net structure — there is no native-code escape hatch and no outlining pass (user decision PD-1, 2026-12-25). This keeps one uniform execution model with no CPU↔runtime boundary overhead, and maps cleanly onto dedicated interaction-net hardware. Emitted Ivy uses only the pinned IVM's **built-in** primitives (scalar arithmetic, I/O), exactly as Vine itself does. Whether this beats idiomatic Vine is a Phase 4 measurement, not a claim.
3. **Make C++ ownership do real work.** `std::move` transfers a wire; scope exit lowers approved resource destruction to erasers; exclusive `T&` parameters become `(in, out)` wire pairs; `std::variant` and `std::unique_ptr` become tagged constructors and owned net structure.

These are hypotheses to validate with the ablations and benchmarks in the testing plan, not guarantees that every program will be faster.

## Planned pipeline

```text
C++20 subset
    │  Clang LibTooling: subset, effects, ownership, and alias checks
    ▼
Clang AST → LLVM 23.1 IR
    │  curated -O3 cleanup + post-cleanup IR contract check
    │  RefToWirePair
    │  LinearizeSSA + independent net IR verifier
    ▼
Verified linear net IR
    ├── IvyEmitter → .iv → pinned IVM       (Phases 3–4)
    └── AOT net emitter/runtime             (future Phase 5)
```

Loom emits **pure interaction nets only**: no Loom-defined native code regions exist. Emitted Ivy uses only the pinned IVM's built-in primitives (scalar arithmetic, I/O), exactly as Vine does.

## Planned repository layout

The current project contains documentation and working-agreement files only. The remaining entries are the approved target layout, not a statement that those files or directories have been created.

```text
Loom/
├── README.md
├── AGENTS.md                    # phased-work and user-owned-commit rules
├── docs/
│   ├── 00_LANGUAGE_SPEC.md
│   ├── 01_ARCHITECTURE.md
│   ├── 02_ROADMAP.md
│   └── 03_TESTING_AND_BENCHMARKS.md
├── CMakeLists.txt                 # future; intentionally absent now
├── include/inet/                  # future user-facing C++20 headers
│   ├── core.hpp
│   ├── tree.hpp
│   └── intrinsics.hpp
├── src/
│   ├── driver/                    # CLI wrapping Clang, optimizer, backend
│   ├── frontend/                  # LibTooling subset and alias checkers
│   ├── middleend/                 # RefToWirePair, LinearizeSSA
│   ├── backend/                   # IvyEmitter; future AOT net runtime
├── tests/
│   ├── frontend_reject/           # invalid inputs; clean diagnostics required
│   ├── ir_lowering/               # positive lowering and LLVM FileCheck tests
│   └── benchmarks/                # equivalent C++20 and Vine benchmarks
└── third_party/vine/              # future pinned Ivy/IVM git submodule
```

## Toolchain and upstream baseline

- Input language: C++20, with `-fno-exceptions -fno-rtti` and the additional restrictions in the language specification.
- Compiler libraries: Clang/LLVM **23.1**, pinned before implementation. Phase 0 must record whether prebuilt development packages, including Clang LibTooling headers and libraries, are available on the target host; a source build requires an approximate disk, RAM, and build-time budget before compilation starts.
- Initial target: Ivy and IVM from a **commit-pinned** `VineLang/vine` submodule. The emitter must target that commit's grammar and interaction rules rather than a moving `main` branch. (Pin approved: `cf0c325834d5bf4c8d43aa36f7fb76faf2496988`; the `third_party/vine` submodule itself is deferred to Phase 3 entry.)
- Later target: a dedicated AOT C or Rust **net** runtime, selected only after Phase 4 measurements and a Phase 5 design review.

Upstream references: [Ivy overview](https://vine.dev/docs/ivy-ivm/ivy), [interaction system](https://vine.dev/docs/ivy-ivm/interaction-system), [IVM](https://vine.dev/docs/ivy-ivm/ivm), [extrinsics](https://vine.dev/docs/ivy-ivm/extrinsics) (built-in IVM primitives used by emitted Ivy), and [statistics](https://vine.dev/docs/ivy-ivm/statistics).

## Current implementation gate

Phase 0 (specification and feasibility) is complete and user-accepted (2026-12-25): the toolchain is pinned (Clang/LLVM 23.1.5, prebuilt with LibTooling), the Ivy/IVM commit is pinned (`cf0c325834d5bf4c8d43aa36f7fb76faf2496988`), and a minimal upstream Ivy program was parsed and executed by the pinned IVM. The design is **pure interaction nets only** (decision PD-1): no Loom-defined native code regions, no outlining pass. Each further phase starts only with the user's explicit approval, and no performance claim is made without benchmark evidence.

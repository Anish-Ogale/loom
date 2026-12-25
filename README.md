# Loom

> **Working name:** Loom, inferred from the repository directory. It can be changed globally before the first implementation phase without affecting the architecture.
>
> **Status:** documentation-only planning baseline. No compiler implementation, build system, tests, or runtime submodule exists yet. Performance figures below are goals, not measured claims.

Loom is a planned compiler for a **value-semantic, alias-free C++20 subset**. It lowers programs to **interaction nets**, initially emitting **Ivy** for the **IVM** runtime from [`VineLang/vine`](https://github.com/VineLang/vine). A dedicated ahead-of-time native runtime is a later, separate phase.

The goal is to make interaction-net parallelism accessible through idiomatic modern C++ rather than requiring developers to learn Vine. Loom aims to combine standard C++20 editing and `clangd` support with LLVM optimization, explicit ownership lowering, and coarse-grained parallel execution.

## Documentation

The documents are normative in the following order:

1. [`docs/00_LANGUAGE_SPEC.md`](docs/00_LANGUAGE_SPEC.md) — accepted C++20 subset, ownership and aliasing rules, diagnostics, and source-to-net semantics.
2. [`docs/01_ARCHITECTURE.md`](docs/01_ARCHITECTURE.md) — compiler passes, intermediate representations, Ivy/IVM integration, native extrinsics, and runtime contracts.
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
2. **Use native code where it is strongest.** Pure, non-allocating scalar leaf regions and eligible tight math loops can become atomic native extrinsics. Interaction nets remain responsible for coarse-grained trees, divide-and-conquer, and dataflow.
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
    │  ExtrinsicOutliner candidate analysis (analysis only)
    │  LinearizeSSA + independent net IR verifier
    │  ExtrinsicOutliner region transformation
    ▼
Verified linear net IR
    ├── IvyEmitter → .iv → pinned IVM       (Phases 3–4)
    └── Native AOT emitter/runtime           (future Phase 5)
```

Pure native regions use the C ABI bridge planned for `src/runtime_ffi/`; their inputs and outputs remain explicit linear values. Custom extrinsic support in the pinned IVM is a feasibility gate, not an assumption.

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
│   ├── middleend/                 # RefToWirePair, LinearizeSSA, ExtrinsicOutliner
│   ├── backend/                   # IvyEmitter; future AOT NativeRuntime
│   └── runtime_ffi/               # C ABI bridge for native extrinsics
├── tests/
│   ├── frontend_reject/           # invalid inputs; clean diagnostics required
│   ├── ir_lowering/               # positive lowering and LLVM FileCheck tests
│   └── benchmarks/                # equivalent C++20 and Vine benchmarks
└── third_party/vine/              # future pinned Ivy/IVM git submodule
```

## Toolchain and upstream baseline

- Input language: C++20, with `-fno-exceptions -fno-rtti` and the additional restrictions in the language specification.
- Compiler libraries: Clang/LLVM **23.1**, pinned before implementation. Phase 0 must record whether prebuilt development packages, including Clang LibTooling headers and libraries, are available on the target host; a source build requires an approximate disk, RAM, and build-time budget before compilation starts.
- Initial target: Ivy and IVM from a **commit-pinned** `VineLang/vine` submodule. The emitter must target that commit's grammar and interaction rules rather than a moving `main` branch.
- Later target: a dedicated AOT C or Rust runtime, selected only after Phase 4 measurements and a Phase 5 design review.

Upstream references: [Ivy overview](https://vine.dev/docs/ivy-ivm/ivy), [interaction system](https://vine.dev/docs/ivy-ivm/interaction-system), [IVM](https://vine.dev/docs/ivy-ivm/ivm), [extrinsics](https://vine.dev/docs/ivy-ivm/extrinsics), and [statistics](https://vine.dev/docs/ivy-ivm/statistics).

## Current implementation gate

Implementation may start only after the pre-Phase-0 execution OD approvals are recorded, the Phase 0 exit criteria in the roadmap are met, and the user accepts the Phase 0 review. In particular, the team must pin the toolchain and Ivy/IVM commit, demonstrate a minimal upstream Ivy program, and record pinned-commit port-arity, calling-convention, thread-safety, marshaling, and custom-extrinsic feasibility rather than assuming support. Until then, this repository intentionally contains planning documentation only.

//===- IvyEmitter.h - Loom Net IR -> Ivy text emitter ---------*- C++ -*-===//
//
// Loom Phase 3 (Stage B), 2026-12-27.
//
// Consumes VERIFIED loom-net-ir v1 (NetModule) and deterministically emits
// Ivy text for the pinned VineLang/vine commit
// cf0c325834d5bf4c8d43aa36f7fb76faf2496988 (PD-1: pure interaction nets
// only; every emitted agent is a pinned IVM built-in).
//
// Emission contract (verified against the pinned upstream sources and
// against nets emitted by the pinned Vine compiler itself; see
// docs/evidence/phase-3/phase-3-summary.md):
//
//   - Each Loom function becomes a global net `:loom:<mangled-name>` whose
//     free-port interface tree is a right-nested chain of `ivm:x`
//     combinators over the slots
//       [IO pair?, param portals..., returns tree]
//     where the IO pair is `ivm:x(io_in io_out)`, param portals are the
//     Argument node output wires, and the returns tree is `ivm:eraser`
//     (0 returns), a bare wire (1), or a nested x-chain (>=2).
//     Stage B CORE-1: the IO pair slot is present ONLY for IO-bearing
//     functions (NetFunction::HasIO — the middle-end IOEffectAnalysis
//     marking, independently verified as LOOM-VER-121/122, is the single
//     normative source) and for the entry function (which always keeps the
//     IO-root pair per the runner contract below). Pure non-entry
//     functions emit no IO pair slot, no io_in/io_out portal wires, and no
//     pass-through rewrite: their interface chain is the param portals
//     plus the returns tree only.
//   - `ivm:x`/`ivm:y` are the two symmetric interaction combinators
//     (labels 0/1). Same-label principal ports annihilate and route aux
//     wires pairwise; this is the call/interface mechanism (mirrors
//     upstream vi_to_ivm: vi:ref/vi:tuple/vi:fn -> ivm.x, vi:dup -> ivm.y).
//   - Binary primitives (2 in, 1 out) emit as
//     `ivm:ext:merge[<fn>](<in2> <out>)` with the principal port on <in1>;
     // 1-in-1-out as `ivm:ext:split[<fn>](<out> ivm:eraser)`;
//     1-in-2-out as `ivm:ext:split[<fn>](<o1> <o2>)` (pinned runtime
     // arities, util/src/arithmetic.rs + ivm/src/host/ext/common.rs).
//   - δ (Dup) on copyable scalars emits as balanced binary `ivm:y` trees
//     (architecture §5.5 ceil/floor splits; never linear chains); on f64
//     as balanced `ivm:ext:split[vi:f64:fork]` trees (boxed f64 is
//     non-COPY at the pin; scalar-mapping §3).
//   - ε (Erase) emits as `ivm:eraser` on copyable types and as
//     `ivm:ext:split[vi:f64:drop](ivm:eraser ivm:eraser)` on f64.
//   - io_start/io_finish are interface boundaries: the runtime boots
//     `iv:main` by linking its graft to a fresh `ivm:x` node whose aux0
//     carries the IO extrinsic value and whose aux1 is the result root
//     (ivm/src/host/runner.rs); io_start's output wire is the net's io_in
//     portal and io_finish's input wire is the io_out portal. IO operations
//     emit as the pinned root:io:* extrinsic calls, strictly ordered by
//     the token wire chain.
//   - Calls emit as `ivm:graft[:loom:<callee>] = <mirror tree>` where the
//     mirror tree reproduces the callee interface shape with the caller's
//     wires; same-label annihilation routes args/results/IO. INVARIANT
//     (Watchdog round 1): the mirror tree shape must EXACTLY equal the
//     callee's EMITTED interface shape, so the graft decision keys on
//     CalleeKeepIO = callee.HasIO || (callee is the designated entry) —
//     the same condition that shaped the callee's interface:
//       - callee.HasIO (caller keeps IO): thread the implicit IO context
//         through a leading `ivm:x(cur_io next_io)` slot (established
//         IO-callee path; callers whose own token chain continues past the
//         call clean-reject LOOM-BE-021 — NetIR cannot route token wires
//         through calls);
//       - callee.HasIO && pure non-entry caller: clean-reject LOOM-BE-081
//         (marking inconsistency; LOOM-VER-122 rejects upstream);
//       - !callee.HasIO && CalleeKeepIO (pure designated entry as callee):
//         mirror the pair slot with an ISOLATED INERT pass-through pair
//         (fresh wires + link) and do NOT advance the caller's context —
//         the slot is inert (the entry performs no IO) and advancing CurIO
//         would break LOOM-BE-021 continuity for callers whose explicit
//         token chain continues past the call;
//       - !CalleeKeepIO (pure non-entry callee): VALUE SLOTS ONLY — no IO
//         pair slot and no pass-through link.
//   - The iv:main wrapper mirrors upstream insert_main_net
//     (vine/src/components/emitter.rs): the runtime IO value enters at the
//     wrapper's outer x node and the entry net's io_out wire becomes the
//     result root, which the runner requires to hold an IO value.
//
// Clean-reject (never mis-emit): multi-result calls, IoToken-typed
// params/returns/call args, io_read_* nodes, Branch/Loop/aggregate node
// kinds, IO node kinds inside pure (hasio-false, non-entry) functions
// (LOOM-BE-080), pure-function calls to IO-bearing callees (LOOM-BE-081),
// and names outside the Ivy lexer's path alphabet.
// Each rejection carries a LOOM-BE-NNN diagnostic; see
// docs/evidence/phase-3/phase-3-summary.md for the blocked-scope record.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_BACKEND_IVYEMITTER_H
#define LOOM_BACKEND_IVYEMITTER_H

#include "NetIR.h"

#include <cstdint>
#include <string>
#include <vector>

namespace loom::backend {

/// Options for Ivy emission.
struct IvyEmitterOptions {
  /// Mangled name of the entry function. When empty, no iv:main wrapper is
  /// emitted (library mode: only the :loom:* global nets).
  std::string EntryFunction;
  /// Constant arguments supplied to the entry function's parameters by the
  /// iv:main wrapper, in parameter order. Integer/bool params take the
  /// zero-extended value (range-checked against the param width,
  /// LOOM-BE-065); f32 params take the IEEE-754 bits; f64 params take the
  /// full 64-bit IEEE-754 pattern, materialized by the wrapper via a
  /// vi:f64:from_bits(lo, hi) tree (LOOM-BE-014, Stage B 2026-12-28).
  std::vector<std::uint64_t> EntryArgs;
};

/// Result of Ivy emission.
struct IvyEmitterResult {
  bool Success = false;
  std::string Ivy;   ///< valid only when Success
  std::string Error; ///< LOOM-BE-NNN diagnostic when !Success
};

/// Emits the module as deterministic Ivy text. Functions are emitted
/// sorted by qualified name; statements in node-id order; fresh wires from
/// a per-net sequential counter. Identical input + options produce
/// byte-identical output (architecture §9).
IvyEmitterResult emitIvyModule(const loom::middleend::NetModule &M,
                               const IvyEmitterOptions &Opts);

} // namespace loom::backend

#endif // LOOM_BACKEND_IVYEMITTER_H

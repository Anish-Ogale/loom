// Loom Phase 3 NEGATIVE test (Stage B Core 2 Inc 3 Step 3): N-3
// degenerate self-referential block shapes must CLEAN-REJECT with
// LOOM-MID-083 (driver exit code 1) BEFORE curated cleanup — these
// shapes crash upstream LLVM 23.1.5 SimplifyCFG, so the degenerate-CFG
// check (runDegenerateCFGCheck) runs as pipeline step 0, ahead of
// cleanup.
//
// This file is deliberately NOT in tests/ir_lowering/phase3/manifest.json:
// the Phase 3 corpus runner only executes manifest entries, and this
// translation unit must never reach execution — it must be rejected by the
// middle-end. Verify the rejection fires with:
//
//   python3 scripts/emit_ir.py /tmp/neg tests/ir_lowering/phase3/negative_degenerate_selfloop.cpp
//   build-w1/loom-middleend-driver /tmp/neg/negative_degenerate_selfloop.ll \
//       /tmp/neg/negative_degenerate_selfloop.sidetable -o /tmp/neg/out.netir
//
// Expected: "[LOOM-MID-083] degenerate CFG: basic block branches to
// itself ..." (driver exit code 1). The check reports the FIRST degenerate
// block in module order and stops, so with both shapes below the
// phase3_entry shape (non-entry unconditional self-loop) is the one
// reported; the helper's entry-block self-reference is the same check
// firing on the IsEntry disjunct.
//
// Covered N-3 shapes:
//   1. phase3_entry — non-entry block with an unconditional branch to
//      itself (exit-less self-loop; no structured lowering exists).
//   2. helper_entry_selfref — the ENTRY block branches to itself
//      (self-referential entry block; crashes upstream SimplifyCFG).
// The third N-3 disjunct (conditional branch with duplicate
// successors) is not expressible from C++ source after clang codegen
// (instcombine folds it); it remains covered by the same check for
// hand-written IR.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry() {
  inet::IoToken io = inet::io_start();
spin:
  goto spin; // non-entry unconditional self-loop
}

void helper_entry_selfref() {
entry:
  goto entry; // entry-block self-reference
}

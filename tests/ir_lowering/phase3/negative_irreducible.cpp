// Loom Phase 3 NEGATIVE test (Stage B Core 2 Inc 3 Step 3): irreducible
// multi-entry cycle must CLEAN-REJECT (LOOM-MID-079).
//
// This file is deliberately NOT in tests/ir_lowering/phase3/manifest.json:
// the Phase 3 corpus runner only executes manifest entries, and this
// translation unit must never reach execution — it must be rejected by the
// middle-end. Verify the rejection fires with:
//
//   python3 scripts/emit_ir.py /tmp/neg tests/ir_lowering/phase3/negative_irreducible.cpp
//   build-w1/loom-middleend-driver /tmp/neg/negative_irreducible.ll \
//       /tmp/neg/negative_irreducible.sidetable -o /tmp/neg/out.netir
//
// Expected: "[LOOM-MID-079] unsupported CFG shape: edge into a then-arm
// block from outside the arm (irreducible control flow)" (driver exit
// code 1).
//
// Shape: the cycle {entry1, entry2} has TWO entries from outside the
// cycle — the fallthrough into entry1 and the `goto entry2` edge — so no
// single header dominates the cycle (irreducible CFG). The S1-S4 region
// structurer requires single-entry regions; the predecessor-containment
// check in discoverMergeDiamond catches the outside edge into the arm.
// Natural loops (single entry) lower fine — see loop_*.cpp; only
// multi-entry cycles are rejected.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c) {
  inet::IoToken io = inet::io_start();
  std::uint32_t i = 0;
  if (c) goto entry2;
entry1:
  i += 1u;
entry2:
  i += 2u;
  if (i < 10u) goto entry1; // back edge; cycle entered from two points
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(i));
  inet::io_finish(std::move(io));
}

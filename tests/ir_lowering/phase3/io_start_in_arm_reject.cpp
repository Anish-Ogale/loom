// Loom Phase 3 NEGATIVE test (Stage B Core 2 Inc 3, Item 4 — LOOM-MID-043
// marker check): io_start() inside a branch arm must CLEAN-REJECT.
//
// This file is deliberately NOT in tests/ir_lowering/phase3/manifest.json:
// the Phase 3 corpus runner only executes manifest entries, and this
// translation unit must never reach execution — it must be rejected by the
// middle-end. Verify the rejection fires with:
//
//   python3 scripts/emit_ir.py /tmp/neg tests/ir_lowering/phase3/io_start_in_arm_reject.cpp
//   build-w1/loom-middleend-driver /tmp/neg/io_start_in_arm_reject.ll \
//       /tmp/neg/io_start_in_arm_reject.sidetable -o /tmp/neg/out.netir
//
// Expected: "[LOOM-MID-079] io_start() call inside a branch arm of ..."
// (the structurer's arm guard; the dynamic single-IO-root check passes
// here because there is exactly ONE static io_start site, so the
// structurer's arm-level guard is the operative layer).
//
// Why this matters (Item 4): arms of an IO diamond are discovered with
// InheritedThreaded=true, and a PURE sibling arm is later promoted to
// HasIO=true with pass-through io_start/io_finish MARKER nodes. Promotion
// is computed only AFTER discoverRegion returns, so any arm containing a
// real io_start() call is detected by scanOwnIO during discovery and
// rejected here BEFORE promotion can mask it — promoted pure arms stay
// pass-through only. Defense in depth behind this guard: the emitter
// rejects multiple io_start nodes per net (LOOM-BE-051) and the verifier
// rejects them too (LOOM-VER-041).
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c) {
  if (c) {
    inet::IoToken io = inet::io_start();  // io_start INSIDE a branch arm
    io = inet::io_print_char(std::move(io), 65);
    inet::io_finish(std::move(io));
  }
}

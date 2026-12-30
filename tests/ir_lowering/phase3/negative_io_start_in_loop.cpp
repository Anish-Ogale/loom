// Loom Phase 3 NEGATIVE test (Stage B Core 2 Inc 3 Step 3): io_start()
// inside a loop body must CLEAN-REJECT with LOOM-MID-043 (dynamic
// single-IO-root, spec §6.3 item 3).
//
// This file is deliberately NOT in tests/ir_lowering/phase3/manifest.json:
// the Phase 3 corpus runner only executes manifest entries, and this
// translation unit must never reach execution — it must be rejected by the
// middle-end. Verify the rejection fires with:
//
//   python3 scripts/emit_ir.py /tmp/neg tests/ir_lowering/phase3/negative_io_start_in_loop.cpp
//   build-w1/loom-middleend-driver /tmp/neg/negative_io_start_in_loop.ll \
//       /tmp/neg/negative_io_start_in_loop.sidetable -o /tmp/neg/out.netir
//
// Expected: "[LOOM-MID-043] dynamic single-IO-root violation ...
// evaluated io_start() call site inside a loop body ... executes once per
// iteration from one static site" (driver exit code 1).
//
// Why: one static io_start site inside a loop executes once PER
// ITERATION, so the dynamic root count is unbounded — exactly what
// spec §6.3 item 3 forbids. runSingleIORootCheck detects loop-body call
// sites via the loop nesting forest before lowering; the structurer
// independently rejects io_start inside loop bodies (LOOM-MID-079) as
// defense in depth, and the verifier re-checks the NetIR level
// (LOOM-VER-041/152).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  for (std::uint32_t i = 0; i < n; ++i) {
    inet::IoToken io = inet::io_start(); // once per iteration — forbidden
    io = inet::io_print_char(std::move(io), 65u);
    inet::io_finish(std::move(io));
  }
}

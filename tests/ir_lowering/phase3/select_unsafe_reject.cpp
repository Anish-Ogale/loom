// Loom Phase 3 NEGATIVE test (Stage B Core 2 Inc 3 Step 2.4 — safe-select
// guard): a select whose operand may be trapping, diverging, or
// effect-bearing must CLEAN-REJECT (LOOM-MID-024, AIR-SELECT-002; kickoff
// invariant 4). Eager bit-select lowering evaluates both operands
// unconditionally, so it may not absorb potentially-trapping values.
//
// This file is deliberately NOT in tests/ir_lowering/phase3/manifest.json:
// the Phase 3 corpus runner only executes manifest entries, and this
// translation unit must never reach execution — it must be rejected by the
// middle-end. Verify the rejection fires with:
//
//   python3 scripts/emit_ir.py /tmp/neg tests/ir_lowering/phase3/select_unsafe_reject.cpp
//   build-w1/loom-middleend-driver /tmp/neg/select_unsafe_reject.ll \
//       /tmp/neg/select_unsafe_reject.sidetable -o /tmp/neg/out.netir
//
// Expected: "[LOOM-MID-024] unsafe select: operand may be trapping,
// diverging, or effect-bearing".
//
// Shape notes: the inner ternary guards the trapping udiv (d ? x/d2 : y),
// so curated cleanup keeps the division inside a diamond and merges it
// through a phi; the outer ternary then post-cleanup lowers to
//   %r = select i1 %c, i32 %phi, i32 %add
// whose true operand is the phi carrying the udiv result. The safe-select
// guard is syntactic and conservative: phi operands and div/rem results
// are rejected by construction (this program would in fact be safe to
// lower eagerly — the div is dominated by its guard — but the v1 guard
// does not do that analysis; guarded Branch lowering for such shapes is
// the recorded follow-up). The same guard rejects call, load, and nested
// select operands.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, bool d, std::uint32_t x, std::uint32_t y,
                  std::uint32_t d2) {
  inet::IoToken io = inet::io_start();
  std::uint32_t inner = d ? x / d2 : y;  // guarded trapping div diamond
  std::uint32_t r = c ? inner : (x + y); // select over the phi result
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

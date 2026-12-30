// Loom Phase 3 differential test: path-sensitive guarded ternary with
// effect tokens in both arms (Stage B Core 2 Inc 3) — Phase 3 execution-
// oracle promotion of guarded_ternary from tests/ir_lowering/io_guarded_
// arms.cpp (T-204, Lane D). The function body is VERBATIM from the Phase 2
// corpus file; phase3_entry is a thin wrapper. Each of the three
// io_guarded_arms functions gets its own Phase 3 entry file because a
// single entry cannot call all three: spec §6.3 item 3 (single dynamic
// io_start root) clean-rejects that shape with LOOM-MID-040 (verified
// empirically).
//
// Spec: 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation); §4.1 (path-sensitive
// ownership: both arms textually move from io, but exactly one evaluates —
// a static use counter would false-positive here).
#include <utility>
#include <inet/intrinsics.hpp>

// Verbatim from tests/ir_lowering/io_guarded_arms.cpp (guarded_ternary).
int guarded_ternary(bool c) {
  inet::IoToken io = inet::io_start();
  // Path-sensitive ownership (spec §4.1): exactly one arm evaluates, so the
  // token is consumed exactly once on every path. A static use counter would
  // false-positive here; the spec requires path-sensitive acceptance.
  io = c ? inet::io_print_char(std::move(io), 65)
         : inet::io_flush(std::move(io));
  inet::io_finish(std::move(io));
  return c ? 1 : 0;
}

int phase3_entry(bool c) {
  return guarded_ternary(c);
}

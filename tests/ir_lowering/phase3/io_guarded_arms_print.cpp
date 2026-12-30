// Loom Phase 3 differential test: guarded evaluation of an arm containing
// an effect token (Stage B Core 2 Inc 3) — Phase 3 execution-oracle
// promotion of guarded_print from tests/ir_lowering/io_guarded_arms.cpp
// (T-204, Lane D). The function body is VERBATIM from the Phase 2 corpus
// file; phase3_entry is a thin wrapper. Each of the three io_guarded_arms
// functions gets its own Phase 3 entry file because a single entry cannot
// call all three: spec §6.3 item 3 (single dynamic io_start root) clean-
// rejects that shape with LOOM-MID-040 (verified empirically).
//
// Spec: 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation; unselected arms are
// not evaluated); 01_ARCHITECTURE.md §5.8 (an inactive arm containing an
// effect token must never be constructed or connected to an active
// evaluation path); 00_LANGUAGE_SPEC.md §4.1 (path-sensitive ownership).
#include <utility>
#include <inet/intrinsics.hpp>

// Verbatim from tests/ir_lowering/io_guarded_arms.cpp (guarded_print):
// the effectful arm remains guarded; every path consumes the token exactly
// once (path-sensitive ownership, spec §4.1).
int guarded_print(bool c) {
  inet::IoToken io = inet::io_start();
  if (c) {
    io = inet::io_print_char(std::move(io), 65);  // effect only on the taken arm
  }
  inet::io_finish(std::move(io));                  // every path consumes exactly once
  return c ? 1 : 0;
}

int phase3_entry(bool c) {
  return guarded_print(c);
}

// Loom Phase 3 differential test: guarded switch arms containing effect
// tokens (Stage B Core 2 Inc 3) — Phase 3 execution-oracle promotion of
// guarded_switch from tests/ir_lowering/io_guarded_arms.cpp (T-204, Lane D).
// The function body is VERBATIM from the Phase 2 corpus file; phase3_entry
// is a thin wrapper. Each of the three io_guarded_arms functions gets its
// own Phase 3 entry file because a single entry cannot call all three:
// spec §6.3 item 3 (single dynamic io_start root) clean-rejects that shape
// with LOOM-MID-040 (verified empirically).
//
// Spec: 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation; unselected arms are
// not evaluated); 01_ARCHITECTURE.md §5.8. Note: clang lowers this
// two-way switch (case 0 + default) to an icmp + conditional branch
// diamond, so it structures under S1-S4 without a SwitchInst terminator.
#include <utility>
#include <inet/intrinsics.hpp>

// Verbatim from tests/ir_lowering/io_guarded_arms.cpp (guarded_switch).
int guarded_switch(int x) {
  inet::IoToken io = inet::io_start();
  switch (x) {
    case 0:
      io = inet::io_print_char(std::move(io), 65);
      break;
    default:
      io = inet::io_flush(std::move(io));
      break;
  }
  inet::io_finish(std::move(io));
  return x;
}

int phase3_entry(int x) {
  return guarded_switch(x);
}

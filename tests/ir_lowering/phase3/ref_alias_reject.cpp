// Loom Phase 3 NEGATIVE test (Stage B Core 3, Watchdog CRITICAL-2
// regression): aliased exclusive reference arguments must CLEAN-REJECT.
//
// Spec §5.2 rows 1-2 mandate REJECT for two exclusive references to the
// same object, or an exclusive + read-only reference to the same object.
// The frontend alias lane implements this (LOOM-ALIAS-001/002) but is not
// wired into the emit_ir.py gate used by the corpus runners, so the
// RefToWirePair transform defensively rejects aliased ref args at the call
// site (LOOM-MID-067): store-backs execute in param order, which need not
// match the callee's store order, silently miscompiling aliased calls.
//
// Expected: "[LOOM-MID-067] aliased reference arguments at call to ..."
#include <cstdint>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void h(std::int32_t &a, std::int32_t &b,
                                 std::int32_t x, std::int32_t y) {
  b = y;
  a = x;
}

void phase3_entry(std::int32_t x, std::int32_t y) {
  std::int32_t v = 0;
  h(v, v, x, y); // ALIASED: both exclusive refs bind to the same object
  (void)v;
}

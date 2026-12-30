// Loom Phase 3 differential test: recursive PURE designated entry
// (Stage B Core 2 Inc 3 Step 2.2, CalleeKeepIO inert-pair check).
//
// The entry is pure (no io_*), so its emitted interface keeps the IO-root
// pair only via the entry default (KeepIO = HasIO || IsEntry). Every
// self-call graft must mirror that pair slot exactly (graft shape ==
// callee interface shape) via the isolated inert pass-through pair — the
// same rule as entry_as_callee.cpp, now exercised on a recursive cycle.
// Byte-exact vs native clang++ -O3 -ffp-contract=off (both print nothing;
// the assertion is the structural graft/interface shape check plus
// balanced IVM memory on the recursive unfold).
#include <cstdint>

std::uint32_t phase3_entry(std::uint32_t n) {
  if (n == 0u) return 0u;
  return n + phase3_entry(n - 1u);
}

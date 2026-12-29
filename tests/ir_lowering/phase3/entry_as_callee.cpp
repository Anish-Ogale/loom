// Loom Phase 3 differential test: pure designated entry called as a callee
// (Stage B CORE-1, Watchdog round 1 finding 1 regression).
//
// The designated entry is PURE, so its emitted interface keeps the IO-root
// pair only via the entry default (KeepIO = HasIO || IsEntry). Every graft
// mirroring it must reproduce that pair slot exactly (graft shape == callee
// interface shape):
//   - io_helper (IO-bearing caller) mirrors the pair slot with an isolated
//     inert pass-through pair (threading would advance CurIO past the call
//     and break LOOM-BE-021 for its explicit NetIR token chain, which cannot
//     route token wires through calls);
//   - pure_helper (pure non-entry caller) mirrors the pair slot with an
//     isolated inert pass-through pair (it has no context to thread).
// Emitters that keyed the graft on Callee->HasIO alone emitted value-slot-
// only grafts against the entry's pair-carrying interface — a silent shape
// mismatch on verifier-valid input (demonstrated live at the pinned IVM:
// vicious circle + unbalanced memory when the bad graft is made live).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

std::uint32_t phase3_entry(std::uint32_t x) { return x + 1u; }

// External linkage so curated cleanup keeps both helpers and the calls.
std::uint32_t io_helper(std::uint32_t y) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = phase3_entry(y);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  inet::io_finish(std::move(io));
  return r;
}

std::uint32_t pure_helper(std::uint32_t z) { return phase3_entry(z) * 2u; }

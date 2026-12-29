// Loom Phase 3 differential test: S1-S4 pure helper calls inside IO branches
// (Stage B Core 2 Inc 2) — a pure helper (zero IO ports) called from inside
// an IO-bearing arm; the call graft mirrors value slots only. All real IO
// ops are inside the branch arms.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t pure_helper(std::uint32_t v) {
  return v * 3u + 1u;
}

void phase3_entry(bool c, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c) {
    std::uint32_t r = pure_helper(x);
    io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
    io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  } else {
    io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(x));
  }
  inet::io_finish(std::move(io));
}

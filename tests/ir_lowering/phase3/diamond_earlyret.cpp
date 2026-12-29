// Loom Phase 3 differential test: S1-S4 both-arms-return early returns
// (Stage B Core 2 Inc 2) — a helper whose if/else arms both return; each
// arm sub-net carries the function's return types and the caller's Call
// node receives the Branch output.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

static std::uint32_t pick(bool c, std::uint32_t x, std::uint32_t d) {
  if (c) {
    return x / d;
  }
  return x % d;
}

void phase3_entry(bool c, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y = pick(c, x, d);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: S1-S4 if/else diamond structuring
// (Stage B Core 2 Inc 2) — pure diamond with phi merge, live-ins used in
// both arms, IO outside the arms (explicit token chain in the parent).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y;
  if (c) {
    y = x / d;
  } else {
    y = x % d;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

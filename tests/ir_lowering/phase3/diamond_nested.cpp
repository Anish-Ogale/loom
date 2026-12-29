// Loom Phase 3 differential test: S1-S4 nested if/else diamonds (Stage B
// Core 2 Inc 2) — inner diamond inside the then-arm region, phi merges at
// two levels, live-ins unioned across arms.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c1, bool c2, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y;
  if (c1) {
    if (c2) {
      y = x / d;
    } else {
      y = x % d;
    }
  } else {
    y = x + d;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

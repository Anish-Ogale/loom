// Loom Phase 3 differential test: S1-S4 narrow signed i8/i16 operations
// inside Branch arms (Stage B Core 2 Inc 2) — narrow-width legalization
// chains (sext/mask) must work inside arm sub-nets exactly as in flat code.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::int8_t a, std::int16_t b) {
  inet::IoToken io = inet::io_start();
  std::int32_t y;
  if (c) {
    y = static_cast<std::int32_t>(a) + static_cast<std::int32_t>(b);
  } else {
    y = static_cast<std::int32_t>(a) - static_cast<std::int32_t>(b);
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 24));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

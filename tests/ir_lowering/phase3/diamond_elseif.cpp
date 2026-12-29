// Loom Phase 3 differential test: S1-S4 else-if chains + multi-variable phi
// merges (Stage B Core 2 Inc 2) — a 3-way else-if chain over bool conditions
// lowers to nested diamonds; two variables merge via phi at each level.
// Bool conditions avoid LLVM lowering the chain to a switch instruction.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c1, bool c2, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y;
  std::uint32_t z;
  if (c1) {
    y = x + d;
    z = x - d;
  } else if (c2) {
    y = x * d;
    z = x / d;
  } else {
    y = x ^ d;
    z = x | d;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(z));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(z >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

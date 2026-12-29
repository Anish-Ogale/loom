// Loom Phase 3 differential test: S1-S4 dead-branch laziness — guarded
// division by zero (Stage B Core 2 Inc 2) — when d==0 the else arm is
// selected and the trapping x/d in the then arm is NEVER evaluated.
// Native C++20 would be UB if the division executed; the guard ensures it
// does not. Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y;
  if (d != 0u) {
    y = x / d; // trapping op — only evaluated when d != 0
  } else {
    y = 42u; // safe fallback
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

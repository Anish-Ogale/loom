// Loom Phase 3 differential test: guarded div/rem by zero (Stage B Core 2
// Inc 3 Step 2.3 laziness) — when c is false the then arm (containing the
// trapping x/d and x%d with d == 0) is NEVER evaluated; the diamond
// structuring keeps the arm lazy (guarded evaluation, spec §6.8).
// Native C++20 would be UB if the division executed; the guard ensures it
// does not. Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y;
  if (c) {
    y = x / d + x % d; // trapping ops — only evaluated when c is true
  } else {
    y = 42u;           // safe fallback (d may be 0 here)
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

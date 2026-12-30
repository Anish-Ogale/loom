// Loom Phase 3 differential test: short-circuit && guarding a trapping
// RHS (Stage B Core 2 Inc 3 Step 2.3 laziness). The RHS x/d is evaluated
// ONLY when the LHS guard d != 0 holds; with d == 0 the trapping division
// never executes. The && lowers to nested guarded diamonds whose inner
// arm is lazy. Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y = (d != 0u && x / d > 3u) ? 1u : 0u;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

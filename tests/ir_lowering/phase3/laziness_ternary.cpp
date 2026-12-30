// Loom Phase 3 differential test: ternary ?: with a TRAPPING arm
// (Stage B Core 2 Inc 3 Step 2.3 laziness). The condition selects one
// arm lazily: with c == false the trapping x/d (d == 0) is never
// evaluated. Complementary to io_guarded_arms_ternary.cpp (effectful
// arm): this one proves trapping-arm laziness.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x, std::uint32_t d) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y = c ? x / d : 42u;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — i8/i16 loop-carried accumulators. The zero-extended
// storage invariant for narrow integers must be preserved inside the
// recursive loop sub-net (masking legalization on every iteration).
// Byte-exact vs native clang++ -O3 (wrapping at 8/16 bits verified with
// n=300).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint8_t sum = 0;
  std::uint16_t wide = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    sum = static_cast<std::uint8_t>(sum + i);
    wide = static_cast<std::uint16_t>(wide + sum);
  }
  io = inet::io_print_byte(std::move(io), sum);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(wide));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(wide >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — while loop with an inverted (eq-zero) exit condition
// and two loop-carried values. Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t sum = 0;
  std::uint32_t i = n;
  while (i > 0) {
    sum += i;
    i -= 1;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

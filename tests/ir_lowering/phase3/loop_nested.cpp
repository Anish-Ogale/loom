// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — nested for loops. The inner loop lowers to a recursive
// sub-net inside the outer loop's body regions; the inner loop's state
// init and live-ins include values defined in the outer loop header.
// Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n, std::uint32_t m) {
  inet::IoToken io = inet::io_start();
  std::uint32_t sum = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    for (std::uint32_t j = 0; j < m; ++j) {
      sum += i * j;
    }
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — f64 loop-carried value through the recursive sub-net:
// boxed f64 state crosses the call/return boundary each iteration and
// multi-use inside the loop body exercises vi:f64:fork / vi:f64:drop.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  double sum = 0.0;
  for (std::uint32_t i = 0; i < n; ++i) {
    sum += static_cast<double>(i) * 0.5;
  }
  std::uint32_t lo = static_cast<std::uint32_t>(sum);
  std::uint32_t hi = static_cast<std::uint32_t>(sum + sum); // multi-use: fork
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(lo));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(lo >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(hi));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(hi >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

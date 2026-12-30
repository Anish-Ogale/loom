// Loom Phase 3 differential test: direct recursion — factorial (Stage B
// Core 2 Inc 3 Step 2.2). Non-tail recursive call (the multiply happens
// after the call returns) with a both-return diamond guard.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t fact(std::uint32_t n) {
  if (n <= 1u) return 1u;
  return n * fact(n - 1u);
}

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = fact(n);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

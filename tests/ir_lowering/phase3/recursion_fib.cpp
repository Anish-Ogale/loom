// Loom Phase 3 differential test: direct recursion — fibonacci (Stage B
// Core 2 Inc 3 Step 2.2). Recursive calls lower to lazy ivm:graft nodes
// whose recursion unfolds only when executed; the if/else inside fib
// structures as a both-return diamond whose arms are region sub-nets.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t fib(std::uint32_t n) {
  if (n < 2u) return n;
  return fib(n - 1u) + fib(n - 2u);
}

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = fib(n);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

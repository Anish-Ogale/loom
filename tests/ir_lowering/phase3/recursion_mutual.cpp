// Loom Phase 3 differential test: mutual recursion — even/odd (Stage B
// Core 2 Inc 3 Step 2.2). Two functions call each other in a cycle; both
// lower to lazy ivm:graft nodes that unfold only when executed. The bool
// return legalizes through the i1 -> n32 0/1 mapping; the entry's ternary
// on the result structures as a diamond.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static bool is_odd(std::uint32_t n);
__attribute__((noinline)) static bool is_even(std::uint32_t n) {
  if (n == 0u) return true;
  return is_odd(n - 1u);
}
__attribute__((noinline)) static bool is_odd(std::uint32_t n) {
  if (n == 0u) return false;
  return is_even(n - 1u);
}

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = is_even(n) ? 1u : 0u;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

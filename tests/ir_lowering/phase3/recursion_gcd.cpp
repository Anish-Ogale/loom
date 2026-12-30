// Loom Phase 3 differential test: direct recursion — GCD (Stage B Core 2
// Inc 3 Step 2.2). Tail-recursive two-argument self-call with a trapping
// rem in the recursive argument (guarded by the b == 0 base case).
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t gcd(std::uint32_t a,
                                                   std::uint32_t b) {
  if (b == 0u) return a;
  return gcd(b, a % b);
}

void phase3_entry(std::uint32_t a, std::uint32_t b) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = gcd(a, b);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

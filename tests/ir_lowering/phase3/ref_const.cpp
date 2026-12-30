// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// const T& read-only borrows. The callee receives a value input with ZERO
// output wire (spec §5.1); the caller preserves ownership via explicit δ
// duplication (the @inet.dup on the multi-use value in the caller).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) std::int32_t read_plus(const std::int32_t &x) {
  return x + 1;
}

__attribute__((noinline)) std::int32_t read_both(const std::int32_t &a,
                                                  const std::int32_t &b) {
  return a + b;
}

void phase3_entry(std::int32_t v) {
  inet::IoToken io = inet::io_start();
  std::int32_t x = v;
  std::int32_t r1 = read_plus(x);
  std::int32_t r2 = read_both(x, x); // two borrows of same object: ALLOWED
  std::int32_t r3 = x + r1 + r2;     // x still owned here
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r3 >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

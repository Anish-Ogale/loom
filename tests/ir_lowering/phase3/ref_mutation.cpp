// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// exclusive T& in-place scalar mutation across a noinline call boundary.
// The callee's T& param lowers to an (in, out) wire pair: the caller
// passes the current value as `in`, the callee returns the updated value
// as `out`, and the caller resumes with the out wire as the unique new
// owner (spec §5.1, architecture §5.3).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void increment(std::int32_t &x) { x = x + 1; }

__attribute__((noinline)) std::int32_t add_to(std::int32_t &x, std::int32_t v) {
  x = x + v;
  return x;
}

void phase3_entry(std::int32_t a) {
  inet::IoToken io = inet::io_start();
  std::int32_t x = a;
  increment(x);
  std::int32_t r = add_to(x, 5);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(x));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(x >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

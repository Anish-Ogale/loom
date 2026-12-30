// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// chained calls passing T& through multiple boundaries (sequential calls
// on the same variable), plus narrow integer (i8 signed wrap) and f64 ref
// params exercising the zext storage invariant and vi:f64:fork/drop inside
// (in,out) wire pairs.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void bump(std::int32_t &x) { x = x + 1; }

__attribute__((noinline)) void narrow_wrap(std::int8_t &v) {
  v = static_cast<std::int8_t>(v + 100);
}

__attribute__((noinline)) void f64_scale(double &d, double factor) {
  d = d * factor;
}

void phase3_entry(std::int32_t n, std::int32_t small, double f) {
  inet::IoToken io = inet::io_start();
  std::int32_t x = n;
  bump(x);
  bump(x); // sequential calls on the same variable (chained T& passing)
  std::int8_t narrow = static_cast<std::int8_t>(small);
  narrow_wrap(narrow);
  double d = f;
  f64_scale(d, 2.0);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(x));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(x >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(narrow));
  std::uint32_t dbits = static_cast<std::uint32_t>(d);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(dbits));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(dbits >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

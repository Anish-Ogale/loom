// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// REGRESSION (Watchdog HIGH-1): all-constant multi-value return structs.
// When every struct field is constant, IRBuilder's constant folder would
// collapse the insertvalue chain; the transform must emit real
// InsertValueInst nodes so the middle-end's chain tracing finds every field.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void const_outs(std::int32_t &a, std::int32_t &b) {
  b = 2;
  a = 1; // both stores are constants → all-constant return struct
}

__attribute__((noinline)) std::int32_t const_ret_and_out(std::int32_t &o) {
  o = 42;     // constant out
  return 7;   // constant original return → all-constant struct {7, 42}
}

void phase3_entry(std::int32_t x) {
  inet::IoToken io = inet::io_start();
  std::int32_t a = x, b = x;
  const_outs(a, b);
  std::int32_t o = x;
  std::int32_t r = const_ret_and_out(o);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(a));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(b));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(o));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

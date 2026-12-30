// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// REGRESSION (Watchdog CRITICAL-1): store-then-load through a ref param.
// The load after the store must observe the STORED value, not the pre-call
// in-value. Cleanup's instcombine forwards adjacent store→load pairs, but a
// may-alias intervening store blocks forwarding, leaving a surviving load
// that the transform must resolve to the current (stored) value.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) std::int32_t store_load(std::int32_t &a,
                                                   std::int32_t &b) {
  a = 1;
  b = 2;          // may-alias store blocks instcombine forwarding of a's load
  return a + b;   // load of a AFTER the store: must read 1, not the in-value
}

__attribute__((noinline)) std::int32_t read_then_write(std::int32_t &a) {
  std::int32_t before = a; // load BEFORE any store: reads the in-value
  a = before + 10;
  return before;
}

void phase3_entry(std::int32_t x, std::int32_t y) {
  inet::IoToken io = inet::io_start();
  std::int32_t a = x, b = y;
  std::int32_t r1 = store_load(a, b);
  std::int32_t c = x;
  std::int32_t r2 = read_then_write(c);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(a));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(b));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(c));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

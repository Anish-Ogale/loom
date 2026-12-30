// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// multi-ref params: void swap(int&, int&) lowers each T& to an (in, out)
// wire pair; the call returns both out values as a multi-result struct.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void swap(std::int32_t &a, std::int32_t &b) {
  std::int32_t t = a;
  a = b;
  b = t;
}

void phase3_entry(std::int32_t x, std::int32_t y) {
  inet::IoToken io = inet::io_start();
  std::int32_t a = x;
  std::int32_t b = y;
  swap(a, b);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(a));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(a >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(b));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(b >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

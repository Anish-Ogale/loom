// Loom Phase 3 differential test: function calls — call chains, multi-use
// of params (δ trees), multi-use across call boundaries, and helpers with
// multiple params. Straight-line subset only (recursion requires
// conditionals, which are a documented multi-BB blocker).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

static std::uint32_t helper2(std::uint32_t p, std::uint32_t q) {
  return p * q + p;   // multi-use of p (δ)
}

static std::uint32_t mid(std::uint32_t x) {
  return helper2(x, 3u) + helper2(x + 1u, 2u);   // x used across calls (δ)
}

static std::uint32_t top(std::uint32_t x, std::uint32_t y) {
  return mid(x) + mid(y) + x;                    // x multi-use: call + add
}

void phase3_entry(std::uint32_t x, std::uint32_t y) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r0 = top(x, y);
  std::uint32_t r1 = mid(x + y);
  std::uint32_t r2 = helper2(x, y) + helper2(y, x);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r1 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r2 >> 8));
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: S1-S4 f64 live-in/live-out across Branch
// arms (Stage B Core 2 Inc 2) — f64 values flow into and out of both arms;
// multi-use f64 inside an arm exercises vi:f64:fork δ duplication.
// The noinline helper in the else arm prevents instcombine from folding the
// diamond into an eager select (LOOM-MID-077).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static double scale(double v) { return v * 2.0; }

void phase3_entry(bool c, double x) {
  inet::IoToken io = inet::io_start();
  double y;
  if (c) {
    y = x + 1.0;
  } else {
    y = scale(x);
  }
  // Multi-use of y across the merge: fork δ on the branch output.
  std::uint32_t lo = static_cast<std::uint32_t>(y);
  std::uint32_t hi = static_cast<std::uint32_t>(y + y);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(lo));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(lo >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(hi));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(hi >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

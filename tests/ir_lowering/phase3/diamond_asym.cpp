// Loom Phase 3 differential test: S1-S4 asymmetric IO branch (Stage B
// Core 2 Inc 2) — the then-arm prints, the else-arm is empty and is
// promoted to HasIO=true with pass-through io_start/io_finish markers
// (VER-134 arm-marking equality). This run takes the promoted else-arm.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c) {
    io = inet::io_print_char(std::move(io), x);
  }
  inet::io_finish(std::move(io));
}

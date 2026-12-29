// Loom Phase 3 differential test: S1-S4 IO threading through branches
// (Stage B Core 2 Inc 2) — IO operations inside both arms; the parent
// keeps no io_start/io_finish of its own (task §2.2) and each arm carries
// io_start/io_finish portal marker nodes.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c) {
    io = inet::io_print_char(std::move(io), x);
  } else {
    io = inet::io_print_char(std::move(io), x + 1u);
  }
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — IO before, inside, and after a loop. The LLVM token is
// loop-carried through a header token phi; the token cannot cross the sub-
// net boundary as a value, so the loop sub-net carries structural IO
// portals (io_start/io_finish markers) and the parent's token chain skips
// the loop Call (emitter IO-continuation redirect). io_start() inside a
// loop body remains rejected upstream (LOOM-MID-043).
// Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  io = inet::io_print_char(std::move(io), 65u); // before
  std::uint32_t sum = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    sum += i;
    io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(i)); // inside
  }
  io = inet::io_print_char(std::move(io), 10u); // after
  inet::io_finish(std::move(io));
}

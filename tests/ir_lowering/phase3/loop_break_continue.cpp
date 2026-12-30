// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — break and continue in sequential loops. The trapping
// division in each conditional arm keeps the branch real (instcombine
// cannot fold it into an eager select, which is Step 2.4 scope). break
// exits through an exit arm returning per-edge live-out slot values
// (exit-phi merge at the loop exit); continue reconverges at the latch
// through a merge diamond with a latch phi. The two loops are sequential:
// the second loop's header is the first loop's exit block.
// Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t sum = 0;
  // Loop 1: continue
  for (std::uint32_t i = 0; i < n; ++i) {
    if (i % 2u == 0u) {
      sum += n / (i + 1u);
      continue;
    }
    sum += i;
  }
  // Loop 2: break
  for (std::uint32_t j = 0; j < n; ++j) {
    if (sum > 100u) {
      sum += n / (j + 1u);
      break;
    }
    sum += j;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

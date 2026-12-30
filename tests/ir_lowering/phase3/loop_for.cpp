// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) — basic for loop with a loop-carried accumulator. The
// loop lowers to a recursive sub-net `<entry>.loop0` (state = header phis,
// live-ins = loop-invariant values); the back edge becomes a lazy
// ivm:graft self-call and the parent emits one Call with the initial
// state. Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t sum = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    sum += i;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

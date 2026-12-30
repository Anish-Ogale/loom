// Loom Phase 3 differential test: DENSE multi-way switch lowering
// (Stage B Core 2 Inc 3 Step 2.3). A switch with consecutive case values
// and a default lowers to a chain of binary branches
// (if (x==v1) A1 else if (x==v2) A2 ... else D) — see
// lowerOneSwitch in MiddleEndPipeline.cpp for the documented
// chained-binary vs N+1-arm design choice. The else-if chain structures
// as nested S1-S4 diamonds; the case values merge through the phi at the
// common merge block (including the case that cleanup threads directly
// from the switch block into the merge). Byte-exact vs native
// clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r;
  switch (x) {
    case 0u: r = 10u; break;
    case 1u: r = 20u; break;
    case 2u: r = 30u; break;
    case 3u: r = 40u; break;
    default: r = 99u; break;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: SPARSE multi-way switch lowering
// (Stage B Core 2 Inc 3 Step 2.3). Widely-separated case values keep a
// real SwitchInst terminator through curated cleanup (unlike dense
// switches, which instcombine may re-form); the chained-binary lowering
// compares the condition against each case value in turn. Byte-exact vs
// native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r;
  switch (x) {
    case 1u: r = 10u; break;
    case 100u: r = 20u; break;
    case 10000u: r = 30u; break;
    default: r = 99u; break;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: switch with IO ARMS (Stage B Core 2
// Inc 3 Step 2.3). Each case arm performs an io_print_char; the
// chained-binary lowering turns the switch into a nested diamond chain
// whose arms are IO-bearing regions, so the threaded-IO machinery
// (io_start/io_finish portals, VER-134 identical arm markings, structural
// token chain) must carry the effect token through exactly one arm.
// Complements io_guarded_arms_switch.cpp (whose two-way switch clang
// lowers to a plain icmp diamond): this one keeps a real multi-way
// SwitchInst through cleanup. Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  switch (x) {
    case 0u:
      io = inet::io_print_char(std::move(io), 65u);
      break;
    case 1u:
      io = inet::io_print_char(std::move(io), 66u);
      break;
    case 2u:
      io = inet::io_print_char(std::move(io), 67u);
      break;
    default:
      io = inet::io_print_char(std::move(io), 88u);
      break;
  }
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: DEFAULT-ONLY switch (Stage B Core 2
// Inc 3 Step 2.3) — the degenerate N=0 case of the chained-binary switch
// lowering (a plain unconditional branch to the default destination).
// Curated cleanup folds this shape away before lowering in practice; the
// test locks in that the degenerate form passes through the pipeline
// end-to-end. Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = 1u;
  switch (x) {
    default: r = 77u; break;
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: S1-S4 nested IO branches + sequential
// io_* calls inside arms (Stage B Core 2 Inc 2) — an inner if/else inside
// an outer IO arm; multiple sequential io_print_* calls within one arm
// verify CurIO save/restore across nested Branch nodes. All real IO ops
// are inside branch arms (none outside), matching the emitter's IO-context
// model where the context cannot continue past an IO-arm Branch.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c1, bool c2, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c1) {
    if (c2) {
      io = inet::io_print_char(std::move(io), x);
      io = inet::io_print_char(std::move(io), 66u); // 'B'
    } else {
      io = inet::io_print_char(std::move(io), 67u); // 'C'
      io = inet::io_print_char(std::move(io), 68u); // 'D'
    }
  } else {
    io = inet::io_print_char(std::move(io), 69u); // 'E'
  }
  inet::io_finish(std::move(io));
}

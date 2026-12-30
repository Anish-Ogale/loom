// Loom Phase 3 differential test: MIXED IO with io_finish directly after
// the branch (Stage B Core 2 Inc 3). Shape:
//   print('['); if (c) print(x); else print(x+1); io_finish();
// IO before the branch and inside both arms, with the region's own
// io_finish call immediately after the Branch — the post-branch token
// context is the Branch's NextIO output (emitter IOContinuation redirect
// applies to the io_finish chain check and the io_out portal name).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  io = inet::io_print_char(std::move(io), 91u);        // '[' pre-branch
  if (c) {
    io = inet::io_print_char(std::move(io), x);        // then-arm IO
  } else {
    io = inet::io_print_char(std::move(io), x + 1u);   // else-arm IO
  }
  inet::io_finish(std::move(io));                      // directly after branch
}

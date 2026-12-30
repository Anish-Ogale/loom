// Loom Phase 3 differential test: MIXED IO with no pre-branch IO op
// (Stage B Core 2 Inc 3). Shape:
//   io_start(); if (c) print(x); else print(x+1); print(']'); io_finish();
// IO inside both arms and after the branch only — the post-branch print's
// NetIR token input is the io_start output wire itself (the structural
// chain skips the Branch), so the emitter's IOContinuation redirect maps
// the io_start wire name to the Branch's NextIO context.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c) {
    io = inet::io_print_char(std::move(io), x);        // then-arm IO
  } else {
    io = inet::io_print_char(std::move(io), x + 1u);   // else-arm IO
  }
  io = inet::io_print_char(std::move(io), 93u);        // ']' post-branch
  inet::io_finish(std::move(io));
}

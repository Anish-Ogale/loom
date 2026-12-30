// Loom Phase 3 differential test: NESTED mixed IO (Stage B Core 2 Inc 3) —
// own IO operations both outside and inside an INNER branch, all within an
// outer IO arm. Shape:
//   io_start();
//   if (c1) { print('['); if (c2) print(x); else print(x+1); print(']'); }
//   else   { print('E'); }
//   io_finish();
// The outer then-arm region carries its own IO ops around a child IO
// diamond: it anchors on an io_start MARKER node, threads the token through
// pre-inner-branch ops -> inner Branch -> post-inner-branch ops, and closes
// with a trailing io_finish marker. The top-level region keeps the all-IO-
// in-arms mode (its own io_start/io_finish calls are dropped).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c1, bool c2, std::uint32_t x) {
  inet::IoToken io = inet::io_start();
  if (c1) {
    io = inet::io_print_char(std::move(io), 91u);      // '[' outer-arm own op
    if (c2) {
      io = inet::io_print_char(std::move(io), x);      // inner then-arm IO
    } else {
      io = inet::io_print_char(std::move(io), x + 1u); // inner else-arm IO
    }
    io = inet::io_print_char(std::move(io), 93u);      // ']' outer-arm own op
  } else {
    io = inet::io_print_char(std::move(io), 69u);      // 'E' outer else arm
  }
  inet::io_finish(std::move(io));
}

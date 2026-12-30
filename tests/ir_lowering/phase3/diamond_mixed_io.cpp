// Loom Phase 3 differential test: MIXED IO — IO operations both inside and
// outside branch arms in one region (Stage B Core 2 Inc 3). Shape:
//   print('['); if (c) print(x); else print(x+1); print(']');
// i.e. IO before the branch, IO inside both arms, IO after the branch — all
// in one region. The io_start call stays exactly once at the top of the
// region and io_finish exactly once at the bottom; the token threads
// sequentially through pre-branch ops -> Branch (arms thread CurIO->NextIO)
// -> post-branch ops.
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
  io = inet::io_print_char(std::move(io), 93u);        // ']' post-branch
  inet::io_finish(std::move(io));
}

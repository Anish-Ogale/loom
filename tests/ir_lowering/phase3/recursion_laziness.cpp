// Loom Phase 3 differential test: guarded infinite SELF-recursion
// (Stage B Core 2 Inc 3 Step 2.2) — pure-recursion variant of
// loop_laziness.cpp. Here the guard and the diverging self-call live
// inside the recursive function itself (a both-return diamond in rec),
// whereas loop_laziness.cpp guards the call from the entry. With c=true
// the else arm is never selected, so the lazy ivm:graft self-call never
// unfolds and the program terminates. Only guarded argsets are run
// (c=true); the diverging arm must never be evaluated.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t rec(std::uint32_t n, bool c) {
  if (c) return n + 1u;  // safe arm
  return rec(n + 1u, c); // diverging self-call — NEVER evaluated when c
}

void phase3_entry(bool c, std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r = rec(n, c);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

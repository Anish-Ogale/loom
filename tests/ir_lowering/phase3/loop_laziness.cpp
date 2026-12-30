// Loom Phase 3 differential test: guarded infinite recursion (Stage B
// Core 2 Inc 3 Step 2.1) — direct recursion is now allowed (the same lazy
// ivm:graft mechanism as loop sub-net self-calls). inf_rec diverges if
// ever executed; with c=true the else arm is never selected, so its graft
// never unfolds and the program terminates. Only guarded argsets are
// run (c=true); the diverging arm must never be evaluated.
// Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

// Infinite self-recursion with no base case: diverges if ever executed.
__attribute__((noinline)) static std::uint32_t inf_rec(std::uint32_t n) {
  return inf_rec(n + 1u);
}

void phase3_entry(bool c, std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r;
  if (c) {
    r = n + 1u;          // safe arm
  } else {
    r = inf_rec(n);      // diverging arm — NEVER evaluated when c is true
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

// Loom Phase 3 differential test: natural loop lowering (Stage B Core 2
// Inc 3 Step 2.1) with CONDITIONAL IO inside the loop body — the IO token
// bypasses the io_print_byte call on some paths (even i), so the token
// flows through a header token phi <-> latch merge token phi CYCLE.
// Watchdog Core 2 Inc 3 Finding 1: the previous defer-until-classified
// token fixpoint deadlocked on such token-phi cycles (each phi waited for
// the other) and the final pass falsely rejected the program as "phi node
// mixing effect-token and non-token values"; identifyTokenValues now
// classifies all-token phi cycles correctly via an order-independent
// token-flow fixpoint. Byte-exact vs native clang++ -O3.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  io = inet::io_print_char(std::move(io), 91u); // '[' before
  for (std::uint32_t i = 0; i < n; ++i)
    if (i % 2u == 1u)
      io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(i)); // odd i only
  io = inet::io_print_char(std::move(io), 93u); // ']' after
  io = inet::io_print_char(std::move(io), 10u); // newline
  inet::io_finish(std::move(io));
}

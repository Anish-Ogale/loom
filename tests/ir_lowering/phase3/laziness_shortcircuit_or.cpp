// Loom Phase 3 differential test: short-circuit || guarding a DIVERGING
// RHS (Stage B Core 2 Inc 3 Step 2.3 laziness). The RHS call inf_rec(n)
// diverges if ever executed; with c == true the LHS short-circuits and
// the lazy graft never unfolds. Only c=true argsets are run.
// Byte-exact vs native clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) static std::uint32_t inf_rec(std::uint32_t n) {
  return inf_rec(n + 1u); // diverges if ever executed
}

void phase3_entry(bool c, std::uint32_t n) {
  inet::IoToken io = inet::io_start();
  std::uint32_t y = (c || inf_rec(n) > 0u) ? 1u : 0u;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(y));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

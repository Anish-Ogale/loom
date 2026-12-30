// Loom Phase 3 differential test: Stage B Core 3 — RefToWirePair
// write-only T& output parameter. The callee never reads the `in` value;
// the in wire is erased (ε) inside the callee with ZERO spurious δ nodes
// and no dummy initial value — the caller's actual current value flows
// into the in wire exactly once and is erased (spec §5.1 (in,out) pair;
// the write-only case is the degenerate form where in is unused).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) void set_to(std::int32_t &out, std::int32_t v) {
  out = v; // write-only: out is never read
}

__attribute__((noinline)) std::int32_t compute_and_set(std::int32_t &out,
                                                        std::int32_t a,
                                                        std::int32_t b) {
  out = a * b; // write-only out + separate return value
  return a + b;
}

void phase3_entry(std::int32_t x, std::int32_t y) {
  inet::IoToken io = inet::io_start();
  std::int32_t result = 0;
  set_to(result, x);
  std::int32_t sum = compute_and_set(result, x, y);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(result));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(result >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sum >> 8));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

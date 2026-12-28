// Loom Phase 3 differential test: i1 boolean ops + bool return
// (Stage B gate ticket 1 — regression for the pre-existing VER-090 bug).
// Post-cleanup instcombine narrows C++ bool &/|/^ back to i1 and/or/xor;
// the deferred narrow-binop path previously retyped i1 results to n32(1)
// ("u1"), which the netir format rejects (LOOM-VER-090) — valid bool code
// could not compile (fail-closed, but a real bug). i1 and/or/xor now lower
// directly on boolean (n32 0/1) wires with boolean result type; signed i1
// predicates and non-and/or/xor i1 opcodes clean-reject conservatively.
// The bool return exercises the exact VER-090 shape (returns u1 -> bool).
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

bool phase3_entry(bool a, bool b) {
  inet::IoToken io = inet::io_start();
  bool r0 = a & b;               // and i1 (post-cleanup)
  bool r1 = a | b;               // or i1
  bool r2 = a ^ b;               // xor i1
  bool r3 = !a;                  // xor i1 with true
  bool r4 = a == b;              // icmp eq i1
  bool r5 = a != b;              // icmp ne i1
  bool r6 = (a & b) | (a ^ !b);  // nested: multi-use δ on i1 wires
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r5));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r6));
  inet::io_finish(std::move(io));
  return r0;                     // bool return — the VER-090 regression shape
}

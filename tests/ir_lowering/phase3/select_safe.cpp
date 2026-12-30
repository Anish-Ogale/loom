// Loom Phase 3 differential test: SAFE select lowering (Stage B Core 2
// Inc 3 Step 2.4). A select whose operands are pure, non-trapping, and
// guaranteed-terminating (constants, arguments, results of add/sub/mul/
// and/or/xor/shl/shr, icmp/fcmp, casts) lowers EAGERLY as bit-select
// arithmetic over n32 cells:
//   result = f ^ ((t ^ f) & (0 - c))
// with c the 0/1 boolean condition wire (c=0 -> mask 0 -> result f;
// c=1 -> mask all-ones -> result t). Exact for wrapping n32 arithmetic,
// narrow zero-extended cells, and the 0/1 boolean representation.
// Covered shapes: argument/binop/bitwise/shift/constant operands, an
// icmp condition, a select feeding a branch condition, and a select
// inside a diamond arm (structuring mode). Byte-exact vs native
// clang++ -O3 -ffp-contract=off.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(bool c, std::uint32_t a, std::uint32_t b) {
  inet::IoToken io = inet::io_start();
  std::uint32_t r0 = c ? a : b;                    // argument operands
  std::uint32_t r1 = c ? a + b : a - b;            // pure binop operands
  std::uint32_t r2 = c ? (a & b) : (a | b);        // bitwise operands
  std::uint32_t r3 = c ? (a << 2u) : (b >> 1u);     // shift operands
  std::uint32_t r4 = c ? 7u : 9u;                   // constant operands
  std::uint32_t r5 = (a != b) ? (a ^ b) : (a + b); // icmp condition
  std::uint32_t sel = c ? a : b;                   // feeds branch condition
  std::uint32_t r6;
  if (sel > 50u) {
    r6 = sel + 1u;
  } else {
    r6 = c ? a + b : a - b;                        // select inside an arm
  }
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r5));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(r6));
  io = inet::io_print_char(std::move(io), 10u);
  inet::io_finish(std::move(io));
}

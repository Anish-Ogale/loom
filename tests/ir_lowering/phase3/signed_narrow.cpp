// Loom Phase 3 differential test: signed narrow-width consumption chains
// (scalar-mapping §4). Watchdog Stage A round 1 regression coverage:
//  - F-1: sext i8->i16 across a noinline call boundary, observed through
//    FULL 4-byte prints of the zext'd result and narrow shifts. An
//    unmasked 32-bit sext result (merely retyped to i16) leaked garbage
//    high bits into narrow consumers — silent wrong-code; fixed by masking
//    sext-to-narrow results to the destination width.
//  - F-2: negative i8/i16 params, narrow signed comparisons (icmp slt/sge
//    i16 survive curated cleanup — verified by probe), narrow ashr i16
//    (deferred narrow binop path with operand sext chains), signed
//    sdiv/srem with negative operands (post-cleanup these are sext->i32 +
//    sdiv/srem i32 + trunc: instcombine does not narrow division, so the
//    LegalizeCast SExt chain + i32 primitives are what source-level C++
//    exercises — probe evidence in artifacts/phase-3/stageA-fixes/), and
//    32-bit ashr with all four result bytes printed (ashr vs lshr
//    observable). Comparison results are printed via plain zext (bool
//    arithmetic would lower to select, clean-rejected LOOM-MID-077).
// Straight-line subset only. Params keep the body non-foldable; the
// harness compares IVM stdout against native clang++ -O3 byte-for-byte.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) std::int16_t widen(std::int8_t y) {
  return y; // sext i8 -> i16 across the call boundary (F-1 regression)
}

__attribute__((noinline)) std::int16_t signed_ops(std::int16_t a,
                                                  std::int16_t b) {
  // Manifest args keep b != 0 and avoid INT16_MIN / -1 (defined div/rem).
  std::int16_t h = a >> 2; // ashr i16 post-cleanup (narrow binop path)
  std::int16_t q = a / b;  // sext->i32 sdiv + trunc post-cleanup
  std::int16_t r = a % b;  // sext->i32 srem + trunc post-cleanup
  return static_cast<std::int16_t>(h + q + r);
}

void phase3_entry(std::int8_t y, std::int16_t a, std::int16_t b,
                  std::int16_t c, std::int32_t sa) {
  inet::IoToken io = inet::io_start();
  // F-1 regression: sext-to-narrow result observed across the call boundary.
  std::int16_t wide = widen(y);
  std::uint32_t w =
      static_cast<std::uint32_t>(static_cast<std::uint16_t>(wide));
  std::uint16_t wsh = static_cast<std::uint16_t>(wide) >> 4;
  std::uint16_t winc = static_cast<std::uint16_t>(wide) + 1u;
  // F-2: narrow signed ops with negative operands.
  std::int16_t so = signed_ops(a, b);
  std::uint32_t sop =
      static_cast<std::uint32_t>(static_cast<std::uint16_t>(so));
  // F-2: narrow signed comparisons with negative operands (independent
  // operand pairs so instcombine cannot fold one into the other).
  bool lt = a < b; // icmp slt i16 post-cleanup
  bool ge = a >= c; // icmp sge i16 post-cleanup
  std::uint32_t vlt = static_cast<std::uint32_t>(lt);
  std::uint32_t vge = static_cast<std::uint32_t>(ge);
  // F-2: 32-bit ashr with all four bytes printed (ashr != lshr observable).
  std::uint32_t ashr = static_cast<std::uint32_t>(sa >> 7);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(w));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(w >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(w >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(w >> 24));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(wsh));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(wsh >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(winc));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(winc >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sop));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(sop >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(vlt));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(vge));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(ashr));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(ashr >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(ashr >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(ashr >> 24));
  inet::io_finish(std::move(io));
}

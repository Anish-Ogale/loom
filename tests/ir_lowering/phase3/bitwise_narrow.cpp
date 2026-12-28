// Loom Phase 3 differential test: bitwise ops, shifts, and narrow-width
// (u8/i8/u16/i16) wrap/masking/sign-extension legalization (scalar-mapping
// §4). Straight-line subset only. Params keep the body non-foldable; the
// harness compares IVM stdout against native clang++ -O3 byte-for-byte.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t a, std::uint32_t b, std::uint8_t x,
                  std::int8_t y) {
  inet::IoToken io = inet::io_start();
  std::uint32_t band = a & b;
  std::uint32_t bor = a | b;
  std::uint32_t bxor = a ^ b;
  std::uint32_t shl = a << 3;
  std::uint32_t lshr = a >> 5;
  std::int32_t sa = static_cast<std::int32_t>(a);
  std::uint32_t ashr = static_cast<std::uint32_t>(sa >> 7); // arithmetic shr
  // Narrow-width wrap: u8 arithmetic promotes to int, result truncated back
  // to u8 (mask legalization); i8 sign-extends on widening (sext chain).
  std::uint8_t nadd = static_cast<std::uint8_t>(x + 200u);  // wraps mod 256
  std::uint8_t nmul = static_cast<std::uint8_t>(x * 3u);
  std::int16_t wide = static_cast<std::int16_t>(y);         // sext i8->i16
  std::uint16_t zwide = static_cast<std::uint16_t>(x);     // zext u8->u16
  std::uint8_t back = static_cast<std::uint8_t>(wide);      // trunc i16->i8
  std::uint32_t v0 = band;
  std::uint32_t v1 = bor;
  std::uint32_t v2 = bxor;
  std::uint32_t v3 = shl;
  std::uint32_t v4 = lshr;
  std::uint32_t v5 = ashr;
  std::uint32_t v6 = nadd;
  std::uint32_t v7 = nmul;
  std::uint32_t v8 = static_cast<std::uint32_t>(static_cast<std::uint16_t>(wide));
  std::uint32_t v9 = static_cast<std::uint32_t>(back) + zwide;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v6));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v7));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v8 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v9));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v9 >> 8));
  inet::io_finish(std::move(io));
}

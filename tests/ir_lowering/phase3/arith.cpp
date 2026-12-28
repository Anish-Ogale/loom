// Loom Phase 3 differential test: 32-bit scalar arithmetic, comparisons
// (including swapped-operand gt/ge), and wrap-around edge cases.
// Straight-line subset only (no conditionals/loops/arrays — multi-BB CFG
// lowering is a documented Phase 2B blocker). The demo takes params so
// curated -O3 cannot constant-fold the body; the Phase 3 harness supplies
// the args at the iv:main wrapper and compares IVM stdout against native
// clang++ -O3 byte-for-byte.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t a, std::uint32_t b, std::int32_t c) {
  inet::IoToken io = inet::io_start();
  std::uint32_t add = a + b;   // wrapping add
  std::uint32_t sub = a - b;   // wrapping sub
  std::uint32_t mul = a * b;   // wrapping mul
  std::uint32_t q = a / b;     // checked div (args chosen with b != 0)
  std::uint32_t r = a % b;     // checked rem
  std::int32_t sadd = c + 1;   // signed add
  std::int32_t sdiv = c / 2;   // signed div (vi:i32:div)
  bool gt = a > b;             // swapped-operand unsigned cmp
  bool ge = c >= 0;            // swapped-operand signed cmp
  bool lt = a < b;
  bool eq = a == b;
  std::uint32_t v0 = add;
  std::uint32_t v1 = sub;
  std::uint32_t v2 = mul;
  std::uint32_t v3 = q;
  std::uint32_t v4 = r;
  std::uint32_t v5 = static_cast<std::uint32_t>(sadd);
  std::uint32_t v6 = static_cast<std::uint32_t>(sdiv);
  std::uint32_t v7 = static_cast<std::uint32_t>(gt);
  std::uint32_t v8 = static_cast<std::uint32_t>(ge);
  std::uint32_t v9 = static_cast<std::uint32_t>(lt);
  std::uint32_t v10 = static_cast<std::uint32_t>(eq);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v6));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v6 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v7));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v9));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v10));
  inet::io_finish(std::move(io));
}

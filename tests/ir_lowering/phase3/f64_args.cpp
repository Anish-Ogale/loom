// Loom Phase 3 differential test: f64 entry args (LOOM-BE-014, Stage B
// 2026-12-28 — previously an emitter clean-reject). The iv:main wrapper
// materializes the boxed f64 from its 64-bit IEEE pattern via a
// vi:f64:from_bits(lo, hi) merge tree (same pattern as Const-F64 emission;
// mirrors upstream construct_f64s). The entry param is multi-use, so the
// boxed-f64 δ (vi:f64:fork) on an entry arg is exercised too.
// Straight-line subset only; harness compares IVM stdout against native
// clang++ -O3 byte-for-byte.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(double d, std::int32_t i) {
  inet::IoToken io = inet::io_start();
  // Multi-use f64 entry arg: fork δ inside the entry net.
  double e = d * 2.0; // separate statements: no llvm.fmuladd (MID-027)
  double f = d + 1.0;
  std::uint32_t v0 = static_cast<std::uint32_t>(e); // f64 -> u32
  std::uint32_t v1 = static_cast<std::uint32_t>(f);
  std::uint32_t v2 = static_cast<std::uint32_t>(i);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 24));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2 >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2 >> 24));
  inet::io_finish(std::move(io));
}

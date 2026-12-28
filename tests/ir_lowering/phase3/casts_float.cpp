// Loom Phase 3 differential test: casts and float conversions — int<->float
// conversions, f32/f64 arithmetic, and f64 multi-use (boxed-f64 δ via
// vi:f64:fork). Straight-line subset only. f64 values are constructed
// inside the body from literals/conversions (f64 entry args are supported
// since Stage B 2026-12-28, LOOM-BE-014 — see f64_args.cpp). Note: i32<->f32 bitcast primitives
// (vi:f32:to_bits/from_bits) are implemented in the middle-end and emitter
// but not exercised here — std::bit_cast is not in the Phase 1 opaque
// allowlist, so no source-level bitcast is available in the subset.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t ubits, std::int32_t i, float f) {
  inet::IoToken io = inet::io_start();
  // f32 <-> i32 bitcast round trip (vi:f32:to_bits / vi:f32:from_bits).
  float ffrom = static_cast<float>(ubits);       // uint->float conversion
  std::uint32_t bits = static_cast<std::uint32_t>(ffrom); // float->uint
  // int -> f32 -> int round trip.
  float fi = static_cast<float>(i);
  std::int32_t back = static_cast<std::int32_t>(fi);
  // f32 arithmetic on the param.
  float fsum = f + f;                            // multi-use f32 (copyable)
  float fprod = f * 3.0f;
  // f64: constructed from literal + conversion; multi-use exercises the
  // boxed-f64 δ (vi:f64:fork) and ε (vi:f64:drop) paths.
  double d = static_cast<double>(i) * 1.5;
  double e = d + d;                              // f64 δ (fork)
  // NB: kept as separate statements — a single `e * 2.0 - d` expression
  // makes clang form llvm.fmuladd.f64 (fp-contract), which has no exact
  // pinned primitive and is clean-rejected (LOOM-MID-027); see the phase-3
  // summary blocked-scope record.
  double g1 = e * 2.0;
  double g = g1 - d;                             // f64 arith + another fork
  std::uint32_t gi = static_cast<std::uint32_t>(g); // f64 -> u32 (to_n32)
  // f32 -> f64 -> f32 conversion round trip.
  double fwide = static_cast<double>(f);
  float fnarrow = static_cast<float>(fwide);
  std::uint32_t v0 = bits;
  std::uint32_t v1 = static_cast<std::uint32_t>(back);
  std::uint32_t v2 = static_cast<std::uint32_t>(fsum);
  std::uint32_t v3 = static_cast<std::uint32_t>(fprod);
  std::uint32_t v4 = gi;
  std::uint32_t v5 = static_cast<std::uint32_t>(fnarrow);
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 24));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5));
  inet::io_finish(std::move(io));
}

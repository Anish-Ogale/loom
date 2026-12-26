// Loom frontend positive test: inet/core.hpp approved scalar aliases and
// API-version constants
// Ticket T-304 (Phase 1 closeout, 2026-12-25). Derived from
// docs/00_LANGUAGE_SPEC.md §3.1 (approved scalars) and §7.1 (inet/core.hpp
// inventory: kApiVersionMajor/kApiVersionMinor + i8/u8/i16/u16/i32/u32/f32/f64).
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd.
// Regression coverage for the T-301a finding that core.hpp-including TUs
// false-fired 10x LOOM-STD-012 under -I before the core.hpp symbols were
// added to the Opaque-Builtin Boundary allowlist (T-304).
#include <inet/core.hpp>

// The approved scalar aliases are usable value types and the API-version
// constants are compile-time declarations (spec §7.1). Multi-use of an f64
// is valid: f64 is copyable-via-primitive, not linear-only (spec §3.1).
int core_scalars_demo() {
  inet::i32 a = 40;
  inet::u32 b = 2u;
  inet::i32 c = a + static_cast<inet::i32>(b);
  inet::f64 d = 1.5;
  inet::f64 e = d + d; // copyable-via-primitive: multiple uses valid
  bool version_ok = inet::kApiVersionMajor == 0u && inet::kApiVersionMinor >= 1u;
  inet::u8 small = 7u;
  return version_ok && e > 0.0 && small < 10u ? c : 0;
}

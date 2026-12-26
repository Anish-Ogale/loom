//===- core.hpp - Loom approved public value-type facilities -*- C++ -*-===//
//
// Loom Phase 1, consolidated integration ticket T-301a (2026-12-25).
// Promoted from the reviewed Lane C draft (artifacts/proposals/
// core-hpp-draft.hpp) after the spec §3.1 scalar fold-in and the §7.1
// inventory recording landed in docs/00_LANGUAGE_SPEC.md.
//
// Role of inet/core.hpp (docs/00_LANGUAGE_SPEC.md section 7.1):
//   "common approved value-type facilities and compile-time declarations."
//
// What this header contains, and why:
//   1. API version constants          - compile-time declarations.
//   2. Approved scalar aliases        - the common approved value-type
//                                        facilities, transcribed from the
//                                        accepted Phase 0 record
//                                        docs/evidence/phase-0/scalar-mapping.md
//                                        section 2 (approved 2026-12-25) and
//                                        spec section 3.1.
//
// What this header deliberately DOES NOT contain:
//   - User-callable @inet.dup / @inet.erase: compiler-level operations only
//     (spec section 7). They must not appear in any public header.
//   - Thin wrappers around std:: facilities: excluded by decision OD-3
//     (pure LibTooling symbol allowlisting; no wrapper headers for std).
//   - Type-classification traits (is_copyable etc.): classification is the
//     frontend's job (architecture section 4.1); public traits would expand
//     the Opaque-Builtin Boundary allowlist surface (spec section 2.1).
//   - Anything from the Deferred Backlog (roadmap): std::tuple/std::pair,
//     64-bit integer support, dynamic containers, custom deleters.
//
// PD-1 (2026-12-25): pure interaction nets only; nothing here relates to
// native-code regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef INET_CORE_HPP
#define INET_CORE_HPP

#include <cstdint>

namespace inet {

/// Compile-time API version of the approved Loom public surface.
/// Bump MINOR for additive inventory changes, MAJOR for contract changes.
inline constexpr unsigned kApiVersionMajor = 0u;
inline constexpr unsigned kApiVersionMinor = 1u;

/// Approved scalar aliases (docs/evidence/phase-0/scalar-mapping.md section 2,
/// accepted 2026-12-25; spec section 3.1). Only the widths and encodings
/// supported by the pinned Clang 23.1.5 / IVM (VineLang/vine@cf0c325)
/// combination are approved.
///
/// Encoding notes (accepted clarifications, scalar-mapping.md sections 3-4):
///   - All integers up to 32 bits live in ivm:n32; unsigned types zero-extend,
///     signed types sign-extend. Narrow types (8/16-bit) require explicit
///     masking / sign-extension legalization after wrapping operations.
///   - i32 arithmetic wraps mod 2^32 (Loom defines i32 overflow as wrap).
///   - f32 is ivm:f32 (IEEE-754 bits as integer payload), inline copyable.
///   - f64 is COPYABLE-VIA-PRIMITIVE, not linear-only (spec section 3.1):
///     heap-boxed in the IVM, every duplication lowers to an explicit
///     vi:f64:fork and every erasure to vi:f64:drop. Because a defined
///     duplication primitive exists, const double& parameters and multiple
///     uses of a double remain valid; copies are made explicit per spec
///     section 4.2.
///   - bool is n32 0/1 with mandatory i1->n32 legalization in the
///     post-cleanup IR contract. Plain char is signed 8-bit on the pinned
///     host; fixed-width types are recommended over plain char.
///
/// Rejected as native scalars (do NOT alias): std::int64_t / std::uint64_t
/// (software (n32,n32) pair only if separately approved later), __int128,
/// long double, and any odd width.
using i8 = std::int8_t;    /// approved with n32 widening + masking rules
using u8 = std::uint8_t;   /// approved with n32 widening rules
using i16 = std::int16_t;  /// approved with n32 widening + masking rules
using u16 = std::uint16_t; /// approved with n32 widening rules
using i32 = std::int32_t;  /// approved; wrap mod 2^32; vi:i32:* op level
using u32 = std::uint32_t; /// approved; ivm:n32; vi:n32:*
using f32 = float;         /// approved; ivm:f32
using f64 = double;        /// approved; copyable-via-primitive
                           /// (vi:f64:fork / vi:f64:drop), NOT linear-only

/// bool and char are fundamental types and need no alias.

} // namespace inet

#endif // INET_CORE_HPP

//===- intrinsics.hpp - Loom public header: compiler ops and effectful I/O -===//
//
// Loom Phase 1, Lane C (ticket T-203). Public header; part of the approved
// C++20 surface (docs/00_LANGUAGE_SPEC.md section 3.1 "Effect tokens" and
// section 7).
//
// Contract sources:
//   spec section 1      - an effect token is a value; tokens are linear-only
//                         and are not erasable.
//   spec section 3.1    - "Effect tokens: only tokens declared by approved
//                         inet/intrinsics.hpp operations. They are linear-only
//                         and cannot be stored in general aggregates."
//   spec section 4.2.6  - an effect token MUST be consumed by an approved
//                         intrinsic or returned under its contract; it MUST
//                         NOT be connected to ε (erasure).
//   spec section 6.3    - observable I/O only through approved intrinsics;
//                         an explicit linear effect token puts ordering in the
//                         net rather than in thread scheduling.
//   spec section 7      - "@inet.erase and @inet.dup are compiler-level
//                         operations, not permission for user code ...".
//   architecture section 8 / decision PD-1 (2026-12-25) - emitted Ivy uses
//                         only the pinned IVM's built-in primitives, exactly
//                         as Vine does.
//
// Lowering targets (verified at the pinned upstream commit
// VineLang/vine@cf0c325834d5bf4c8d43aa36f7fb76faf2496988,
// ivm/src/host/ext/common.rs io_stdio):
//   inet::io_start      -> the IO value the pinned IVM boots ::main with
//   inet::io_print_char -> root:io:print_char (IO, u32 scalar) -> IO
//   inet::io_print_byte -> root:io:print_byte (IO, u32) -> IO (low 8 bits)
//   inet::io_flush      -> root:io:flush      IO -> IO
//   inet::io_read_byte  -> root:io:read_byte  IO -> (u32, IO); EOF = 0xFFFFFFFF
//   inet::io_read_char  -> root:io:read_char  IO -> (u32, IO); EOF = 0xFFFFFFFF,
//                         malformed UTF-8 = 0xFFFD (U+FFFD)
//   inet::io_finish     -> program-end consumption of the final token
//                         (emitter-defined end contract; never ε-erasure)
//
// Deferred deliberately (do not add without a specification change):
//   - @inet.dup / @inet.erase: compiler-level only (spec section 7); NOT
//     declared here. User code must never duplicate or erase tokens.
//   - vi:io:split / vi:io:merge / vi:io:ready: these duplicate the IO value;
//     token duplication is forbidden in the initial subset. They belong to
//     the Phase 4 parallel design and require a specification change.
//   - print-int / print-float conveniences: the pinned IVM has no such
//     built-ins; they would lower to net-level digit/encoding routines over
//     io_print_char / io_print_byte. Candidate for a later inventory addition.
//   - File I/O (root:io:file:*), args (root:io:args), error inspection: no
//     approved C++20 value types for paths / strings / errors yet.
//
// PUBLIC SYMBOL INVENTORY (proposal for spec section 7 / section 2.1):
//   inet::IoToken                                   linear-only effect token type
//   inet::io_start() -> IoToken                     effectful; creates entry token
//   inet::io_print_char(IoToken, std::uint32_t) -> IoToken   effectful
//   inet::io_print_byte(IoToken, std::uint8_t)  -> IoToken   effectful
//   inet::io_flush(IoToken) -> IoToken                       effectful
//   inet::io_read_byte(IoToken, std::uint32_t&) -> IoToken   effectful
//   inet::io_read_char(IoToken, std::uint32_t&) -> IoToken   effectful
//   inet::io_finish(IoToken) -> void                        effectful
//
// Ownership and ordering contract (applies to every operation above):
//   - The token is linear-only: exactly one owner at all times. Each
//     operation consumes its input token and produces the next token (except
//     io_start, which creates the first token, and io_finish, which consumes
//     the final token).
//   - Native call pattern: `io = inet::io_print_char(std::move(io), ...);`.
//     The std::move is the ownership transfer (spec section 4.3: it lowers to
//     a wire transfer without a δ node); the argument is consumed and the
//     target is reinitialized before any read. Passing an lvalue token
//     without std::move is a native compile error (deleted copy
//     constructor) - the native expression of linearity.
//   - Observable effects are totally ordered by the token chain: an operation
//     may not execute before the operation that produced its input token.
//   - Tokens cannot be stored in general aggregates, copied, or erased
//     (spec sections 3.1 / 4.2.6). These rules are enforced by the Loom
//     frontend at the call site; they are not all natively enforceable.
//   - Read operations return the read value through an EXCLUSIVE reference
//     out-parameter (spec section 5.1: an (in, out) wire pair), keeping the
//     token itself out of aggregate returns.
//
// Native C++20 reference behavior: the inline bodies below perform the
// equivalent host stdio operation so that native Clang -std=c++20 execution
// is differentially comparable with pinned-IVM execution (roadmap Phase 3).
// The Loom frontend treats calls to these functions as opaque allowlisted
// intrinsics (spec section 2.1, decision OD-3): it validates the call-site
// contract and lowers to the pinned IVM built-in named above; it does NOT
// inspect these bodies. IoToken's native representation is a move-only type
// with an opaque std::uint32_t payload (closeout T-304, 2026-12-25: an EMPTY
// class loses its value parameters and return type in Clang CodeGen — the
// Itanium ABI drops empty-class parameters, measured in
// artifacts/phase-1/T-301b/REPORT.md and artifacts/phase-1/T-304/ — so the
// payload keeps the token visible in IR signatures for the Phase 2 binding
// contract). The deleted copy operations are the native expression of
// "linear-only, no duplication operation".
//
//===----------------------------------------------------------------------===//

#ifndef INET_INTRINSICS_HPP
#define INET_INTRINSICS_HPP

#include <cstdint>
#include <cstdio>

namespace inet {

/// Linear-only I/O effect token (spec section 3.1). Native reference
/// behavior: a move-only type with an opaque std::uint32_t payload (see the
/// header block above); the deleted copy operations express
/// "no duplication operation". Only inet::io_start() creates a token.
/// Loom rules checked at the call site (not natively enforceable): the token
/// cannot be stored in general aggregates and must be consumed by an approved
/// intrinsic or returned under its contract; it is never erased.
class IoToken {
public:
    IoToken(const IoToken&) = delete;
    IoToken& operator=(const IoToken&) = delete;
    IoToken(IoToken&&) noexcept = default;
    IoToken& operator=(IoToken&&) noexcept = default;

private:
    IoToken() noexcept = default;
    friend IoToken io_start() noexcept;

    // Opaque scalar payload (closeout T-304, 2026-12-25): an EMPTY class
    // loses its value parameters and return type in Clang CodeGen (Itanium
    // ABI drops empty-class parameters; measured in
    // artifacts/phase-1/T-301b/REPORT.md and re-measured in
    // artifacts/phase-1/T-304/ir-before/). A uint32_t payload keeps the
    // token visible in IR signatures at -O0 and through -O3 cleanup, so
    // Phase 2 can bind effect-token wires from the IR instead of
    // reconstructing them from mangled names. The payload carries no
    // defined Loom semantics; native reference behavior is unchanged.
    std::uint32_t opaque_handle_ = 0;
};

/// Creates the entry I/O token. Lowering: the IO value the pinned IVM boots
/// ::main with. Effectful (it introduces the effect chain); call exactly once
/// at the start of the program entry point.
inline IoToken io_start() noexcept {
    return IoToken();
}

namespace detail {

/// EOF sentinel shared by the read operations; mirrors the pinned built-ins
/// (u32::MAX). Valid bytes are 0-255 and valid scalars are <= 0x10FFFF, so
/// the sentinel is unambiguous.
inline constexpr std::uint32_t kEofSentinel = 0xFFFFFFFFu;
/// Replacement scalar for malformed UTF-8 input; mirrors the pinned
/// root:io:read_char (U+FFFD).
inline constexpr std::uint32_t kReplacementScalar = 0xFFFDu;

/// Host-side UTF-8 encoding of one Unicode scalar value, mirroring
/// root:io:print_char on the approved domain. Header-internal: opaque to the
/// Loom frontend (spec section 2.1); not part of the public inventory.
inline void native_write_scalar(std::uint32_t scalar) noexcept {
    if (scalar < 0x80u) {
        std::fputc(static_cast<int>(scalar), stdout);
    } else if (scalar < 0x800u) {
        std::fputc(static_cast<int>(0xC0u | (scalar >> 6u)), stdout);
        std::fputc(static_cast<int>(0x80u | (scalar & 0x3Fu)), stdout);
    } else if (scalar < 0x10000u) {
        std::fputc(static_cast<int>(0xE0u | (scalar >> 12u)), stdout);
        std::fputc(static_cast<int>(0x80u | ((scalar >> 6u) & 0x3Fu)), stdout);
        std::fputc(static_cast<int>(0x80u | (scalar & 0x3Fu)), stdout);
    } else {
        std::fputc(static_cast<int>(0xF0u | (scalar >> 18u)), stdout);
        std::fputc(static_cast<int>(0x80u | ((scalar >> 12u) & 0x3Fu)), stdout);
        std::fputc(static_cast<int>(0x80u | ((scalar >> 6u) & 0x3Fu)), stdout);
        std::fputc(static_cast<int>(0x80u | (scalar & 0x3Fu)), stdout);
    }
}

/// Host-side UTF-8 decoding of one scalar from stdin, mirroring
/// root:io:read_char on valid UTF-8 input: EOF -> kEofSentinel, malformed
/// input -> kReplacementScalar. Header-internal; opaque to the Loom frontend.
/// Byte-consumption details on malformed input follow the host implementation
/// and are outside defined Loom behavior.
inline std::uint32_t native_read_scalar() noexcept {
    const int first = std::fgetc(stdin);
    if (first == EOF) {
        return kEofSentinel;
    }
    const std::uint32_t b0 =
        static_cast<std::uint32_t>(static_cast<unsigned char>(first));
    if (b0 < 0x80u) {
        return b0;
    }
    int extra = 0;
    std::uint32_t scalar = 0;
    std::uint32_t minimum = 0;
    if (b0 >= 0xC0u && b0 < 0xE0u) {
        extra = 1; scalar = b0 & 0x1Fu; minimum = 0x80u;
    } else if (b0 >= 0xE0u && b0 < 0xF0u) {
        extra = 2; scalar = b0 & 0x0Fu; minimum = 0x800u;
    } else if (b0 >= 0xF0u && b0 < 0xF8u) {
        extra = 3; scalar = b0 & 0x07u; minimum = 0x10000u;
    } else {
        return kReplacementScalar;
    }
    for (int i = 0; i < extra; ++i) {
        const int next = std::fgetc(stdin);
        if (next == EOF) {
            return kReplacementScalar;
        }
        const std::uint32_t bx =
            static_cast<std::uint32_t>(static_cast<unsigned char>(next));
        if ((bx & 0xC0u) != 0x80u) {
            return kReplacementScalar;
        }
        scalar = (scalar << 6u) | (bx & 0x3Fu);
    }
    if (scalar < minimum || scalar > 0x10FFFFu ||
        (scalar >= 0xD800u && scalar < 0xE000u)) {
        return kReplacementScalar;
    }
    return scalar;
}

} // namespace detail

/// Prints one Unicode scalar value (native body UTF-8 encodes it; lowering is
/// root:io:print_char). Domain: a valid Unicode scalar value (0x0-0xD7FF,
/// 0xE000-0x10FFFF); outside this domain the behavior is outside defined Loom
/// behavior (the pinned built-in traps on invalid scalars). Consumes io and
/// returns the next token; ordered after whatever produced io.
inline IoToken io_print_char(IoToken io, std::uint32_t scalar) noexcept {
    detail::native_write_scalar(scalar);
    return io;
}

/// Writes one byte (lowering: root:io:print_byte; the std::uint8_t is
/// zero-extended to n32 per the approved scalar mapping, and the built-in
/// writes its low 8 bits - identical observable behavior). Consumes io.
inline IoToken io_print_byte(IoToken io, std::uint8_t byte) noexcept {
    std::fputc(static_cast<int>(byte), stdout);
    return io;
}

/// Flushes pending output (lowering: root:io:flush). Consumes io.
inline IoToken io_flush(IoToken io) noexcept {
    std::fflush(stdout);
    return io;
}

/// Reads one byte from stdin into out (lowering: root:io:read_byte). out is
/// an EXCLUSIVE reference out-parameter (spec section 5.1): an initialized
/// input and an output on every normal return. EOF is reported as
/// out == 0xFFFFFFFF (the pinned built-in's sentinel; valid bytes are 0-255,
/// so the sentinel is unambiguous). Consumes io.
inline IoToken io_read_byte(IoToken io, std::uint32_t& out) noexcept {
    const int c = std::fgetc(stdin);
    out = (c == EOF) ? detail::kEofSentinel
                     : static_cast<std::uint32_t>(static_cast<unsigned char>(c));
    return io;
}

/// Reads one UTF-8 scalar from stdin into out (lowering: root:io:read_char).
/// EOF -> out == 0xFFFFFFFF; malformed UTF-8 -> out == 0xFFFD (U+FFFD).
/// A host I/O error is outside defined Loom behavior (the pinned built-in
/// routes it to its error path). Consumes io.
inline IoToken io_read_char(IoToken io, std::uint32_t& out) noexcept {
    out = detail::native_read_scalar();
    return io;
}

/// Consumes the final token of the effect chain. The token MUST NOT be erased
/// (spec section 4.2.6); this is the approved program-end consumer. Native
/// reference behavior: flushes stdout. Lowering: the emitter-defined
/// program-end connection of the IO value (Phase 3 contract).
inline void io_finish(IoToken io) noexcept {
    (void)io; // the token is consumed by the call itself
    std::fflush(stdout);
}

} // namespace inet

#endif // INET_INTRINSICS_HPP

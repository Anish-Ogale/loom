// Loom frontend rejection test: user file declaring an allowlisted inet::
// root inside namespace inet must NOT gain opacity (rule-3c residual, closed)
// Ticket T-304 (Phase 1 closeout, 2026-12-25). Derived from
// docs/00_LANGUAGE_SPEC.md §2.1 (user code remains checked; no blanket
// exemption) and §7.2 (opaque trust is gated on the canonical include/inet/
// path AND symbol identity — symbol identity alone grants nothing).
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Regression coverage for the Watchdog phase-1 finding 3: under the former
// symbol-keyed file learning, the allowlisted-root redeclaration below
// learned this USER file as opaque, silently skipping the banned raw
// pointer in the same namespace from every lane (zero diagnostics).
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative).
#include <inet/intrinsics.hpp>

namespace inet {
// Redeclaration of an ALLOWLISTED root (inet::io_start) in a USER file.
// Closeout T-304: this is a user-written declaration in namespace inet and
// is diagnosed LOOM-STD-012; it must NOT make this file opaque.
inline IoToken io_start() noexcept; // @expect LOOM-STD-012 primary 20:1

// Banned feature inside the same user-file namespace inet: a raw pointer
// with address-of. The subset lane must still check user-file namespace
// inet declarations (LOOM-TYPE-001), and the opaque lane diagnoses the
// namespace violation (LOOM-STD-012) — the file fails either way.
inline int banned_helper() {
  int x = 0;
  int *p = &x; // @expect LOOM-TYPE-001 primary 28:3 (address-of 28:12 extra)
  return *p;
}
} // namespace inet

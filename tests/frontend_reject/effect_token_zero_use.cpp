// Loom frontend rejection test: zero-use non-erasable value (discarded effect-token temporary)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.6 (a zero-use value whose type is not erasable MUST be rejected; never connected to ε); include/inet/intrinsics.hpp (IoToken is non-erasable)
// Status: IMPLEMENTED 2026-12-25 (T-302, R2-4 narrow middle path) - the
// ownership lane flags discarded expression-statement calls returning
// non-erasable linear-only types (LOOM-OWN-003 at the statement start).
// General CFG/dtor-based temporary tracking remains deferred to Phase 2
// IR linearity rejection (see manifest.json notes).
#include <utility>
#include <inet/intrinsics.hpp>

// Implementation note (T-302, 2026-12-25): detected by the ownership lane's
// narrow discarded-temporary scanner (DiscardedTemporaryScanner in
// src/frontend/ownership/OwnershipChecker.cpp).

// spec §4.2.6: a zero-use value whose type is not erasable MUST be rejected.
// io_start() returns a non-erasable effect token; discarding the return
// leaves a zero-use non-erasable value that MUST NOT be connected to ε.
void f() {
  inet::io_start();  // discarded non-erasable temporary  // @expect LOOM-OWN-003 primary 25:3
}

// Loom frontend rejection test: observable side effect bypassing the effect-token contract
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §6.3 (observable I/O only through approved intrinsics with an explicit linear effect token); include/inet/intrinsics.hpp (inet::detail is header-internal, not in the public inventory)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §6.3: observable I/O is available ONLY through approved intrinsics
// with an explicit linear effect token. inet::detail::* is header-internal
// and not part of the public symbol inventory (include/inet/intrinsics.hpp);
// calling the host stdio helper directly performs an observable side effect
// outside the effect-token contract.
void f() {
  inet::detail::native_write_scalar(65);  // direct host stdio, no token  // @expect LOOM-EFF-003 primary 18:3
}

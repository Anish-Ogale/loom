// Loom frontend rejection test: multiple uses of an effect token
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.5 (a multiple use of a linear-only value is a compile-time error, never an implicit delta); 00_LANGUAGE_SPEC.md §6.3 (explicit linear effect token); include/inet/intrinsics.hpp (IoToken ownership contract)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §4.2.5 / §6.3: a multiple use of an effect token is a compile-time
// error, never an implicit δ. The token produced by io_start() is consumed
// by the first io_finish and then used again by the second io_finish.
void f() {
  inet::IoToken io = inet::io_start();
  inet::io_finish(std::move(io));  // first use (secondary)  // @expect LOOM-OWN-001 secondary 17:19
  inet::io_finish(std::move(io));  // second use of the consumed token (primary)  // @expect LOOM-OWN-001 primary 18:19
}

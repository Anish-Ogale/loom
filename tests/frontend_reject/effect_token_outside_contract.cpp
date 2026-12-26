// Loom frontend rejection test: effect token consumed outside the approved intrinsic contract
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.6 (consumed by an approved intrinsic or returned under its contract); 00_LANGUAGE_SPEC.md §6.3 (I/O only through approved intrinsics); include/inet/intrinsics.hpp (ownership and ordering contract)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §4.2.6 / §6.3: an effect token MUST be consumed by an approved
// intrinsic or returned under its contract. Passing the token to an ordinary
// user function that drops it takes the token outside the approved
// intrinsic contract (conservative reading; see PENDING.md).
void consume_token(inet::IoToken t) {}  // not an approved intrinsic (secondary)  // @expect LOOM-EFF-002 secondary 16:20

void f() {
  inet::IoToken io = inet::io_start();
  consume_token(std::move(io));  // token leaves the approved contract (primary)  // @expect LOOM-EFF-002 primary 20:3
}

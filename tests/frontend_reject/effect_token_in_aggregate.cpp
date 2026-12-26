// Loom frontend rejection test: effect token stored in a general aggregate
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (effect tokens are linear-only and cannot be stored in general aggregates); 00_LANGUAGE_SPEC.md §2.1 (user code remains checked)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §3.1: effect tokens are linear-only and cannot be stored in general
// aggregates. A user aggregate with an effect-token field is rejected at the
// user source location (spec §2.1: user-supplied fields remain checked).
struct Holder {
  inet::IoToken token;  // effect token as an aggregate field  // @expect LOOM-EFF-001 primary 16:3
};

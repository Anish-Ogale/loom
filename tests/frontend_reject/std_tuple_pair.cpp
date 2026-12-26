// Loom frontend rejection test: std::tuple and std::pair (deferred)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (std::tuple and std::pair deferred)
#include <tuple>
#include <utility>

int f() {
  std::tuple<int, int> t;  // @expect LOOM-STD-002 primary 13:3
  std::pair<int, int> p;  // @expect LOOM-STD-002 primary 14:3
  return 0;
}

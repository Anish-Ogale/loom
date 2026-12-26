// Loom frontend rejection test: unapproved standard container (std::vector)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (unapproved standard-library containers); 00_LANGUAGE_SPEC.md §2.1 (no blanket standard-library exemption)
#include <vector>

int f() {
  std::vector<int> v;  // @expect LOOM-STD-001 primary 12:3
  return 0;
}

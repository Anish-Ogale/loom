// Loom frontend rejection test: copy of a linear-only type
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.4 (linear-only fields make the containing type non-copyable)
#include <memory>

int g() {
  auto p = std::make_unique<int>(5);
  auto q = p;  // @expect LOOM-OWN-007 primary 13:3
  return 0;
}

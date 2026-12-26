// Loom frontend rejection test: alias: two exclusive borrows of the same unique_ptr pointee
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §6.6 (alias rules apply to the pointee and all other arguments); 00_LANGUAGE_SPEC.md §5.2 (row 1)
#include <memory>

void f(int& a, int& b) {}

int g() {
  auto p = std::make_unique<int>(5);
  f(*p, *p);  // @expect LOOM-ALIAS-001 primary 15:5; LOOM-ALIAS-001 secondary 15:9
  return 0;
}

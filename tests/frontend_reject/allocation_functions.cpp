// Loom frontend rejection test: allocation functions (malloc/calloc/realloc/free)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (malloc, calloc, realloc, free)
#include <cstdlib>

void f() {
  std::malloc(16);  // @expect LOOM-TYPE-007 primary 12:3
  std::calloc(4, 4);  // @expect LOOM-TYPE-007 primary 13:3
  std::realloc(nullptr, 32);  // @expect LOOM-TYPE-007 primary 14:3
  std::free(nullptr);  // @expect LOOM-TYPE-007 primary 15:3
}

// Loom frontend rejection test: std::unique_ptr with an unsupported pointee type
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (owned nodes: unique_ptr<T> for a single supported T)
#include <memory>

int f() {
  std::unique_ptr<int*> p;  // @expect LOOM-TYPE-015 primary 12:3; LOOM-TYPE-001 primary 12:19
  return 0;
}

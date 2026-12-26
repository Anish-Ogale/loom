// Loom frontend rejection test: std::unique_ptr::get
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (unique_ptr get)
#include <memory>

int f() {
  auto p = std::make_unique<int>(5);
  auto raw = p.get();  // @expect LOOM-TYPE-012 primary 13:14
  return 0;
}

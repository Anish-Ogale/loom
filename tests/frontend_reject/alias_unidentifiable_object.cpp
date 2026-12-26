// Loom frontend rejection test: alias: reference whose object cannot be identified conservatively
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (row: any reference whose object cannot be identified conservatively - Reject; checker MUST be conservative)
#include <array>

void f(int& a, int& b) {}

int g(std::array<int, 2>& arr, bool c) {
  f(c ? arr[0] : arr[1], arr[0]);  // @expect LOOM-ALIAS-006 primary 14:5; LOOM-ALIAS-006 secondary 14:26
  return 0;
}

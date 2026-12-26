// Loom frontend rejection test: alias: array elements with dynamic indices and no disjointness proof
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (row: array elements with dynamic indices - allow only with proof of disjointness)
#include <array>

void f(int& a, int& b) {}

int g(std::array<int, 4>& arr, int i, int j) {
  f(arr[i], arr[j]);  // @expect LOOM-ALIAS-004 primary 14:5; LOOM-ALIAS-004 secondary 14:13
  return 0;
}

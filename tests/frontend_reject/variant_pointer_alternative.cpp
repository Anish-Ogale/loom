// Loom frontend rejection test: std::variant with a pointer alternative
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (tagged unions: reference, pointer, and unsupported alternatives are forbidden)
#include <variant>

int f() {
  std::variant<int*, int> v;  // @expect LOOM-TYPE-014 primary 12:3; LOOM-TYPE-001 primary 12:16
  return 0;
}

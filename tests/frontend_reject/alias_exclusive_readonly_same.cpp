// Loom frontend rejection test: alias: exclusive plus read-only reference to the same object
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (row: exclusive and read-only reference to the same object - Reject)
void f(int& a, const int& b) {}

int g() {
  int x = 0;
  f(x, x);  // @expect LOOM-ALIAS-002 primary 13:5; LOOM-ALIAS-002 secondary 13:8
  return 0;
}

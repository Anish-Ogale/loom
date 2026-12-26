// Loom frontend rejection test: const_cast
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (const_cast)
int f() {
  const int ci = 0;
  int* p = const_cast<int*>(&ci);  // @expect LOOM-TYPE-006 primary 11:12
  return *p;
}

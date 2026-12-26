// Loom frontend rejection test: reference return value / escaping reference via return
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (references as return values); 00_LANGUAGE_SPEC.md §5.1 (reference parameters may not escape through returns)
int& identity(int& x) {  // @expect LOOM-REF-003 primary 9:1
  return x;  // @expect LOOM-REF-007 primary 10:3
}

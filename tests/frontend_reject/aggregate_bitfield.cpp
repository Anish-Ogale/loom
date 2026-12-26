// Loom frontend rejection test: bit-field in an aggregate
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (aggregates: no bit-field layout dependence may affect semantics)
struct S {
  unsigned int flags : 3;;  // @expect LOOM-TYPE-050 primary 10:3
};

int f() {
  return 0;
}

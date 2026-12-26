// Loom frontend rejection test: unsupported scalar type: long double
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (only widths and encodings supported by the pinned Clang/IVM combination); docs/evidence/phase-0/scalar-mapping.md §2 (long double rejected)
int f() {
  long double big = 5.0L;  // @expect LOOM-SCALAR-001 primary 10:3
  return 0;
}

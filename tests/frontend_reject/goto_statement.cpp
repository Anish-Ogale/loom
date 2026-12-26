// Loom frontend rejection test: goto statement
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (goto); 00_LANGUAGE_SPEC.md §6.4 (structured control flow only)
int f(int x) {
  if (x > 0) {
    goto done;  // @expect LOOM-CTRL-001 primary 11:5
  }
  return 1;

done:
  return 0;
}

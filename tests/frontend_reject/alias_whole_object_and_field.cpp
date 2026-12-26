// Loom frontend rejection test: alias: whole object plus one of its fields
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (row: whole object plus any field with any exclusive participant - Reject)
struct S {
  int a;
  int b;
};

void f(S& whole, int& field) {}

int g() {
  S s{1, 2};
  f(s, s.a);  // @expect LOOM-ALIAS-003 primary 18:5; LOOM-ALIAS-003 secondary 18:8
  return 0;
}

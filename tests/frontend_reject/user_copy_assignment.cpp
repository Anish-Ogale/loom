// Loom frontend rejection test: user-provided copy assignment operator
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (user-provided copy/move assignment operators)
struct S {
  int x;

  S& operator=(const S& other) {  // @expect LOOM-TYPE-037 primary 12:3
    x = other.x;
    return *this;
  }
};

int f() {
  return 0;
}

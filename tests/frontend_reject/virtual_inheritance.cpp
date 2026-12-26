// Loom frontend rejection test: virtual inheritance
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (virtual inheritance)
struct Base {
  int x;
};

struct Derived : virtual Base {};  // @expect LOOM-TYPE-031 primary 13:18

int f() {
  return 0;
}

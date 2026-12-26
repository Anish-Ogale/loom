// Loom frontend rejection test: invalid user template argument to an allowlisted facility
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §2.1 (user-supplied template arguments remain checked; fail at the user source location)
#include <memory>

struct Bad {
  int* p;  // @expect LOOM-TYPE-001 primary 12:3
};

int f() {
  auto u = std::make_unique<Bad>();  // @expect LOOM-STD-010 primary 16:29
  return 0;
}

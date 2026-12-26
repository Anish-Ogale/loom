// Loom frontend rejection test: std::unique_ptr with custom deleter
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (unique_ptr custom deleters); 00_LANGUAGE_SPEC.md §2.1 (user code remains checked)
#include <memory>

struct MyDeleter {
  void operator()(int* p) const {}  // @expect LOOM-TYPE-001 primary 12:19
};

int f() {
  std::unique_ptr<int, MyDeleter> p;  // @expect LOOM-TYPE-010 primary 16:3
  return 0;
}

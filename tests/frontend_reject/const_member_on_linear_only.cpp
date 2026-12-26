// Loom frontend rejection test: const member function on a linear-only class
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (const member functions on linear-only classes); 00_LANGUAGE_SPEC.md §5.1 (implicit object parameter)
#include <memory>

struct Box {
  std::unique_ptr<int> p;

  int read() const {  // @expect LOOM-REF-006 primary 14:3
    return 0;
  }
};

int g() {
  return 0;
}

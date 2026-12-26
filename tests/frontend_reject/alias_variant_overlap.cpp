// Loom frontend rejection test: alias: variant alternative accesses that may denote the same active object
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (overlap includes alternative accesses that may denote the same active variant object)
#include <variant>

void f(int& a, double& b) {}

int g(std::variant<int, double>& v) {
  f(std::get<int>(v), std::get<double>(v));  // @expect LOOM-ALIAS-005 primary 14:5; LOOM-ALIAS-005 secondary 14:23
  return 0;
}

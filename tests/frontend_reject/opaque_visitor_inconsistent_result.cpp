// Loom frontend rejection test: std::visit with inconsistent visitor result type
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §6.5 (consistent result type)
#include <variant>

struct Vis {
  int operator()(int x) { return x; }
  double operator()(double d) { return d; }
};

int f(std::variant<int, double>& v) {
  return std::visit(Vis{}, v);  // @expect LOOM-STD-011 primary 17:10
}

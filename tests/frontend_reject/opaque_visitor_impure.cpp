// Loom frontend rejection test: impure user visitor passed to std::visit
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §2.1 (visitor callables remain checked); 00_LANGUAGE_SPEC.md §6.5 (std::visit requires supported pure callables)
#include <iostream>
#include <variant>

int f(std::variant<int, double>& v) {
  return std::visit([](auto x) {
    std::cout << x;  // @expect LOOM-STD-011 primary 14:5
    return 0;
  }, v);
}

// Loom frontend rejection test: multiple uses of a linear-only value
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.5 (a multiple use of a linear-only value is a compile-time error, never an implicit delta)
#include <memory>
#include <utility>

void f(std::unique_ptr<int> a, std::unique_ptr<int> b) {}

int g() {
  auto p = std::make_unique<int>(5);
  f(std::move(p), std::move(p));  // @expect LOOM-OWN-001 secondary 16:5; LOOM-OWN-001 primary 16:19
  return 0;
}

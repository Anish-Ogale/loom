// Loom frontend rejection test: use-after-move of a linear-only value
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.3 (after a move the source local is consumed and MUST NOT be read)
#include <memory>
#include <utility>

void consume(std::unique_ptr<int> q) {}

int g() {
  auto p = std::make_unique<int>(5);
  consume(std::move(p));
  int v = *p;  // @expect LOOM-OWN-005 primary 17:11
  return v;
}

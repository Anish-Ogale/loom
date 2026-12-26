// Loom frontend rejection test: exclusive reference output undefined on a normal return path
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §5.1 (exclusive T& is an output on every normal return); 01_ARCHITECTURE.md §5.3 (reject an output undefined on any normal path)
#include <memory>
#include <utility>

void consume(std::unique_ptr<int> q) {}

void f(std::unique_ptr<int>& p, bool c) {
  if (c) {
    consume(std::move(p));  // @expect LOOM-OWN-006 primary 16:13
  }
  return;
}

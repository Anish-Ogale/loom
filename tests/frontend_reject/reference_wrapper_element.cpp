// Loom frontend rejection test: reference semantics as a container/variant element
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (references as container elements)
#include <functional>
#include <variant>

int f() {
  int x = 0;
  std::variant<std::reference_wrapper<int>, int> v{std::ref(x)};  // @expect LOOM-REF-002 primary 14:16
  return 0;
}

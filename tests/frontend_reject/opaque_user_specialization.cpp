// Loom frontend rejection test: user-written specialization of a std facility
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §2.1 (user-written specializations remain checked)
#include <memory>

struct Widget {
  int x;
};

namespace std {
template <> struct default_delete<Widget> {  // @expect LOOM-STD-012 primary 16:1
  void operator()(Widget*) const {}
};
}  // namespace std

int f() {
  return 0;
}

// Loom positive conformance test: alias: proven-disjoint fields and constant array indices (allowed)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §5.2 (exclusive references to compiler-proven disjoint direct fields - Allow; array elements with distinct constant indices - Allow)
#include <array>

struct S {
  int a;
  int b;
};

void f(int& x, int& y) {}

int disjoint_demo() {
  S s{1, 2};
  f(s.a, s.b);  // compiler-proven disjoint direct fields: ALLOWED (spec §5.2)

  std::array<int, 4> arr{1, 2, 3, 4};
  f(arr[0], arr[1]);  // distinct constant indices: ALLOWED (spec §5.2)

  return s.a + arr[2];
}

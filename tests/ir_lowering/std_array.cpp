// Loom positive conformance test: std::array of a supported type
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (fixed arrays); 00_LANGUAGE_SPEC.md §2.1 (allowlisted facility used with host library)
#include <array>

int array_demo() {
  std::array<int, 4> a{1, 2, 3, 4};
  std::array<int, 4> b = a;  // array copy

  int total = 0;
  for (int i = 0; i < 4; ++i) {
    total += a[i] + b[i];  // dynamic-index reads are permitted; only reference aliasing needs a proof
  }
  return total + a[0];  // constant-index access
}

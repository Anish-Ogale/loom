// Loom positive conformance test: loop-carried ownership and guarded division
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §4.1 (ownership is path-sensitive across loop iterations); 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation)
#include <array>

struct Acc {
  int sum;
  int count;
};

int loops_demo(std::array<int, 5>& a) {
  Acc acc{0, 0};

  for (int i = 0; i < 5; ++i) {
    if (a[i] < 0) {
      continue;
    }
    acc.sum += a[i];
    acc.count += 1;
    if (acc.count == 3) {
      break;
    }
  }

  // Guarded division: the divisor is nonzero on the taken arm (spec §6.8).
  return acc.count == 0 ? 0 : acc.sum / acc.count;
}

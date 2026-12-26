// Loom positive conformance test: pure function composition and summaries
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §1 (pure function); 00_LANGUAGE_SPEC.md §6.2 (purity computed from body and callee summaries)
int helper(int x) {
  return x * 2;
}

int mid(int x) {
  return helper(x) + 1;
}

int top(int x) {
  return mid(x) + mid(x + 1);
}

int pure_demo() {
  return top(3) + helper(4);
}

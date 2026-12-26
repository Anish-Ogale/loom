// Loom positive conformance test: immutable constexpr/const globals (allowed)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.2 (immutable constexpr/const globals are allowed)
constexpr int kMax = 100;
const double kScale = 2.5;

int globals_demo() {
  return kMax + static_cast<int>(kScale);
}

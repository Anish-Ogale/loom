// Loom positive conformance test: zero-use values of erasable types (accepted, erased)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §4.2.6 (zero-use erasable values are erased); 00_LANGUAGE_SPEC.md §9 (zero remaining uses of an erasable value)
int zero_use() {
  int unused_scalar = 42;     // zero-use erasable scalar
  double unused_double = 1.5; // zero-use erasable scalar (boxed f64: vi:f64:drop)

  return 0;
}

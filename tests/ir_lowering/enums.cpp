// Loom positive conformance test: scoped and unscoped enumerations with fixed underlying values
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (enumerations)
enum class Color : unsigned int { Red = 0, Green = 1, Blue = 2 };
enum Status : int { Ok = 0, Err = 1 };

int enum_demo() {
  Color c = Color::Green;
  int s = 0;
  switch (c) {
    case Color::Red:
      s = 1;
      break;
    case Color::Green:
      s = 2;
      break;
    case Color::Blue:
      s = 3;
      break;
  }
  Status st = Ok;
  return s + (st == Ok ? 10 : 20) + static_cast<int>(c);
}

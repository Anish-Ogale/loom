// Loom positive conformance test: approved scalar conversions
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (conversions follow C++20 and must have a defined Ivy lowering); docs/evidence/phase-0/scalar-mapping.md §4 (masking/sign-extension rules)
#include <cstdint>

int conversions() {
  std::int32_t i = 42;
  std::uint32_t u = static_cast<std::uint32_t>(i);
  std::int16_t n = static_cast<std::int16_t>(i);
  std::uint8_t small = static_cast<std::uint8_t>(u);
  double d = static_cast<double>(i);
  float f = static_cast<float>(d);
  std::int32_t back = static_cast<std::int32_t>(f);
  bool b = static_cast<bool>(u);

  return static_cast<int>(u) + n + small + back + static_cast<int>(f) + (b ? 1 : 0);
}

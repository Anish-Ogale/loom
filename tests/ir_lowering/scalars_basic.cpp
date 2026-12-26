// Loom positive conformance test: approved scalar types
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (scalars); docs/evidence/phase-0/scalar-mapping.md §2 (approved widths)
#include <cstdint>

int scalars() {
  bool b = true;
  char c = 'x';
  std::int8_t i8 = -5;
  std::uint8_t u8 = 250;
  std::int16_t i16 = -300;
  std::uint16_t u16 = 60000;
  std::int32_t i32 = -70000;
  std::uint32_t u32 = 4000u;
  float f = 1.5f;
  double d = 2.5;

  return (b ? 1 : 0) + c + i8 + u8 + i16 + u16 + i32 + static_cast<int>(u32) +
         static_cast<int>(f) + static_cast<int>(d);
}

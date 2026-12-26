// Loom positive conformance test: scope exit: type-directed erasure of owned values
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §4.4 (RAII and scope exit); 00_LANGUAGE_SPEC.md §9 (scope exit for approved owned types)
#include <memory>

int scope_demo() {
  int total = 0;

  {
    auto p = std::make_unique<int>(5);
    total += *p;
  }  // scope exit: owned node erased (type-directed destruction)

  {
    struct Inner {
      std::unique_ptr<int> a;
      std::unique_ptr<int> b;
    };
    Inner in{std::make_unique<int>(1), std::make_unique<int>(2)};
    total += *in.a + *in.b;
  }  // scope exit: aggregate erased field-wise, recursively

  return total;
}

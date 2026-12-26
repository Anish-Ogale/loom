// Loom positive conformance test: copyable aggregates vs owned types; move and reinitialization after move
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §4.2 (copy semantics); 00_LANGUAGE_SPEC.md §4.3 (move semantics); 00_LANGUAGE_SPEC.md §9 (source-to-net contract)
#include <utility>

struct Pair {
  int a;
  int b;
};

int copies() {
  Pair x{1, 2};
  Pair y = x;                    // explicit aggregate copy (field-wise δ after LinearizeSSA)
  return x.a + x.b + y.a + y.b; // multiple uses of copyable values
}

int moves() {
  Pair x{1, 2};
  Pair y = std::move(x);         // ownership transfer: wire transfer, no δ
  x = Pair{3, 4};                // reinitialization after move, before any read (spec §4.3)
  return x.a + y.b;
}

int scalars() {
  int v = 5;
  return v + v + v;              // three uses: deterministic balanced δ tree
}

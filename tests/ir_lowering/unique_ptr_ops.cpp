// Loom positive conformance test: approved std::unique_ptr operations
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (owned nodes: approved construction, move, reset, destruction, exclusive dereference only); 00_LANGUAGE_SPEC.md §6.6
#include <memory>
#include <utility>

int unique_ops() {
  auto p = std::make_unique<int>(5);  // approved construction
  *p = 42;                            // exclusive dereference (write borrow)
  int v = *p;                         // exclusive dereference (read borrow)

  auto q = std::move(p);              // move transfers the owned node; p is consumed
  q = std::make_unique<int>(7);       // library move-assignment: old node erased, new node owned
  q.reset();                          // approved reset (destruction)

  auto r = std::make_unique<int>(9);
  return *r + v;                      // r erased at scope exit
}

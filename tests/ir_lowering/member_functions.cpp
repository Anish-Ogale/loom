// Loom positive conformance test: member functions: const on copyable, non-const on linear-only, stateless static
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §5.1 (this is an exclusive borrow for non-const, read-only for const member functions); 00_LANGUAGE_SPEC.md §3.2 (stateless static member functions allowed)
#include <memory>

struct Counter {
  int value;

  int get() const { return value; }  // const member function on a COPYABLE class: allowed
  void bump() { value = value + 1; } // non-const member function: exclusive this borrow
};

struct Box {
  std::unique_ptr<int> p;

  int read() { return *p; }  // non-const member function on a linear-only class: allowed (spec §5.1)
};

struct Util {
  static int answer() { return 42; }  // stateless static member function: allowed (spec §3.2)
};

int members_demo() {
  Counter c{0};
  c.bump();
  int a = c.get();

  Box b{std::make_unique<int>(9)};
  int r = b.read();

  return a + r + Util::answer();
}

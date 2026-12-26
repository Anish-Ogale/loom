// Loom positive conformance test: read-only references to copyable types
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §5.1 (const T& is a read-only input borrow; T MUST be copyable); 00_LANGUAGE_SPEC.md §5.2 (two read-only references to overlapping copyable objects - Allow)
int read_plus(const int& x) {
  return x + 1;
}

int both(const int& a, const int& b) {
  return a + b;
}

int readonly_demo() {
  int x = 5;
  int r = read_plus(x);  // read-only borrow of a copyable type; caller keeps ownership
  int s = both(x, x);    // two read-only borrows of the same copyable object: ALLOWED (spec §5.2)
  return r + s + x;      // x is still owned here
}

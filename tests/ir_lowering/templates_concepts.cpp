// Loom positive conformance test: user templates, concepts, constexpr, consteval (checked after instantiation)
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §2.3 (templates, concepts, constexpr, consteval checked after Clang instantiation and constant evaluation)
template <typename T>
T add(T a, T b) {
  return a + b;
}

template <typename T>
concept Addable = requires(T a, T b) { a + b; };

template <Addable T>
T addc(T a, T b) {
  return a + b;
}

constexpr int sq(int x) {
  return x * x;
}

consteval int csq(int x) {
  return x * x;
}

static_assert(sq(5) == 25);
constexpr int kComputed = csq(6);

int templates_demo() {
  return add(1, 2) + static_cast<int>(add(1.5, 2.5)) + addc(3, 4) + sq(7) + kComputed;
}

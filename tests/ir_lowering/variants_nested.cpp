// Loom positive conformance test: std::variant: active access, assignment, aggregates, nesting, visit
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (tagged unions); 00_LANGUAGE_SPEC.md §6.5 (variant access and std::visit)
#include <variant>

struct Pt {
  int x;
  int y;
};

struct VSum {
  int operator()(int v) { return v; }
  int operator()(double d) { return static_cast<int>(d); }
};

int variant_demo() {
  std::variant<int, double> v{3};
  int a = std::get<int>(v);  // active alternative

  v = 2.5;  // change active alternative; the inactive int owns no value
  double b = std::get<double>(v);

  std::variant<Pt, int> w{Pt{1, 2}};  // variant of an aggregate
  std::variant<std::variant<int, double>, int> nested{std::variant<int, double>{7}};

  int visited = std::visit(VSum{}, v);

  return a + static_cast<int>(b) + std::get<Pt>(w).x +
         std::get<int>(std::get<std::variant<int, double>>(nested)) + visited;
}

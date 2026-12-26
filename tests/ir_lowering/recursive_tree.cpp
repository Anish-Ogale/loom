// Loom positive conformance test: recursive owned tree from aggregates, variant, and unique_ptr
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (recursive trees MUST be expressible from aggregates, std::variant, and std::unique_ptr); 00_LANGUAGE_SPEC.md §6.7 (recursion allowed)
#include <memory>
#include <utility>
#include <variant>

// Recursive owned tree expressed solely from approved aggregates,
// std::variant, and std::unique_ptr (spec §3.1). No inet/tree.hpp
// convenience is required.

struct List;
using ListPtr = std::unique_ptr<List>;

struct List {
  std::variant<int, ListPtr> item;
};

int sum(List& l);

struct SumVisitor {
  int operator()(int v) { return v; }
  int operator()(ListPtr& next) { return sum(*next); }
};

int sum(List& l) {
  return std::visit(SumVisitor{}, l.item);
}

int tree_demo() {
  List leaf{std::variant<int, ListPtr>{7}};
  auto node = std::make_unique<List>(std::move(leaf));
  List top{std::variant<int, ListPtr>{std::move(node)}};
  return sum(top);
}

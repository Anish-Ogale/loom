// Loom frontend positive test: inet/tree.hpp value-semantic conveniences
// Ticket T-303 (consolidated verification). Derived from
// docs/00_LANGUAGE_SPEC.md §3.1 (recursive trees expressible from aggregates,
// std::variant, std::unique_ptr; inet/tree.hpp conveniences must preserve
// those rules) and §7.1 (tree.hpp inventory).
// Mode: ACCEPT - zero Loom diagnostics expected from every lane.
#include <inet/tree.hpp>

int tree_demo() {
  inet::Tree<int> t =
      inet::make_branch<int>(inet::make_leaf<int>(1), inet::make_leaf<int>(2));
  bool leaf = inet::is_leaf<int>(t);
  unsigned d = inet::depth<int>(t);
  inet::Tree<int> single = inet::make_leaf<int>(42);
  return leaf ? (int)d : (int)inet::depth<int>(single);
}

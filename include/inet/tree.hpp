//===- tree.hpp - Loom public header: value-semantic tree conveniences ---===//
//
// Loom Phase 1, Lane C (ticket T-203). Public header; part of the approved
// C++20 surface (docs/00_LANGUAGE_SPEC.md section 3.1 and section 7).
//
// Contract sources:
//   docs/00_LANGUAGE_SPEC.md section 3.1 - "Recursive trees MUST be expressible
//     from aggregates, std::variant, and std::unique_ptr. inet/tree.hpp may
//     provide conveniences only when those conveniences preserve these rules
//     and have native C++20 reference behavior."
//   docs/00_LANGUAGE_SPEC.md section 7   - role of inet/tree.hpp.
//   docs/01_ARCHITECTURE.md section 3    - include/inet/ owns approved public
//     C++20 declarations and reference behavior; no compiler magic.
//
// PD-1 (2026-12-25): pure interaction nets only. This header contains no
// [[inet::extrinsic]]-style attributes, no native-code regions, no outlining
// hooks, and no runtime_ffi surface.
//
// Inventory status: PROPOSED. docs/00_LANGUAGE_SPEC.md section 7 records the
// approved public API inventory through the consolidated serialized-file
// ticket; until that lands, the symbol inventory below is the proposal that
// Lane A (T-201, Opaque-Builtin Boundary allowlist) and the consolidated
// ticket should transcribe. Do not add symbols without updating this block.
//
// PUBLIC SYMBOL INVENTORY (proposal for spec section 7 / section 2.1):
//   inet::Tree<T>                                aggregate; one member
//                                                std::variant<T, Branch<T>> node
//   inet::Branch<T>                              aggregate; two members
//                                                std::unique_ptr<Tree<T>> left/right
//   inet::make_leaf<T>(T value) -> Tree<T>       pure; by-value parameter
//   inet::make_branch<T>(Tree<T>, Tree<T>) -> Tree<T>
//                                                pure; by-value parameters
//   inet::is_leaf<T>(Tree<T&) -> bool            pure; EXCLUSIVE borrow
//   inet::depth<T>(Tree<T&) -> std::uint32_t     pure; EXCLUSIVE borrow; recursive
//
// Why every query takes an exclusive Tree<T>& (spec sections 5.1, 3.2, 4.2.4):
// Branch<T> owns its children through std::unique_ptr, so Tree<T> is
// linear-only for EVERY T (a linear-only field makes the containing type
// non-copyable, matching the deleted implicit copy constructor). Read-only
// const T& borrows of linear-only types are deferred in the initial subset,
// so an exclusive (in, out) borrow is the only conformant query shape today.
// Read-only overloads can be proposed later; they would never apply to
// Tree<T> as defined here.
//
// Native C++20 reference behavior: ordinary aggregate / std::variant /
// std::unique_ptr semantics; nothing in this header is compiler magic. The
// Loom frontend treats calls to the functions below as opaque allowlisted
// operations (spec section 2.1, decision OD-3): it validates the call-site
// contract and does not inspect these bodies.
//
//===----------------------------------------------------------------------===//

#ifndef INET_TREE_HPP
#define INET_TREE_HPP

#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

namespace inet {

template <typename T>
struct Tree;

/// Branch alternative of Tree<T>: two owned children.
/// Aggregate only - no user-provided special members (spec section 3.2).
template <typename T>
struct Branch {
    std::unique_ptr<Tree<T>> left;
    std::unique_ptr<Tree<T>> right;
};

/// A value-semantic binary tree: a leaf holding a T, or a branch with two
/// owned subtrees. Expressible solely from an approved aggregate, an approved
/// std::variant, and approved std::unique_ptr owned nodes (spec section 3.1).
/// Aggregate only - no user-provided special members.
///
/// Ownership: Tree<T> is linear-only for every T (Branch<T> holds
/// std::unique_ptr members), matching the native deleted copy constructor.
/// Moves transfer ownership; scope exit erases recursively (spec 4.2 / 4.4).
template <typename T>
struct Tree {
    std::variant<T, Branch<T>> node;
};

/// Makes a leaf tree. Pure. The by-value parameter consumes the caller's
/// value (copy for copyable T, move for linear-only T); ownership of the leaf
/// value moves into the returned tree.
template <typename T>
inline Tree<T> make_leaf(T value) {
    return Tree<T>{std::variant<T, Branch<T>>{std::move(value)}};
}

/// Makes a branch tree from two subtrees. Pure. Both by-value parameters
/// consume the caller's subtrees; ownership moves into the returned tree.
template <typename T>
inline Tree<T> make_branch(Tree<T> left, Tree<T> right) {
    Branch<T> branch{std::make_unique<Tree<T>>(std::move(left)),
                     std::make_unique<Tree<T>>(std::move(right))};
    return Tree<T>{std::variant<T, Branch<T>>{std::move(branch)}};
}

/// True if the tree is a leaf. Pure. Exclusive borrow: the tree is an
/// initialized input and an output on every normal return (spec section 5.1),
/// whether or not the value changes - here it never changes.
template <typename T>
inline bool is_leaf(Tree<T>& tree) noexcept {
    return tree.node.index() == 0u;
}

/// Number of edges on the longest root-to-leaf path (a leaf has depth 0).
/// Pure and recursive. Exclusive borrow of the tree and, through approved
/// std::unique_ptr dereference, of each child (spec section 6.6). std::visit
/// evaluates only the active alternative's callable (spec section 6.5).
template <typename T>
inline std::uint32_t depth(Tree<T>& tree) {
    return std::visit(
        [](auto& alternative) -> std::uint32_t {
            using Alternative = std::decay_t<decltype(alternative)>;
            if constexpr (std::is_same_v<Alternative, T>) {
                return 0u;
            } else {
                const std::uint32_t left_depth = depth(*alternative.left);
                const std::uint32_t right_depth = depth(*alternative.right);
                return 1u + (left_depth > right_depth ? left_depth : right_depth);
            }
        },
        tree.node);
}

} // namespace inet

#endif // INET_TREE_HPP

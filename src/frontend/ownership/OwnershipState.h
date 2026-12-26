//===- OwnershipState.h - Path-sensitive ownership state --------*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202, fix attempt 1). Dataflow state for
// the path-sensitive ownership checker.
//
// Spec contract (docs/00_LANGUAGE_SPEC.md section 4.1):
//   "Every net-resident value MUST have exactly one owning use on every
//    execution path... ownership is path-sensitive. A static SSA use count
//    alone is not sufficient: each branch, loop iteration, phi input, and
//    early return must preserve the invariant dynamically."
//
// The state is a per-program-point map from tracked values to a
// POSSIBILISTIC status: a bitmask of the ownership statuses that hold on
// SOME incoming path. A violation exists when a use/scope-exit/return
// encounters a bad status on ANY path ("exists a violating path" semantics,
// which is what "MUST hold on every path" requires). Merging at
// control-flow joins is a plain bitwise OR - a join itself is never a
// violation; only uses are. (The previous absorbing-Conflict design
// reported merges eagerly and suppressed downstream use-after-move
// detection; replaced in fix attempt 1 after review.)
//
// Tracked values are: locals and by-value parameters of net-resident type
// (including scalars - spec 4.3 applies to them too; review finding 12),
// and exclusive (non-const lvalue reference) parameters - an exclusive T&
// parameter is an initialized input and an output on every normal return
// path (spec 5.1), so its status is checked at every return (LOOM-OWN-006
// when some path leaves it consumed).
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_OWNERSHIP_OWNERSHIPSTATE_H
#define LOOM_FRONTEND_OWNERSHIP_OWNERSHIPSTATE_H

#include "clang/AST/Decl.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

namespace loom {
namespace ownership {

/// Possibilistic ownership status bits. A value's status at a program
/// point is a bitmask: OwnedBit set = some path still owns the value;
/// ConsumedBit set = some path has transferred it away. Both bits set =
/// the paths disagree, which is legal at a join and diagnosed only when a
/// use/scope-exit/return encounters the bad case on some path.
enum OwnStatusBits : unsigned {
  OwnedBit = 1u,
  ConsumedBit = 2u,
};

/// Per-block dataflow state.
struct OwnershipState {
  /// Tracked values (VarDecls: locals and parameters) and their
  /// possibilistic status at this program point. A missing key means the
  /// value's lifetime has not begun or has already ended on all paths.
  llvm::DenseMap<const clang::VarDecl *, unsigned> Values;

  /// Whether this state is reachable at all (false = unreachable bottom).
  bool Reachable = false;

  bool operator==(const OwnershipState &Other) const {
    return Reachable == Other.Reachable && Values == Other.Values;
  }
  bool operator!=(const OwnershipState &Other) const {
    return !(*this == Other);
  }
};

/// Result of merging incoming states at a control-flow join.
struct MergeResult {
  OwnershipState State;
};

/// Merges two incoming states: per-value status is the bitwise OR (union of
/// possible statuses); keys present on only one side pass through (the
/// value's lifetime has not begun / has ended on the other path).
MergeResult mergeStates(const OwnershipState &A, const OwnershipState &B);

/// Merges a list of incoming states (used at joins with >2 predecessors).
MergeResult mergeStates(llvm::ArrayRef<OwnershipState> States);

} // namespace ownership
} // namespace loom

#endif // LOOM_FRONTEND_OWNERSHIP_OWNERSHIPSTATE_H

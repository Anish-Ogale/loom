//===- OwnershipDiagnosticCodes.h - LOOM-OWN-* stable codes -----*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202, fix attempt 1). Stable machine-
// readable diagnostic codes emitted by the path-sensitive ownership checker
// (src/frontend/ownership/OwnershipChecker.cpp).
//
// Contract: docs/00_LANGUAGE_SPEC.md section 8.1 (stable code, primary
// location, concise explanation, secondary locations for both sides of a
// conflict) and section 4.1 (ownership invariant).
//
// FIX ATTEMPT 1 (review finding 4 / user decision): codes now follow the
// reconciled LOOM-<CAT>-NNN catalog proposed by Lane D
// (tests/frontend_reject/README.md, manifest.json). Meanings aligned:
//   LOOM-OWN-001 multiple uses of a linear-only value   (was LOOM-OWN-002)
//   LOOM-OWN-003 zero-use non-erasable value            (was LOOM-OWN-004)
//   LOOM-OWN-005 use-after-move (any use of a consumed) (was LOOM-OWN-001
//                                                       and LOOM-OWN-008)
//   LOOM-OWN-006 exclusive-ref output undefined         (unchanged)
//   LOOM-OWN-007 copy of a linear-only type             (was LOOM-OWN-003
//                                                       and LOOM-OWN-007)
//   LOOM-OWN-008 Lane B extension: ownership dataflow did not converge
//               (no Lane D catalog entry yet; flagged for the consolidated
//               spec 8.3 catalog ticket).
// DO NOT renumber once referenced by tests.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_OWNERSHIP_OWNERSHIPDIAGNOSTICCODES_H
#define LOOM_FRONTEND_OWNERSHIP_OWNERSHIPDIAGNOSTICCODES_H

namespace loom {
namespace ownership {

/// Spec 4.2.5 / Lane D catalog LOOM-OWN-001: a LINEAR-ONLY value receives a
/// second CONSUMING use (owning use) on some execution path after it was
/// already transferred - exactly the point where an implicit delta node
/// would otherwise be inserted. Never lowered to a delta node.
/// Primary: the second owning use. Secondary: the first owning use.
/// (Lane D also accepts LOOM-OWN-005 for this case.)
constexpr char kLinearMultipleOwners[] = "LOOM-OWN-001";

/// Spec 4.2.6 / Lane D catalog LOOM-OWN-003: a value with zero remaining
/// uses whose type is not erasable reaches scope exit, a path end, or is
/// overwritten without being consumed first. Effect tokens MUST be consumed
/// by an approved intrinsic or returned under their contract; they MUST NOT
/// be connected to epsilon. Primary: the scope exit / path end /
/// overwriting assignment. Secondary: the value's declaration.
constexpr char kZeroUseNonErasable[] = "LOOM-OWN-003";

/// Spec 4.3 / Lane D catalog LOOM-OWN-005: use-after-move - ANY use (read,
/// borrow, dereference, or a second consuming use of a copyable value) of a
/// consumed (moved-from) local on some execution path. Primary: the
/// offending use. Secondary: the first consuming use.
constexpr char kUseAfterMove[] = "LOOM-OWN-005";

/// Spec 4.1 / 5.1 / architecture 5.3 / Lane D catalog LOOM-OWN-006: an
/// exclusive (non-const) T& parameter's output is consumed on some normal
/// return path, so the output is not defined on every path. Primary: the
/// consuming use that destroyed the output on that path (falling back to
/// the return when no consume location is recorded). Secondary: the return.
constexpr char kRefOutputUndefined[] = "LOOM-OWN-006";

/// Spec 4.2.4 / Lane D catalog LOOM-OWN-007: a copy (implicit or explicit)
/// of a linear-only / non-copyable type, including std::unique_ptr copy
/// construction/assignment and capture-by-copy of a linear-only value.
/// Primary: the copy. Secondary: the source value's declaration when
/// available.
constexpr char kCopyOfLinearOnly[] = "LOOM-OWN-007";

/// Lane B extension (no Lane D catalog entry yet; flagged for the
/// consolidated spec 8.3 catalog ticket): the ownership dataflow hit its
/// iteration cap without converging, so exactly-once ownership could not be
/// proven. Emitted conservatively instead of guessing (spec 4.1).
constexpr char kDataflowNoConvergence[] = "LOOM-OWN-008";

} // namespace ownership
} // namespace loom

#endif // LOOM_FRONTEND_OWNERSHIP_OWNERSHIPDIAGNOSTICCODES_H

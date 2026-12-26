//===- AliasDiagnosticCodes.h - LOOM-ALIAS-*/LOOM-REF-* codes ----*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202, fix attempt 1). Stable machine-
// readable diagnostic codes emitted by the alias checker
// (src/frontend/alias/AliasChecker.cpp), implementing the alias matrix of
// docs/00_LANGUAGE_SPEC.md section 5.2 and the parameter-mapping rules of
// section 5.1.
//
// Contract: spec section 8.1 (stable code, primary location, concise
// explanation, secondary locations for both sides of a conflict).
//
// FIX ATTEMPT 1 (review finding 4 / user decision): codes follow the
// reconciled LOOM-<CAT>-NNN catalog proposed by Lane D
// (tests/frontend_reject/README.md, manifest.json):
//   - LOOM-ALIAS-004 / LOOM-ALIAS-005 were SWAPPED vs Lane D's catalog;
//     now 004 = dynamic array indices (row 7), 005 = variant overlap.
//   - Read-only-reference and escape codes moved from the ALIAS category
//     to Lane D's REF category: LOOM-REF-005 (read-only ref to linear-only
//     type), LOOM-REF-006 (const member function on linear-only class),
//     LOOM-REF-007 (escaping reference).
//   - Location convention aligned with Lane D's manifest: PRIMARY at the
//     EARLIER participant in argument order (the member object expression
//     participates as argument 0), SECONDARY note with the same code at
//     the LATER participant.
// DO NOT renumber once referenced by tests.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_ALIAS_ALIASDIAGNOSTICCODES_H
#define LOOM_FRONTEND_ALIAS_ALIASDIAGNOSTICCODES_H

namespace loom {
namespace aliasing {

/// Spec 5.2 row 1 / Lane D LOOM-ALIAS-001: two exclusive (non-const T&)
/// references to the same object or overlapping subobjects.
constexpr char kExclusiveExclusiveOverlap[] = "LOOM-ALIAS-001";

/// Spec 5.2 row 2 / Lane D LOOM-ALIAS-002: an exclusive and a read-only
/// (const T&) reference to the same object or overlapping subobjects.
constexpr char kExclusiveReadOnlyOverlap[] = "LOOM-ALIAS-002";

/// Spec 5.2 row 5 / Lane D LOOM-ALIAS-003: a whole object plus any
/// field/subobject of that object, with any exclusive participant.
constexpr char kWholePlusSubobject[] = "LOOM-ALIAS-003";

/// Spec 5.2 row 7 / Lane D LOOM-ALIAS-004: array elements with dynamic
/// indices and no disjointness proof. (Swapped with -005 in fix attempt 1
/// to match Lane D's catalog.)
constexpr char kDynamicIndexNoProof[] = "LOOM-ALIAS-004";

/// Spec 5.2 overlap definition / Lane D LOOM-ALIAS-005: variant alternative
/// accesses that may denote the same active variant object (same
/// alternative, or distinct alternatives without an active-alternative
/// proof). (Swapped with -004 in fix attempt 1.)
constexpr char kVariantAlternativeOverlap[] = "LOOM-ALIAS-005";

/// Spec 5.2 row 8 / Lane D LOOM-ALIAS-006: a reference whose object cannot
/// be identified conservatively (casts, obscuring calls, reference-
/// parameter bindings, template obscurity).
constexpr char kUnidentifiableObject[] = "LOOM-ALIAS-006";

/// Spec 5.1 / Lane D LOOM-REF-005: a read-only reference (const T&
/// parameter) whose referred-to type is linear-only. Read-only borrows
/// require a copyable type in the initial subset.
constexpr char kReadOnlyRefLinearOnly[] = "LOOM-REF-005";

/// Spec 5.1 / Lane D LOOM-REF-006: a const member function on a
/// linear-only class (the implicit object parameter would be a read-only
/// borrow of a linear-only type).
constexpr char kConstMemberLinearOnly[] = "LOOM-REF-006";

/// Spec 5.1 / Lane D LOOM-REF-007: a reference parameter escapes through a
/// return, a field or global store, or a by-reference lambda capture.
constexpr char kReferenceEscapes[] = "LOOM-REF-007";

} // namespace aliasing
} // namespace loom

#endif // LOOM_FRONTEND_ALIAS_ALIASDIAGNOSTICCODES_H

//===- AccessPath.h - Conservative access paths for alias analysis -*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202). Conservative access-path
// representation and comparison for the alias checker, implementing the
// overlap semantics of docs/00_LANGUAGE_SPEC.md section 5.2:
//
//   "Overlap includes identical access paths, a whole object and its
//    subobject, and alternative accesses that may denote the same active
//    variant object. The checker MUST be conservative when C++ evaluation
//    order, casts, templates, or member calls obscure the access path."
//
// An access path is a root object plus a sequence of segments (field,
// constant/dynamic array index, variant alternative, unique_ptr
// dereference). Comparison is deliberately conservative:
//
//   - distinct value locals / parameters are Disjoint (they are distinct
//     objects), unless a root is a reference-typed parameter whose binding
//     is unknown at the call site (RootReliable=false) - then Unknown;
//   - distinct direct fields of the same record are Disjoint (unions are
//     outside the subset, spec 3.2);
//   - distinct constant array indices are Disjoint;
//   - dynamic array indices are never proven disjoint -> Unknown;
//   - different variant alternatives MayOverlap (the active alternative is
//     not tracked path-sensitively here; a future active-alternative proof
//     could allow distinct alternatives - deferred);
//   - a path that is a strict prefix of another MayOverlap (whole object
//     plus subobject);
//   - explicit casts, non-std::get/std::visit calls, and other obscuring
//     constructs produce an invalid path -> Unknown.
//
// Fresh temporaries (prvalue materializations) are modeled as distinct
// roots keyed by their expression node, so `f(T{}, T{})` with two read-only
// parameters is correctly Disjoint rather than rejected.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_ALIAS_ACCESSPATH_H
#define LOOM_FRONTEND_ALIAS_ACCESSPATH_H

#include "../TypeClassification.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

namespace loom {
namespace aliasing {

enum class AccessSegmentKind {
  Field,              ///< direct field of a record
  ArrayConstantIndex, ///< a[k] with compile-time constant k
  ArrayDynamicIndex,  ///< a[i] with non-constant i
  VariantAlternative, ///< std::get<T> / std::get<I> on a std::variant
  UniquePtrDeref,     ///< *p on an approved std::unique_ptr
};

struct AccessSegment {
  AccessSegmentKind Kind = AccessSegmentKind::Field;
  /// Field: the field declaration.
  const clang::FieldDecl *Field = nullptr;
  /// ArrayConstantIndex: the constant index value.
  int64_t ConstantIndex = 0;
  /// ArrayDynamicIndex: the (non-constant) index expression.
  const clang::Expr *IndexExpr = nullptr;
  /// VariantAlternative: alternative identity. Exactly one of
  /// AlternativeByIndex / AlternativeType is meaningful when
  /// AlternativeIdentified is true; when false the alternative could not
  /// be determined and comparisons conservatively return Unknown.
  bool AlternativeIdentified = false;
  bool AlternativeByIndex = false;
  unsigned AlternativeIndex = 0;
  clang::QualType AlternativeType;
};

enum class AccessRootKind {
  LocalValue,  ///< a value local or value parameter (RootDecl)
  ThisObject,  ///< *this of the enclosing function
  Temporary,   ///< a fresh prvalue materialization (RootExpr)
  Unknown,     ///< unidentifiable object
};

struct AccessPath {
  AccessRootKind RootKind = AccessRootKind::Unknown;
  /// LocalValue root: the variable. Reference-typed locals are resolved
  /// through their initializer during construction.
  const clang::VarDecl *RootDecl = nullptr;
  /// Temporary root: the materializing expression (identity key).
  const clang::Expr *RootExpr = nullptr;
  /// False when the root is a reference-typed parameter (or resolved
  /// through one): its binding is unknown at the call site, so two such
  /// roots cannot be proven disjoint.
  bool RootReliable = true;
  llvm::SmallVector<AccessSegment, 4> Segments;
  /// False when the object cannot be identified conservatively (casts,
  /// obscuring calls, template obscurity).
  bool Valid = false;

  /// True if any segment is a dynamic array index (used to select
  /// LOOM-ALIAS-005 vs LOOM-ALIAS-006 for Unknown relations).
  bool hasDynamicIndex() const {
    for (const AccessSegment &S : Segments)
      if (S.Kind == AccessSegmentKind::ArrayDynamicIndex)
        return true;
    return false;
  }
  /// True if any segment is a variant alternative access (used to select
  /// LOOM-ALIAS-004).
  bool hasVariantAccess() const {
    for (const AccessSegment &S : Segments)
      if (S.Kind == AccessSegmentKind::VariantAlternative)
        return true;
    return false;
  }
};

enum class PathRelation {
  Identical,  ///< both paths denote the same object
  Disjoint,   ///< compiler-proven disjoint objects
  MayOverlap, ///< whole+subobject, or may denote the same active object
  Unknown,    ///< cannot be compared conservatively
};

/// Compares two access paths conservatively. Unknown is returned whenever
/// disjointness cannot be proven; callers must treat Unknown as rejection
/// for any exclusive participant (spec 5.2 rows 7-8).
PathRelation compareAccessPaths(const AccessPath &A, const AccessPath &B,
                                clang::ASTContext &Ctx);

/// Builds the conservative access path of an expression.
///
/// \param E      The argument / object expression at a call site.
/// \param Ctx    AST context.
/// \param Tokens Effect-token registry (type classification).
/// \param Seen   Cycle guard for reference-local resolution; callers pass
///               an empty set.
AccessPath buildAccessPath(const clang::Expr *E, clang::ASTContext &Ctx,
                           const EffectTokenRegistry &Tokens,
                           llvm::SmallPtrSetImpl<const clang::VarDecl *> &Seen);

/// Convenience overload with a fresh cycle guard.
AccessPath buildAccessPath(const clang::Expr *E, clang::ASTContext &Ctx,
                           const EffectTokenRegistry &Tokens);

} // namespace aliasing
} // namespace loom

#endif // LOOM_FRONTEND_ALIAS_ACCESSPATH_H

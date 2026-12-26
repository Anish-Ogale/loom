//===- TypeClassification.h - Shared Loom type classes --------*- C++ -*-===//
//
// Loom Phase 1. Shared type classification used by the frontend checkers.
// Hoisted from src/frontend/ownership/ (Lane B, T-202) to the shared
// src/frontend/ location by consolidated ticket T-301a (2026-12-25); this
// header is the single reference classifier the consolidated driver injects
// into Lane C's MetadataBuilder (ClassifyFn seam).
//
// Implements the classification contracts of docs/00_LANGUAGE_SPEC.md:
//   section 1    - copyable / linear-only / erasable definitions
//   section 3.1  - initial types (scalars, enums, aggregates, std::array,
//                  std::variant, std::unique_ptr, effect tokens)
//   section 4.2  - copy and erasure follow the type
//
// HOME: shared src/frontend/ component since consolidated ticket T-301a
// (2026-12-25). DO NOT let two classifiers diverge silently: this header is
// the single reference.
//
// Recursion convention (recursive owned trees, spec section 3.1): classifying
// a record that (transitively) contains std::unique_ptr<Self> re-enters the
// in-progress record. Lane B uses the coinductive convention required by
// "Recursive trees MUST be expressible": a re-entered in-progress record is
// tentatively treated as erasable and non-copyable; any non-erasable field
// encountered elsewhere in the cycle still makes the whole cycle
// non-erasable. The convention is recorded here so the consolidated
// classifier can adopt or revise it explicitly.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_TYPECLASSIFICATION_H
#define LOOM_FRONTEND_TYPECLASSIFICATION_H

#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Type.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <string>

namespace loom {

/// Coarse Loom type categories (spec section 3.1).
enum class LoomTypeClass {
  Scalar,      ///< bool, char, fixed-width integers, IEEE floats, enums
  Aggregate,   ///< struct/class of supported value fields
  Array,       ///< std::array<T, N>
  Variant,     ///< std::variant<Alts...>
  UniquePtr,   ///< std::unique_ptr<T> with default deleter
  EffectToken, ///< linear-only token declared by approved inet intrinsics
  Unsupported  ///< anything else (raw pointers, references, ...); Lane A
               ///< (T-201) rejects these; Lane B classifiers return
               ///< conservative "not copyable, not erasable" for them
};

/// Classification result for one QualType.
struct LoomTypeInfo {
  LoomTypeClass Class = LoomTypeClass::Unsupported;
  bool Copyable = false;   ///< spec section 1: has a type-aware duplication
  bool LinearOnly = false; ///< spec section 1: no duplication operation
  bool Erasable = false;   ///< spec section 1: may be erased at zero uses
  bool NetResident = false; ///< all Loom values are net-resident (PD-1);
                            ///< false only for Unsupported classes
};

/// Registry for effect-token type names. Effect tokens are declared by
/// approved inet/intrinsics.hpp operations (Lane C, T-203). Per review
/// finding 14, Lane B uses an EXPLICIT registry only - the previous
/// "any inet::*Token record" naming heuristic was invented and has been
/// removed. The default registry pre-registers inet::IoToken (Lane C's
/// intrinsics.hpp effect token); the consolidated allowlist inventory
/// (spec section 2.1 / section 7) replaces and extends this set.
///
/// Name matching ignores inline namespace components (review finding 11:
/// libc++ places std facilities in std::__1), so registered names are
/// matched with loomQualifiedNameEquals.
class EffectTokenRegistry {
public:
  EffectTokenRegistry();

  /// Registers a fully-qualified effect-token type name, e.g.
  /// "inet::IoToken". Returns false if the name was already registered.
  bool registerEffectToken(llvm::StringRef QualifiedName);

  /// Returns true if the record declaration denotes a registered effect
  /// token. No naming heuristic: only explicitly registered names match.
  bool isEffectToken(const clang::CXXRecordDecl *RD) const;

private:
  llvm::SmallVector<std::string, 8> RegisteredNames;
};

/// True if ND's qualified name equals Expected, ignoring inline namespace
/// components (libc++ puts std facilities in the inline namespace
/// std::__1; review finding 11). Also skips transparent declaration
/// contexts (linkage specifications). Record/class contexts do not match.
bool loomQualifiedNameEquals(const clang::NamedDecl *ND,
                             llvm::StringRef Expected);

/// Classifies a type. Strips sugar (typedefs, elaborated types, const/
/// volatile qualification) before classifying; reference and pointer types
/// are Unsupported (rejected by Lane A subset validation).
///
/// \param InProgress Records currently being classified; used for the
///        coinductive recursive-tree convention described at the top of
///        this file. Callers pass an empty set.
LoomTypeInfo classifyLoomType(clang::QualType QT, clang::ASTContext &Ctx,
                              const EffectTokenRegistry &Tokens,
                              llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *>
                                  &InProgress);

/// Convenience overload with a fresh InProgress set.
LoomTypeInfo classifyLoomType(clang::QualType QT, clang::ASTContext &Ctx,
                              const EffectTokenRegistry &Tokens);

/// True if QT is (after stripping sugar and references) a std::unique_ptr
/// with the default deleter for a single T (spec section 3.1 owned nodes).
bool isApprovedUniquePtr(clang::QualType QT, clang::ASTContext &Ctx);

/// True if QT is a std::variant specialization.
bool isStdVariant(clang::QualType QT, clang::ASTContext &Ctx);

/// True if QT is a std::array<T, N> specialization.
bool isStdArray(clang::QualType QT, clang::ASTContext &Ctx);

/// Returns the pointed-to type T of an approved std::unique_ptr<T>, or a
/// null QualType if QT is not an approved unique_ptr.
clang::QualType uniquePtrPointeeType(clang::QualType QT, clang::ASTContext &Ctx);

} // namespace loom

#endif // LOOM_FRONTEND_TYPECLASSIFICATION_H

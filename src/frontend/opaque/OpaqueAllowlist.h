#ifndef LOOM_FRONTEND_OPAQUE_OPAQUEALLOWLIST_H
#define LOOM_FRONTEND_OPAQUE_OPAQUEALLOWLIST_H

// Loom Phase 1 — Lane A (T-201): Opaque-Builtin Boundary allowlist (OD-3).
// Fix attempt 1 (2026-12-25) — addresses phase1-lanes-review.md findings
// 3 and 7 and the user decisions of 2026-12-25:
//   * std::make_unique is APPROVED as the unique_ptr construction path
//     (user decision 2026-12-25) and is on the inventory below.
//   * Loom public-header symbols (namespace inet: the inet/core.hpp
//     API-version constants kApiVersionMajor/kApiVersionMinor and scalar
//     aliases i8/u8/i16/u16/i32/u32/f32/f64 (closeout T-304), inet::IoToken,
//     the seven inet::io_* operations, and inet::Tree / Branch / make_leaf /
//     make_branch / is_leaf / depth from inet/tree.hpp) are allowlisted
//     opaque roots, and the bodies of inet/core.hpp, inet/tree.hpp,
//     inet/intrinsics.hpp are opaque to the checkers (pruned like system
//     headers via the canonical-path gate isInLoomPublicHeader, T-304).
//
// Implements the explicit, versioned allowlist required by
// docs/00_LANGUAGE_SPEC.md §2.1 and the OD-3 decision (pure LibTooling
// symbol allowlisting with semantic metadata; no thin wrapper headers):
// docs/02_ROADMAP.md OD decision record, docs/01_ARCHITECTURE.md §4.3.
//
// Each entry records the metadata spec §2.1 requires: type contract,
// ownership class, aliasing behavior, approved template arguments,
// copyable/linear-only/erasable classification, purity and effects, native
// C++20 reference behavior, and lowering contract.
//
// The boundary is validated at call sites and type contracts
// (OpaqueBoundaryChecker): allowlisted symbols are checked WITHOUT recursing
// into libstdc++/libc++/Loom-header internals, while user-supplied template
// arguments, fields, lambdas, captures, callbacks and specializations remain
// fully checked. Non-allowlisted std::/inet:: symbols are rejected.
//
// PD-1 constraint: pure interaction nets only; no extrinsics, no
// native-code regions, no runtime_ffi, no outlining.

#include "../effects/EffectSummary.h"

#include <clang/AST/DeclBase.h>
#include <llvm/ADT/StringRef.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace clang {
class FunctionDecl;
class NamedDecl;
class Decl;
} // namespace clang

namespace loom {
namespace frontend {
namespace opaque {

/// Ownership class of an allowlisted operation (spec §2.1 metadata).
enum class OwnershipClass {
  Value,
  ExclusiveBorrow,
  ReadOnlyBorrow,
  OwnedNode,
  EffectToken,
  NotApplicable,
};

/// Purity/effect metadata of an allowlisted operation (spec §2.1). Mapped to
/// the effect lattice in ../effects/ by makeEffectSummaryProvider below.
enum class BoundaryPurity { Pure, ReadOnly, Effectful };

/// Copyable / linear-only classification (spec §1, §2.1). Conditional means
/// "depends on the template arguments" (e.g. std::variant, std::array).
enum class CopyLinearClass { Copyable, LinearOnly, Conditional, NotApplicable };

/// Erasability classification (spec §1, §2.1).
enum class ErasabilityClass { Erasable, NonErasable, Conditional, NotApplicable };

/// One allowlist entry (spec §2.1: "Each allowlist entry MUST record ...").
struct AllowlistEntry {
  /// Root name directly below namespace std or namespace inet, e.g.
  /// "std::unique_ptr", "std::make_unique", "inet::io_print_char".
  std::string RootName;
  /// "class-template", "class", "function-template" or "function".
  std::string Kind;
  std::string TypeContract;
  OwnershipClass Ownership = OwnershipClass::NotApplicable;
  std::string AliasingBehavior;
  std::string ApprovedTemplateArguments;
  CopyLinearClass CopyLinear = CopyLinearClass::NotApplicable;
  ErasabilityClass Erasability = ErasabilityClass::NotApplicable;
  BoundaryPurity Purity = BoundaryPurity::Pure;
  std::string NativeReferenceBehavior;
  std::string LoweringContract;
  /// Approved member-operation names ("ctor", "move-ctor", "move-assign",
  /// "copy-assign", "dtor", "reset", "operator*", ...). For namespace-scope
  /// function roots, {"*"} approves the function itself.
  std::vector<std::string> ApprovedOperations;
};

/// Result of resolving a callee against the allowlist.
struct OperationMatch {
  const AllowlistEntry *Entry = nullptr;
  std::string Operation;
  bool OperationApproved = false;
};

/// The versioned allowlist. The default constructor loads the Phase 1
/// inventory (std::unique_ptr, std::make_unique, std::variant, std::array,
/// std::move, std::get, std::visit, and the inet:: public-header symbols);
/// the consolidated driver may extend it with addEntry() as the spec §7
/// inventory grows. The allowlist is deliberately narrower than the set of
/// declarations visible to Clang (spec §2.1).
class OpaqueAllowlist {
public:
  OpaqueAllowlist();

  const AllowlistEntry *findRoot(llvm::StringRef RootName) const {
    for (const AllowlistEntry &E : Entries)
      if (E.RootName == RootName)
        return &E;
    return nullptr;
  }

  /// Resolves a callee to (entry, operation, approved). Returns nullopt if
  /// the callee is not a std::/inet:: symbol or its root is not allowlisted.
  std::optional<OperationMatch>
  matchOperation(const clang::FunctionDecl *Callee) const;

  void addEntry(AllowlistEntry E) { Entries.push_back(std::move(E)); }

  /// Roots whose rejection is owned by the subset checker because spec §3.2
  /// names them explicitly (std::tuple, std::pair). The boundary checker
  /// skips them so one violation produces one diagnostic.
  static bool isSubsetOwnedRoot(llvm::StringRef RootName) {
    return RootName == "std::tuple" || RootName == "std::pair";
  }

  /// True for unapproved smart-pointer roots, which the catalog assigns the
  /// dedicated code LOOM-STD-003 (tests/frontend_reject/README.md).
  static bool isSmartPointerRoot(llvm::StringRef RootName) {
    return RootName == "std::shared_ptr" || RootName == "std::weak_ptr";
  }

private:
  std::vector<AllowlistEntry> Entries;
};

// ---------------------------------------------------------------------------
// Opaque-root extraction helpers
//
// isInStdNamespace / isInInetNamespace / isImplicitOpaqueInstantiation /
// isInImplicitOpaqueInstantiation are declared in the shared
// ../LoomNamespaceUtils.h (T-301a ODR dedup; T-304 hoist), not here.
// opaqueRootName is opaque-lane-specific (std AND inet roots) and remains
// here.
// ---------------------------------------------------------------------------

/// The opaque root name of D: "std::unique_ptr", "std::chrono",
/// "inet::io_print_char", "inet::detail", ... — or "" if D is under neither
/// namespace std nor namespace inet. Inline namespaces are skipped so
/// libc++ std::__1 and libstdc++ std::__cxx11 resolve to the same logical
/// root.
std::string opaqueRootName(const clang::NamedDecl *D);

// ---------------------------------------------------------------------------
// Effect-summary provider adapter (fix attempt 1, review finding 7: the
// ExternalSummaryProvider seam in ../effects/EffectAnalyzer.h is CONNECTED
// to the allowlist purity metadata here).
//
// Driver wiring:
//   loom::frontend::effects::EffectAnalyzer Analyzer(Ctx, Registry);
//   Analyzer.setExternalSummaryProvider(
//       loom::frontend::opaque::makeEffectSummaryProvider(Allowlist));
//
// The returned provider answers with the recorded purity of allowlisted
// std::/inet:: operations (Pure/ReadOnly/Effectful mapped onto the effect
// lattice) and std::nullopt for everything else (user functions are answered
// by the analyzer's own summary table; unknown externals stay Unknown).
// ---------------------------------------------------------------------------
std::function<std::optional<loom::frontend::effects::EffectSummary>(
    const clang::FunctionDecl *)>
makeEffectSummaryProvider(const OpaqueAllowlist &Allowlist);

} // namespace opaque
} // namespace frontend
} // namespace loom

#endif // LOOM_FRONTEND_OPAQUE_OPAQUEALLOWLIST_H

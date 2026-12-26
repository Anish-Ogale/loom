#ifndef LOOM_FRONTEND_OPAQUE_OPAQUEBOUNDARYCHECKER_H
#define LOOM_FRONTEND_OPAQUE_OPAQUEBOUNDARYCHECKER_H

// Loom Phase 1 — Lane A (T-201): Opaque-Builtin Boundary checker (OD-3).
// Fix attempt 1 (2026-12-25) — addresses phase1-lanes-review.md findings
// 3, 6, 7 and the user decisions of 2026-12-25.
//
// Validates the allowlist of OpaqueAllowlist.h at the call-site and
// type-contract boundary (docs/00_LANGUAGE_SPEC.md §2.1, docs/01_ARCHITECTURE.md
// §4.3):
//
//   * Allowlisted std::/inet:: types and operations are validated WITHOUT
//     recursing into libstdc++/libc++/Loom-header internals. Opacity trust
//     is gated on the canonical include/inet/ path AND symbol identity
//     (closeout T-304, 2026-12-25; rule-3c residual closed): TraverseDecl
//     prunes (a) implicit instantiations of std/inet templates, (b)
//     declarations in system headers (Clang's driver-controlled
//     classification), (c) declarations under namespace std in system
//     headers, and (d) declarations inside the canonical Loom public-header
//     directory (<LOOM_INCLUDE_DIR>/inet/, isInLoomPublicHeader). Symbol
//     identity alone NEVER grants opacity: a user file that declares an
//     allowlisted inet:: root inside namespace inet gets no opacity — every
//     user-file declaration in namespace std/inet is diagnosed LOOM-STD-012
//     here, and the subset/effects lanes check such files fully (they prune
//     only system headers and the canonical Loom headers). A user file
//     merely NAMED inet/tree.hpp gets no opacity: its declarations are not
//     under namespace std/inet and are fully checked. User-written
//     declarations in namespace std/inet are diagnosed LOOM-STD-012 here.
//   * User code remains fully checked: user-supplied template arguments are
//     recursively validated — including the fields of user record arguments
//     (review finding 7 / spec §2.1 "struct fields") — references and
//     reference_wrapper elements (LOOM-REF-002), wide scalars
//     (LOOM-SCALAR-001), effect tokens in aggregates (LOOM-EFF-001),
//     non-allowlisted nested symbols (LOOM-STD-001/003) and invalid user
//     type arguments (LOOM-STD-010) are rejected at the user source
//     location; user-written declarations/specializations in namespace std
//     or inet are rejected (LOOM-STD-012); non-allowlisted symbols are
//     rejected at type TypeLocs, call sites, constructor expressions and
//     using-declarations.
//   * std::tuple / std::pair are skipped here: their rejection
//     (LOOM-STD-002) is owned by the subset checker.
//
// Diagnostic rendering (fix attempt 1, review finding 6):
// "[LOOM-CAT-NNN] message" via the same "%0" custom-diagnostic mechanism as
// Lane B's LoomDiagnostic.h, with codes aligned to the proposed catalog in
// tests/frontend_reject/README.md. Codes marked (ext) occupy free catalog
// slots and are proposed for the consolidated catalog ticket.
//
// PD-1 constraint: pure interaction nets only; no extrinsics, no
// native-code regions, no runtime_ffi, no outlining.
//
// Build integration is deferred to the consolidated CMakeLists.txt ticket.

#include "OpaqueAllowlist.h"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/FrontendAction.h>
#include <llvm/ADT/StringRef.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace loom {
namespace frontend {
namespace opaque {

/// Stable diagnostic codes (spec §8.1), aligned with the proposed catalog in
/// tests/frontend_reject/README.md. Rendered as "[LOOM-CAT-NNN] message".
namespace diag {
constexpr char NonAllowlistedSymbol[] = "LOOM-STD-001";
constexpr char UnapprovedSmartPointer[] = "LOOM-STD-003";
constexpr char BannedOperation[] = "LOOM-STD-004";      // (ext) unapproved operation of an allowlisted symbol
constexpr char InvalidGetTarget[] = "LOOM-STD-005";     // (ext) std::get target not array/variant
constexpr char InvalidVisitTarget[] = "LOOM-STD-006";   // (ext) std::visit argument not a variant
constexpr char InvalidBoundaryArgument[] = "LOOM-STD-010";
constexpr char InvalidBoundaryCallable[] = "LOOM-STD-011";
constexpr char UserOpaqueNamespaceDecl[] = "LOOM-STD-012";
constexpr char UniquePtrCustomDeleter[] = "LOOM-TYPE-010";
constexpr char UniquePtrArrayForm[] = "LOOM-TYPE-011";
constexpr char UniquePtrGet[] = "LOOM-TYPE-012";
constexpr char UniquePtrRelease[] = "LOOM-TYPE-013";
constexpr char VariantForbiddenAlternative[] = "LOOM-TYPE-014";
constexpr char UniquePtrUnsupportedPointee[] = "LOOM-TYPE-015";
constexpr char ReferenceSemanticsElement[] = "LOOM-REF-002";
constexpr char ScalarWidth[] = "LOOM-SCALAR-001";
constexpr char EffectTokenInAggregate[] = "LOOM-EFF-001";
} // namespace diag

/// Configuration for the boundary checker.
struct BoundaryOptions {
  /// Fully qualified record type names denoting linear effect tokens
  /// (default: Lane C's inet::IoToken). Used for LOOM-EFF-001 at boundary
  /// argument sites.
  std::vector<std::string> EffectTokenTypeNames = {"inet::IoToken"};
};

/// Result of the recursive user-argument query (checkArgType). The query
/// itself reports nothing; the caller maps the result to the
/// context-appropriate catalog code and location (see emitArgDiagnostic).
enum class ArgKind {
  Valid,
  /// Pointer / member pointer / void / C array / function type / volatile.
  InvalidDirect,
  /// Integer wider than 32 bits or floating wider than 64 bits
  /// (Phase 0 scalar-mapping §2).
  WideScalar,
  /// Reference type or std::reference_wrapper root (reference semantics as
  /// an element/alternative).
  RefSemantics,
  /// Registered effect-token type stored in an aggregate context.
  TokenInAggregate,
  /// Nested std::/inet:: root that is not on the allowlist (Root holds it).
  NonAllowlistedSymbol,
  /// User record type with a recursively invalid field (Root holds the
  /// nested non-allowlisted root, if any).
  InvalidNestedFields,
};

struct ArgCheck {
  ArgKind Kind = ArgKind::Valid;
  std::string Root;
};

/// Boundary-argument contexts, selecting the catalog code for direct
/// invalidity (the catalog assigns dedicated codes to unique_ptr pointees
/// and variant alternatives).
enum class ArgContext { UniquePtrPointee, VariantAlternative, ArrayElement, GenericArg };

class OpaqueBoundaryChecker
    : public clang::RecursiveASTVisitor<OpaqueBoundaryChecker> {
public:
  OpaqueBoundaryChecker(clang::ASTContext &Ctx,
                        const OpaqueAllowlist &Allowlist,
                        const BoundaryOptions &Options = BoundaryOptions())
      : Ctx(Ctx), Allowlist(Allowlist), Options(Options) {}

  bool shouldVisitTemplateInstantiations() const { return true; }

  /// Prunes library internals (fix attempt 2 + closeout T-304): implicit
  /// std/inet instantiations, system headers, namespace std library decls,
  /// and declarations inside the canonical Loom public-header directory
  /// (isInLoomPublicHeader). Symbol identity alone never grants opacity:
  /// user-file declarations in namespace std/inet — including
  /// redeclarations of allowlisted inet roots — are diagnosed LOOM-STD-012
  /// (owned here); namespace openings are descended so inner decls are
  /// reported at their own locations.
  bool TraverseDecl(clang::Decl *D);

  /// T-302 KI-2/3: tracks the first token of the enclosing statement so
  /// statement-level rejections (LOOM-STD-001) pin there per spec §8.3,
  /// instead of at an inner token (operator, variable name).
  bool TraverseCompoundStmt(clang::CompoundStmt *S);

  /// Type-contract boundary: every user-written template specialization
  /// type, including user template arguments (recursively checked).
  bool VisitTemplateSpecializationTypeLoc(
      clang::TemplateSpecializationTypeLoc TL);

  /// Call-site boundary: std::/inet:: function calls and member calls.
  bool VisitCallExpr(clang::CallExpr *E);

  /// Call-site boundary: std::/inet:: constructor expressions.
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *E);

  /// using-declarations naming std::/inet:: symbols.
  bool VisitUsingDecl(clang::UsingDecl *D);

  /// Optional provider returning whether a callable is pure; used for the
  /// std::visit pure-callable contract (spec §6.5) when the driver wires
  /// effect summaries. The checker additionally performs a self-contained
  /// witness scan of the visitor body (first call to a non-allowlisted
  /// symbol or an effectful allowlisted operation), so the contract is
  /// enforced even without the provider.
  using CallPurityProvider =
      std::function<std::optional<bool>(const clang::FunctionDecl *)>;
  void setCallPurityProvider(CallPurityProvider P) {
    PurityProvider = std::move(P);
  }

private:
  using Base = clang::RecursiveASTVisitor<OpaqueBoundaryChecker>;

  clang::ASTContext &Ctx;
  const OpaqueAllowlist &Allowlist;
  BoundaryOptions Options;
  CallPurityProvider PurityProvider;

  /// T-302 KI-2/3: begin location of the enclosing statement (set by
  /// TraverseCompoundStmt); invalid when outside any statement.
  clang::SourceLocation StatementAnchor;

  /// Emits "[CODE] message" as an error via the "%0" custom-diagnostic
  /// mechanism (same convention as Lane B's LoomDiagnostic.h).
  void report(clang::SourceLocation Loc, llvm::StringRef Code,
              const std::string &Message);

  // isInSystemHeader is NOT a member here: the single shared implementation
  // lives in ../LoomNamespaceUtils.h (T-301a ODR dedup).
  bool isEffectTokenType(clang::QualType QT) const;

  /// Begin location with fallback.
  static clang::SourceLocation declLoc(const clang::Decl *D);

  /// Validates the template arguments of an allowlisted (or user) template
  /// specialization type at its written location.
  void validateTemplateArgs(const AllowlistEntry *Entry,
                            const clang::TemplateSpecializationType *TST,
                            clang::TemplateSpecializationTypeLoc TL);

  /// Recursive user-argument query (reports nothing).
  ArgCheck checkArgType(clang::QualType QT, unsigned Depth);

  /// Maps an ArgCheck result to the context-appropriate catalog code and
  /// location. DeclLoc is the specialization type's begin location (used
  /// for the dedicated unique_ptr/variant codes); ArgLoc is the written
  /// argument location.
  void emitArgDiagnostic(const ArgCheck &C, clang::SourceLocation ArgLoc,
                         clang::SourceLocation DeclLoc, ArgContext Context);

  /// Call-site boundary for one resolved callee.
  void checkStdOperation(const clang::FunctionDecl *Callee,
                         clang::SourceLocation Loc, const clang::CallExpr *E);

  bool isDefaultDeleteFor(clang::QualType Deleter, clang::QualType T) const;

  /// True if the expression's type (after stripping references) is a
  /// template specialization whose opaque root is one of Roots.
  bool hasOpaqueRootType(const clang::Expr *E,
                         std::initializer_list<llvm::StringRef> Roots) const;

  /// Resolves a visitor argument to its call operator, when possible.
  const clang::FunctionDecl *resolveVisitorCallee(const clang::Expr *E) const;

  /// First call inside the visitor body to a non-allowlisted std::/inet::
  /// symbol, an effectful allowlisted operation, or an indirect call;
  /// invalid SourceLocation when none exists.
  clang::SourceLocation findImpureWitness(const clang::FunctionDecl *Visitor);
};

/// ASTConsumer running the boundary checker over the translation unit.
class OpaqueBoundaryConsumer : public clang::ASTConsumer {
public:
  explicit OpaqueBoundaryConsumer(
      OpaqueAllowlist Allowlist = OpaqueAllowlist(),
      BoundaryOptions Options = BoundaryOptions())
      : Allowlist(std::move(Allowlist)), Options(std::move(Options)) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override;

  void setCallPurityProvider(OpaqueBoundaryChecker::CallPurityProvider P) {
    PurityProvider = std::move(P);
  }

private:
  OpaqueAllowlist Allowlist;
  BoundaryOptions Options;
  OpaqueBoundaryChecker::CallPurityProvider PurityProvider;
};

/// Frontend action for clang::tooling::newFrontendActionFactory.
class OpaqueBoundaryAction : public clang::ASTFrontendAction {
public:
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI,
                    llvm::StringRef InputFile) override;
};

} // namespace opaque
} // namespace frontend
} // namespace loom

#endif // LOOM_FRONTEND_OPAQUE_OPAQUEBOUNDARYCHECKER_H

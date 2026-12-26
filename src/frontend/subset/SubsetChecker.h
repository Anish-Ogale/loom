#ifndef LOOM_FRONTEND_SUBSET_SUBSETCHECKER_H
#define LOOM_FRONTEND_SUBSET_SUBSETCHECKER_H

// Loom Phase 1 — Lane A (T-201): subset validation checker.
// Fix attempt 1 (2026-12-25) — addresses phase1-lanes-review.md findings
// 5, 6, 8, 15 and user decisions of 2026-12-25.
//
// Enforces the accepted/forbidden construct list of docs/00_LANGUAGE_SPEC.md
// §2, §3.1, §3.2, §6 on the Clang semantic AST, before LLVM code generation
// (docs/01_ARCHITECTURE.md §4.1). Every rejection is reported with a stable
// machine-readable diagnostic code (spec §8.1) rendered as
//
//   [LOOM-CAT-NNN] <explanation>
//
// at the primary user source location — the same rendering convention as
// the shared src/frontend/LoomDiagnostic.h (hoisted by T-301a): "%0" custom
// diagnostic with the full "[CODE] message" text as the single argument,
// aligned with the proposed catalog in tests/frontend_reject/README.md.
//
// Rule ownership (one violation → exactly one diagnostic):
//   * THIS checker owns: casts, control-flow bans, special members,
//     reference TYPE rules at declaration sites (reference fields
//     LOOM-REF-001, reference returns LOOM-REF-003, rvalue-ref parameters
//     LOOM-REF-004), storage-class rules, volatile/atomics, scalar widths
//     (LOOM-SCALAR-001, Phase 0 scalar-mapping §2), lambda this-captures,
//     allocation expressions, the malloc family, nullptr values, address-of,
//     effect tokens stored in aggregate fields (LOOM-EFF-001), and the
//     explicitly spec-named std::tuple / std::pair rejections (LOOM-STD-002).
//   * Raw pointer / member-pointer / C-array TYPES are reported here at the
//     written TypeLoc (VisitPointerTypeLoc / VisitMemberPointerTypeLoc /
//     VisitArrayTypeLoc), covering typedefs, template arguments and sizeof
//     operands uniformly.
//   * LANE B (T-202) owns — and this checker deliberately does NOT
//     duplicate: read-only-reference-to-linear-only (LOOM-REF-005),
//     const-member-function-on-linear-only (LOOM-REF-006), and reference
//     PARAMETER escapes through returns / captures / stores
//     (LOOM-REF-007 / Lane B codes). Removed in fix attempt 1 per review
//     finding 5.
//   * ALL other std::/inet:: symbol rules (non-allowlisted symbols,
//     allowlisted-symbol contract validation, template-argument boundary
//     checks) are owned by the Opaque-Builtin Boundary checker in ../opaque/
//     (OD-3). std::tuple / std::pair are the documented exception.
//   * Effect/purity summaries and the effect-token call contract
//     (LOOM-EFF-002/003) are owned by ../effects/.
//
// Loom public headers (inet/core.hpp, inet/tree.hpp, inet/intrinsics.hpp)
// are OPAQUE (OD-3, spec §2.1) — but opacity is keyed on SYMBOL IDENTITY,
// never on file paths (fix attempt 2, re-review OD-3 deviation): a
// declaration is pruned as library/public-header internal iff it belongs to
// namespace std or namespace inet (decl-context chain) or sits in a system
// header (Clang's driver-controlled classification). A user file merely
// NAMED inet/tree.hpp gets NO opacity: its declarations are not in those
// namespaces and are fully checked. User-written declarations inside
// namespace std/inet are diagnosed LOOM-STD-012 by the opaque boundary
// checker (../opaque/), so this checker prunes them silently to keep one
// violation → one diagnostic. User code calling inet::/std:: symbols is
// validated at the use site by the opaque checker against the allowlist.
//
// PD-1 constraint: pure interaction nets only. This file contains no
// [[inet::extrinsic]], no native-code attributes, no runtime_ffi and no
// outlining-related code.
//
// Build integration is deferred to the consolidated CMakeLists.txt ticket;
// this translation unit only depends on Clang LibTooling headers.

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/FrontendAction.h>
#include <llvm/ADT/StringRef.h>
#include <string>
#include <vector>

namespace loom {
namespace frontend {
namespace subset {

/// Stable diagnostic codes (spec §8.1), aligned with the proposed catalog in
/// tests/frontend_reject/README.md. Codes marked (ext) are Lane A extensions
/// in free catalog slots, proposed for the consolidated catalog ticket:
/// the catalog is PROPOSED and renaming requires a spec review.
namespace diag {
constexpr char RawPointer[] = "LOOM-TYPE-001";        // also member pointers, address-of, this-captures (ext usage)
constexpr char PointerArithmetic[] = "LOOM-TYPE-002";
constexpr char NullptrValue[] = "LOOM-TYPE-003";
constexpr char VoidPointer[] = "LOOM-TYPE-004";
constexpr char ReinterpretCast[] = "LOOM-TYPE-005";
constexpr char ConstCast[] = "LOOM-TYPE-006";
constexpr char AllocationFunction[] = "LOOM-TYPE-007";
constexpr char UnionType[] = "LOOM-TYPE-008";
constexpr char CStyleArray[] = "LOOM-TYPE-009";       // (ext) C-style array type
constexpr char NewExpression[] = "LOOM-TYPE-016";      // (ext) new-expression
constexpr char DeleteExpression[] = "LOOM-TYPE-017";   // (ext) delete-expression
constexpr char MutableGlobal[] = "LOOM-TYPE-020";
constexpr char StaticLocal[] = "LOOM-TYPE-021";
constexpr char MutableStaticMember[] = "LOOM-TYPE-022";
constexpr char ThreadLocal[] = "LOOM-TYPE-023";
constexpr char VolatileQualified[] = "LOOM-TYPE-024";
constexpr char AtomicType[] = "LOOM-TYPE-025";
constexpr char InlineAssembly[] = "LOOM-TYPE-026";
constexpr char VirtualFunction[] = "LOOM-TYPE-030";
constexpr char VirtualInheritance[] = "LOOM-TYPE-031";
constexpr char RttiConstruct[] = "LOOM-TYPE-032";      // typeid / dynamic_cast
constexpr char ExceptionConstruct[] = "LOOM-TYPE-033";
constexpr char UserDestructor[] = "LOOM-TYPE-034";
constexpr char UserCopyConstructor[] = "LOOM-TYPE-035";
constexpr char UserMoveConstructor[] = "LOOM-TYPE-036";
constexpr char UserCopyAssignment[] = "LOOM-TYPE-037";
constexpr char UserMoveAssignment[] = "LOOM-TYPE-038";
constexpr char BitField[] = "LOOM-TYPE-050";  // (T-302) bit-field layout dependence
constexpr char ReferenceField[] = "LOOM-REF-001";
constexpr char ReferenceReturn[] = "LOOM-REF-003";
constexpr char RvalueReferenceParameter[] = "LOOM-REF-004";
constexpr char GotoStatement[] = "LOOM-CTRL-001";
constexpr char StructuredBinding[] = "LOOM-CTRL-002";  // (ext) structured bindings
constexpr char StdTuplePair[] = "LOOM-STD-002";
constexpr char ScalarWidth[] = "LOOM-SCALAR-001";
constexpr char EffectTokenInAggregate[] = "LOOM-EFF-001";
} // namespace diag

/// Configuration for the subset checker.
struct SubsetOptions {
  /// Fully qualified record type names denoting linear effect tokens
  /// (default: Lane C's inet::IoToken, include/inet/intrinsics.hpp:106 —
  /// line verified by the T-301a inet-name drift check,
  /// artifacts/phase-1/T-301a/check_inet_drift.py).
  /// Used for LOOM-EFF-001 (token stored in an aggregate field).
  std::vector<std::string> EffectTokenTypeNames = {"inet::IoToken"};
};

/// RecursiveASTVisitor implementing the spec §3.1 / §3.2 / §6 bans owned by
/// this checker (see the ownership list in the file header).
///
/// Library internals are never diagnosed: TraverseDecl prunes any subtree
/// rooted at a declaration inside namespace std or namespace inet (symbol
/// identity via the decl-context chain), or inside a system header. Host
/// libstdc++/libc++ and Lane C header implementation details (raw pointers,
/// deleted special members, host stdio calls, ...) therefore never produce
/// false positives, and no file path ever grants opacity. User-written
/// template instantiations ARE traversed (shouldVisitTemplateInstantiations),
/// per spec §2.3.
///
/// NOTE: the pruning gate is intentionally duplicated in ../effects/ and
/// ../opaque/ because a shared src/frontend/ header is outside this ticket's
/// leased paths. Keep the three copies in sync; the consolidated ticket
/// should factor them into one shared header.
class SubsetChecker : public clang::RecursiveASTVisitor<SubsetChecker> {
public:
  explicit SubsetChecker(clang::ASTContext &Ctx,
                         const SubsetOptions &Options = SubsetOptions());

  bool shouldVisitTemplateInstantiations() const { return true; }

  /// Prune library-internal subtrees (namespace std, namespace inet — symbol
  /// identity, never file paths — and system headers).
  bool TraverseDecl(clang::Decl *D);

  // --- Type-level bans, reported at the written TypeLoc -------------------
  bool VisitPointerTypeLoc(clang::PointerTypeLoc TL);
  bool VisitMemberPointerTypeLoc(clang::MemberPointerTypeLoc TL);
  bool VisitArrayTypeLoc(clang::ArrayTypeLoc TL);

  // --- Declaration-site rules ----------------------------------------------
  bool VisitVarDecl(clang::VarDecl *D);
  bool VisitParmVarDecl(clang::ParmVarDecl *D);
  bool VisitFieldDecl(clang::FieldDecl *D);
  bool VisitFunctionDecl(clang::FunctionDecl *D);
  bool VisitCXXMethodDecl(clang::CXXMethodDecl *D);
  bool VisitCXXConstructorDecl(clang::CXXConstructorDecl *D);
  bool VisitCXXDestructorDecl(clang::CXXDestructorDecl *D);
  bool VisitCXXRecordDecl(clang::CXXRecordDecl *D);
  bool VisitRecordDecl(clang::RecordDecl *D);
  bool VisitEnumDecl(clang::EnumDecl *D);
  bool VisitDecompositionDecl(clang::DecompositionDecl *D);
  bool VisitLambdaExpr(clang::LambdaExpr *E);

  // --- Expression-level bans ------------------------------------------------
  bool VisitCXXReinterpretCastExpr(clang::CXXReinterpretCastExpr *E);
  bool VisitCXXConstCastExpr(clang::CXXConstCastExpr *E);
  bool VisitCXXDynamicCastExpr(clang::CXXDynamicCastExpr *E);
  bool VisitCXXTypeidExpr(clang::CXXTypeidExpr *E);
  bool VisitCXXThrowExpr(clang::CXXThrowExpr *E);
  bool VisitCXXTryStmt(clang::CXXTryStmt *S);
  bool VisitGotoStmt(clang::GotoStmt *S);
  bool VisitIndirectGotoStmt(clang::IndirectGotoStmt *S);
  bool VisitAddrLabelExpr(clang::AddrLabelExpr *E);
  bool VisitAsmStmt(clang::AsmStmt *S);
  bool VisitCXXNewExpr(clang::CXXNewExpr *E);
  bool VisitCXXDeleteExpr(clang::CXXDeleteExpr *E);
  bool VisitCXXNullPtrLiteralExpr(clang::CXXNullPtrLiteralExpr *E);
  bool VisitUnaryOperator(clang::UnaryOperator *Op);
  bool VisitBinaryOperator(clang::BinaryOperator *Op);
  bool VisitCallExpr(clang::CallExpr *E);

  // --- std::tuple / std::pair (spec §3.2 explicit naming; owned here) -------
  bool VisitTemplateSpecializationTypeLoc(
      clang::TemplateSpecializationTypeLoc TL);

private:
  using Base = clang::RecursiveASTVisitor<SubsetChecker>;

  clang::ASTContext &Ctx;
  SubsetOptions Options;

  /// Emits "[CODE] message" as an error, using the same "%0" custom
  /// diagnostic mechanism as Lane B's LoomDiagnostic.h.
  void report(clang::SourceLocation Loc, llvm::StringRef Code,
              const std::string &Message);

  // Namespace-identity helpers (isInStdNamespace / isInInetNamespace /
  // isInSystemHeader / stdRootName) are NOT members here: the single shared
  // implementations live in ../LoomNamespaceUtils.h (T-301a ODR dedup).

  /// Volatile / atomic / scalar-width checks at declaration sites (pointer
  /// and array types are owned by the TypeLoc visitors above and are NOT
  /// re-checked here). Scalar widths per the approved Phase 0 mapping
  /// (docs/evidence/phase-0/scalar-mapping.md §2): integers wider than 32
  /// bits and floating types wider than 64 bits are rejected.
  void checkDeclType(clang::QualType QT, clang::SourceLocation Loc);

  /// True if QT (desugared) is a registered effect-token type.
  bool isEffectTokenType(clang::QualType QT) const;
};

/// ASTConsumer running the subset checker over the translation unit.
class SubsetCheckConsumer : public clang::ASTConsumer {
public:
  explicit SubsetCheckConsumer(SubsetOptions Options = SubsetOptions())
      : Options(std::move(Options)) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override;

private:
  SubsetOptions Options;
};

/// Frontend action so the checker can be driven with
/// clang::tooling::newFrontendActionFactory<SubsetCheckAction>().
/// The consolidated driver may instead instantiate SubsetCheckConsumer
/// directly with a configured SubsetOptions.
class SubsetCheckAction : public clang::ASTFrontendAction {
public:
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI,
                    llvm::StringRef InputFile) override;
};

} // namespace subset
} // namespace frontend
} // namespace loom

#endif // LOOM_FRONTEND_SUBSET_SUBSETCHECKER_H

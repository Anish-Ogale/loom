// Loom Phase 1 — Lane A (T-201): subset validation checker implementation.
// Fix attempt 1 (2026-12-25). See SubsetChecker.h for the contract, rule
// ownership (including the rules REMOVED here because Lane B owns them) and
// PD-1 constraints.

#include "SubsetChecker.h"

#include "../LoomNamespaceUtils.h" // T-301a: single shared namespace helpers

#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/LambdaCapture.h>
#include <clang/AST/OperationKinds.h>
#include <clang/AST/Stmt.h>
#include <clang/AST/TypeLoc.h>
#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/DiagnosticIDs.h>
#include <clang/Basic/Lambda.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Basic/Specifiers.h>

using namespace clang;

namespace loom {
namespace frontend {
namespace subset {

SubsetChecker::SubsetChecker(ASTContext &Ctx, const SubsetOptions &Options)
    : Ctx(Ctx), Options(Options) {}

void SubsetChecker::report(SourceLocation Loc, llvm::StringRef Code,
                           const std::string &Message) {
  // Rendering convention (aligned with Lane B's LoomDiagnostic.h and the
  // proposed catalog): "[LOOM-CAT-NNN] message". The custom diagnostic
  // format string is simply "%0" and the full text is passed as the single
  // argument, so the code sits in a fixed position and message text never
  // needs %-escaping.
  std::string Text = ("[" + Code + "] " + Message).str();
  DiagnosticsEngine &Diags = Ctx.getDiagnostics();
  unsigned ID = Diags.getCustomDiagID(DiagnosticsEngine::Error, "%0");
  Diags.Report(Loc, ID) << Text;
}

// Namespace-identity helpers (isInStdNamespace / isInInetNamespace /
// isInSystemHeader / stdRootName) are the SINGLE shared implementations in
// ../LoomNamespaceUtils.h (consolidated ticket T-301a ODR dedup; previously
// triplicated across subset/effects/opaque). Call sites below use ::loom::
// qualified names.

bool SubsetChecker::TraverseDecl(Decl *D) {
  if (!D)
    return true;
  if (D == Ctx.getTranslationUnitDecl())
    return Base::TraverseDecl(D);
  // OD-3 opacity, closeout T-304 (2026-12-25): pruning is gated on the
  // canonical include/inet/ path plus library-internal identity — never on
  // namespace membership alone. Pruned as library/public-header internals:
  //   - system headers (Clang's driver-controlled classification);
  //   - the canonical Loom public headers (isInLoomPublicHeader — the real
  //     include/inet/*.hpp under LOOM_INCLUDE_DIR);
  //   - inside namespace std/inet only: implicit instantiations and their
  //     members (their locations may point at the user file — the point of
  //     instantiation) and implicit compiler-generated decls.
  // Everything else is fully checked — including USER-WRITTEN declarations
  // in namespace std/inet in user files. Previously those were pruned by
  // namespace membership, which (together with the opaque lane's former
  // symbol-keyed file learning) let a user file declaring an allowlisted
  // inet:: root hide banned features from every lane; the opaque lane owns
  // the LOOM-STD-012 namespace-violation diagnostic (one violation → one
  // diagnostic), this lane owns the banned-feature rules. Host
  // libstdc++/libc++ and Loom-header implementation details (raw pointers,
  // deleted special members, host stdio calls, ...) remain pruned by the
  // rules above and never produce false positives.
  if (::loom::isInSystemHeader(D, Ctx) || ::loom::isInLoomPublicHeader(D, Ctx))
    return true;
  if ((::loom::isInStdNamespace(D) || ::loom::isInInetNamespace(D)) &&
      (::loom::isInImplicitOpaqueInstantiation(D) || D->isImplicit()))
    return true; // library machinery, never user-written
  return Base::TraverseDecl(D);
}

// stdRootName is the single shared implementation in ../LoomNamespaceUtils.h
// (T-301a ODR dedup); see the note above TraverseDecl.

// ---------------------------------------------------------------------------
// Type-level bans, reported at the written TypeLoc. This uniformly covers
// typedefs, template arguments, cast targets and sizeof operands, because
// every user-written type appears as a TypeLoc in user source.
// ---------------------------------------------------------------------------

bool SubsetChecker::VisitPointerTypeLoc(PointerTypeLoc TL) {
  if (TL.getTypePtr()->getPointeeType()->isVoidType())
    report(TL.getBeginLoc(), diag::VoidPointer,
           "void* is not in the Loom subset (spec §3.2)");
  else
    report(TL.getBeginLoc(), diag::RawPointer,
           "raw pointer types are not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitMemberPointerTypeLoc(MemberPointerTypeLoc TL) {
  report(TL.getBeginLoc(), diag::RawPointer,
         "pointer-to-member types are raw pointers and are not in the Loom "
         "subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitArrayTypeLoc(ArrayTypeLoc TL) {
  report(TL.getBeginLoc(), diag::CStyleArray,
         "C-style arrays are not in the Loom subset; use std::array of a "
         "supported element type (spec §3.1)");
  return true;
}

// ---------------------------------------------------------------------------
// Declaration-site rules
// ---------------------------------------------------------------------------

void SubsetChecker::checkDeclType(QualType QT, SourceLocation Loc) {
  // Pointer and array types are owned by the TypeLoc visitors and are not
  // re-checked here, so one violation produces one diagnostic.
  QualType Canon = QT.getCanonicalType();
  if (Canon.isVolatileQualified())
    report(Loc, diag::VolatileQualified,
           "volatile-qualified types and accesses are not in the Loom subset "
           "(spec §3.2)");
  if (Canon->isAtomicType())
    report(Loc, diag::AtomicType,
           "atomic types are not in the Loom subset (spec §3.2)");
  // Scalar widths per the approved Phase 0 mapping
  // (docs/evidence/phase-0/scalar-mapping.md §2): integers wider than 32
  // bits (u64/i64/i128, LP64 long) and floating types wider than 64 bits
  // (long double) are rejected as native scalars. `double` (64-bit, boxed
  // f64) remains approved.
  if (const auto *BT = Canon->getAs<BuiltinType>()) {
    if (BT->isIntegerType() && Ctx.getTypeSize(Canon) > 32)
      report(Loc, diag::ScalarWidth,
             "unsupported scalar width: integers wider than 32 bits are "
             "rejected as native scalars (spec §3.1; scalar-mapping §2)");
    else if (BT->isFloatingType() && Ctx.getTypeSize(Canon) > 64)
      report(Loc, diag::ScalarWidth,
             "unsupported scalar type: floating types wider than 64 bits "
             "(long double) are rejected (spec §3.1; scalar-mapping §2)");
  }
}

bool SubsetChecker::isEffectTokenType(QualType QT) const {
  const auto *RT = QT->getAs<RecordType>();
  if (!RT)
    return false;
  std::string QN = RT->getDecl()->getQualifiedNameAsString();
  for (const std::string &Name : Options.EffectTokenTypeNames)
    if (QN == Name)
      return true;
  return false;
}

bool SubsetChecker::VisitVarDecl(VarDecl *D) {
  if (D->isImplicit())
    return true;
  // ParmVarDecl, DecompositionDecl/BindingDecl and ImplicitParamDecl have
  // their own visitors; the walk-up chain would otherwise run these rules a
  // second time for the same declaration.
  if (isa<ParmVarDecl>(D) || isa<DecompositionDecl>(D) ||
      isa<BindingDecl>(D) || isa<ImplicitParamDecl>(D))
    return true;

  SourceLocation Loc = D->getBeginLoc();
  if (D->getTSCSpec() != TSCS_unspecified) {
    report(Loc, diag::ThreadLocal,
           "thread_local storage is not in the Loom subset (spec §3.2)");
  } else if (D->isStaticLocal()) {
    report(Loc, diag::StaticLocal,
           "static local variables are not in the Loom subset (spec §3.2)");
  } else if (D->isStaticDataMember()) {
    if (!D->isConstexpr() &&
        !D->getType().getCanonicalType().isConstQualified())
      report(Loc, diag::MutableStaticMember,
             "mutable static data members are not in the Loom subset; only "
             "immutable constexpr/const statics are allowed (spec §3.2)");
  } else if (D->getDeclContext()->isFileContext() ||
             D->getDeclContext()->isNamespace()) {
    if (!D->isConstexpr() &&
        !D->getType().getCanonicalType().isConstQualified())
      report(Loc, diag::MutableGlobal,
             "mutable global or namespace-scope variables are not in the "
             "Loom subset; only immutable constexpr/const globals are "
             "allowed (spec §3.2)");
  }
  checkDeclType(D->getType(), Loc);
  return true;
}

bool SubsetChecker::VisitParmVarDecl(ParmVarDecl *D) {
  if (D->isImplicit())
    return true;
  QualType QT = D->getType();
  SourceLocation Loc = D->getBeginLoc();
  checkDeclType(QT, Loc);

  if (QT->isRValueReferenceType()) {
    // spec §3.2 rejects rvalue-reference parameters other than the approved
    // implementation of move operations. User-provided move operations are
    // themselves rejected by the special-member rules, so the duplicate is
    // suppressed for them here.
    const auto *MD = dyn_cast<CXXMethodDecl>(D->getDeclContext());
    if (!MD || !MD->isCopyOrMoveConstructorOrAssignment())
      report(Loc, diag::RvalueReferenceParameter,
             "rvalue-reference parameters are not in the Loom subset "
             "(spec §3.2)");
    return true;
  }
  // NOTE (fix attempt 1, review finding 5): the read-only-reference-to-
  // linear-only check (LOOM-REF-005) is owned by Lane B's AliasChecker
  // (src/frontend/alias/AliasChecker.cpp VisitParmVarDecl) and was REMOVED
  // from this checker to guarantee one violation → one diagnostic.
  return true;
}

bool SubsetChecker::VisitFieldDecl(FieldDecl *D) {
  if (D->isImplicit())
    return true;
  // Lambda capture fields are owned by Lane B's escape analysis (reference
  // parameter captures) and by the this-capture check in VisitLambdaExpr;
  // this checker does not re-check them here.
  if (const auto *RD = dyn_cast<CXXRecordDecl>(D->getParent()))
    if (RD->isLambda())
      return true;

  QualType QT = D->getType();
  SourceLocation Loc = D->getBeginLoc();
  checkDeclType(QT, Loc);
  // T-302 (LOOM-TYPE-050): conservative v1 reading of spec §3.1 — bit-field
  // layout dependence is rejected outright; proving that a given bit-field
  // cannot affect semantics is deferred (would need layout analysis).
  if (D->isBitField())
    report(Loc, diag::BitField,
           "bit-field layout dependence is not in the Loom subset "
           "(spec §3.1)");
  if (QT->isReferenceType())
    report(Loc, diag::ReferenceField,
           "reference fields are not in the Loom subset (spec §3.2)");
  // spec §3.1: effect tokens are linear-only and cannot be stored in
  // general aggregates. The field declaration is the user source location
  // of the violation.
  if (isEffectTokenType(QT))
    report(Loc, diag::EffectTokenInAggregate,
           "effect tokens are linear-only and cannot be stored in general "
           "aggregates (spec §3.1)");
  return true;
}

bool SubsetChecker::VisitFunctionDecl(FunctionDecl *D) {
  if (D->isImplicit())
    return true;
  QualType RT = D->getReturnType();
  // Copy/move assignment operators have compiler-specified signatures
  // returning T&. The reference-return ban does not apply to them: implicit
  // ones are skipped above, defaulted ones are allowed, and user-provided
  // ones are rejected by the special-member rules.
  const auto *MD = dyn_cast<CXXMethodDecl>(D);
  bool IsSpecialMemberAssign =
      MD && MD->isCopyOrMoveConstructorOrAssignment();
  if (!IsSpecialMemberAssign && RT->isReferenceType())
    report(D->getBeginLoc(), diag::ReferenceReturn,
           "reference return values are not in the Loom subset (spec §3.2)");
  checkDeclType(RT, D->getBeginLoc());
  return true;
}

bool SubsetChecker::VisitCXXMethodDecl(CXXMethodDecl *D) {
  if (D->isImplicit())
    return true;
  SourceLocation Loc = D->getBeginLoc();
  if (D->isVirtual())
    report(Loc, diag::VirtualFunction,
           "virtual functions are not in the Loom subset (spec §3.2)");
  if (D->isCopyAssignmentOperator() && !D->isDefaulted())
    report(Loc, diag::UserCopyAssignment,
           "user-provided copy assignment operators are not in the Loom "
           "subset (spec §3.2)");
  if (D->isMoveAssignmentOperator() && !D->isDefaulted())
    report(Loc, diag::UserMoveAssignment,
           "user-provided move assignment operators are not in the Loom "
           "subset (spec §3.2)");
  // NOTE (fix attempt 1, review finding 5): the const-member-function-on-
  // linear-only check (LOOM-REF-006) is owned by Lane B's AliasChecker
  // (VisitCXXMethodDecl) and was REMOVED from this checker to guarantee one
  // violation → one diagnostic.
  return true;
}

bool SubsetChecker::VisitCXXConstructorDecl(CXXConstructorDecl *D) {
  if (D->isImplicit())
    return true;
  if (!D->isCopyOrMoveConstructor() || D->isDefaulted())
    return true;
  // Distinguish copy (const T&) from move (T&&) constructors by the
  // parameter type; the catalog assigns separate codes (035 / 036).
  bool IsMove = D->getNumParams() >= 1 &&
                D->getParamDecl(0)->getType()->isRValueReferenceType();
  if (IsMove)
    report(D->getBeginLoc(), diag::UserMoveConstructor,
           "user-provided move constructors are not in the Loom subset "
           "(spec §3.2)");
  else
    report(D->getBeginLoc(), diag::UserCopyConstructor,
           "user-provided copy constructors are not in the Loom subset "
           "(spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXDestructorDecl(CXXDestructorDecl *D) {
  if (D->isImplicit())
    return true;
  if (!D->isDefaulted())
    report(D->getBeginLoc(), diag::UserDestructor,
           "user-defined destructors are not in the Loom subset; approved "
           "types have compiler-specified destruction (spec §3.2, §4.4)");
  return true;
}

bool SubsetChecker::VisitCXXRecordDecl(CXXRecordDecl *D) {
  if (D->isImplicit() || !D->isCompleteDefinition())
    return true;
  for (const CXXBaseSpecifier &B : D->bases())
    if (B.isVirtual())
      report(B.getBeginLoc(), diag::VirtualInheritance,
             "virtual inheritance is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitRecordDecl(RecordDecl *D) {
  if (D->isImplicit())
    return true;
  if (D->isUnion())
    report(D->getBeginLoc(), diag::UnionType,
           "unions are not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitEnumDecl(EnumDecl *D) {
  if (D->isImplicit())
    return true;
  // Fixed underlying type width follows the same approved scalar mapping.
  if (D->isFixed()) {
    QualType Underlying = D->getIntegerType();
    if (!Underlying.isNull())
      checkDeclType(Underlying, D->getBeginLoc());
  }
  return true;
}

bool SubsetChecker::VisitDecompositionDecl(DecompositionDecl *D) {
  report(D->getBeginLoc(), diag::StructuredBinding,
         "structured bindings are not an accepted construct of the initial "
         "Loom subset (spec §3, §6); unsupported constructs must be "
         "rejected with a source-located diagnostic (spec §1)");
  return true;
}

bool SubsetChecker::VisitLambdaExpr(LambdaExpr *E) {
  for (const LambdaCapture &C : E->captures()) {
    // NOTE (fix attempt 1, review finding 5): by-reference captures of
    // reference PARAMETERS (LOOM-REF-007 escapes) are owned by Lane B's
    // AliasChecker EscapeScanner and were REMOVED from this checker.
    // Capturing `this` by reference is a raw-pointer storage rule that no
    // other lane owns, so it remains here.
    if (C.getCaptureKind() == LCK_This)
      report(C.getLocation(), diag::RawPointer,
             "capturing this by reference stores a raw pointer in the "
             "closure, which is not in the Loom subset (spec §3.2, §5.1)");
  }
  return true;
}

// ---------------------------------------------------------------------------
// Expression-level bans
// ---------------------------------------------------------------------------

bool SubsetChecker::VisitCXXReinterpretCastExpr(CXXReinterpretCastExpr *E) {
  report(E->getBeginLoc(), diag::ReinterpretCast,
         "reinterpret_cast is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXConstCastExpr(CXXConstCastExpr *E) {
  report(E->getBeginLoc(), diag::ConstCast,
         "const_cast is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXDynamicCastExpr(CXXDynamicCastExpr *E) {
  report(E->getBeginLoc(), diag::RttiConstruct,
         "dynamic_cast (RTTI) is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXTypeidExpr(CXXTypeidExpr *E) {
  report(E->getBeginLoc(), diag::RttiConstruct,
         "typeid (RTTI) is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXThrowExpr(CXXThrowExpr *E) {
  report(E->getBeginLoc(), diag::ExceptionConstruct,
         "exceptions are not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXTryStmt(CXXTryStmt *S) {
  report(S->getBeginLoc(), diag::ExceptionConstruct,
         "exceptions are not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitGotoStmt(GotoStmt *S) {
  report(S->getBeginLoc(), diag::GotoStatement,
         "goto is not in the Loom subset (spec §3.2, §6.4)");
  return true;
}

bool SubsetChecker::VisitIndirectGotoStmt(IndirectGotoStmt *S) {
  report(S->getBeginLoc(), diag::GotoStatement,
         "indirect goto is not in the Loom subset (spec §3.2, §6.4)");
  return true;
}

bool SubsetChecker::VisitAddrLabelExpr(AddrLabelExpr *E) {
  report(E->getBeginLoc(), diag::GotoStatement,
         "address-of-label is not in the Loom subset (spec §3.2, §6.4)");
  return true;
}

bool SubsetChecker::VisitAsmStmt(AsmStmt *S) {
  // T-302 KI-1: Clang 23's AsmStmt::getBeginLoc() returns an INVALID
  // SourceLocation by design (Stmt.h: "getBeginLoc() const { return {}; }");
  // the asm keyword location is getAsmLoc(). Using getBeginLoc() produced a
  // locationless diagnostic, violating spec §8.1.
  SourceLocation Loc = S->getAsmLoc();
  if (Loc.isInvalid())
    Loc = S->getBeginLoc();
  report(Loc, diag::InlineAssembly,
         "inline assembly is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXNewExpr(CXXNewExpr *E) {
  report(E->getBeginLoc(), diag::NewExpression,
         "new expressions are not approved allocation in the Loom subset; "
         "allocation through approved construction (e.g. std::make_unique) "
         "lowers to net structure, not user-visible malloc (spec §3.2, §6.6)");
  return true;
}

bool SubsetChecker::VisitCXXDeleteExpr(CXXDeleteExpr *E) {
  report(E->getBeginLoc(), diag::DeleteExpression,
         "delete expressions are not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitCXXNullPtrLiteralExpr(CXXNullPtrLiteralExpr *E) {
  report(E->getBeginLoc(), diag::NullptrValue,
         "nullptr as a user value is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitUnaryOperator(UnaryOperator *Op) {
  if (Op->getOpcode() == UO_AddrOf)
    report(Op->getBeginLoc(), diag::RawPointer,
           "address-of yields a raw pointer, which is not in the Loom subset "
           "(spec §3.2)");
  else if (Op->isIncrementDecrementOp() &&
           Op->getSubExpr()->getType()->isPointerType())
    report(Op->getBeginLoc(), diag::PointerArithmetic,
           "pointer arithmetic is not in the Loom subset (spec §3.2)");
  return true;
}

bool SubsetChecker::VisitBinaryOperator(BinaryOperator *Op) {
  bool PointerInvolved = Op->getLHS()->getType()->isPointerType() ||
                         Op->getRHS()->getType()->isPointerType();
  if (!PointerInvolved)
    return true;
  switch (Op->getOpcode()) {
  case BO_Add:
  case BO_Sub:
  case BO_AddAssign:
  case BO_SubAssign:
    report(Op->getBeginLoc(), diag::PointerArithmetic,
           "pointer arithmetic is not in the Loom subset (spec §3.2)");
    break;
  default:
    break;
  }
  return true;
}

bool SubsetChecker::VisitCallExpr(CallExpr *E) {
  const FunctionDecl *Callee = E->getDirectCallee();
  if (!Callee || isa<CXXMethodDecl>(Callee))
    return true;
  // Fix attempt 1 (review finding 15): only the actual C library allocation
  // functions are rejected — a user-defined function that happens to be
  // named malloc/free (in any namespace) is not a false positive target.
  // Require (a) the exact global- or std-namespace qualified name and (b)
  // a declaration located in a system header (i.e. the library's, not the
  // user's).
  std::string QN = Callee->getQualifiedNameAsString();
  bool IsAllocationName =
      QN == "malloc" || QN == "calloc" || QN == "realloc" || QN == "free" ||
      QN == "std::malloc" || QN == "std::calloc" || QN == "std::realloc" ||
      QN == "std::free";
  if (IsAllocationName && ::loom::isInSystemHeader(Callee, Ctx))
    report(E->getBeginLoc(), diag::AllocationFunction,
           "malloc/calloc/realloc/free are not in the Loom subset "
           "(spec §3.2)");
  return true;
}

// ---------------------------------------------------------------------------
// std::tuple / std::pair — named explicitly by spec §3.2, so this checker
// owns their rejection; the opaque boundary checker skips these roots.
// ---------------------------------------------------------------------------

bool SubsetChecker::VisitTemplateSpecializationTypeLoc(
    TemplateSpecializationTypeLoc TL) {
  const TemplateDecl *TD =
      TL.getTypePtr()->getTemplateName().getAsTemplateDecl();
  if (!TD)
    return true;
  std::string Root = ::loom::stdRootName(TD);
  if (Root == "std::tuple" || Root == "std::pair")
    report(TL.getBeginLoc(), diag::StdTuplePair,
           "std::tuple and std::pair are deferred and rejected in the "
           "initial subset (spec §3.2)");
  return true;
}

// ---------------------------------------------------------------------------
// Consumer / action
// ---------------------------------------------------------------------------

void SubsetCheckConsumer::HandleTranslationUnit(ASTContext &Ctx) {
  SubsetChecker Checker(Ctx, Options);
  Checker.TraverseDecl(Ctx.getTranslationUnitDecl());
}

std::unique_ptr<ASTConsumer>
SubsetCheckAction::CreateASTConsumer(CompilerInstance &, llvm::StringRef) {
  return std::make_unique<SubsetCheckConsumer>();
}

} // namespace subset
} // namespace frontend
} // namespace loom

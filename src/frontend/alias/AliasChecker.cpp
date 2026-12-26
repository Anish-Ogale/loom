//===- AliasChecker.cpp - Call-site alias matrix checker ----------*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202). See AliasChecker.h for the contract.
//
// Deferred (documented, not silently accepted):
//   - Interprocedural escape: a reference parameter passed to a callee that
//     itself stores it is not tracked (requires callee summaries; the
//     intraprocedural escape vectors - returns, field/global stores,
//     by-reference lambda captures - are checked here, and reference
//     fields/returns/globals are additionally banned by Lane A subset
//     validation per spec 3.2).
//   - Active-alternative proof for variant accesses: distinct alternatives
//     conservatively MayOverlap (LOOM-ALIAS-004).
//   - Disjointness proofs for dynamic array indices: none are attempted, so
//     dynamic indices reject (LOOM-ALIAS-005) per spec 5.2 row 7.
//
//===----------------------------------------------------------------------===//

#include "AliasChecker.h"

#include "AliasDiagnosticCodes.h"
#include "../LoomDiagnostic.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/LambdaCapture.h"
#include "clang/Frontend/CompilerInstance.h"

#include <string>

namespace loom {
namespace aliasing {

namespace {

/// Strips implicit casts, parens, and cleanup wrappers (mirrors the
/// ownership checker's helper; kept local to keep each module's patch
/// self-contained until the consolidated frontend-common ticket).
const clang::Expr *stripExpr(const clang::Expr *E) {
  while (E) {
    if (const auto *ICE = llvm::dyn_cast<clang::ImplicitCastExpr>(E)) {
      E = ICE->getSubExpr();
      continue;
    }
    if (const auto *PE = llvm::dyn_cast<clang::ParenExpr>(E)) {
      E = PE->getSubExpr();
      continue;
    }
    if (const auto *EWC = llvm::dyn_cast<clang::ExprWithCleanups>(E)) {
      E = EWC->getSubExpr();
      continue;
    }
    if (const auto *CBT = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(E)) {
      E = CBT->getSubExpr();
      continue;
    }
    if (const auto *MTE = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(E)) {
      E = MTE->getSubExpr();
      continue;
    }
    break;
  }
  return E;
}

struct EscapeSite {
  clang::SourceLocation Loc;
  const clang::ParmVarDecl *Param;
  std::string Vector;
};

/// Intraprocedural escape scanner for reference parameters (spec 5.1:
/// "Reference parameters may not escape through returns, fields, captures,
/// or globals").
class EscapeScanner
    : public clang::RecursiveASTVisitor<EscapeScanner> {
public:
  explicit EscapeScanner(
      const llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &RefParams)
      : RefParams(RefParams) {}

  bool VisitReturnStmt(clang::ReturnStmt *RS) {
    if (const clang::Expr *Ret = RS->getRetValue()) {
      if (const clang::ParmVarDecl *P = rootRefParam(Ret))
        Escapes.push_back({RS->getBeginLoc(), P, "return"});
    }
    return true;
  }

  // FIX (T-205 finding 9 / review finding 9): the previous
  // VisitLambdaExpr returned false, and RAV's TRY_TO propagates false up
  // the ENTIRE traversal stack - aborting the scan of the whole function
  // body at the first lambda and missing every later escape site
  // (LOOM-REF-007 false negatives). Overriding TraverseLambdaExpr lets us
  // check the captures, deliberately skip the body (it is a separate
  // function checked by its own VisitFunctionDecl pass; a by-reference
  // capture - the only lambda escape vector for an outer reference - is
  // flagged here at the capture site), and return true so the traversal of
  // the enclosing body CONTINUES.
  bool TraverseLambdaExpr(clang::LambdaExpr *LE) {
    for (const clang::LambdaCapture &Cap : LE->captures()) {
      // By-reference capture lets the reference itself escape into the
      // closure. By-copy capture of a reference variable copies the
      // referred object (ownership rules apply there, not here), so the
      // outer reference does not escape.
      if (Cap.getCaptureKind() != clang::LCK_ByRef)
        continue;
      const auto *VD =
          llvm::dyn_cast_or_null<clang::VarDecl>(Cap.getCapturedVar());
      if (!VD)
        continue;
      const auto *PVD = llvm::dyn_cast<clang::ParmVarDecl>(VD);
      if (PVD && RefParams.count(PVD))
        Escapes.push_back({Cap.getLocation(), PVD, "lambda capture"});
    }
    return true; // continue traversing the enclosing statement stream
  }

  bool VisitBinaryOperator(clang::BinaryOperator *BO) {
    if (BO->isAssignmentOp())
      checkStore(BO->getLHS(), BO->getRHS(), BO->getBeginLoc());
    return true;
  }

  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *OC) {
    if (OC->getOperator() == clang::OO_Equal && OC->getNumArgs() >= 2)
      checkStore(OC->getArg(0), OC->getArg(1), OC->getBeginLoc());
    return true;
  }

  llvm::SmallVector<EscapeSite, 4> Escapes;

private:
  /// Resolves an expression to the reference parameter it denotes, looking
  /// through reference-typed locals.
  const clang::ParmVarDecl *rootRefParam(const clang::Expr *E) {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> Seen;
    return rootRefParamImpl(E, Seen);
  }

  const clang::ParmVarDecl *
  rootRefParamImpl(const clang::Expr *E,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &Seen) {
    E = stripExpr(E);
    if (!E)
      return nullptr;
    const auto *DRE = llvm::dyn_cast<clang::DeclRefExpr>(E);
    if (!DRE)
      return nullptr;
    const auto *VD = llvm::dyn_cast<clang::VarDecl>(DRE->getDecl());
    if (!VD)
      return nullptr;
    if (const auto *PVD = llvm::dyn_cast<clang::ParmVarDecl>(VD))
      return RefParams.count(PVD) ? PVD : nullptr;
    if (VD->getType()->isReferenceType()) {
      if (const clang::Expr *Init = VD->getInit()) {
        if (Seen.insert(VD).second)
          return rootRefParamImpl(Init, Seen);
      }
    }
    return nullptr;
  }

  void checkStore(const clang::Expr *LHS, const clang::Expr *RHS,
                  clang::SourceLocation Loc) {
    const clang::ParmVarDecl *P = rootRefParam(RHS);
    if (!P)
      return;
    const clang::Expr *L = stripExpr(LHS);
    if (!L)
      return;
    if (llvm::isa<clang::MemberExpr>(L)) {
      Escapes.push_back({Loc, P, "field store"});
      return;
    }
    if (const auto *DRE = llvm::dyn_cast<clang::DeclRefExpr>(L)) {
      const auto *VD = llvm::dyn_cast<clang::VarDecl>(DRE->getDecl());
      if (VD && !VD->hasLocalStorage())
        Escapes.push_back({Loc, P, "global store"});
    }
  }

  const llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &RefParams;
};

} // namespace

//===----------------------------------------------------------------------===//
// Visitor entry points
//===----------------------------------------------------------------------===//

bool AliasChecker::VisitCallExpr(clang::CallExpr *CE) {
  // Skip call sites inside allowlisted library bodies (Opaque-Builtin
  // Boundary, spec 2.1).
  if (Ctx.getSourceManager().isInSystemHeader(CE->getBeginLoc()))
    return true;
  checkCallSite(CE);
  return true;
}

bool AliasChecker::VisitParmVarDecl(clang::ParmVarDecl *PVD) {
  if (Ctx.getSourceManager().isInSystemHeader(PVD->getBeginLoc()))
    return true;
  // Skip parameters of copy/move constructors and copy/move assignment
  // operators: their (possibly const-ref) parameters are the native
  // mechanism expressing linear-only-ness (e.g. Lane C's
  // `IoToken(const IoToken&) = delete;` in intrinsics.hpp), not borrow
  // declarations. User-provided special members are rejected by Lane A
  // subset validation (spec 3.2); allowlisted library bodies are the
  // Opaque-Builtin Boundary (spec 2.1).
  if (const auto *CD = llvm::dyn_cast<clang::CXXConstructorDecl>(
          PVD->getDeclContext())) {
    if (CD->isCopyConstructor() || CD->isMoveConstructor())
      return true;
  } else if (const auto *MD = llvm::dyn_cast<clang::CXXMethodDecl>(
                 PVD->getDeclContext())) {
    if (MD->isCopyAssignmentOperator() || MD->isMoveAssignmentOperator())
      return true;
  }
  clang::QualType PT = PVD->getType();
  if (!PT->isLValueReferenceType())
    return true;
  clang::QualType Pointee = PT->getPointeeType();
  if (Pointee.isNull() || !Pointee.isConstQualified())
    return true; // exclusive reference: input+output, any supported type
  // Read-only reference: T MUST be copyable in the initial subset (5.1).
  LoomTypeInfo Info = classifyLoomType(Pointee, Ctx, Tokens);
  if (Info.NetResident && !Info.Copyable) {
    reportOnce(kReadOnlyRefLinearOnly, PVD->getBeginLoc(), PVD,
               "read-only reference to a linear-only type; a const T& "
               "parameter requires a copyable T in the initial subset "
               "(spec 5.1)");
  }
  return true;
}

bool AliasChecker::VisitCXXMethodDecl(clang::CXXMethodDecl *MD) {
  if (MD->isImplicit() ||
      Ctx.getSourceManager().isInSystemHeader(MD->getBeginLoc()))
    return true;
  if (!MD->isConst())
    return true; // non-const member function: exclusive borrow, allowed
  // Const member function: the implicit object parameter is a read-only
  // borrow and must be copyable (spec 5.1).
  const clang::CXXRecordDecl *RD = MD->getParent();
  LoomTypeInfo Info =
      classifyLoomType(Ctx.getCanonicalTagType(RD), Ctx, Tokens);
  if (Info.NetResident && !Info.Copyable) {
    reportOnce(kConstMemberLinearOnly, MD->getBeginLoc(), MD,
               "const member function on a linear-only class; the implicit "
               "object parameter would be a read-only borrow of a "
               "linear-only type (spec 5.1)");
  }
  return true;
}

bool AliasChecker::VisitFunctionDecl(clang::FunctionDecl *FD) {
  if (!FD->hasBody() ||
      Ctx.getSourceManager().isInSystemHeader(FD->getBeginLoc()))
    return true;
  checkEscapes(FD);
  return true;
}

//===----------------------------------------------------------------------===//
// Call-site matrix
//===----------------------------------------------------------------------===//

void AliasChecker::checkCallSite(const clang::CallExpr *CE) {
  const clang::FunctionDecl *Callee = CE->getDirectCallee();
  if (!Callee)
    return; // indirect call: rejected by Lane A subset validation

  llvm::SmallVector<BorrowParticipant, 8> Participants;

  // Member object expression: exclusive borrow for non-const member
  // functions, read-only borrow for const ones (spec 5.1). For operator
  // calls the object is argument 0 and explicit arguments are offset by 1.
  const clang::Expr *ObjectExpr = nullptr;
  const clang::CXXMethodDecl *MD = nullptr;
  unsigned ArgOffset = 0;
  if (const auto *MC = llvm::dyn_cast<clang::CXXMemberCallExpr>(CE)) {
    ObjectExpr = MC->getImplicitObjectArgument();
    MD = MC->getMethodDecl();
  } else if (const auto *OC = llvm::dyn_cast<clang::CXXOperatorCallExpr>(CE)) {
    if (OC->getNumArgs() >= 1) {
      MD = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(OC->getDirectCallee());
      if (MD) {
        // Member operator: argument 0 is the object expression and explicit
        // arguments are offset by 1. Free operators keep 1:1 alignment.
        ObjectExpr = OC->getArg(0);
        ArgOffset = 1;
      }
    }
  }
  if (ObjectExpr && MD) {
    BorrowParticipant P;
    P.Path = buildAccessPath(ObjectExpr, Ctx, Tokens);
    P.Exclusive = !MD->isConst();
    P.ReferredType = ObjectExpr->getType();
    P.Loc = ObjectExpr->getBeginLoc();
    P.ArgExpr = ObjectExpr;
    Participants.push_back(P);
  }

  // Reference arguments.
  for (unsigned I = ArgOffset; I < CE->getNumArgs(); ++I) {
    const unsigned ParamIdx = I - ArgOffset;
    if (ParamIdx >= Callee->getNumParams())
      break;
    const clang::ParmVarDecl *PVD = Callee->getParamDecl(ParamIdx);
    clang::QualType PT = PVD->getType();
    if (!PT->isLValueReferenceType())
      continue; // by-value args: ownership checker; rvalue refs: Lane A
    clang::QualType Pointee = PT->getPointeeType();
    if (Pointee.isNull())
      continue;
    const clang::Expr *Arg = CE->getArg(I);
    BorrowParticipant P;
    P.Path = buildAccessPath(Arg, Ctx, Tokens);
    P.Exclusive = !Pointee.isConstQualified();
    P.ReferredType = Pointee;
    P.Loc = Arg->getBeginLoc();
    P.ArgExpr = Arg;
    Participants.push_back(P);
  }

  // Pairwise matrix over all borrow participants (object expression first,
  // then arguments in order).
  for (unsigned I = 0; I < Participants.size(); ++I)
    for (unsigned J = I + 1; J < Participants.size(); ++J)
      checkPair(Participants[I], Participants[J]);
}

void AliasChecker::checkPair(const BorrowParticipant &A,
                             const BorrowParticipant &B) {
  const PathRelation Relation = compareAccessPaths(A.Path, B.Path, Ctx);
  if (Relation == PathRelation::Disjoint)
    return; // proven disjoint: allowed (spec 5.2 rows 4, 6)

  // Location convention (aligned with Lane D's manifest in fix attempt 1):
  // PRIMARY at the EARLIER participant (A), SECONDARY note with the same
  // code at the LATER participant (B), so both sides of the conflict are
  // identified (spec 8.1).
  if (Relation == PathRelation::Unknown) {
    const char *Code = kUnidentifiableObject;
    const char *Msg =
        "reference object cannot be identified conservatively; overlapping "
        "borrows are rejected (spec 5.2 row 8)";
    if (A.Path.Valid && B.Path.Valid &&
        (A.Path.hasDynamicIndex() || B.Path.hasDynamicIndex())) {
      Code = kDynamicIndexNoProof;
      Msg = "array elements with dynamic indices are allowed only with a "
            "disjointness proof; none is available (spec 5.2 row 7)";
    }
    reportOnce(Code, A.Loc, nullptr, Msg);
    reportNoteOnce(Code, B.Loc, nullptr, "other borrow participant here");
    return;
  }

  // Identical or MayOverlap.
  if (!A.Exclusive && !B.Exclusive) {
    // Two read-only borrows of overlapping objects: allowed only when both
    // referred types are copyable (spec 5.2 row 3); each borrow receives
    // independent explicit duplication.
    const LoomTypeInfo InfoA = classifyLoomType(A.ReferredType, Ctx, Tokens);
    const LoomTypeInfo InfoB = classifyLoomType(B.ReferredType, Ctx, Tokens);
    if (InfoA.Copyable && InfoB.Copyable)
      return; // allowed
    reportOnce(kReadOnlyRefLinearOnly, A.Loc, nullptr,
               "read-only borrows of overlapping linear-only objects; "
               "read-only references require copyable types (spec 5.1, "
               "5.2 row 3)");
    reportNoteOnce(kReadOnlyRefLinearOnly, B.Loc, nullptr,
                   "other borrow participant here");
    return;
  }

  // Any exclusive participant with overlapping paths: reject.
  const char *Code = kExclusiveReadOnlyOverlap;
  const char *Msg =
      "exclusive and read-only references to the same or overlapping "
      "objects (spec 5.2 row 2)";
  if (A.Path.hasVariantAccess() || B.Path.hasVariantAccess()) {
    Code = kVariantAlternativeOverlap;
    Msg = "variant alternative accesses that may denote the same active "
          "variant object, with an exclusive participant (spec 5.2 "
          "overlap definition)";
  } else if (Relation == PathRelation::MayOverlap) {
    Code = kWholePlusSubobject;
    Msg = "whole object plus a subobject of that object, with an exclusive "
          "participant (spec 5.2 row 5)";
  } else if (A.Exclusive && B.Exclusive) {
    Code = kExclusiveExclusiveOverlap;
    Msg = "two exclusive references to the same or overlapping objects "
          "(spec 5.2 row 1)";
  }
  reportOnce(Code, A.Loc, nullptr, Msg);
  reportNoteOnce(Code, B.Loc, nullptr, "other borrow participant here");
}

//===----------------------------------------------------------------------===//
// Escape checks
//===----------------------------------------------------------------------===//

void AliasChecker::checkEscapes(clang::FunctionDecl *FD) {
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> RefParams;
  for (const clang::ParmVarDecl *PVD : FD->parameters()) {
    if (PVD->getType()->isLValueReferenceType())
      RefParams.insert(PVD);
  }
  if (RefParams.empty())
    return;

  EscapeScanner Scanner(RefParams);
  Scanner.TraverseStmt(FD->getBody());
  for (const EscapeSite &Site : Scanner.Escapes) {
    reportOnce(kReferenceEscapes, Site.Loc, Site.Param,
               "reference parameter escapes through a " + Site.Vector +
                   "; reference parameters may not escape through returns, "
                   "fields, captures, or globals (spec 5.1)");
    if (Site.Param->getBeginLoc().isValid())
      reportNoteOnce(kReferenceEscapes, Site.Param->getBeginLoc(),
                     Site.Param, "reference parameter declared here");
  }
}

//===----------------------------------------------------------------------===//
// Diagnostics
//===----------------------------------------------------------------------===//

void AliasChecker::reportOnce(const char *Code,
                              clang::SourceLocation PrimaryLoc,
                              const clang::Decl *Anchor,
                              const llvm::Twine &Message) {
  if (PrimaryLoc.isInvalid())
    return;
  const void *LocKey = reinterpret_cast<const void *>(
      static_cast<uintptr_t>(PrimaryLoc.getRawEncoding()));
  auto Key =
      std::make_tuple(LocKey, static_cast<const void *>(Anchor),
                      std::string(Code));
  if (!Reported.insert(Key).second)
    return;
  emitLoomError(Diags, PrimaryLoc, Code, Message);
}

void AliasChecker::reportNoteOnce(const char *Code,
                                  clang::SourceLocation SecondaryLoc,
                                  const clang::Decl *Anchor,
                                  const llvm::Twine &Message) {
  if (SecondaryLoc.isInvalid())
    return;
  const void *LocKey = reinterpret_cast<const void *>(
      static_cast<uintptr_t>(SecondaryLoc.getRawEncoding()));
  auto Key =
      std::make_tuple(LocKey, static_cast<const void *>(Anchor),
                      std::string(Code));
  if (!ReportedNotes.insert(Key).second)
    return;
  emitLoomNote(Diags, SecondaryLoc, Code, Message);
}

//===----------------------------------------------------------------------===//
// LibTooling entry point
//===----------------------------------------------------------------------===//

namespace {

class AliasASTConsumer : public clang::ASTConsumer {
public:
  AliasASTConsumer(clang::ASTContext &Ctx, clang::DiagnosticsEngine &Diags,
                   std::shared_ptr<EffectTokenRegistry> Tokens)
      : Tokens(std::move(Tokens)), Checker(Ctx, Diags, *this->Tokens) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override {
    Checker.TraverseDecl(Ctx.getTranslationUnitDecl());
  }

private:
  std::shared_ptr<EffectTokenRegistry> Tokens;
  AliasChecker Checker;
};

} // namespace

std::unique_ptr<clang::ASTConsumer> AliasFrontendAction::CreateASTConsumer(
    clang::CompilerInstance &CI, llvm::StringRef /*InFile*/) {
  if (!Tokens)
    Tokens = std::make_shared<EffectTokenRegistry>();
  return std::make_unique<AliasASTConsumer>(CI.getASTContext(),
                                            CI.getDiagnostics(), Tokens);
}

} // namespace aliasing
} // namespace loom

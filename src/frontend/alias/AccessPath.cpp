//===- AccessPath.cpp - Conservative access paths for alias analysis -*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202). See AccessPath.h for the contract.
//
//===----------------------------------------------------------------------===//

#include "AccessPath.h"

#include "clang/AST/ExprCXX.h"
#include "clang/AST/TemplateBase.h"
#include "llvm/ADT/APSInt.h"

#include <string>

namespace loom {
namespace aliasing {

namespace {

/// Strips implicit casts, parens, and cleanup wrappers. Explicit casts are
/// NOT stripped: they obscure the access path (spec 5.2).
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

/// Appends an array-index segment: constant when the index evaluates as a
/// compile-time constant, dynamic otherwise.
void appendIndexSegment(AccessPath &P, const clang::Expr *IndexExpr,
                        clang::ASTContext &Ctx) {
  const clang::Expr *I = stripExpr(IndexExpr);
  clang::Expr::EvalResult Result;
  if (I && I->EvaluateAsInt(Result, Ctx) && Result.Val.isInt()) {
    AccessSegment S;
    S.Kind = AccessSegmentKind::ArrayConstantIndex;
    S.ConstantIndex = Result.Val.getInt().getSExtValue();
    P.Segments.push_back(S);
    return;
  }
  AccessSegment S;
  S.Kind = AccessSegmentKind::ArrayDynamicIndex;
  S.IndexExpr = IndexExpr;
  P.Segments.push_back(S);
}

AccessPath temporaryRoot(const clang::Expr *E) {
  AccessPath P;
  P.RootKind = AccessRootKind::Temporary;
  P.RootExpr = E;
  P.Valid = true;
  return P;
}

} // namespace

AccessPath buildAccessPath(const clang::Expr *E, clang::ASTContext &Ctx,
                           const EffectTokenRegistry &Tokens,
                           llvm::SmallPtrSetImpl<const clang::VarDecl *> &Seen) {
  AccessPath P;
  E = stripExpr(E);
  if (!E)
    return P;
  // Explicit casts obscure the access path (spec 5.2 conservatism).
  if (llvm::isa<clang::ExplicitCastExpr>(E))
    return P;

  if (const auto *DRE = llvm::dyn_cast<clang::DeclRefExpr>(E)) {
    const auto *VD = llvm::dyn_cast<clang::VarDecl>(DRE->getDecl());
    if (!VD)
      return P;
    if (VD->getType()->isReferenceType()) {
      if (const clang::Expr *Init = VD->getInit()) {
        // A reference local denotes exactly its initializer's object.
        if (Seen.insert(VD).second)
          return buildAccessPath(Init, Ctx, Tokens, Seen);
        return P; // resolution cycle: unidentifiable
      }
      // Reference parameter: the binding is unknown at the call site, so
      // this root cannot be proven disjoint from other roots.
      P.RootKind = AccessRootKind::LocalValue;
      P.RootDecl = VD;
      P.RootReliable = false;
      P.Valid = true;
      return P;
    }
    P.RootKind = AccessRootKind::LocalValue;
    P.RootDecl = VD;
    P.Valid = true;
    return P;
  }

  if (llvm::isa<clang::CXXThisExpr>(E)) {
    P.RootKind = AccessRootKind::ThisObject;
    P.Valid = true;
    return P;
  }

  if (const auto *ME = llvm::dyn_cast<clang::MemberExpr>(E)) {
    AccessPath Base = buildAccessPath(ME->getBase(), Ctx, Tokens, Seen);
    if (!Base.Valid)
      return P;
    const auto *FD = llvm::dyn_cast<clang::FieldDecl>(ME->getMemberDecl());
    if (!FD)
      return P; // member function / static member: obscured
    AccessSegment S;
    S.Kind = AccessSegmentKind::Field;
    S.Field = FD;
    Base.Segments.push_back(S);
    return Base;
  }

  if (const auto *ASE = llvm::dyn_cast<clang::ArraySubscriptExpr>(E)) {
    AccessPath Base = buildAccessPath(ASE->getLHS(), Ctx, Tokens, Seen);
    if (!Base.Valid)
      return P;
    appendIndexSegment(Base, ASE->getRHS(), Ctx);
    return Base;
  }

  if (const auto *UO = llvm::dyn_cast<clang::UnaryOperator>(E)) {
    if (UO->getOpcode() == clang::UO_Deref &&
        isApprovedUniquePtr(UO->getSubExpr()->getType(), Ctx)) {
      AccessPath Base = buildAccessPath(UO->getSubExpr(), Ctx, Tokens, Seen);
      if (!Base.Valid)
        return P;
      AccessSegment S;
      S.Kind = AccessSegmentKind::UniquePtrDeref;
      Base.Segments.push_back(S);
      return Base;
    }
    return P;
  }

  if (const auto *OC = llvm::dyn_cast<clang::CXXOperatorCallExpr>(E)) {
    if (OC->getOperator() == clang::OO_Subscript && OC->getNumArgs() >= 2) {
      // std::array subscript.
      AccessPath Base = buildAccessPath(OC->getArg(0), Ctx, Tokens, Seen);
      if (!Base.Valid)
        return P;
      appendIndexSegment(Base, OC->getArg(1), Ctx);
      return Base;
    }
    if (OC->getOperator() == clang::OO_Star && OC->getNumArgs() >= 1 &&
        isApprovedUniquePtr(OC->getArg(0)->getType(), Ctx)) {
      // Approved unique_ptr dereference.
      AccessPath Base = buildAccessPath(OC->getArg(0), Ctx, Tokens, Seen);
      if (!Base.Valid)
        return P;
      AccessSegment S;
      S.Kind = AccessSegmentKind::UniquePtrDeref;
      Base.Segments.push_back(S);
      return Base;
    }
    return P;
  }

  if (const auto *CE = llvm::dyn_cast<clang::CallExpr>(E)) {
    const clang::FunctionDecl *Callee = CE->getDirectCallee();
    if (!Callee)
      return P; // indirect call: obscured (also rejected by Lane A)
    // Qualified-name matching ignores inline namespaces (review finding
    // 11: libc++ places std facilities in std::__1).
    if (loomQualifiedNameEquals(Callee, "std::move") && CE->getNumArgs() >= 1)
      // std::move(x) denotes x's object.
      return buildAccessPath(CE->getArg(0), Ctx, Tokens, Seen);

    if (loomQualifiedNameEquals(Callee, "std::get") && CE->getNumArgs() >= 1) {
      // Variant alternative access.
      AccessPath Base = buildAccessPath(CE->getArg(0), Ctx, Tokens, Seen);
      if (!Base.Valid)
        return P;
      AccessSegment S;
      S.Kind = AccessSegmentKind::VariantAlternative;
      // Read the EXPLICIT template argument (get<T> / get<I>); deduced
      // parameter packs follow it and are skipped. Kinds are checked
      // before use (review finding 1: never call getAsType on non-Type).
      if (const clang::TemplateArgumentList *TArgs =
              Callee->getTemplateSpecializationArgs()) {
        for (unsigned I = 0; I < TArgs->size(); ++I) {
          const clang::TemplateArgument &TA = TArgs->get(I);
          switch (TA.getKind()) {
          case clang::TemplateArgument::Type:
            S.AlternativeIdentified = true;
            S.AlternativeByIndex = false;
            S.AlternativeType = TA.getAsType();
            break;
          case clang::TemplateArgument::Integral:
            S.AlternativeIdentified = true;
            S.AlternativeByIndex = true;
            S.AlternativeIndex = static_cast<unsigned>(
                TA.getAsIntegral().getZExtValue());
            break;
          case clang::TemplateArgument::Expression:
            if (const auto *IL =
                    llvm::dyn_cast_or_null<clang::IntegerLiteral>(
                        stripExpr(TA.getAsExpr()))) {
              S.AlternativeIdentified = true;
              S.AlternativeByIndex = true;
              S.AlternativeIndex =
                  static_cast<unsigned>(IL->getValue().getZExtValue());
            }
            break;
          default:
            break; // Pack (deduced ...Types) and others: skip
          }
          if (S.AlternativeIdentified)
            break; // first explicit argument determines the alternative
        }
      }
      Base.Segments.push_back(S);
      return Base;
    }

    if (loomQualifiedNameEquals(Callee, "std::visit") &&
        CE->getNumArgs() >= 1) {
      // std::visit accesses the active alternative; conservatively this is
      // an access to the whole variant object (no segment added), which
      // overlaps every alternative access.
      return buildAccessPath(CE->getArg(0), Ctx, Tokens, Seen);
    }

    // Other calls: a value-returning call produces a fresh temporary per
    // evaluation (identifiable, distinct root); a reference-returning call
    // obscures the object (unidentifiable).
    if (Callee->getReturnType()->isReferenceType())
      return P;
    return temporaryRoot(E);
  }

  if (llvm::isa<clang::CXXConstructExpr, clang::CXXTemporaryObjectExpr>(E))
    // Fresh prvalue construction: distinct temporary root.
    return temporaryRoot(E);

  return P;
}

AccessPath buildAccessPath(const clang::Expr *E, clang::ASTContext &Ctx,
                           const EffectTokenRegistry &Tokens) {
  llvm::SmallPtrSet<const clang::VarDecl *, 4> Seen;
  return buildAccessPath(E, Ctx, Tokens, Seen);
}

PathRelation compareAccessPaths(const AccessPath &A, const AccessPath &B,
                                 clang::ASTContext &Ctx) {
  if (!A.Valid || !B.Valid)
    return PathRelation::Unknown;
  if (A.RootKind == AccessRootKind::Unknown ||
      B.RootKind == AccessRootKind::Unknown)
    return PathRelation::Unknown;

  bool SameRoot = false;
  if (A.RootKind == B.RootKind) {
    switch (A.RootKind) {
    case AccessRootKind::LocalValue:
      SameRoot = (A.RootDecl == B.RootDecl);
      break;
    case AccessRootKind::ThisObject:
      // One *this per enclosing function; both expressions sit in the same
      // call site, so both this-roots denote the same object.
      SameRoot = true;
      break;
    case AccessRootKind::Temporary:
      SameRoot = (A.RootExpr == B.RootExpr);
      break;
    case AccessRootKind::Unknown:
      return PathRelation::Unknown;
    }
  }

  if (!SameRoot) {
    // Distinct roots denote distinct objects UNLESS a root binding is
    // unknown (reference parameter): two reference parameters may alias.
    if (!A.RootReliable || !B.RootReliable)
      return PathRelation::Unknown;
    return PathRelation::Disjoint;
  }

  // Same root object: compare segment sequences.
  size_t I = 0;
  while (I < A.Segments.size() && I < B.Segments.size()) {
    const AccessSegment &SA = A.Segments[I];
    const AccessSegment &SB = B.Segments[I];
    if (SA.Kind != SB.Kind)
      return PathRelation::Unknown; // obscured divergence
    switch (SA.Kind) {
    case AccessSegmentKind::Field:
      // Distinct direct fields of the same record are disjoint (unions are
      // outside the subset, spec 3.2).
      if (SA.Field != SB.Field)
        return PathRelation::Disjoint;
      break;
    case AccessSegmentKind::ArrayConstantIndex:
      if (SA.ConstantIndex != SB.ConstantIndex)
        return PathRelation::Disjoint;
      break;
    case AccessSegmentKind::ArrayDynamicIndex:
      // Dynamic indices are never proven disjoint here (spec 5.2 row 7).
      return PathRelation::Unknown;
    case AccessSegmentKind::VariantAlternative: {
      // Unidentified alternative (template argument not readable):
      // conservatively Unknown.
      if (!SA.AlternativeIdentified || !SB.AlternativeIdentified)
        return PathRelation::Unknown;
      bool SameAlternative = false;
      if (SA.AlternativeByIndex != SB.AlternativeByIndex)
        return PathRelation::Unknown;
      if (SA.AlternativeByIndex) {
        SameAlternative = (SA.AlternativeIndex == SB.AlternativeIndex);
      } else {
        SameAlternative =
            Ctx.getCanonicalType(SA.AlternativeType) ==
            Ctx.getCanonicalType(SB.AlternativeType);
      }
      if (!SameAlternative)
        // Conservative: the active alternative is not tracked
        // path-sensitively, so distinct alternatives MayOverlap (spec 5.2
        // overlap definition). A future active-alternative proof could
        // allow distinct alternatives; deferred.
        return PathRelation::MayOverlap;
      break;
    }
    case AccessSegmentKind::UniquePtrDeref:
      // Same unique_ptr root: same pointee.
      break;
    }
    ++I;
  }
  if (I == A.Segments.size() && I == B.Segments.size())
    return PathRelation::Identical;
  // One path is a strict prefix of the other: whole object plus subobject.
  return PathRelation::MayOverlap;
}

} // namespace aliasing
} // namespace loom

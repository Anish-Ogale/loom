// Loom Phase 1 — Lane A (T-201): Opaque-Builtin Boundary checker
// implementation. Fix attempt 1 (2026-12-25). See OpaqueBoundaryChecker.h
// for the contract, the emission scheme and the catalog alignment.

#include "OpaqueBoundaryChecker.h"

#include "../LoomNamespaceUtils.h" // T-301a: single shared namespace helpers

#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/TypeLoc.h>
#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/SourceManager.h>

using namespace clang;

namespace loom {
namespace frontend {
namespace opaque {

void OpaqueBoundaryChecker::report(SourceLocation Loc, llvm::StringRef Code,
                                   const std::string &Message) {
  // "[LOOM-CAT-NNN] message" via the "%0" custom-diagnostic mechanism
  // (same convention as Lane B's LoomDiagnostic.h).
  std::string Text = ("[" + Code + "] " + Message).str();
  DiagnosticsEngine &Diags = Ctx.getDiagnostics();
  unsigned ID = Diags.getCustomDiagID(DiagnosticsEngine::Error, "%0");
  Diags.Report(Loc, ID) << Text;
}

// isInSystemHeader is the single shared implementation in
// ../LoomNamespaceUtils.h (T-301a ODR dedup); call sites use ::loom::.
// (The member declaration was removed from OpaqueBoundaryChecker.h.)

SourceLocation OpaqueBoundaryChecker::declLoc(const Decl *D) {
  return D->getBeginLoc().isValid() ? D->getBeginLoc() : D->getLocation();
}

bool OpaqueBoundaryChecker::isEffectTokenType(QualType QT) const {
  const auto *RT = QT->getAs<RecordType>();
  if (!RT)
    return false;
  std::string QN = RT->getDecl()->getQualifiedNameAsString();
  for (const std::string &Name : Options.EffectTokenTypeNames)
    if (QN == Name)
      return true;
  return false;
}

// T-302 KI-2/3: anchor statement-level diagnostics (LOOM-STD-001) at the
// first token of the enclosing statement per spec §8.3. Each direct child
// of a compound statement becomes the anchor while it is traversed; nested
// compounds re-anchor to their own statements. Sub-expression tokens
// (operators, variable names) no longer leak into primary locations.
bool OpaqueBoundaryChecker::TraverseCompoundStmt(CompoundStmt *S) {
  if (!S)
    return true;
  SourceLocation Saved = StatementAnchor;
  for (Stmt *Child : S->body()) {
    StatementAnchor = Child->getBeginLoc();
    TraverseStmt(Child);
  }
  StatementAnchor = Saved;
  return true;
}

bool OpaqueBoundaryChecker::TraverseDecl(Decl *D) {
  if (!D)
    return true;
  if (D == Ctx.getTranslationUnitDecl())
    return Base::TraverseDecl(D);

  // Fix attempt 2 (re-review OD-3 deviation) + closeout T-304 (2026-12-25,
  // rule-3c residual CLOSED): opacity trust is gated on the canonical
  // include/inet/ path AND symbol identity, never on symbol identity alone.
  //   1. Implicit instantiations of std/inet templates are library
  //      internals (skip silently).
  //   2. Namespace std: real std headers are always system headers, so a
  //      decl under namespace std in a NON-system file is unambiguously
  //      user-written → LOOM-STD-012 (namespace openings are descended so
  //      the inner decls are reported at their own locations).
  //   3. Namespace inet:
  //        a. system header → library internal (driver -isystem mode);
  //        b. canonical Loom public header (isInLoomPublicHeader: the real
  //           include/inet/*.hpp under LOOM_INCLUDE_DIR) → opaque header
  //           internal, skipped wholesale like a system header; the USE of
  //           its symbols is validated at the call site;
  //        c. ANY other file (user file) → no opacity, ever: every
  //           declaration in namespace inet is user-written and diagnosed
  //           LOOM-STD-012 — including redeclarations of ALLOWLISTED roots
  //           (an allowlisted symbol name in a user file grants nothing;
  //           the file is never "learned" opaque). Namespace openings are
  //           descended so inner decls are reported at their own locations.
  //   4. Not under namespace std/inet: no opacity from symbol identity.
  //      System headers are still pruned via Clang's classification;
  //      everything else — including files merely NAMED inet/tree.hpp — is
  //      fully checked.
  // The former symbol-keyed file learning (rule 3c residual: a user file
  // declaring an allowlisted inet:: root had its whole file learned opaque,
  // silently skipping its other inet declarations) is REMOVED: learning
  // keyed on symbol identity alone is unsound, and the canonical-path gate
  // makes it unnecessary.
  if (isImplicitOpaqueInstantiation(D))
    return true;

  if (::loom::isInStdNamespace(D)) {
    // Library machinery is never user-written: implicit instantiations and
    // their members (whose locations may point at the user file) and
    // implicit compiler-generated decls are pruned, not diagnosed (T-304).
    if (::loom::isInImplicitOpaqueInstantiation(D) || D->isImplicit())
      return true;
    if (::loom::isInSystemHeader(D, Ctx))
      return true; // library internals
    if (isa<NamespaceDecl>(D))
      return Base::TraverseDecl(D); // descend to the inner decls
    report(declLoc(D), diag::UserOpaqueNamespaceDecl,
           "user-written declarations or specializations in namespace std "
           "are not approved; the OD-3 opaque boundary does not approve "
           "user-written specializations (spec §2.1)");
    return true; // prune the subtree
  }

  if (::loom::isInInetNamespace(D)) {
    if (::loom::isInImplicitOpaqueInstantiation(D) || D->isImplicit())
      return true; // library machinery, never user-written (T-304)
    if (::loom::isInSystemHeader(D, Ctx))
      return true; // (3a) driver marked the Loom public headers -isystem
    if (::loom::isInLoomPublicHeader(D, Ctx))
      return true; // (3b) canonical include/inet/ public header: opaque
    if (isa<NamespaceDecl>(D))
      return Base::TraverseDecl(D); // (3c) descend to the inner decls
    report(declLoc(D), diag::UserOpaqueNamespaceDecl,
           "user-written declarations or specializations in namespace inet "
           "are not approved; the OD-3 opaque boundary does not approve "
           "user-written specializations (spec §2.1)");
    return true; // prune the subtree
  }

  // (4) Not under namespace std/inet: no opacity from symbol identity.
  if (::loom::isInSystemHeader(D, Ctx))
    return true;
  return Base::TraverseDecl(D);
}

// ---------------------------------------------------------------------------
// Type-contract boundary
// ---------------------------------------------------------------------------

bool OpaqueBoundaryChecker::VisitTemplateSpecializationTypeLoc(
    TemplateSpecializationTypeLoc TL) {
  const TemplateSpecializationType *TST = TL.getTypePtr();
  const TemplateDecl *TD = TST->getTemplateName().getAsTemplateDecl();
  if (!TD)
    return true;
  std::string Root = opaqueRootName(TD);

  if (Root.empty()) {
    // User template: recursively check the user-supplied arguments
    // (spec §2.1 "User code remains checked").
    for (unsigned I = 0; I < TST->template_arguments().size(); ++I) {
      const TemplateArgument &Arg = TST->template_arguments()[I];
      if (Arg.getKind() == TemplateArgument::Type)
        emitArgDiagnostic(checkArgType(Arg.getAsType(), 0),
                          TL.getArgLoc(I).getLocation(), TL.getBeginLoc(),
                          ArgContext::GenericArg);
    }
    return true;
  }

  if (OpaqueAllowlist::isSubsetOwnedRoot(Root))
    return true; // reported by the subset checker (LOOM-STD-002)

  const AllowlistEntry *Entry = Allowlist.findRoot(Root);
  if (!Entry) {
    // T-302 KI-2/3: statement-level rejections pin the first token of the
    // enclosing statement (spec §8.3); smart-pointer roots keep their
    // existing type-loc pin (manifest-normative for those tests).
    SourceLocation PinLoc = TL.getBeginLoc();
    if (!OpaqueAllowlist::isSmartPointerRoot(Root) && StatementAnchor.isValid())
      PinLoc = StatementAnchor;
    report(PinLoc,
           OpaqueAllowlist::isSmartPointerRoot(Root)
               ? diag::UnapprovedSmartPointer
               : diag::NonAllowlistedSymbol,
           "symbol '" + Root +
               "' is not on the Loom Opaque-Builtin Boundary allowlist; "
               "parsing a header is not evidence that its operations are "
               "approved (spec §2.1, OD-3)");
    return true;
  }
  validateTemplateArgs(Entry, TST, TL);
  return true;
}

void OpaqueBoundaryChecker::validateTemplateArgs(
    const AllowlistEntry *Entry, const TemplateSpecializationType *TST,
    TemplateSpecializationTypeLoc TL) {
  ArrayRef<TemplateArgument> Args = TST->template_arguments();
  // T-302 KI-5..7: prefer the EVALUATED template arguments from the
  // specialization declaration. As-written literal extents (std::array<int, 4>)
  // are TemplateArgument::Expression and false-fired the Integral check; the
  // specialization decl stores the evaluated Integral. (The canonical TYPE of
  // a concrete specialization is a RecordType, not a TemplateSpecializationType
  // — Clang 23 TypeClass Record — so canonicalizing the type does not help.)
  // Source locations still come from the as-written TypeLoc (TL). The size
  // guard keeps defaulted-argument cases (e.g. unique_ptr's defaulted
  // deleter) on the as-written args, preserving prior verdicts.
  if (const auto *RT = QualType(TST, 0)->getAs<RecordType>())
    if (const auto *Spec =
            dyn_cast<ClassTemplateSpecializationDecl>(RT->getDecl()))
      if (Spec->getTemplateArgs().size() == Args.size())
        Args = Spec->getTemplateArgs().asArray();
  SourceLocation DeclLoc = TL.getBeginLoc();
  const std::string &Root = Entry->RootName;

  if (Root == "std::unique_ptr") {
    if (Args.size() < 1 || Args.size() > 2 ||
        Args[0].getKind() != TemplateArgument::Type) {
      report(DeclLoc, diag::InvalidBoundaryArgument,
             "std::unique_ptr takes one type argument T and optionally the "
             "default deleter (spec §3.1)");
      return;
    }
    QualType T = Args[0].getAsType();
    SourceLocation ArgLoc = TL.getArgLoc(0).getLocation();
    if (T->isArrayType()) {
      report(DeclLoc, diag::UniquePtrArrayForm,
             "std::unique_ptr<T[]> array form is not approved (spec §3.2)");
      return;
    }
    emitArgDiagnostic(checkArgType(T, 0), ArgLoc, DeclLoc,
                      ArgContext::UniquePtrPointee);
    if (Args.size() == 2) {
      // The second argument is approved only when it is the default
      // deleter std::default_delete<T> for the same T (whether defaulted or
      // written explicitly); anything else is a custom deleter.
      if (Args[1].getKind() == TemplateArgument::Type &&
          isDefaultDeleteFor(Args[1].getAsType(), T))
        return;
      report(DeclLoc, diag::UniquePtrCustomDeleter,
             "std::unique_ptr custom deleters are not approved; only the "
             "default deleter is allowlisted (spec §3.2)");
    }
    return;
  }

  if (Root == "std::variant") {
    for (unsigned I = 0; I < Args.size(); ++I) {
      SourceLocation ArgLoc = TL.getArgLoc(I).getLocation();
      if (Args[I].getKind() != TemplateArgument::Type) {
        report(ArgLoc, diag::InvalidBoundaryArgument,
               "std::variant alternatives must be types (spec §3.1)");
        continue;
      }
      emitArgDiagnostic(checkArgType(Args[I].getAsType(), 0), ArgLoc, DeclLoc,
                        ArgContext::VariantAlternative);
    }
    return;
  }

  if (Root == "std::array") {
    if (Args.size() != 2) {
      report(DeclLoc, diag::InvalidBoundaryArgument,
             "std::array takes an element type and a constant extent "
             "(spec §3.1)");
      return;
    }
    if (Args[0].getKind() == TemplateArgument::Type)
      emitArgDiagnostic(checkArgType(Args[0].getAsType(), 0),
                        TL.getArgLoc(0).getLocation(), DeclLoc,
                        ArgContext::ArrayElement);
    else
      report(TL.getArgLoc(0).getLocation(), diag::InvalidBoundaryArgument,
             "std::array element type must be a type (spec §3.1)");
    if (Args[1].getKind() != TemplateArgument::Integral)
      report(TL.getArgLoc(1).getLocation(), diag::InvalidBoundaryArgument,
             "std::array extent must be an integral constant expression "
             "(spec §3.1)");
    return;
  }

  // Generic allowlisted class templates (inet::Tree, inet::Branch, ...):
  // recursively check each type argument at the boundary.
  for (unsigned I = 0; I < Args.size(); ++I) {
    if (Args[I].getKind() == TemplateArgument::Type)
      emitArgDiagnostic(checkArgType(Args[I].getAsType(), 0),
                        TL.getArgLoc(I).getLocation(), DeclLoc,
                        ArgContext::GenericArg);
  }
  // Function roots (std::move, std::get, std::visit, std::make_unique,
  // inet::io_*, inet::make_*, ...) carry their contracts at the call site
  // (checkStdOperation), not here.
}

// ---------------------------------------------------------------------------
// Recursive user-argument query (reports nothing; callers map the result to
// the context-appropriate catalog code and location).
// ---------------------------------------------------------------------------

ArgCheck OpaqueBoundaryChecker::checkArgType(QualType QT, unsigned Depth) {
  if (QT.isNull() || Depth > 16)
    // Depth cap: recursive owned trees (inet::Tree<T> → variant →
    // unique_ptr<Tree<T>> → ...) terminate here; unproven-deep types are
    // accepted conservatively at the cap.
    return {ArgKind::Valid, ""};

  if (QT->isReferenceType())
    return {ArgKind::RefSemantics, ""};
  if (QT->isPointerType() || QT->isMemberPointerType())
    return {ArgKind::InvalidDirect, ""};
  if (QT->isVoidType())
    return {ArgKind::InvalidDirect, ""};
  if (QT->isArrayType())
    return {ArgKind::InvalidDirect, ""};
  if (QT->isFunctionType())
    return {ArgKind::InvalidDirect, ""};
  if (QT.getCanonicalType().isVolatileQualified())
    return {ArgKind::InvalidDirect, ""};

  // Scalar width at argument sites (fix attempt 1, FIX 5): decl sites are
  // owned by the subset checker; template-argument sites are owned here.
  QualType Canon = QT.getCanonicalType();
  if (const auto *BT = Canon->getAs<BuiltinType>()) {
    if (BT->isIntegerType() && Ctx.getTypeSize(Canon) > 32)
      return {ArgKind::WideScalar, ""};
    if (BT->isFloatingType() && Ctx.getTypeSize(Canon) > 64)
      return {ArgKind::WideScalar, ""};
  }

  // Effect tokens cannot be stored in general aggregates (spec §3.1).
  if (isEffectTokenType(QT))
    return {ArgKind::TokenInAggregate, ""};

  if (const auto *TST = QT->getAs<TemplateSpecializationType>()) {
    std::string Root = opaqueRootName(TST->getTemplateName().getAsTemplateDecl());
    if (Root == "std::reference_wrapper")
      return {ArgKind::RefSemantics, Root};
    if (!Root.empty()) {
      if (OpaqueAllowlist::isSubsetOwnedRoot(Root))
        return {ArgKind::Valid, ""}; // reported by the subset checker
      if (!Allowlist.findRoot(Root))
        return {ArgKind::NonAllowlistedSymbol, Root};
      // Allowlisted nested symbol: recursively check its arguments.
      for (const TemplateArgument &Arg : TST->template_arguments()) {
        if (Arg.getKind() != TemplateArgument::Type)
          continue;
        ArgCheck Sub = checkArgType(Arg.getAsType(), Depth + 1);
        if (Sub.Kind != ArgKind::Valid)
          return Sub;
      }
      return {ArgKind::Valid, ""};
    }
    // User template specialization: recursively check its arguments.
    for (const TemplateArgument &Arg : TST->template_arguments()) {
      if (Arg.getKind() != TemplateArgument::Type)
        continue;
      ArgCheck Sub = checkArgType(Arg.getAsType(), Depth + 1);
      if (Sub.Kind != ArgKind::Valid)
        return Sub;
    }
    return {ArgKind::Valid, ""};
  }

  if (const auto *RT = QT->getAs<RecordType>()) {
    const RecordDecl *RD = RT->getDecl();
    std::string Root = opaqueRootName(RD);
    if (!Root.empty()) {
      // Non-template std/inet class used as an argument.
      if (OpaqueAllowlist::isSubsetOwnedRoot(Root))
        return {ArgKind::Valid, ""};
      if (!Allowlist.findRoot(Root))
        return {ArgKind::NonAllowlistedSymbol, Root};
      return {ArgKind::Valid, ""};
    }
    // User record: recursively check its fields (spec §2.1 "struct fields").
    if (const auto *CXXRD = dyn_cast<CXXRecordDecl>(RD)) {
      if (!CXXRD->isCompleteDefinition())
        return {ArgKind::Valid, ""};
      for (const FieldDecl *F : CXXRD->fields()) {
        ArgCheck Sub = checkArgType(F->getType(), Depth + 1);
        if (Sub.Kind != ArgKind::Valid)
          return {ArgKind::InvalidNestedFields, Sub.Root};
      }
    }
    return {ArgKind::Valid, ""};
  }

  return {ArgKind::Valid, ""};
}

void OpaqueBoundaryChecker::emitArgDiagnostic(const ArgCheck &C,
                                              SourceLocation ArgLoc,
                                              SourceLocation DeclLoc,
                                              ArgContext Context) {
  switch (C.Kind) {
  case ArgKind::Valid:
    return;
  case ArgKind::InvalidDirect:
  case ArgKind::WideScalar:
    switch (Context) {
    case ArgContext::UniquePtrPointee:
      report(DeclLoc, diag::UniquePtrUnsupportedPointee,
             "std::unique_ptr with an unsupported pointee type (spec §3.1; "
             "scalar-mapping §2 for width violations)");
      return;
    case ArgContext::VariantAlternative:
      report(DeclLoc, diag::VariantForbiddenAlternative,
             "std::variant with a forbidden alternative type (spec §3.1; "
             "scalar-mapping §2 for width violations)");
      return;
    case ArgContext::ArrayElement:
    case ArgContext::GenericArg:
      if (C.Kind == ArgKind::WideScalar)
        report(ArgLoc, diag::ScalarWidth,
               "unsupported scalar width at a template-argument boundary: "
               "integers wider than 32 bits and floating types wider than "
               "64 bits are rejected (spec §3.1; scalar-mapping §2)");
      else
        report(ArgLoc, diag::InvalidBoundaryArgument,
               "invalid user type argument at an allowlisted boundary "
               "(spec §2.1)");
      return;
    }
    return;
  case ArgKind::RefSemantics:
    report(ArgLoc, diag::ReferenceSemanticsElement,
           "reference semantics as a container element / alternative is not "
           "in the Loom subset (spec §3.2)");
    return;
  case ArgKind::TokenInAggregate:
    report(ArgLoc, diag::EffectTokenInAggregate,
           "effect tokens are linear-only and cannot be stored in general "
           "aggregates (spec §3.1)");
    return;
  case ArgKind::NonAllowlistedSymbol:
    report(ArgLoc,
           OpaqueAllowlist::isSmartPointerRoot(C.Root)
               ? diag::UnapprovedSmartPointer
               : diag::NonAllowlistedSymbol,
           "nested symbol '" + C.Root +
               "' is not on the Loom Opaque-Builtin Boundary allowlist "
               "(spec §2.1, OD-3)");
    return;
  case ArgKind::InvalidNestedFields:
    report(ArgLoc, diag::InvalidBoundaryArgument,
           "user type argument with unsupported fields at an allowlisted "
           "boundary; user-supplied fields remain checked (spec §2.1)");
    return;
  }
}

bool OpaqueBoundaryChecker::isDefaultDeleteFor(QualType Deleter,
                                                QualType T) const {
  const auto *RT = Deleter->getAs<RecordType>();
  if (!RT)
    return false;
  const auto *Spec = dyn_cast<ClassTemplateSpecializationDecl>(RT->getDecl());
  if (!Spec)
    return false;
  if (opaqueRootName(Spec->getSpecializedTemplate()) != "std::default_delete")
    return false;
  const TemplateArgumentList &Args = Spec->getTemplateArgs();
  if (Args.size() != 1 || Args[0].getKind() != TemplateArgument::Type)
    return false;
  return Args[0].getAsType().getCanonicalType() == T.getCanonicalType();
}

// ---------------------------------------------------------------------------
// Call-site boundary
// ---------------------------------------------------------------------------

bool OpaqueBoundaryChecker::VisitCallExpr(CallExpr *E) {
  if (const FunctionDecl *Callee = E->getDirectCallee())
    checkStdOperation(Callee, E->getBeginLoc(), E);
  // Indirect calls have no std/inet callee to validate; raw-pointer rules
  // are owned by the subset checker.
  return true;
}

bool OpaqueBoundaryChecker::VisitCXXConstructExpr(CXXConstructExpr *E) {
  if (const CXXConstructorDecl *Ctor = E->getConstructor())
    checkStdOperation(Ctor, E->getBeginLoc(), nullptr);
  return true;
}

bool OpaqueBoundaryChecker::VisitUsingDecl(UsingDecl *D) {
  for (const UsingShadowDecl *Shadow : D->shadows()) {
    const NamedDecl *Target = Shadow->getTargetDecl();
    std::string Root = opaqueRootName(Target);
    if (Root.empty() || OpaqueAllowlist::isSubsetOwnedRoot(Root))
      continue;
    if (!Allowlist.findRoot(Root))
      report(D->getBeginLoc(),
             OpaqueAllowlist::isSmartPointerRoot(Root)
                 ? diag::UnapprovedSmartPointer
                 : diag::NonAllowlistedSymbol,
             "using-declaration of non-allowlisted symbol '" + Root +
                 "' (spec §2.1, OD-3)");
  }
  return true;
}

void OpaqueBoundaryChecker::checkStdOperation(const FunctionDecl *Callee,
                                              SourceLocation Loc,
                                              const CallExpr *E) {
  std::string Root = opaqueRootName(Callee);
  if (Root.empty())
    return; // not a std::/inet:: symbol
  if (OpaqueAllowlist::isSubsetOwnedRoot(Root))
    return; // reported by the subset checker

  const AllowlistEntry *Entry = Allowlist.findRoot(Root);
  if (!Entry) {
    // T-302 KI-2/3: statement anchor for statement-level rejections
    // (spec §8.3); smart-pointer roots keep the call-site pin.
    SourceLocation PinLoc = Loc;
    if (!OpaqueAllowlist::isSmartPointerRoot(Root) && StatementAnchor.isValid())
      PinLoc = StatementAnchor;
    report(PinLoc,
           OpaqueAllowlist::isSmartPointerRoot(Root)
               ? diag::UnapprovedSmartPointer
               : diag::NonAllowlistedSymbol,
           "symbol '" + Root +
               "' is not on the Loom Opaque-Builtin Boundary allowlist "
               "(spec §2.1, OD-3)");
    return;
  }

  std::optional<OperationMatch> M = Allowlist.matchOperation(Callee);
  if (M && !M->OperationApproved) {
    // The catalog assigns dedicated codes to the unique_ptr operations that
    // expose unowned pointers; other unapproved operations of allowlisted
    // symbols use the (ext) LOOM-STD-004.
    llvm::StringRef Code = diag::BannedOperation;
    if (Root == "std::unique_ptr" && M->Operation == "get")
      Code = diag::UniquePtrGet;
    else if (Root == "std::unique_ptr" && M->Operation == "release")
      Code = diag::UniquePtrRelease;
    report(Loc, Code,
           "operation '" + Root + "::" + M->Operation +
               "' is not an approved operation of the allowlisted symbol "
               "(spec §2.1, §3.1)");
    return;
  }

  // std::make_unique (APPROVED construction path, user decision
  // 2026-12-25): validate the explicit template argument at the call site.
  if (Root == "std::make_unique") {
    const TemplateArgumentList *Args = Callee->getTemplateSpecializationArgs();
    if (Args && Args->size() >= 1 &&
        (*Args)[0].getKind() == TemplateArgument::Type) {
      QualType T = (*Args)[0].getAsType();
      // Written argument location: the callee DeclRefExpr's template
      // argument locs; fall back to the call begin location.
      SourceLocation ArgLoc = Loc;
      if (E) {
        const Expr *Cal = E->getCallee()->IgnoreParenImpCasts();
        if (const auto *DRE = dyn_cast<DeclRefExpr>(Cal))
          if (DRE->getNumTemplateArgs() >= 1)
            ArgLoc = DRE->getTemplateArgs()[0].getLocation();
      }
      if (T->isArrayType()) {
        report(ArgLoc, diag::UniquePtrArrayForm,
               "std::make_unique<T[]> array form is not approved; only the "
               "single-object form is allowlisted (spec §3.2)");
        return;
      }
      emitArgDiagnostic(checkArgType(T, 0), ArgLoc, Loc,
                        ArgContext::GenericArg);
    }
    return;
  }

  // Per-root call contracts.
  if (Root == "std::get" && E && E->getNumArgs() >= 1) {
    if (!hasOpaqueRootType(E->getArg(0), {"std::array", "std::variant"}))
      report(E->getArg(0)->getBeginLoc(), diag::InvalidGetTarget,
             "std::get requires a std::array or std::variant object argument "
             "(spec §6.5)");
  }

  if (Root == "std::visit" && E && E->getNumArgs() >= 2) {
    for (unsigned I = 1; I < E->getNumArgs(); ++I)
      if (!hasOpaqueRootType(E->getArg(I), {"std::variant"}))
        report(E->getArg(I)->getBeginLoc(), diag::InvalidVisitTarget,
               "std::visit requires std::variant arguments (spec §6.5)");

    // spec §6.5: std::visit requires supported pure callables. Enforced two
    // ways: a self-contained witness scan of the visitor body (first call
    // to a non-allowlisted symbol or an effectful allowlisted operation),
    // and the driver-wired purity provider (effect summaries) for
    // user-function impurity.
    const FunctionDecl *Visitor = resolveVisitorCallee(E->getArg(0));
    if (!Visitor)
      return;
    SourceLocation Witness = findImpureWitness(Visitor);
    bool ProviderSaysImpure = false;
    if (PurityProvider) {
      std::optional<bool> IsPure = PurityProvider(Visitor);
      ProviderSaysImpure = IsPure && !*IsPure;
    }
    if (Witness.isValid()) {
      report(Witness, diag::InvalidBoundaryCallable,
             "std::visit requires supported pure callables; the visitor "
             "body performs a non-allowlisted or effectful operation here "
             "(spec §6.5)");
    } else if (ProviderSaysImpure) {
      report(E->getArg(0)->getBeginLoc(), diag::InvalidBoundaryCallable,
             "std::visit requires supported pure callables; the visitor is "
             "not pure according to the recorded effect summaries "
             "(spec §6.5)");
    }
  }
}

bool OpaqueBoundaryChecker::hasOpaqueRootType(
    const Expr *E, std::initializer_list<llvm::StringRef> Roots) const {
  if (!E)
    return false;
  QualType QT = E->getType();
  if (QT->isReferenceType())
    QT = QT->getPointeeType();
  // T-302 KI-8: resolve the template behind BOTH representations of a
  // class-template specialization type. The as-written sugar is a
  // TemplateSpecializationType; the canonical form of a CONCRETE
  // specialization (e.g. the substituted result type of a nested std::get)
  // is a RecordType whose decl is the ClassTemplateSpecializationDecl
  // (Clang 23: TemplateSpecialization is NON_CANONICAL_UNLESS_DEPENDENT).
  // Looking up only the sugar false-fired "not a variant" on valid code.
  const TemplateDecl *Template = nullptr;
  if (const auto *TST = QT->getAs<TemplateSpecializationType>())
    Template = TST->getTemplateName().getAsTemplateDecl();
  if (!Template)
    if (const auto *RT = QT->getAs<RecordType>())
      if (const auto *Spec =
              dyn_cast<ClassTemplateSpecializationDecl>(RT->getDecl()))
        Template = Spec->getSpecializedTemplate();
  if (!Template)
    return false;
  std::string Root = opaqueRootName(Template);
  for (llvm::StringRef R : Roots)
    if (Root == R)
      return true;
  return false;
}

const FunctionDecl *
OpaqueBoundaryChecker::resolveVisitorCallee(const Expr *E) const {
  if (!E)
    return nullptr;
  const Expr *Stripped = E->IgnoreParenImpCasts();
  if (const auto *DRE = dyn_cast<DeclRefExpr>(Stripped))
    return dyn_cast<FunctionDecl>(DRE->getDecl());
  if (const auto *LE = dyn_cast<LambdaExpr>(Stripped))
    if (const CXXRecordDecl *Class = LE->getLambdaClass())
      return Class->getLambdaCallOperator();
  return nullptr;
}

// ---------------------------------------------------------------------------
// std::visit impure-visitor witness scan
// ---------------------------------------------------------------------------

namespace {

class ImpureWitnessScanner
    : public RecursiveASTVisitor<ImpureWitnessScanner> {
public:
  explicit ImpureWitnessScanner(const OpaqueAllowlist &Allowlist)
      : Allowlist(Allowlist) {}

  SourceLocation Witness;

  /// Capture initializers execute at closure creation; nested lambda bodies
  /// execute only through their own operator() and are not scanned here.
  bool TraverseLambdaExpr(LambdaExpr *E) {
    for (Expr *Init : E->capture_inits())
      if (Init && !TraverseStmt(Init))
        return false;
    return true;
  }

  bool TraverseDecl(Decl *D) {
    if (D && isa<CXXRecordDecl>(D))
      return true; // local classes: separate functions
    return Base::TraverseDecl(D);
  }

  /// T-302 KI-4: in a GENERIC lambda pattern, `std::cout << x` is a dependent
  /// BinaryOperator, not a CallExpr — no call node exists for VisitCallExpr
  /// to see (this is also why the opaque lane emitted nothing inside generic
  /// visitor lambdas). Detect the impurity at the symbol reference instead:
  /// a DeclRefExpr to a non-allowlisted std/inet symbol is a use of an
  /// unapproved operation (spec §2.1, §6.5).
  bool VisitDeclRefExpr(DeclRefExpr *E) {
    const NamedDecl *D = E->getDecl();
    if (!D)
      return true;
    std::string Root = opaqueRootName(D);
    if (Root.empty() || Allowlist.findRoot(Root))
      return true; // user symbol or allowlisted operation
    if (Witness.isInvalid())
      Witness = E->getBeginLoc();
    return true;
  }

  bool VisitCallExpr(CallExpr *E) {
    const FunctionDecl *Callee = E->getDirectCallee();
    if (!Callee) {
      if (Witness.isInvalid())
        Witness = E->getBeginLoc(); // indirect call: conservative witness
      return false;                 // stop the scan (first witness wins)
    }
    std::string Root = opaqueRootName(Callee);
    if (Root.empty())
      return true; // user function: purity is the provider's job
    const AllowlistEntry *Entry = Allowlist.findRoot(Root);
    if (!Entry) {
      if (Witness.isInvalid())
        Witness = E->getBeginLoc(); // non-allowlisted std/inet symbol
      return false;
    }
    if (Entry->Purity == BoundaryPurity::Effectful) {
      if (Witness.isInvalid())
        Witness = E->getBeginLoc(); // effectful allowlisted operation (I/O)
      return false;
    }
    return true;
  }

private:
  using Base = RecursiveASTVisitor<ImpureWitnessScanner>;
  const OpaqueAllowlist &Allowlist;
};

} // namespace

SourceLocation
OpaqueBoundaryChecker::findImpureWitness(const FunctionDecl *Visitor) {
  if (!Visitor->hasBody() || !Visitor->getBody())
    return SourceLocation();
  ImpureWitnessScanner Scanner(Allowlist);
  Scanner.TraverseStmt(const_cast<Stmt *>(Visitor->getBody()));
  return Scanner.Witness;
}

// ---------------------------------------------------------------------------
// Consumer / action
// ---------------------------------------------------------------------------

void OpaqueBoundaryConsumer::HandleTranslationUnit(ASTContext &Ctx) {
  OpaqueBoundaryChecker Checker(Ctx, Allowlist, Options);
  if (PurityProvider)
    Checker.setCallPurityProvider(PurityProvider);
  Checker.TraverseDecl(Ctx.getTranslationUnitDecl());
}

std::unique_ptr<ASTConsumer>
OpaqueBoundaryAction::CreateASTConsumer(CompilerInstance &, llvm::StringRef) {
  return std::make_unique<OpaqueBoundaryConsumer>();
}

} // namespace opaque
} // namespace frontend
} // namespace loom

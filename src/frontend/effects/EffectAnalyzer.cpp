// Loom Phase 1 — Lane A (T-201): bottom-up effect analysis implementation.
// Fix attempt 1 (2026-12-25). See EffectAnalyzer.h for the contract,
// the pre-wired inet::IoToken registry and the connected provider seam.

#include "EffectAnalyzer.h"

#include "../LoomNamespaceUtils.h" // T-301a: single shared namespace helpers

#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/ExprConcepts.h>
#include <clang/AST/LambdaCapture.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/Stmt.h>
#include <clang/AST/StmtCXX.h>
#include <clang/AST/TypeLoc.h>
#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/SourceManager.h>

using namespace clang;

namespace loom {
namespace frontend {
namespace effects {

// ---------------------------------------------------------------------------
// Namespace-identity helpers (isInStdNamespace / isInInetNamespace /
// stdRootName / isInSystemHeader) are the SINGLE shared implementations in
// ../LoomNamespaceUtils.h (consolidated ticket T-301a ODR dedup; previously
// triplicated across subset/effects/opaque). Call sites below use ::loom::
// qualified names.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Function collector: gathers every user function with a body, including
// user template instantiations (spec §2.3) and lambda call operators.
// Library internals are pruned (closeout T-304, 2026-12-25): system headers,
// the canonical Loom public headers (isInLoomPublicHeader), and — inside
// namespace std/inet only — implicit instantiations, their members, and
// implicit compiler-generated decls. Namespace membership alone prunes
// NOTHING: user-file declarations in namespace std/inet are user code and
// are collected (the opaque lane diagnoses them LOOM-STD-012). A user file
// merely named inet/tree.hpp is fully collected.
// ---------------------------------------------------------------------------

namespace {

class FunctionCollector : public RecursiveASTVisitor<FunctionCollector> {
public:
  FunctionCollector(ASTContext &Ctx,
                    std::vector<const FunctionDecl *> &Out)
      : Ctx(Ctx), Out(Out) {}

  bool shouldVisitTemplateInstantiations() const { return true; }

  bool TraverseDecl(Decl *D) {
    if (!D)
      return true;
    if (D == Ctx.getTranslationUnitDecl())
      return Base::TraverseDecl(D);
    if (::loom::isInSystemHeader(D, Ctx) || ::loom::isInLoomPublicHeader(D, Ctx))
      return true;
    if ((::loom::isInStdNamespace(D) || ::loom::isInInetNamespace(D)) &&
        (::loom::isInImplicitOpaqueInstantiation(D) || D->isImplicit()))
      return true; // library machinery, never user-written
    return Base::TraverseDecl(D);
  }

  bool VisitFunctionDecl(FunctionDecl *D) {
    if (D->isImplicit())
      return true;
    if (!D->isThisDeclarationADefinition() || !D->getBody())
      return true;
    Out.push_back(D);
    return true;
  }

private:
  using Base = RecursiveASTVisitor<FunctionCollector>;

  ASTContext &Ctx;
  std::vector<const FunctionDecl *> &Out;
};

} // namespace

// ---------------------------------------------------------------------------
// Body scanner: joins direct effects of one function body into a summary and
// enforces the effect-token call contract (spec §6.3).
// ---------------------------------------------------------------------------

class EffectBodyScanner : public RecursiveASTVisitor<EffectBodyScanner> {
public:
  explicit EffectBodyScanner(EffectAnalyzer &Analyzer) : Analyzer(Analyzer) {}

  EffectSummary Result = EffectSummary::Pure;

  /// Capture initializers are evaluated where the lambda is created and are
  /// scanned; the lambda BODY is not — it executes only through the lambda's
  /// operator(), which is collected and summarized as its own function.
  bool TraverseLambdaExpr(LambdaExpr *E) {
    for (Expr *Init : E->capture_inits())
      if (Init && !TraverseStmt(Init))
        return false;
    return true;
  }

  /// Local class member functions are summarized as their own functions.
  bool TraverseDecl(Decl *D) {
    if (D && isa<CXXRecordDecl>(D))
      return true;
    return Base::TraverseDecl(D);
  }

  // Unevaluated operands create no effect and no effect token (Watchdog
  // closeout re-audit findings 1 and 3, 2026-12-25): do NOT descend into
  // noexcept operator operands, sizeof/alignof expression arguments,
  // decltype operands, or requires-expressions — for BOTH the effect
  // summary and the LOOM-EFF-005 io_start count. (typeid is moot: RTTI is
  // independently banned by LOOM-TYPE-032, so such a file is rejected
  // regardless.) RAV's default traversal walks these children; the
  // overrides below skip them. Statement overrides use the 1-arg hide form
  // RAV dispatches to; type/typeloc overrides must match the 2-arg
  // dispatch signature.
  bool TraverseCXXNoexceptExpr(CXXNoexceptExpr *E) { return true; }
  bool TraverseUnaryExprOrTypeTraitExpr(UnaryExprOrTypeTraitExpr *E) {
    return true;
  }
  bool TraverseDecltypeType(DecltypeType *T, bool TraverseQualifier) {
    return true;
  }
  bool TraverseDecltypeTypeLoc(DecltypeTypeLoc TL, bool TraverseQualifier) {
    return true;
  }
  bool TraverseRequiresExpr(RequiresExpr *E) { return true; }

  // Loop-body tracking for the single-entry-token rule (closeout T-304):
  // an io_start() call inside any loop body creates a fresh entry token on
  // every iteration.
  bool TraverseForStmt(ForStmt *S) {
    ++LoopDepth;
    bool Ret = Base::TraverseForStmt(S);
    --LoopDepth;
    return Ret;
  }
  bool TraverseWhileStmt(WhileStmt *S) {
    ++LoopDepth;
    bool Ret = Base::TraverseWhileStmt(S);
    --LoopDepth;
    return Ret;
  }
  bool TraverseDoStmt(DoStmt *S) {
    ++LoopDepth;
    bool Ret = Base::TraverseDoStmt(S);
    --LoopDepth;
    return Ret;
  }
  bool TraverseCXXForRangeStmt(CXXForRangeStmt *S) {
    ++LoopDepth;
    bool Ret = Base::TraverseCXXForRangeStmt(S);
    --LoopDepth;
    return Ret;
  }

  bool VisitCallExpr(CallExpr *E) {
    const FunctionDecl *Callee = E->getDirectCallee();
    const IntrinsicContract *Intrinsic = nullptr;
    bool IsStdMove = false;
    std::string QN;
    if (Callee) {
      QN = Callee->getQualifiedNameAsString();
      Intrinsic = Analyzer.Registry.findIntrinsic(QN);
      // Root-based, not raw-QN: libc++ spells std::move as
      // std::__1::move (re-review LOW item).
      IsStdMove = (::loom::stdRootName(Callee) == "std::move");
    }

    // Single entry-token rule (spec §6.3 item 3, closeout T-304, 2026-12-25;
    // unevaluated-context guard added after Watchdog closeout re-audit
    // finding 1): inet::io_start() creates the entry token of the effect
    // chain. More than one EVALUATED call in the SAME function body creates
    // independent chains, and any evaluated call inside a loop body creates
    // a fresh token per iteration; both are diagnosed LOOM-EFF-005.
    // Unevaluated mentions (noexcept operator, decltype, sizeof/alignof
    // operands, requires-expressions) create no token and are not counted
    // (Traverse* overrides above). The rule is per-function, not per-TU: distinct functions may
    // each create their own entry token (the corpus idiom, e.g.
    // io_guarded_arms.cpp). Dynamic single-IO-root enforcement across
    // function calls (entry-path analysis) is deferred to Phase 2/3
    // verification. Counted only in the final diagnostics-enabled pass so
    // each site is reported exactly once.
    if (Callee && QN == "inet::io_start" && Analyzer.EmitDiagnostics) {
      ++IoStartCount;
      if (LoopDepth > 0)
        Analyzer.report(E->getBeginLoc(), diag::MultipleIoStart,
                        "inet::io_start() inside a loop body creates a fresh "
                        "entry token on every iteration; the effect chain "
                        "must have a single entry (spec §6.3)");
      else if (IoStartCount > 1)
        Analyzer.report(E->getBeginLoc(), diag::MultipleIoStart,
                        "second inet::io_start() in the same function body "
                        "creates an independent effect-token chain; at most "
                        "one entry token per function (spec §6.3)");
    }

    // Effect-token contract (spec §6.3), fix attempt 1: a linear effect
    // token may only flow into an approved intrinsic, through a std::move
    // ownership transfer, or through the token type's OWN special members
    // (move construction/assignment — the native expression of linearity,
    // e.g. the canonical `io = inet::io_print_char(std::move(io), ...)`
    // pattern). Passing a token to any other callee is diagnosed
    // LOOM-EFF-002 with a secondary note at the callee parameter.
    if (Callee && !Intrinsic && !IsStdMove &&
        !isTokenSpecialMember(Callee) && Analyzer.EmitDiagnostics)
      checkTokenContract(E, Callee);

    if (!Callee) {
      // Indirect call: no callee summary exists. Not pure (spec §6.2).
      joinWith(EffectSummary::Unknown);
      return true;
    }

    auto It = Analyzer.Current.find(Callee);
    if (It != Analyzer.Current.end()) {
      joinWith(It->second);
      return true;
    }

    if (Intrinsic) {
      joinWith(Intrinsic->Summary);
      if (Intrinsic->RequiresEffectToken && !hasEffectToken(E) &&
          Analyzer.EmitDiagnostics)
        Analyzer.report(E->getBeginLoc(), diag::EffectTokenContract,
                        "approved I/O intrinsic '" + QN +
                            "' must thread an explicit linear effect token "
                            "(spec §6.3)");
      return true;
    }

    if (Analyzer.Provider) {
      if (std::optional<EffectSummary> S = Analyzer.Provider(Callee)) {
        joinWith(*S);
        return true;
      }
    }

    // Unknown external callee: NOT pure (spec §6.2). Optionally diagnosed
    // when the driver enables strict external-call rejection.
    joinWith(EffectSummary::Unknown);
    if (Analyzer.RejectUnapprovedExternalCalls && Analyzer.EmitDiagnostics)
      Analyzer.report(E->getBeginLoc(), diag::UnapprovedExternalCall,
                      "call to external function '" + QN +
                          "' is not an approved intrinsic or allowlisted "
                          "operation (spec §6.3, §7)");
    return true;
  }

  bool VisitBinaryOperator(BinaryOperator *Op) {
    if (Op->isAssignmentOp() && refersToMutableGlobal(Op->getLHS()))
      joinWith(EffectSummary::Effectful);
    return true;
  }

  bool VisitDeclRefExpr(DeclRefExpr *E) {
    if (const auto *VD = dyn_cast<VarDecl>(E->getDecl())) {
      if (isMutableGlobal(VD))
        // A write to the same global is joined as Effectful by
        // VisitBinaryOperator, which dominates this ReadOnly join.
        joinWith(EffectSummary::ReadOnly);
    }
    if (E->getType().isVolatileQualified())
      joinWith(EffectSummary::Effectful);
    return true;
  }

  bool VisitCXXNewExpr(CXXNewExpr *) {
    joinWith(EffectSummary::Effectful);
    return true;
  }
  bool VisitCXXDeleteExpr(CXXDeleteExpr *) {
    joinWith(EffectSummary::Effectful);
    return true;
  }
  bool VisitCXXThrowExpr(CXXThrowExpr *) {
    joinWith(EffectSummary::Effectful);
    return true;
  }
  bool VisitAsmStmt(AsmStmt *) {
    joinWith(EffectSummary::Effectful);
    return true;
  }

private:
  using Base = RecursiveASTVisitor<EffectBodyScanner>;

  EffectAnalyzer &Analyzer;
  /// io_start() calls seen in this function body (final pass only) and the
  /// loop-nesting depth at the current statement (closeout T-304).
  unsigned IoStartCount = 0;
  unsigned LoopDepth = 0;

  void joinWith(EffectSummary S) { Result = joinSummaries(Result, S); }

  /// LOOM-EFF-002: an effect token passed to a callee that is not an
  /// approved intrinsic (and not a std::move transfer). Primary at the call,
  /// secondary note at the callee parameter declaration.
  void checkTokenContract(const CallExpr *E, const FunctionDecl *Callee) {
    unsigned ArgIndex = 0;
    for (const Expr *Arg : E->arguments()) {
      QualType AT = Arg->getType();
      if (AT->isReferenceType())
        AT = AT->getPointeeType();
      if (Analyzer.Registry.isEffectTokenType(AT)) {
        Analyzer.report(E->getBeginLoc(), diag::EffectTokenContract,
                        "effect token passed to non-approved function '" +
                            Callee->getQualifiedNameAsString() +
                            "'; tokens may only flow through approved "
                            "intrinsics (spec §6.3)");
        if (ArgIndex < Callee->getNumParams()) {
          const ParmVarDecl *P = Callee->getParamDecl(ArgIndex);
          if (P && P->getBeginLoc().isValid())
            Analyzer.reportNote(P->getBeginLoc(), diag::EffectTokenContract,
                                "token-typed parameter declared here");
        }
        return; // one diagnostic per call
      }
      ++ArgIndex;
    }
  }

  static bool isMutableGlobal(const VarDecl *VD) {
    const DeclContext *DC = VD->getDeclContext();
    if (!DC->isFileContext() && !DC->isNamespace())
      return false;
    return !VD->isConstexpr() &&
           !VD->getType().getCanonicalType().isConstQualified();
  }

  /// True if Callee is a special member (constructor/assignment/destructor)
  /// of a registered effect-token type — exempt from the LOOM-EFF-002 check.
  bool isTokenSpecialMember(const FunctionDecl *Callee) const {
    const auto *MD = dyn_cast<CXXMethodDecl>(Callee);
    if (!MD)
      return false; // covers ctors/dtors too (both are CXXMethodDecls)
    return Analyzer.Registry.isEffectTokenRecord(MD->getParent());
  }

  bool refersToMutableGlobal(Expr *E) const {
    E = E->IgnoreParenImpCasts();
    if (const auto *DRE = dyn_cast<DeclRefExpr>(E)) {
      if (const auto *VD = dyn_cast<VarDecl>(DRE->getDecl()))
        return isMutableGlobal(VD);
      return false;
    }
    if (const auto *ME = dyn_cast<MemberExpr>(E))
      return refersToMutableGlobal(ME->getBase());
    return false;
  }

  bool hasEffectToken(const CallExpr *E) const {
    QualType RT = E->getType();
    if (RT->isReferenceType())
      RT = RT->getPointeeType();
    if (Analyzer.Registry.isEffectTokenType(RT))
      return true;
    for (const Expr *Arg : E->arguments()) {
      QualType AT = Arg->getType();
      if (AT->isReferenceType())
        AT = AT->getPointeeType();
      if (Analyzer.Registry.isEffectTokenType(AT))
        return true;
    }
    return false;
  }
};

// ---------------------------------------------------------------------------
// IntrinsicRegistry — pre-wired to Lane C's delivered inventory
// (include/inet/intrinsics.hpp), fix attempt 1 / review finding 7.
// ---------------------------------------------------------------------------

IntrinsicRegistry::IntrinsicRegistry() {
  // The linear effect token type (intrinsics.hpp:73).
  registerEffectTokenType("inet::IoToken");
  // The seven approved I/O operations with their contracts. All are
  // effectful and require the explicit linear effect token; io_start
  // satisfies the token requirement through its return type, io_finish
  // through its argument.
  registerIntrinsic("inet::io_start", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_print_char", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_print_byte", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_flush", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_read_byte", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_read_char", {EffectSummary::Effectful, true});
  registerIntrinsic("inet::io_finish", {EffectSummary::Effectful, true});
}

bool IntrinsicRegistry::isEffectTokenType(QualType QT) const {
  const auto *RT = QT->getAs<RecordType>();
  if (!RT)
    return false;
  return isEffectTokenRecord(RT->getDecl());
}

bool IntrinsicRegistry::isEffectTokenRecord(const RecordDecl *RD) const {
  if (!RD)
    return false;
  std::string QN = RD->getQualifiedNameAsString();
  for (const std::string &Name : EffectTokenTypeNames)
    if (QN == Name)
      return true;
  return false;
}

// ---------------------------------------------------------------------------
// EffectAnalyzer
// ---------------------------------------------------------------------------

void EffectAnalyzer::report(SourceLocation Loc, llvm::StringRef Code,
                            const std::string &Message) {
  // "[LOOM-CAT-NNN] message" via the "%0" custom-diagnostic mechanism
  // (same convention as Lane B's LoomDiagnostic.h).
  std::string Text = ("[" + Code + "] " + Message).str();
  DiagnosticsEngine &Diags = Ctx.getDiagnostics();
  unsigned ID = Diags.getCustomDiagID(DiagnosticsEngine::Error, "%0");
  Diags.Report(Loc, ID) << Text;
}

void EffectAnalyzer::reportNote(SourceLocation Loc, llvm::StringRef Code,
                                const std::string &Message) {
  std::string Text = ("[" + Code + "] " + Message).str();
  DiagnosticsEngine &Diags = Ctx.getDiagnostics();
  unsigned ID = Diags.getCustomDiagID(DiagnosticsEngine::Note, "%0");
  Diags.Report(Loc, ID) << Text;
}

void EffectAnalyzer::collectFunctions() {
  FunctionCollector Collector(Ctx, Functions);
  Collector.TraverseDecl(Ctx.getTranslationUnitDecl());
}

EffectSummary EffectAnalyzer::analyzeBody(const FunctionDecl *FD) {
  EffectBodyScanner Scanner(*this);
  Scanner.TraverseStmt(const_cast<Stmt *>(FD->getBody()));
  return Scanner.Result;
}

void EffectAnalyzer::run() {
  collectFunctions();

  // Optimistic initialization (Pure) with monotone upgrades: a function's
  // recomputed summary joins its callees' current summaries, which only ever
  // increase, so the iteration converges to the least fixpoint. Pure
  // recursive functions therefore stay Pure, while any direct effect in a
  // body upgrades its function regardless of the initial value.
  for (const FunctionDecl *FD : Functions)
    Current[FD] = EffectSummary::Pure;

  // The lattice has four values and summaries only increase, so each
  // function changes at most three times: 3N+1 iterations always suffice.
  // The cap below is a strict superset; reaching it would indicate a bug,
  // and is diagnosed rather than silently accepted (review finding 13).
  const unsigned MaxIterations = 4 * Functions.size() + 16;
  bool Converged = false;
  EmitDiagnostics = false; // silence diagnostics during the fixpoint
  for (unsigned Iter = 0; Iter < MaxIterations; ++Iter) {
    bool Changed = false;
    for (const FunctionDecl *FD : Functions) {
      EffectSummary S = analyzeBody(FD);
      EffectSummary &Slot = Current[FD];
      if (Slot != S) {
        Slot = S;
        Changed = true;
      }
    }
    if (!Changed) {
      Converged = true;
      break;
    }
  }
  if (!Converged) {
    // Diagnosed rather than silently accepted (review finding 13).
    EmitDiagnostics = true;
    report(SourceLocation(), diag::AnalysisDidNotConverge,
           "internal error: effect analysis fixpoint did not converge within "
           "the iteration cap");
    EmitDiagnostics = false;
  }

  // One final pass with diagnostics enabled so each violating call site is
  // reported exactly once.
  EmitDiagnostics = true;
  for (const FunctionDecl *FD : Functions)
    analyzeBody(FD);
  EmitDiagnostics = false;

  for (const FunctionDecl *FD : Functions)
    Table.record(FD, Current[FD]);
}

// ---------------------------------------------------------------------------
// Consumer / action
// ---------------------------------------------------------------------------

void EffectAnalysisConsumer::HandleTranslationUnit(ASTContext &Ctx) {
  EffectAnalyzer Analyzer(Ctx, Registry);
  Analyzer.run();
  Table = Analyzer.summaries();

  // Fix attempt 1 (review finding 16): no output unless a stream was
  // explicitly configured.
  if (SummaryOS) {
    for (const auto &Entry : Table)
      *SummaryOS << "loom-effect-summary: "
                 << Entry.first->getQualifiedNameAsString() << " "
                 << toString(Entry.second) << "\n";
  }
}

std::unique_ptr<ASTConsumer>
EffectAnalysisAction::CreateASTConsumer(CompilerInstance &, llvm::StringRef) {
  return std::make_unique<EffectAnalysisConsumer>();
}

} // namespace effects
} // namespace frontend
} // namespace loom

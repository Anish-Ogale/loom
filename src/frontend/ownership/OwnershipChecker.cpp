//===- OwnershipChecker.cpp - Path-sensitive ownership checker --*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202). See OwnershipChecker.h for the
// contract and the conservative-stance notes.
//
// Implementation notes:
//   - The Clang CFG contains one element per AST node, so transfer runs on
//     "statement roots": element statements with no ancestor that is either
//     another element of the same block or the block terminator. Each root
//     is processed with full recursive pattern context (a bare DeclRefExpr
//     element cannot know it is a move source, a return value, or an
//     assignment LHS). The terminator statement is processed separately.
//   - Consuming patterns mark their operand subtrees handled so the generic
//     recursion never consumes the same value twice; non-consuming uses are
//     idempotent and need no marking (duplicates are de-duplicated at
//     emission).
//   - FirstConsumeLoc is function-global rather than path-specific: it is
//     used only for secondary note locations, never for accept/reject
//     decisions, which are purely path-sensitive through OwnershipState.
//
//===----------------------------------------------------------------------===//

#include "OwnershipChecker.h"

#include "../LoomDiagnostic.h"
#include "OwnershipDiagnosticCodes.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/ASTTypeTraits.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/LambdaCapture.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Frontend/CompilerInstance.h"
#include "llvm/ADT/SmallVector.h"

namespace loom {
namespace ownership {

namespace {

/// Strips implicit casts, parens, and cleanup wrappers. Explicit casts are
/// NOT stripped: they obscure the access path (spec 5.2 conservatism) and
/// rootLocalOf refuses them.
const clang::Expr *strip(const clang::Expr *E) {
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

/// Inserts S and all descendants into Handled.
///
/// FIX attempt 1 (T-205 follow-up): the previous version used
/// `if (!Handled.insert(Cur).second) continue;` as the traversal guard.
/// Because processStmt inserts the dispatched node into Handled BEFORE
/// calling the pattern handlers, markSubtreeHandled was always invoked on
/// an already-handled root: the insert failed, the `continue` skipped child
/// expansion, and the subtree was never marked. The children were then
/// re-processed by processStmt's fall-through generic recursion, producing
/// false use-after-move reads (e.g. `auto node = make_unique<T>(std::move(x))`
/// read x after consuming it). Traversal control now uses a separate
/// Visited set so children are always expanded and marked.
void markSubtreeHandled(const clang::Stmt *S, HandledSet &Handled) {
  if (!S)
    return;
  llvm::SmallVector<const clang::Stmt *, 16> Worklist;
  llvm::SmallPtrSet<const clang::Stmt *, 32> Visited;
  Worklist.push_back(S);
  while (!Worklist.empty()) {
    const clang::Stmt *Cur = Worklist.pop_back_val();
    if (!Visited.insert(Cur).second)
      continue; // traversal guard only; Handled is updated unconditionally
    Handled.insert(Cur);
    for (const clang::Stmt *C : Cur->children()) {
      if (C)
        Worklist.push_back(C);
    }
  }
}

clang::SourceLocation blockLoc(const clang::CFGBlock *B,
                               const clang::FunctionDecl *FD) {
  if (const clang::Stmt *T = B->getTerminatorStmt())
    return T->getBeginLoc();
  for (const clang::CFGElement &E : *B) {
    if (auto CS = E.getAs<clang::CFGStmt>())
      return CS->getStmt()->getBeginLoc();
  }
  return FD->getBeginLoc();
}

} // namespace

//===----------------------------------------------------------------------===//
// Local collection
//===----------------------------------------------------------------------===//

namespace {

/// Collects tracked locals of one function body. Needs access to the
/// checker's TrackedValue type, so it is declared as a friend-free helper
/// operating on the public-ish dense map via a small adapter: the checker
/// passes its own map and this class only writes through it.
class LocalCollector
    : public clang::RecursiveASTVisitor<LocalCollector> {
public:
  using MapTy = llvm::DenseMap<const clang::VarDecl *, LoomTypeInfo>;

  LocalCollector(clang::ASTContext &Ctx, const EffectTokenRegistry &Tokens,
                 MapTy &OutTypes,
                 llvm::DenseMap<const clang::VarDecl *, clang::SourceLocation>
                     &OutLocs)
      : Ctx(Ctx), Tokens(Tokens), OutTypes(OutTypes), OutLocs(OutLocs) {}

  bool VisitVarDecl(clang::VarDecl *VD) {
    if (VD->isImplicit() || llvm::isa<clang::ParmVarDecl>(VD))
      return true;
    // Only automatic locals are owned values; statics/globals are rejected
    // by Lane A subset validation.
    if (!VD->hasLocalStorage())
      return true;
    // Reference-typed locals alias their initializer; rootLocalOf resolves
    // them, so they are not tracked directly.
    if (VD->getType()->isReferenceType())
      return true;
    LoomTypeInfo Info = classifyLoomType(VD->getType(), Ctx, Tokens);
    // Review finding 12: scalars ARE tracked - spec 4.3 (consumed local
    // MUST NOT be read) applies to every net-resident type, not only
    // aggregates.
    if (Info.NetResident) {
      OutTypes[VD] = Info;
      OutLocs[VD] = VD->getBeginLoc();
    }
    return true;
  }

private:
  clang::ASTContext &Ctx;
  const EffectTokenRegistry &Tokens;
  MapTy &OutTypes;
  llvm::DenseMap<const clang::VarDecl *, clang::SourceLocation> &OutLocs;
};

} // namespace

//===----------------------------------------------------------------------===//
// Visitor entry
//===----------------------------------------------------------------------===//

namespace {

/// T-302 R2-4 (approved narrow middle path): discarded full-expression
/// temporaries. Spec §4.2.6: a zero-use value whose type is not erasable
/// MUST be rejected (never connected to ε). The GENERAL case — CFG/dtor-based
/// tracking of every temporary — is deferred (Phase 2 IR linearity rejection
/// backstops it); this scanner covers the narrow, unambiguous case: an
/// expression-statement CALL whose return type is a non-erasable linear-only
/// value (e.g. a discarded inet::io_start() effect token). Void returns and
/// erasable returns (unique_ptr temporaries destroy themselves) are not
/// flagged.
class DiscardedTemporaryScanner
    : public clang::RecursiveASTVisitor<DiscardedTemporaryScanner> {
public:
  DiscardedTemporaryScanner(clang::ASTContext &Ctx,
                            clang::DiagnosticsEngine &Diags,
                            const EffectTokenRegistry &Tokens)
      : Ctx(Ctx), Diags(Diags), Tokens(Tokens) {}

  /// Expression statements are direct children of a compound statement;
  /// check each one, then continue the default traversal.
  bool TraverseCompoundStmt(clang::CompoundStmt *CS) {
    for (clang::Stmt *S : CS->body())
      checkDiscarded(S);
    return Base::TraverseCompoundStmt(CS);
  }

  /// Descend into lambda bodies explicitly (they execute as part of the
  /// enclosing function's scan; lambda call operators are skipped at the
  /// VisitFunctionDecl hook to avoid duplicate reports).
  bool TraverseLambdaExpr(clang::LambdaExpr *LE) {
    for (clang::Expr *Init : LE->capture_inits())
      if (Init && !TraverseStmt(Init))
        return false;
    if (clang::Stmt *Body = LE->getBody())
      if (!TraverseStmt(Body))
        return false;
    return true;
  }

  /// Local-class member functions are scanned through their own
  /// VisitFunctionDecl invocation, not through the enclosing body.
  bool TraverseDecl(clang::Decl *D) {
    if (D && clang::isa<clang::CXXRecordDecl>(D))
      return true;
    return Base::TraverseDecl(D);
  }

private:
  using Base = clang::RecursiveASTVisitor<DiscardedTemporaryScanner>;
  clang::ASTContext &Ctx;
  clang::DiagnosticsEngine &Diags;
  const EffectTokenRegistry &Tokens;

  static const clang::Stmt *stripWrappers(const clang::Stmt *S) {
    while (true) {
      if (const auto *EWC = clang::dyn_cast<clang::ExprWithCleanups>(S)) {
        S = EWC->getSubExpr();
        continue;
      }
      if (const auto *PE = clang::dyn_cast<clang::ParenExpr>(S)) {
        S = PE->getSubExpr();
        continue;
      }
      if (const auto *ICE = clang::dyn_cast<clang::ImplicitCastExpr>(S)) {
        S = ICE->getSubExpr();
        continue;
      }
      if (const auto *MTE = clang::dyn_cast<clang::MaterializeTemporaryExpr>(S)) {
        S = MTE->getSubExpr();
        continue;
      }
      if (const auto *CBTE = clang::dyn_cast<clang::CXXBindTemporaryExpr>(S)) {
        S = CBTE->getSubExpr();
        continue;
      }
      break;
    }
    return S;
  }

  void checkDiscarded(const clang::Stmt *S) {
    if (!S)
      return;
    const clang::Stmt *Core = stripWrappers(S);
    // Operator calls (assignments especially) STORE their result into an
    // operand — e.g. `io = io_print_char(std::move(io), 65);` consumes the
    // old token and re-owns the new one; that is token threading, not a
    // zero-use discard. Only plain function/member calls are in scope for
    // this narrow check (AST ground truth: the assignment statement's core
    // is a CXXOperatorCallExpr typed as the left operand's type).
    if (clang::isa<clang::CXXOperatorCallExpr>(Core))
      return;
    const auto *CE = clang::dyn_cast<clang::CallExpr>(Core);
    if (!CE)
      return;
    clang::QualType QT = CE->getType();
    if (QT.isNull() || QT->isVoidType())
      return;
    LoomTypeInfo Info = classifyLoomType(QT, Ctx, Tokens);
    const bool NonErasableLinear =
        !Info.Erasable &&
        (Info.LinearOnly || Info.Class == LoomTypeClass::EffectToken);
    if (!NonErasableLinear)
      return;
    emitLoomError(Diags, S->getBeginLoc(), kZeroUseNonErasable,
                  "discarded non-erasable temporary: a zero-use value whose "
                  "type is not erasable MUST be consumed by a move, store, "
                  "return, or approved intrinsic (spec 4.2.6)");
  }
};

} // namespace

bool OwnershipChecker::VisitFunctionDecl(clang::FunctionDecl *FD) {
  if (!FD->hasBody())
    return true;
  // Skip allowlisted library bodies (Opaque-Builtin Boundary, spec 2.1):
  // Lane B must not recursively diagnose host-library internals.
  if (Ctx.getSourceManager().isInSystemHeader(FD->getBeginLoc()))
    return true;
  if (FD->isImplicit())
    return true;
  // Check instantiations, not template patterns (spec 2.3).
  if (FD->getDescribedFunctionTemplate() && !FD->isTemplateInstantiation())
    return true;
  // T-302 R2-4 narrow discarded-temporary check. Lambda call operators are
  // covered by the enclosing function's scan (the scanner descends into
  // lambda bodies); scanning them here too would duplicate the diagnostic.
  const auto *ParentRecord = clang::dyn_cast<clang::CXXRecordDecl>(FD->getParent());
  if (!ParentRecord || !ParentRecord->isLambda()) {
    DiscardedTemporaryScanner Scanner(Ctx, Diags, Tokens);
    Scanner.TraverseStmt(FD->getBody());
  }
  analyzeFunction(FD);
  return true;
}

void OwnershipChecker::analyzeFunction(clang::FunctionDecl *FD) {
  Values.clear();
  ExclusiveRefParams.clear();
  FirstConsumeLoc.clear();
  ElemBlock.clear();
  TermBlock.clear();
  HomeCache.clear();
  CurBlock = nullptr;

  collectTrackedLocals(FD);

  clang::CFG::BuildOptions BO;
  BO.AddLifetime = true;      // uniform scope-exit markers for all locals
  BO.AddImplicitDtors = true; // implicit destructor elements
  std::unique_ptr<clang::CFG> TheCFG =
      clang::CFG::buildCFG(FD, FD->getBody(), &Ctx, BO);
  if (!TheCFG)
    return; // unsupported CFG shape; the driver / Lane A diagnose it
  buildBlockMaps(*TheCFG);
  runDataflow(FD, *TheCFG);
}

//===----------------------------------------------------------------------===//
// Cross-block guard: home-block computation (see OwnershipChecker.h)
//===----------------------------------------------------------------------===//

void OwnershipChecker::buildBlockMaps(clang::CFG &TheCFG) {
  // BFS from the entry block over reachable blocks.
  llvm::SmallVector<const clang::CFGBlock *, 32> Worklist;
  llvm::SmallPtrSet<const clang::CFGBlock *, 32> Seen;
  Worklist.push_back(&TheCFG.getEntry());
  while (!Worklist.empty()) {
    const clang::CFGBlock *B = Worklist.pop_back_val();
    if (!Seen.insert(B).second)
      continue;
    for (const clang::CFGElement &E : *B) {
      if (auto CS = E.getAs<clang::CFGStmt>())
        ElemBlock[CS->getStmt()] = B;
    }
    if (const clang::Stmt *T = B->getTerminatorStmt())
      TermBlock[T] = B;
    for (const clang::CFGBlock::AdjacentBlock &Succ : B->succs()) {
      const clang::CFGBlock *S = Succ.getReachableBlock();
      if (!S)
        S = Succ.getPossiblyUnreachableBlock();
      if (S)
        Worklist.push_back(S);
    }
  }
}

const clang::Stmt *OwnershipChecker::parentStmt(const clang::Stmt *S) {
  if (!S)
    return nullptr;
  clang::DynTypedNodeList Parents = Ctx.getParents(*S);
  for (const clang::DynTypedNode &P : Parents) {
    if (const clang::Stmt *PS = P.get<clang::Stmt>())
      return PS;
    // An initializer's AST parent is its VarDecl (a Decl, not a Stmt);
    // walk through declaration ancestors to the enclosing statement
    // (e.g. init expr -> VarDecl -> DeclStmt). Without this, init
    // expressions look parentless and are misclassified as statement
    // roots, getting processed twice (once as an element root, once via
    // their DeclStmt) — double consumes and false diagnostics.
    if (const clang::Decl *PD = P.get<clang::Decl>()) {
      llvm::SmallPtrSet<const clang::Decl *, 8> SeenDecls;
      const clang::Decl *D = PD;
      while (D && SeenDecls.insert(D).second) {
        clang::DynTypedNodeList DParents = Ctx.getParents(*D);
        bool Advanced = false;
        for (const clang::DynTypedNode &DP : DParents) {
          if (const clang::Stmt *PS2 = DP.get<clang::Stmt>())
            return PS2;
          if (const clang::Decl *PD2 = DP.get<clang::Decl>()) {
            D = PD2;
            Advanced = true;
            break;
          }
        }
        if (!Advanced)
          break;
      }
    }
  }
  return nullptr;
}

const clang::CFGBlock *
OwnershipChecker::firstElemBlock(const clang::Stmt *S) {
  if (!S)
    return nullptr;
  auto It = ElemBlock.find(S);
  if (It != ElemBlock.end())
    return It->second;
  for (const clang::Stmt *C : S->children()) {
    if (const clang::CFGBlock *H = firstElemBlock(C))
      return H;
  }
  return nullptr;
}

const clang::CFGBlock *OwnershipChecker::homeBlock(const clang::Stmt *S) {
  if (!S)
    return nullptr;
  auto Cached = HomeCache.find(S);
  if (Cached != HomeCache.end())
    return Cached->second;
  const clang::CFGBlock *Result = nullptr;
  auto IE = ElemBlock.find(S);
  if (IE != ElemBlock.end()) {
    Result = IE->second;
  } else {
    auto IT = TermBlock.find(S);
    if (IT != TermBlock.end()) {
      Result = IT->second;
    } else if (const clang::CFGBlock *H = firstElemBlock(S)) {
      Result = H;
    } else if (const clang::Stmt *P = parentStmt(S)) {
      Result = homeBlock(P);
    }
  }
  HomeCache[S] = Result;
  return Result;
}

bool OwnershipChecker::isRootOfBlock(const clang::Stmt *S,
                                     const clang::CFGBlock *B) {
  // Walk up from S's parent: S is a root of B unless the walk hits an
  // element of B or B's terminator first. Reaching a node whose home block
  // is foreign means S starts a new evaluated region of B (e.g. the RHS of
  // a short-circuit &&, whose parent || lives in the predecessor block).
  const clang::Stmt *P = parentStmt(S);
  while (P) {
    auto IE = ElemBlock.find(P);
    if (IE != ElemBlock.end())
      return IE->second != B;
    if (TermBlock.find(P) != TermBlock.end() && TermBlock[P] == B)
      return false; // P is B's terminator
    const clang::CFGBlock *H = homeBlock(P);
    if (H && H != B)
      return true;
    P = parentStmt(P);
  }
  return true;
}

void OwnershipChecker::collectTrackedLocals(clang::FunctionDecl *FD) {
  llvm::DenseMap<const clang::VarDecl *, LoomTypeInfo> Types;
  llvm::DenseMap<const clang::VarDecl *, clang::SourceLocation> Locs;
  LocalCollector Collector(Ctx, Tokens, Types, Locs);
  Collector.TraverseStmt(FD->getBody());
  for (const auto &KV : Types)
    Values[KV.first] = TrackedValue{KV.second, Locs[KV.first]};

  // Parameters: by-value parameters of net-resident non-scalar type are
  // owned inputs; exclusive (non-const) reference parameters are tracked so
  // their output definedness can be checked at every return (spec 5.1).
  for (const clang::ParmVarDecl *PVD : FD->parameters()) {
    clang::QualType PT = PVD->getType();
    if (PT->isLValueReferenceType()) {
      clang::QualType Pointee = PT->getPointeeType();
      if (Pointee.isNull() || Pointee.isConstQualified())
        continue; // read-only borrow: no output wire (spec 5.1)
      ExclusiveRefParams.insert(PVD);
      Values[PVD] = TrackedValue{classifyLoomType(Pointee, Ctx, Tokens),
                                 PVD->getBeginLoc()};
    } else if (!PT->isRValueReferenceType()) {
      LoomTypeInfo Info = classifyLoomType(PT, Ctx, Tokens);
      // Scalars tracked too (review finding 12; spec 4.3).
      if (Info.NetResident)
        Values[PVD] = TrackedValue{Info, PVD->getBeginLoc()};
    }
  }
}

//===----------------------------------------------------------------------===//
// Dataflow
//===----------------------------------------------------------------------===//

void OwnershipChecker::runDataflow(clang::FunctionDecl *FD,
                                   clang::CFG &TheCFG) {
  llvm::DenseMap<const clang::CFGBlock *, OwnershipState> In, Out;
  llvm::SmallVector<const clang::CFGBlock *, 64> Worklist;
  llvm::SmallPtrSet<const clang::CFGBlock *, 32> InWorklist;

  OwnershipState Entry;
  Entry.Reachable = true;
  for (const auto &KV : Values) {
    if (llvm::isa<clang::ParmVarDecl>(KV.first))
      Entry.Values[KV.first] = OwnedBit;
  }

  const clang::CFGBlock *EntryBlock = &TheCFG.getEntry();
  In[EntryBlock] = Entry;
  Worklist.push_back(EntryBlock);
  InWorklist.insert(EntryBlock);

  const unsigned Cap = 64 + 8 * TheCFG.size();
  unsigned Iterations = 0;

  while (!Worklist.empty()) {
    const clang::CFGBlock *B = Worklist.pop_back_val();
    InWorklist.erase(B);

    if (++Iterations > Cap) {
      // Conservative fallback: the possibilistic lattice is finite and
      // merges are monotonic (bitwise OR), so this should not happen; if it
      // does, refuse to prove exactly-once ownership rather than guess
      // (spec 4.1). LOOM-OWN-008 is a Lane B extension code (no Lane D
      // catalog entry yet; flagged for the consolidated catalog ticket).
      for (const clang::CFGBlock *RB : Worklist) {
        for (const auto &KV : In[RB].Values) {
          reportOnce(kDataflowNoConvergence, blockLoc(RB, FD), KV.first,
                     "ownership dataflow did not converge; exactly-one "
                     "owning use could not be established on every path "
                     "(spec 4.1)");
        }
      }
      break;
    }

    OwnershipState State = In[B];
    transferBlock(B, State, FD);

    auto ItOut = Out.find(B);
    if (ItOut != Out.end() && ItOut->second == State)
      continue;
    Out[B] = State;

    for (const clang::CFGBlock::AdjacentBlock &Succ : B->succs()) {
      const clang::CFGBlock *S = Succ.getReachableBlock();
      if (!S)
        S = Succ.getPossiblyUnreachableBlock();
      if (!S)
        continue;
      OwnershipState &InS = In[S];
      // Possibilistic merge: bitwise OR per value. A join is never itself
      // a violation; uses/scope-exits/returns diagnose the bad case on the
      // path where it occurs (see OwnershipState.h).
      MergeResult M = mergeStates(InS, State);
      if (!InS.Reachable || InS != M.State) {
        InS = M.State;
        if (InWorklist.insert(S).second)
          Worklist.push_back(S);
      }
    }
  }
}

void OwnershipChecker::transferBlock(const clang::CFGBlock *B,
                                     OwnershipState &State,
                                     clang::FunctionDecl *FD) {
  CurBlock = B;
  llvm::SmallPtrSet<const clang::Stmt *, 32> HandledStorage;
  HandledSet &Handled = HandledStorage;

  // Process elements in execution order. Only statement ROOTS are processed
  // here; non-root elements are reached by recursion from their root (same
  // block) or from their own block's terminator. The cross-block guard in
  // processStmt/homeBlock ensures recursion never processes nodes evaluated
  // in other blocks (FIX attempt 1: previously an if-terminator's recursion
  // consumed locals inside branch bodies in the condition block's state,
  // producing false use-after-move diagnostics on disjoint paths).
  for (const clang::CFGElement &E : *B) {
    if (auto LE = E.getAs<clang::CFGLifetimeEnds>()) {
      clang::SourceLocation Loc = blockLoc(B, FD);
      if (const clang::Stmt *Trigger = LE->getTriggerStmt())
        Loc = Trigger->getBeginLoc();
      processScopeExit(LE->getVarDecl(), State, Loc);
      continue;
    }
    if (auto AD = E.getAs<clang::CFGAutomaticObjDtor>()) {
      processScopeExit(AD->getVarDecl(), State, blockLoc(B, FD));
      continue;
    }
    auto CS = E.getAs<clang::CFGStmt>();
    if (!CS)
      continue;
    const clang::Stmt *S = CS->getStmt();
    if (!S || !isRootOfBlock(S, B))
      continue;
    processStmt(S, State, FD, Handled);
  }

  // Terminator: returns get ownership checks; other terminators (branch
  // conditions, loop conditions, short-circuit operators) are processed as
  // ordinary statements, with the cross-block guard limiting recursion to
  // nodes this block evaluates.
  if (const clang::Stmt *Terminator = B->getTerminatorStmt()) {
    if (const auto *RS = llvm::dyn_cast<clang::ReturnStmt>(Terminator))
      processReturn(RS, State, FD, Handled);
    else
      processStmt(Terminator, State, FD, Handled);
  } else if (B->succ_begin() == B->succ_end()) {
    // Falling off the end of the function (e.g. void exit block).
    checkPathEnd(State, blockLoc(B, FD));
  }
  CurBlock = nullptr;
}

//===----------------------------------------------------------------------===//
// Statement transfer
//===----------------------------------------------------------------------===//

void OwnershipChecker::processStmt(const clang::Stmt *S,
                                   OwnershipState &State,
                                   clang::FunctionDecl *FD,
                                   HandledSet &Handled) {
  if (!S || Handled.count(S))
    return;
  // Cross-block guard (FIX attempt 1): never process a node whose home
  // block is not the block being transferred. Foreign nodes are processed
  // as roots of their own block or via their own block's terminator, in
  // that block's state — processing them here would apply another path's
  // state to them (false use-after-move / missed consumes).
  if (CurBlock) {
    const clang::CFGBlock *H = homeBlock(S);
    if (H && H != CurBlock)
      return;
  }
  Handled.insert(S);

  if (const auto *DS = llvm::dyn_cast<clang::DeclStmt>(S)) {
    processDeclStmt(DS, State, FD, Handled);
  } else if (const auto *RS = llvm::dyn_cast<clang::ReturnStmt>(S)) {
    processReturn(RS, State, FD, Handled);
    return; // processReturn handles the subtree
  } else if (const auto *OC = llvm::dyn_cast<clang::CXXOperatorCallExpr>(S)) {
    processOperatorCall(OC, State, FD, Handled);
    return; // handler recurses as needed
  } else if (const auto *CE = llvm::dyn_cast<clang::CallExpr>(S)) {
    processCallExpr(CE, State, FD, Handled);
    return; // processCallExpr recurses into children itself (or marks the
            // subtree handled on the std::move path); do not fall through
  } else if (const auto *CE = llvm::dyn_cast<clang::CXXConstructExpr>(S)) {
    processConstructExpr(CE, State, FD, Handled);
    return; // processConstructExpr recurses into children itself
  } else if (const auto *BO = llvm::dyn_cast<clang::BinaryOperator>(S)) {
    if (BO->isAssignmentOp())
      processAssignment(BO, BO->getLHS(), BO->getRHS(), State, FD, Handled);
    // non-assignment operators: children are reads, handled by recursion
  } else if (const auto *UO = llvm::dyn_cast<clang::UnaryOperator>(S)) {
    if (UO->getOpcode() == clang::UO_Deref &&
        isApprovedUniquePtr(UO->getSubExpr()->getType(), Ctx))
      recordUse(UO->getSubExpr(), State, /*Consuming=*/false,
                UO->getBeginLoc()); // exclusive borrow of the pointee
  } else if (const auto *LE = llvm::dyn_cast<clang::LambdaExpr>(S)) {
    processLambdaExpr(LE, State, FD, Handled);
    return; // processLambdaExpr recurses into children itself
  } else if (const auto *DRE = llvm::dyn_cast<clang::DeclRefExpr>(S)) {
    recordUse(DRE, State, /*Consuming=*/false, DRE->getBeginLoc());
    return; // no children
  }

  // Generic recursion into children not claimed by a pattern.
  for (const clang::Stmt *C : S->children())
    processStmt(C, State, FD, Handled);
}

void OwnershipChecker::processDeclStmt(const clang::DeclStmt *DS,
                                       OwnershipState &State,
                                       clang::FunctionDecl *FD,
                                       HandledSet &Handled) {
  for (const clang::Decl *D : DS->decls()) {
    const auto *VD = llvm::dyn_cast<clang::VarDecl>(D);
    if (!VD)
      continue;
    const TrackedValue *TV = trackedValue(VD);
    if (!TV)
      continue;
    const clang::Expr *Init = VD->getInit();
    if (!Init) {
      State.Values[VD] = OwnedBit; // default-initialized owned value
      continue;
    }
    const clang::Expr *E0 = strip(Init);
    const clang::Expr *MoveArg = nullptr;
    if (isStdMove(E0, MoveArg)) {
      recordUse(MoveArg, State, /*Consuming=*/true, Init->getBeginLoc());
      markSubtreeHandled(Init, Handled);
    } else if (const auto *CE = llvm::dyn_cast<clang::CXXConstructExpr>(E0)) {
      // Copy/move diagnostics for a declaration report at the declaration
      // start (Lane D manifest: copy_of_linear_only expects the statement
      // location); use records keep the expression location.
      processConstructExpr(CE, State, FD, Handled, DS->getBeginLoc());
      markSubtreeHandled(Init, Handled);
    } else if (E0->isLValue() && rootLocalOf(E0)) {
      // Copy initialization from an lvalue rooted at a tracked value.
      recordUse(E0, State, /*Consuming=*/false, Init->getBeginLoc());
      if (TV->Info.LinearOnly) {
        reportOnce(kCopyOfLinearOnly, DS->getBeginLoc(), VD,
                   "copy initialization of a linear-only type; linear-only "
                   "values have no duplication operation (spec 4.2.4)");
        if (TV->DeclLoc.isValid())
          reportNoteOnce(kCopyOfLinearOnly, TV->DeclLoc, VD,
                         "destination declared here");
      }
      // Copyable copy: explicit type-directed duplication (spec 4.2).
    }
    // prvalue / obscured initializers: subexpressions are processed by the
    // generic recursion below.
    State.Values[VD] = OwnedBit;
  }
}

void OwnershipChecker::processCallExpr(const clang::CallExpr *CE,
                                       OwnershipState &State,
                                       clang::FunctionDecl *FD,
                                       HandledSet &Handled) {
  const clang::SourceLocation Loc = CE->getBeginLoc();

  // std::move: ownership transfer (spec 4.3).
  const clang::Expr *MoveArg = nullptr;
  if (isStdMove(CE, MoveArg)) {
    recordUse(MoveArg, State, /*Consuming=*/true, Loc);
    markSubtreeHandled(CE, Handled);
    return;
  }

  // Implicit object argument of a member call: exclusive borrow for
  // non-const member functions, read-only borrow for const ones (spec 5.1).
  // Overlap between the object expression and reference arguments is
  // checked by the alias checker.
  if (const auto *MC = llvm::dyn_cast<clang::CXXMemberCallExpr>(CE)) {
    if (const clang::Expr *Object = MC->getImplicitObjectArgument())
      recordUse(Object, State, /*Consuming=*/false, Loc);
  }

  const clang::FunctionDecl *Callee = CE->getDirectCallee();

  // Variant access: std::get / std::visit borrow the variant object.
  // Qualified-name matching ignores inline namespaces (review finding 11).
  if (Callee) {
    if ((loomQualifiedNameEquals(Callee, "std::get") ||
         loomQualifiedNameEquals(Callee, "std::visit")) &&
        CE->getNumArgs() >= 1)
      recordUse(CE->getArg(0), State, /*Consuming=*/false, Loc);
  }

  // Argument/parameter ownership rules.
  if (Callee) {
    for (unsigned I = 0; I < CE->getNumArgs(); ++I) {
      const clang::Expr *Arg = CE->getArg(I);
      if (I >= Callee->getNumParams())
        break;
      const clang::ParmVarDecl *PVD = Callee->getParamDecl(I);
      clang::QualType PT = PVD->getType();
      if (PT->isLValueReferenceType()) {
        // Exclusive or read-only borrow; no ownership transfer.
        recordUse(Arg, State, /*Consuming=*/false, Arg->getBeginLoc());
      } else if (PT->isRValueReferenceType()) {
        // Consuming bind; a std::move inside the argument is handled by
        // the generic recursion.
      } else {
        // By-value parameter: an LVALUE argument is a copy (spec 4.2);
        // xvalue arguments (e.g. std::move(x)) transfer and are handled by
        // the generic recursion.
        const clang::Expr *A0 = strip(Arg);
        if (A0->isLValue()) {
          if (const clang::VarDecl *Src = rootLocalOf(A0)) {
            recordUse(Arg, State, /*Consuming=*/false, Arg->getBeginLoc());
            LoomTypeInfo ParamInfo = classifyLoomType(PT, Ctx, Tokens);
            if (ParamInfo.LinearOnly) {
              reportOnce(kCopyOfLinearOnly, Arg->getBeginLoc(), Src,
                         "by-value argument copies a linear-only type; "
                         "linear-only values have no duplication operation "
                         "(spec 4.2.4)");
            }
          }
        }
      }
    }
  }

  for (const clang::Stmt *C : CE->children())
    processStmt(C, State, FD, Handled);
}

void OwnershipChecker::processOperatorCall(
    const clang::CXXOperatorCallExpr *OC, OwnershipState &State,
    clang::FunctionDecl *FD, HandledSet &Handled) {
  const clang::SourceLocation Loc = OC->getBeginLoc();
  const clang::OverloadedOperatorKind Op = OC->getOperator();

  if (Op == clang::OO_Equal && OC->getNumArgs() >= 2) {
    const clang::Expr *LHS = OC->getArg(0);
    const clang::Expr *RHS = OC->getArg(1);
    const auto *MD =
        llvm::dyn_cast_or_null<clang::CXXMethodDecl>(OC->getDirectCallee());
    // Only a plain `x = ...` writes the local itself; `*p = ...` writes
    // through a borrow of the root (see processAssignment).
    const clang::VarDecl *LRoot = rootLocalOf(LHS);
    const TrackedValue *LTV = LRoot ? trackedValue(LRoot) : nullptr;
    const bool PlainLHS =
        LRoot && llvm::isa<clang::DeclRefExpr>(strip(LHS));
    if (MD && MD->isMoveAssignmentOperator()) {
      // Move assignment: RHS transfers; a plain LHS local is reinitialized.
      // FIX (T-205 finding 2): when the RHS root is not identifiable (a
      // call expression), recurse into the RHS so consuming uses hidden
      // inside call arguments - e.g. the canonical
      // `io = inet::io_print_char(std::move(io), ...)` pattern - are
      // tracked BEFORE the LHS reinit decision. Previously
      // markSubtreeHandled(RHS) suppressed that recursion and
      // reinitOrOverwrite emitted a false LOOM-OWN-003/004.
      if (rootLocalOf(RHS)) {
        if (const clang::VarDecl *Src = rootLocalOf(RHS)) {
          if (Src == LRoot && LTV && PlainLHS)
            reportOnce(kUseAfterMove, Loc, Src,
                       "self move-assignment reads the moved-from object "
                       "(spec 4.3)");
          recordUse(RHS, State, /*Consuming=*/true, Loc);
        }
        markSubtreeHandled(RHS, Handled);
      } else {
        processStmt(RHS, State, FD, Handled);
      }
      if (LTV && PlainLHS) {
        reinitOrOverwrite(LRoot, *LTV, State, Loc);
        markSubtreeHandled(LHS, Handled);
      } else {
        recordUse(LHS, State, /*Consuming=*/false, Loc);
      }
      return;
    }
    if (MD && MD->isCopyAssignmentOperator()) {
      if (rootLocalOf(RHS)) {
        recordUse(RHS, State, /*Consuming=*/false, Loc);
        markSubtreeHandled(RHS, Handled);
      } else {
        processStmt(RHS, State, FD, Handled);
      }
      if (LTV && PlainLHS) {
        if (LTV->Info.LinearOnly) {
          reportOnce(kCopyOfLinearOnly, Loc, LRoot,
                     "copy assignment of a linear-only type (spec 4.2.4)");
        }
        reinitOrOverwrite(LRoot, *LTV, State, Loc);
        markSubtreeHandled(LHS, Handled);
      }
      return;
    }
    processAssignment(OC, LHS, RHS, State, FD, Handled);
    return;
  }

  if (Op == clang::OO_Star && OC->getNumArgs() >= 1) {
    // Approved unique_ptr dereference: exclusive borrow of the pointee
    // (spec 6.6). The unique_ptr local itself is read, not consumed.
    // Record the read once at the operator location and mark the operand
    // handled so the generic recursion does not record it a second time at
    // the operand location (duplicate diagnostics).
    const clang::Expr *Obj = OC->getArg(0);
    if (rootLocalOf(Obj)) {
      recordUse(Obj, State, /*Consuming=*/false, Loc);
      markSubtreeHandled(Obj, Handled);
    }
  } else if (Op == clang::OO_Subscript && OC->getNumArgs() >= 1) {
    // std::array subscript: borrow of the array object.
    const clang::Expr *Obj = OC->getArg(0);
    if (rootLocalOf(Obj)) {
      recordUse(Obj, State, /*Consuming=*/false, Loc);
      markSubtreeHandled(Obj, Handled);
    }
  }
  // Other operators: arguments are reads, recorded by the generic recursion
  // below (DeclRefExpr dispatch), so no separate recordUse loop here.

  for (const clang::Stmt *C : OC->children())
    processStmt(C, State, FD, Handled);
}

void OwnershipChecker::processConstructExpr(
    const clang::CXXConstructExpr *CE, OwnershipState &State,
    clang::FunctionDecl *FD, HandledSet &Handled,
    clang::SourceLocation ReportLoc) {
  const clang::SourceLocation Loc =
      ReportLoc.isValid() ? ReportLoc : CE->getBeginLoc();
  const clang::CXXConstructorDecl *Ctor = CE->getConstructor();

  if (Ctor->isMoveConstructor() && CE->getNumArgs() >= 1) {
    const clang::Expr *Src = CE->getArg(0);
    recordUse(Src, State, /*Consuming=*/true, CE->getBeginLoc());
    markSubtreeHandled(Src, Handled);
  } else if (Ctor->isCopyConstructor() && CE->getNumArgs() >= 1) {
    const clang::Expr *Src = CE->getArg(0);
    recordUse(Src, State, /*Consuming=*/false, CE->getBeginLoc());
    LoomTypeInfo Info = classifyLoomType(CE->getType(), Ctx, Tokens);
    if (Info.LinearOnly) {
      reportOnce(kCopyOfLinearOnly, Loc, rootLocalOf(Src),
                 "copy construction of a linear-only type (spec 4.2.4)");
    }
    markSubtreeHandled(Src, Handled);
  } else {
    // Other constructors: by-value arguments follow the call rules.
    for (unsigned I = 0; I < CE->getNumArgs(); ++I) {
      const clang::Expr *Arg = CE->getArg(I);
      if (I >= Ctor->getNumParams())
        break;
      clang::QualType PT = Ctor->getParamDecl(I)->getType();
      if (PT->isLValueReferenceType()) {
        recordUse(Arg, State, /*Consuming=*/false, Arg->getBeginLoc());
      } else if (!PT->isRValueReferenceType()) {
        // By-value constructor argument: an lvalue is a copy (spec 4.2).
        const clang::Expr *A0 = strip(Arg);
        if (A0->isLValue()) {
          if (const clang::VarDecl *Src = rootLocalOf(A0)) {
            recordUse(Arg, State, /*Consuming=*/false, Arg->getBeginLoc());
            if (classifyLoomType(PT, Ctx, Tokens).LinearOnly)
              reportOnce(kCopyOfLinearOnly, Arg->getBeginLoc(), Src,
                         "constructor argument copies a linear-only type "
                         "(spec 4.2.4)");
          }
        }
      }
    }
  }

  for (const clang::Stmt *C : CE->children())
    processStmt(C, State, FD, Handled);
}

void OwnershipChecker::processAssignment(const clang::Stmt *S,
                                         const clang::Expr *LHS,
                                         const clang::Expr *RHS,
                                         OwnershipState &State,
                                         clang::FunctionDecl *FD,
                                         HandledSet &Handled) {
  const clang::SourceLocation Loc = S->getBeginLoc();
  const clang::Expr *R0 = strip(RHS);
  const clang::VarDecl *LRoot = rootLocalOf(LHS);
  const TrackedValue *LTV = LRoot ? trackedValue(LRoot) : nullptr;
  // Only a plain `x = ...` writes the local itself; `*p = ...`,
  // `s.field = ...`, `a[i] = ...` write THROUGH a borrow of the root and
  // must not reinitialize it.
  const bool PlainLHS =
      LRoot && llvm::isa<clang::DeclRefExpr>(strip(LHS));

  const clang::Expr *MoveArg = nullptr;
  // 1. RHS consuming uses FIRST (FIX T-205 finding 2): a call RHS may hide
  //    consuming uses (e.g. io = inet::io_print_char(std::move(io), ...)),
  //    which must be recorded before the LHS reinit decision.
  bool RhsHandled = false;
  if (isStdMove(R0, MoveArg) && rootLocalOf(MoveArg)) {
    if (const clang::VarDecl *Src = rootLocalOf(MoveArg)) {
      if (Src == LRoot && LTV && PlainLHS)
        reportOnce(kUseAfterMove, Loc, Src,
                   "self move-assignment reads the moved-from object "
                   "(spec 4.3)");
      recordUse(MoveArg, State, /*Consuming=*/true, Loc);
    }
    markSubtreeHandled(RHS, Handled);
    RhsHandled = true;
  }
  if (!RhsHandled)
    processStmt(RHS, State, FD, Handled);

  // 2. LHS status logic.
  if (LTV && PlainLHS) {
    if (!isStdMove(R0, MoveArg) && R0->isLValue() && rootLocalOf(R0)) {
      // Copy assignment from an lvalue rooted at a tracked value (the
      // source read was already recorded during RHS processing).
      if (LTV->Info.LinearOnly) {
        reportOnce(kCopyOfLinearOnly, Loc, LRoot,
                   "copy assignment of a linear-only type (spec 4.2.4)");
      }
    }
    // Move-assign / fresh-prvalue assign / copy-assign all define the LHS;
    // reinitOrOverwrite reports overwriting an owned non-erasable value.
    reinitOrOverwrite(LRoot, *LTV, State, Loc);
    markSubtreeHandled(LHS, Handled);
  } else {
    // Write through a borrow (e.g. *p = v, s.field = v): the root
    // expression is a read; a write to a consumed root is use-after-move.
    recordUse(LHS, State, /*Consuming=*/false, Loc);
  }

  processStmt(LHS, State, FD, Handled);
}

void OwnershipChecker::processReturn(const clang::ReturnStmt *RS,
                                     OwnershipState &State,
                                     clang::FunctionDecl *FD,
                                     HandledSet &Handled) {
  const clang::SourceLocation Loc = RS->getBeginLoc();
  if (const clang::Expr *Ret = RS->getRetValue()) {
    if (rootLocalOf(Ret)) {
      // Returning a tracked value moves it out (implicit move on return,
      // spec 4.1/4.3): exactly one owning use.
      recordUse(Ret, State, /*Consuming=*/true, Loc);
      markSubtreeHandled(Ret, Handled);
    } else {
      processStmt(Ret, State, FD, Handled);
    }
  }
  checkPathEnd(State, Loc);
}

void OwnershipChecker::checkPathEnd(OwnershipState &State,
                                    clang::SourceLocation Loc) {
  // Exclusive reference outputs must be defined on every normal return
  // path (spec 4.1, 5.1; architecture 5.3). Possibilistic status: consumed
  // on SOME path => the output is undefined there => LOOM-OWN-006.
  for (const clang::ParmVarDecl *PVD : ExclusiveRefParams) {
    auto It = State.Values.find(PVD);
    if (It == State.Values.end())
      continue;
    if (It->second & ConsumedBit) {
      // Primary location: the consuming use that destroyed the output on
      // that path (Lane D manifest: undefined_reference_output expects the
      // consume location), falling back to the path end.
      clang::SourceLocation Primary = Loc;
      auto FIt = FirstConsumeLoc.find(PVD);
      if (FIt != FirstConsumeLoc.end() && FIt->second.isValid())
        Primary = FIt->second;
      reportOnce(kRefOutputUndefined, Primary, PVD,
                 "exclusive reference output is consumed on some return "
                 "path; every normal return must define each declared "
                 "reference output (spec 4.1, 5.1)");
      reportNoteOnce(kRefOutputUndefined, Loc, PVD,
                     "return path here does not define the output");
      if (PVD->getBeginLoc().isValid())
        reportNoteOnce(kRefOutputUndefined, PVD->getBeginLoc(), PVD,
                       "reference parameter declared here");
    }
  }

  // Owned non-erasable values must not reach a path end on any path: they
  // would have to be erased, which spec 4.2.6 forbids.
  for (const auto &KV : State.Values) {
    if (!(KV.second & OwnedBit))
      continue;
    if (llvm::isa<clang::ParmVarDecl>(KV.first))
      continue; // parameters checked above / owned by the caller
    const TrackedValue *TV = trackedValue(KV.first);
    if (!TV || TV->Info.Erasable)
      continue;
    reportOnce(kZeroUseNonErasable, Loc, KV.first,
               "owned non-erasable value reaches the end of the path on "
               "some path without exactly one owning use; non-erasable "
               "values MUST NOT be erased (spec 4.1, 4.2.6)");
    if (TV->DeclLoc.isValid())
      reportNoteOnce(kZeroUseNonErasable, TV->DeclLoc, KV.first,
                     "value declared here");
  }
}

void OwnershipChecker::processScopeExit(const clang::VarDecl *VD,
                                        OwnershipState &State,
                                        clang::SourceLocation Loc) {
  const TrackedValue *TV = trackedValue(VD);
  if (!TV)
    return;
  auto It = State.Values.find(VD);
  if (It == State.Values.end())
    return; // lifetime not begun or already ended on this path
  if ((It->second & OwnedBit) && !TV->Info.Erasable) {
    reportOnce(kZeroUseNonErasable, Loc, VD,
               "non-erasable value reaches scope exit on some path with "
               "zero remaining owning uses; it MUST be consumed by a move, "
               "store, return, or approved intrinsic (spec 4.2.6, 4.4)");
    if (TV->DeclLoc.isValid())
      reportNoteOnce(kZeroUseNonErasable, TV->DeclLoc, VD,
                     "value declared here");
  }
  // Owned erasable values are erased by type-directed erasure at scope
  // exit (spec 4.4); consumed values get trivial cleanup (spec 4.3).
  State.Values.erase(VD);
}

void OwnershipChecker::processLambdaExpr(const clang::LambdaExpr *LE,
                                         OwnershipState &State,
                                         clang::FunctionDecl *FD,
                                         HandledSet &Handled) {
  for (const clang::LambdaCapture &Cap : LE->captures()) {
    const auto *VD =
        llvm::dyn_cast_or_null<clang::VarDecl>(Cap.getCapturedVar());
    if (!VD || !trackedValue(VD))
      continue;
    if (Cap.getCaptureKind() == clang::LCK_ByCopy) {
      // Capture-by-copy duplicates the value (spec 4.2).
      recordUseDecl(VD, State, /*Consuming=*/false, Cap.getLocation());
      if (trackedValue(VD)->Info.LinearOnly)
        reportOnce(kCopyOfLinearOnly, Cap.getLocation(), VD,
                   "lambda capture-by-copy duplicates a linear-only value "
                   "(spec 4.2.4)");
    }
    // Capture-by-reference borrows; escaping references are rejected by
    // the alias checker (spec 5.1).
  }
  for (const clang::Stmt *C : LE->children())
    processStmt(C, State, FD, Handled);
}

void OwnershipChecker::reinitOrOverwrite(const clang::VarDecl *VD,
                                         const TrackedValue &TV,
                                         OwnershipState &State,
                                         clang::SourceLocation Loc) {
  auto It = State.Values.find(VD);
  if (It == State.Values.end()) {
    State.Values[VD] = OwnedBit;
    return;
  }
  // Overwriting a value that is still owned on SOME path without consuming
  // it first discards a non-erasable value implicitly (spec 4.1, 4.2.6).
  // Reinitialization of a consumed local is allowed (spec 4.3).
  if ((It->second & OwnedBit) && !TV.Info.Erasable) {
    reportOnce(kZeroUseNonErasable, Loc, VD,
               "assignment overwrites an owned non-erasable value on some "
               "path without consuming it first (spec 4.1, 4.2.6)");
  }
  // After the assignment every path owns the new value.
  It->second = OwnedBit;
}

//===----------------------------------------------------------------------===//
// Expression helpers
//===----------------------------------------------------------------------===//

const clang::VarDecl *OwnershipChecker::rootLocalOf(const clang::Expr *E) const {
  llvm::SmallPtrSet<const clang::VarDecl *, 4> Seen;
  return rootLocalOfImpl(E, Seen);
}

const clang::VarDecl *OwnershipChecker::rootLocalOfImpl(
    const clang::Expr *E,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &Seen) const {
  E = strip(E);
  if (!E)
    return nullptr;
  // Explicit casts obscure the access path (spec 5.2 conservatism).
  if (llvm::isa<clang::ExplicitCastExpr>(E))
    return nullptr;

  if (const auto *DRE = llvm::dyn_cast<clang::DeclRefExpr>(E)) {
    const auto *VD = llvm::dyn_cast<clang::VarDecl>(DRE->getDecl());
    if (!VD)
      return nullptr;
    // Resolve reference-typed locals through their initializer so that
    // `T& r = x; f(r, x)` denotes one object.
    if (VD->getType()->isReferenceType()) {
      if (const clang::Expr *Init = VD->getInit()) {
        if (Seen.insert(VD).second)
          return rootLocalOfImpl(Init, Seen);
      }
    }
    return VD;
  }
  if (const auto *ME = llvm::dyn_cast<clang::MemberExpr>(E))
    return rootLocalOfImpl(ME->getBase(), Seen);
  if (const auto *ASE = llvm::dyn_cast<clang::ArraySubscriptExpr>(E))
    return rootLocalOfImpl(ASE->getLHS(), Seen);
  if (const auto *UO = llvm::dyn_cast<clang::UnaryOperator>(E)) {
    if (UO->getOpcode() == clang::UO_Deref &&
        isApprovedUniquePtr(UO->getSubExpr()->getType(), Ctx))
      return rootLocalOfImpl(UO->getSubExpr(), Seen);
    return nullptr;
  }
  if (const auto *OC = llvm::dyn_cast<clang::CXXOperatorCallExpr>(E)) {
    if ((OC->getOperator() == clang::OO_Star ||
         OC->getOperator() == clang::OO_Subscript) &&
        OC->getNumArgs() >= 1)
      return rootLocalOfImpl(OC->getArg(0), Seen);
    return nullptr;
  }
  if (const auto *CE = llvm::dyn_cast<clang::CallExpr>(E)) {
    const clang::Expr *Arg = nullptr;
    if (isStdMove(CE, Arg))
      return rootLocalOfImpl(Arg, Seen);
    return nullptr; // other calls obscure the root
  }
  return nullptr;
}

bool OwnershipChecker::isStdMove(const clang::Expr *E,
                                 const clang::Expr *&Arg) const {
  E = strip(E);
  const auto *CE = llvm::dyn_cast_or_null<clang::CallExpr>(E);
  if (!CE || CE->getNumArgs() < 1)
    return false;
  const clang::FunctionDecl *FD = CE->getDirectCallee();
  // Qualified-name matching ignores inline namespaces (review finding 11:
  // libc++ places std::move in std::__1).
  if (!FD || !loomQualifiedNameEquals(FD, "std::move"))
    return false;
  Arg = CE->getArg(0);
  return true;
}

void OwnershipChecker::recordUse(const clang::Expr *E, OwnershipState &State,
                                 bool Consuming, clang::SourceLocation Loc) {
  if (!E)
    return;
  recordUseDecl(rootLocalOf(E), State, Consuming, Loc);
}

void OwnershipChecker::recordUseDecl(const clang::VarDecl *VD,
                                     OwnershipState &State, bool Consuming,
                                     clang::SourceLocation Loc) {
  if (!VD)
    return;
  const TrackedValue *TV = trackedValue(VD);
  if (!TV)
    return;
  auto It = State.Values.find(VD);
  if (It == State.Values.end())
    return; // lifetime not begun or already ended on all paths
  const unsigned Status = It->second;
  if (Status == 0)
    return;

  if (Consuming) {
    if (Status & ConsumedBit) {
      // Second owning use on SOME path.
      if (TV->Info.LinearOnly) {
        reportOnce(kLinearMultipleOwners, Loc, VD,
                   "second owning use of a linear-only value on some path; "
                   "implicit duplication of linear-only values is forbidden "
                   "(spec 4.1, 4.2.5)");
      } else {
        reportOnce(kUseAfterMove, Loc, VD,
                   "consuming use of an already-transferred value on some "
                   "path (spec 4.1, 4.3)");
      }
      auto FirstIt = FirstConsumeLoc.find(VD);
      if (FirstIt != FirstConsumeLoc.end() && FirstIt->second.isValid())
        reportNoteOnce(TV->Info.LinearOnly ? kLinearMultipleOwners
                                           : kUseAfterMove,
                       FirstIt->second, VD, "first consuming use here");
    }
    // Owned paths become Consumed; already-consumed paths stay Consumed.
    It->second = ConsumedBit;
    FirstConsumeLoc.try_emplace(VD, Loc);
    return;
  }

  // Non-consuming use (read/borrow): use-after-move on any consumed path.
  if (Status & ConsumedBit) {
    reportOnce(kUseAfterMove, Loc, VD,
               "use of consumed (moved-from) value on some path; a "
               "moved-from local MUST NOT be read (spec 4.3)");
    auto FirstIt = FirstConsumeLoc.find(VD);
    if (FirstIt != FirstConsumeLoc.end() && FirstIt->second.isValid())
      reportNoteOnce(kUseAfterMove, FirstIt->second, VD,
                     "first consuming use here");
  }
}

//===----------------------------------------------------------------------===//
// Diagnostics
//===----------------------------------------------------------------------===//

void OwnershipChecker::reportOnce(const char *Code,
                                  clang::SourceLocation PrimaryLoc,
                                  const clang::Decl *Anchor,
                                  const llvm::Twine &Message) {
  if (PrimaryLoc.isInvalid())
    return;
  const void *LocKey =
      reinterpret_cast<const void *>(static_cast<uintptr_t>(
          PrimaryLoc.getRawEncoding()));
  auto Key = std::make_tuple(LocKey, static_cast<const void *>(Anchor),
                             std::string(Code));
  if (!Reported.insert(Key).second)
    return;
  emitLoomError(Diags, PrimaryLoc, Code, Message);
}

void OwnershipChecker::reportNoteOnce(const char *Code,
                                      clang::SourceLocation SecondaryLoc,
                                      const clang::Decl *Anchor,
                                      const llvm::Twine &Message) {
  if (SecondaryLoc.isInvalid())
    return;
  const void *LocKey =
      reinterpret_cast<const void *>(static_cast<uintptr_t>(
          SecondaryLoc.getRawEncoding()));
  auto Key = std::make_tuple(LocKey, static_cast<const void *>(Anchor),
                             std::string(Code));
  if (!ReportedNotes.insert(Key).second)
    return;
  emitLoomNote(Diags, SecondaryLoc, Code, Message);
}

//===----------------------------------------------------------------------===//
// LibTooling entry point
//===----------------------------------------------------------------------===//

namespace {

class OwnershipASTConsumer : public clang::ASTConsumer {
public:
  OwnershipASTConsumer(clang::ASTContext &Ctx, clang::DiagnosticsEngine &Diags,
                       std::shared_ptr<EffectTokenRegistry> Tokens)
      : Tokens(std::move(Tokens)), Checker(Ctx, Diags, *this->Tokens) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override {
    Checker.TraverseDecl(Ctx.getTranslationUnitDecl());
  }

private:
  std::shared_ptr<EffectTokenRegistry> Tokens;
  OwnershipChecker Checker;
};

} // namespace

std::unique_ptr<clang::ASTConsumer> OwnershipFrontendAction::CreateASTConsumer(
    clang::CompilerInstance &CI, llvm::StringRef /*InFile*/) {
  if (!Tokens)
    Tokens = std::make_shared<EffectTokenRegistry>();
  return std::make_unique<OwnershipASTConsumer>(CI.getASTContext(),
                                                CI.getDiagnostics(), Tokens);
}

} // namespace ownership
} // namespace loom

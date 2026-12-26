//===- OwnershipChecker.h - Path-sensitive ownership checker ----*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202).
//
// Enforces the ownership invariant of docs/00_LANGUAGE_SPEC.md section 4.1:
//   "Every net-resident value MUST have exactly one owning use on every
//    execution path... ownership is path-sensitive. A static SSA use count
//    alone is not sufficient: each branch, loop iteration, phi input, and
//    early return must preserve the invariant dynamically."
//
// Method: per-function dataflow over the Clang CFG (clang/Analysis/CFG.h)
// with the possibilistic path-sensitive state from OwnershipState.h
// (status = bitmask of statuses possible on SOME path; joins OR the bits;
// violations are diagnosed at uses/scope-exits/returns on any path - see
// OwnershipState.h for why joins themselves are never diagnosed). The CFG
// is built with lifetime markers (BuildOptions::AddLifetime) and implicit
// destructor elements (AddImplicitDtors) so that scope exits are visible
// uniformly for every tracked local, including trivially-destructible
// aggregates and scalars (review finding 12: spec 4.3 applies to scalars).
//
// Tracked constructs (ticket T-202 scope):
//   - moves (std::move, move construction/assignment)        -> transfer
//   - copies (copy construction/assignment, by-value lvalue)  -> 4.2 rules
//   - scope exits (lifetime ends, implicit dtors, returns)   -> 4.4 erasure
//   - variant access (std::get, std::visit)                   -> borrows
//   - std::unique_ptr linearity                               -> 3.1/4.3
//   - loop-carried values and multi-return paths              -> fixpoint
//   - exclusive T& outputs defined on every normal return     -> 4.1/5.1
//
// FIX attempt 1 (T-205 findings): move-assign/copy-assign with a call RHS
// recurses into the RHS so consuming uses hidden inside call arguments
// (io = inet::io_print_char(std::move(io), ...)) are tracked before the LHS
// reinit decision (finding 2).
//
// Conservative-stance notes (deliberate, documented):
//   - Expressions whose root value cannot be identified (calls returning
//     references, explicit casts, template obscurity) are treated as
//     untracked; the alias checker rejects unidentifiable reference objects
//     at call sites (spec 5.2), so ownership stays conservative rather than
//     unsound here.
//   - Diagnostics are de-duplicated across fixpoint iterations by
//     (code, primary location, anchor decl).
//   - Functions defined in system headers are skipped: allowlisted library
//     bodies are the Opaque-Builtin Boundary of spec 2.1 (Lane A, T-201);
//     Lane B must not recursively diagnose host-library internals.
//   - Template patterns are skipped; instantiations are checked (spec 2.3).
//
// PD-1: pure interaction nets only; nothing here emits or relates to
// native-code regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_OWNERSHIP_OWNERSHIPCHECKER_H
#define LOOM_FRONTEND_OWNERSHIP_OWNERSHIPCHECKER_H

#include "OwnershipState.h"
#include "../TypeClassification.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Frontend/FrontendAction.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <memory>
#include <set>
#include <string>
#include <tuple>

namespace loom {
namespace ownership {

/// Set of AST nodes already handled by a consuming pattern, so the generic
/// recursion never processes them a second time.
using HandledSet = llvm::SmallPtrSetImpl<const clang::Stmt *>;

/// RecursiveASTVisitor driving the per-function path-sensitive ownership
/// analysis. Construct with the ASTContext, the DiagnosticsEngine, and the
/// effect-token registry shared with the rest of the frontend.
class OwnershipChecker
    : public clang::RecursiveASTVisitor<OwnershipChecker> {
public:
  OwnershipChecker(clang::ASTContext &Ctx, clang::DiagnosticsEngine &Diags,
                   const EffectTokenRegistry &Tokens)
      : Ctx(Ctx), Diags(Diags), Tokens(Tokens) {}

  /// Analyzes every user function definition in the translation unit.
  bool VisitFunctionDecl(clang::FunctionDecl *FD);

private:
  /// Per-value metadata collected before dataflow.
  struct TrackedValue {
    LoomTypeInfo Info;
    clang::SourceLocation DeclLoc;
  };

  void analyzeFunction(clang::FunctionDecl *FD);
  void collectTrackedLocals(clang::FunctionDecl *FD);
  void runDataflow(clang::FunctionDecl *FD, clang::CFG &TheCFG);
  void transferBlock(const clang::CFGBlock *Block, OwnershipState &State,
                     clang::FunctionDecl *FD);

  /// --- Cross-block guard (FIX attempt 1, T-205 finding 2 follow-up) ---
  /// A terminator's or root's subtree can span several CFG blocks (an
  /// if-branch's ReturnStmt lives in the branch block, not the condition
  /// block). Processing such foreign nodes in the current block's state
  /// corrupts path-sensitivity (e.g. consuming a local on ALL paths when
  /// only one path returns). Each AST node therefore has a "home block":
  /// the block that evaluates it. Recursion never crosses into a node whose
  /// home block differs from the block being transferred; foreign nodes are
  /// processed as roots of their own block or via their own block's
  /// terminator.
  void buildBlockMaps(clang::CFG &TheCFG);
  const clang::CFGBlock *homeBlock(const clang::Stmt *S);
  const clang::CFGBlock *firstElemBlock(const clang::Stmt *S);
  const clang::Stmt *parentStmt(const clang::Stmt *S);
  bool isRootOfBlock(const clang::Stmt *S, const clang::CFGBlock *B);

  /// Element statement node -> block that evaluates it.
  llvm::DenseMap<const clang::Stmt *, const clang::CFGBlock *> ElemBlock;
  /// Terminator statement node -> block it terminates.
  llvm::DenseMap<const clang::Stmt *, const clang::CFGBlock *> TermBlock;
  /// Memoized home block per node.
  llvm::DenseMap<const clang::Stmt *, const clang::CFGBlock *> HomeCache;
  /// Block currently being transferred (null outside transferBlock).
  const clang::CFGBlock *CurBlock = nullptr;

  void processStmt(const clang::Stmt *S, OwnershipState &State,
                   clang::FunctionDecl *FD, HandledSet &Handled);
  void processDeclStmt(const clang::DeclStmt *DS, OwnershipState &State,
                       clang::FunctionDecl *FD, HandledSet &Handled);
  void processCallExpr(const clang::CallExpr *CE, OwnershipState &State,
                       clang::FunctionDecl *FD, HandledSet &Handled);
  void processOperatorCall(const clang::CXXOperatorCallExpr *OC,
                           OwnershipState &State, clang::FunctionDecl *FD,
                           HandledSet &Handled);
  void processConstructExpr(const clang::CXXConstructExpr *CE,
                            OwnershipState &State, clang::FunctionDecl *FD,
                            HandledSet &Handled,
                            clang::SourceLocation ReportLoc =
                                clang::SourceLocation());
  void processAssignment(const clang::Stmt *S, const clang::Expr *LHS,
                         const clang::Expr *RHS, OwnershipState &State,
                         clang::FunctionDecl *FD, HandledSet &Handled);
  void processReturn(const clang::ReturnStmt *RS, OwnershipState &State,
                     clang::FunctionDecl *FD, HandledSet &Handled);
  void processScopeExit(const clang::VarDecl *VD, OwnershipState &State,
                        clang::SourceLocation Loc);
  void processLambdaExpr(const clang::LambdaExpr *LE, OwnershipState &State,
                         clang::FunctionDecl *FD, HandledSet &Handled);

  /// End-of-path checks shared by return terminators and fall-off-the-end
  /// exits: exclusive reference outputs must be defined, and owned
  /// non-erasable values must not reach the path end.
  void checkPathEnd(OwnershipState &State, clang::SourceLocation Loc);

  /// Assignment to a tracked value: reinitialization after a move is
  /// allowed (spec 4.3); overwriting an owned non-erasable value is not.
  void reinitOrOverwrite(const clang::VarDecl *VD, const TrackedValue &TV,
                         OwnershipState &State, clang::SourceLocation Loc);

  /// Root tracked value of an expression, looking through implicit casts,
  /// parens, member expressions, array subscripts, approved unique_ptr
  /// dereferences, reference-typed locals (via their initializer), and
  /// std::move. Returns nullptr when the root cannot be identified
  /// conservatively.
  const clang::VarDecl *rootLocalOf(const clang::Expr *E) const;
  const clang::VarDecl *
  rootLocalOfImpl(const clang::Expr *E,
                  llvm::SmallPtrSetImpl<const clang::VarDecl *> &Seen) const;

  /// True if E is a std::move(...) call; Arg receives the operand.
  bool isStdMove(const clang::Expr *E, const clang::Expr *&Arg) const;

  /// Records a use of the value rooted at E. Consuming uses transfer
  /// ownership; non-consuming uses are reads/borrows. Emits LOOM-OWN-001 /
  /// -002 / -008 on use-after-transfer per the code partition in
  /// OwnershipDiagnosticCodes.h.
  void recordUse(const clang::Expr *E, OwnershipState &State, bool Consuming,
                 clang::SourceLocation Loc);
  /// Same, for an already-resolved value declaration (e.g. lambda
  /// captures, which have no expression node).
  void recordUseDecl(const clang::VarDecl *VD, OwnershipState &State,
                     bool Consuming, clang::SourceLocation Loc);

  /// Emits a diagnostic once per (code, location, anchor) triple.
  void reportOnce(const char *Code, clang::SourceLocation PrimaryLoc,
                  const clang::Decl *Anchor, const llvm::Twine &Message);
  void reportNoteOnce(const char *Code, clang::SourceLocation SecondaryLoc,
                      const clang::Decl *Anchor, const llvm::Twine &Message);

  const TrackedValue *trackedValue(const clang::VarDecl *VD) const {
    auto It = Values.find(VD);
    return It == Values.end() ? nullptr : &It->second;
  }

  clang::ASTContext &Ctx;
  clang::DiagnosticsEngine &Diags;
  const EffectTokenRegistry &Tokens;

  /// Tracked values of the function currently being analyzed (locals and
  /// parameters). Cleared per function.
  llvm::DenseMap<const clang::VarDecl *, TrackedValue> Values;
  /// Exclusive (non-const lvalue reference) parameters of the current
  /// function; their outputs must be defined on every normal return path.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> ExclusiveRefParams;
  /// First consuming-use location per value, for secondary diagnostics.
  /// Approximate across paths (see .cpp notes).
  llvm::DenseMap<const clang::VarDecl *, clang::SourceLocation>
      FirstConsumeLoc;
  /// De-duplication of diagnostics across fixpoint iterations and functions.
  std::set<std::tuple<const void *, const void *, std::string>> Reported;
  std::set<std::tuple<const void *, const void *, std::string>> ReportedNotes;
};

/// LibTooling entry point: runs OwnershipChecker over a translation unit.
/// The driver (Lane C / consolidated ticket) instantiates this action with
/// the shared EffectTokenRegistry once the allowlist inventory exists.
class OwnershipFrontendAction : public clang::ASTFrontendAction {
public:
  explicit OwnershipFrontendAction(
      std::shared_ptr<EffectTokenRegistry> Tokens = nullptr)
      : Tokens(std::move(Tokens)) {}

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI,
                    llvm::StringRef InFile) override;

private:
  std::shared_ptr<EffectTokenRegistry> Tokens;
};

} // namespace ownership
} // namespace loom

#endif // LOOM_FRONTEND_OWNERSHIP_OWNERSHIPCHECKER_H

//===- AliasChecker.h - Call-site alias matrix checker ----------*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202).
//
// Enforces the alias matrix of docs/00_LANGUAGE_SPEC.md section 5.2 at every
// call site, comparing conservative access paths (AccessPath.h) for all
// reference arguments and member object expressions:
//
//   | Arguments                                              | Result |
//   |--------------------------------------------------------|--------|
//   | two exclusive refs, same/overlapping object            | Reject |
//   | exclusive + read-only ref, same/overlapping object     | Reject |
//   | two read-only refs, overlapping copyable objects       | Allow  |
//   | exclusive refs to proven-disjoint direct fields       | Allow  |
//   | whole object + any field, any exclusive participant    | Reject |
//   | array elements, distinct constant indices              | Allow  |
//   | array elements, dynamic indices without proof          | Reject |
//   | escaping / unidentifiable reference object             | Reject |
//
// Also enforces section 5.1 parameter mapping:
//   - read-only references (const T& params, const member function object
//     parameters) to linear-only types are rejected (LOOM-ALIAS-007);
//   - reference parameters may not escape through returns, fields,
//     captures, or globals (LOOM-ALIAS-008).
//
// Member object expressions participate as borrow participants: for a
// non-const member function the object expression is an exclusive borrow,
// for a const member function a read-only borrow (spec 5.1), and the same
// overlap rules apply to it as to reference arguments.
//
// Conservative stance: Unknown path relations reject whenever any
// participant is exclusive, and reject unidentifiable objects outright
// (spec 5.2 rows 7-8). Two read-only participants with identical/overlapping
// paths are allowed only when both referred types are copyable.
//
// FIX attempt 1 (review findings 4/9, T-205): diagnostic codes follow Lane
// D's reconciled LOOM-<CAT>-NNN catalog (ALIAS-004/005 swapped to match;
// read-only-ref and escape codes moved to REF-005/006/007); the
// primary/secondary location convention is PRIMARY at the EARLIER
// participant, SECONDARY at the later one (Lane D manifest); the escape
// scanner no longer aborts traversal at the first lambda (TraverseLambda-
// Expr override).
//
// Calls located in system headers are skipped (Opaque-Builtin Boundary,
// spec 2.1 - Lane A owns library-body treatment).
//
// PD-1: pure interaction nets only.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_ALIAS_ALIASCHECKER_H
#define LOOM_FRONTEND_ALIAS_ALIASCHECKER_H

#include "AccessPath.h"
#include "../TypeClassification.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Frontend/FrontendAction.h"
#include "llvm/ADT/SmallVector.h"

#include <memory>
#include <set>
#include <string>
#include <tuple>

namespace loom {
namespace aliasing {

/// RecursiveASTVisitor enforcing the spec 5.2 alias matrix and the spec 5.1
/// reference-parameter rules.
class AliasChecker : public clang::RecursiveASTVisitor<AliasChecker> {
public:
  AliasChecker(clang::ASTContext &Ctx, clang::DiagnosticsEngine &Diags,
               const EffectTokenRegistry &Tokens)
      : Ctx(Ctx), Diags(Diags), Tokens(Tokens) {}

  /// Call-site matrix check for every call in user code.
  bool VisitCallExpr(clang::CallExpr *CE);

  /// Declaration-level checks: read-only reference parameters and const
  /// member functions on linear-only types (spec 5.1).
  bool VisitParmVarDecl(clang::ParmVarDecl *PVD);
  bool VisitCXXMethodDecl(clang::CXXMethodDecl *MD);

  /// Escape check for reference parameters of each user function.
  bool VisitFunctionDecl(clang::FunctionDecl *FD);

private:
  /// One borrow participant at a call site: a reference argument or the
  /// member object expression.
  struct BorrowParticipant {
    AccessPath Path;
    bool Exclusive = false;
    clang::QualType ReferredType;
    clang::SourceLocation Loc;
    const clang::Expr *ArgExpr = nullptr;
  };

  void checkCallSite(const clang::CallExpr *CE);
  void checkPair(const BorrowParticipant &A, const BorrowParticipant &B);
  void checkEscapes(clang::FunctionDecl *FD);

  void reportOnce(const char *Code, clang::SourceLocation PrimaryLoc,
                  const clang::Decl *Anchor, const llvm::Twine &Message);
  void reportNoteOnce(const char *Code, clang::SourceLocation SecondaryLoc,
                      const clang::Decl *Anchor, const llvm::Twine &Message);

  clang::ASTContext &Ctx;
  clang::DiagnosticsEngine &Diags;
  const EffectTokenRegistry &Tokens;

  std::set<std::tuple<const void *, const void *, std::string>> Reported;
  std::set<std::tuple<const void *, const void *, std::string>> ReportedNotes;
};

/// LibTooling entry point: runs AliasChecker over a translation unit.
class AliasFrontendAction : public clang::ASTFrontendAction {
public:
  explicit AliasFrontendAction(
      std::shared_ptr<EffectTokenRegistry> Tokens = nullptr)
      : Tokens(std::move(Tokens)) {}

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI,
                    llvm::StringRef InFile) override;

private:
  std::shared_ptr<EffectTokenRegistry> Tokens;
};

} // namespace aliasing
} // namespace loom

#endif // LOOM_FRONTEND_ALIAS_ALIASCHECKER_H

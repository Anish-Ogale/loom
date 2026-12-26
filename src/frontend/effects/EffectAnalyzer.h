#ifndef LOOM_FRONTEND_EFFECTS_EFFECTANALYZER_H
#define LOOM_FRONTEND_EFFECTS_EFFECTANALYZER_H

// Loom Phase 1 — Lane A (T-201): bottom-up effect analysis.
// Fix attempt 1 (2026-12-25) — addresses phase1-lanes-review.md findings
// 6, 7, 13, 16 and the user decisions of 2026-12-25.
//
// Computes pure / read-only / unknown / effectful summaries for every user
// function in the translation unit, bottom-up from function bodies and
// callee summaries (docs/00_LANGUAGE_SPEC.md §6.2, docs/01_ARCHITECTURE.md
// §4.1). Unknown callees are NOT pure: a call to a callee with no recorded
// summary joins `Unknown` into the caller, and `Unknown` never joins down to
// `Pure`.
//
// I/O contract (spec §6.3): observable I/O is available only through
// approved intrinsics, and each such intrinsic carries an explicit linear
// effect token. The IntrinsicRegistry comes PRE-WIRED to Lane C's delivered
// inventory (include/inet/intrinsics.hpp): the effect-token type
// `inet::IoToken` (intrinsics.hpp:73) and the seven approved operations
// inet::io_start / io_print_char / io_print_byte / io_flush / io_read_byte /
// io_read_char / io_finish. Calls that pass an effect token to a callee that
// is not a registered intrinsic (and not a std::move ownership transfer) are
// diagnosed LOOM-EFF-002 with a secondary note at the callee parameter;
// calls to a registered token-requiring intrinsic without a token are
// diagnosed LOOM-EFF-002 as well. Optionally
// (setRejectUnapprovedExternalCalls) calls to external functions that are
// neither user-defined in this TU, nor registered intrinsics, nor
// allowlisted operations (via the external summary provider) are diagnosed
// LOOM-EFF-003.
//
// Diagnostic rendering (fix attempt 1, review finding 6): "[LOOM-CAT-NNN]
// message" via the same "%0" custom-diagnostic mechanism as Lane B's
// LoomDiagnostic.h, aligned with tests/frontend_reject/README.md.
//
// Integration contract with ../opaque/ (fix attempt 1, review finding 7 —
// the seam is now CONNECTED): the opaque module provides
//   loom::frontend::opaque::makeEffectSummaryProvider(Allowlist)
// which returns exactly this analyzer's ExternalSummaryProvider type, wired
// to the OD-3 allowlist purity metadata. Driver wiring:
//   EffectAnalyzer Analyzer(Ctx, Registry);
//   Analyzer.setExternalSummaryProvider(
//       opaque::makeEffectSummaryProvider(Allowlist));
// so allowlisted std::/inet:: operations contribute their recorded purity
// (e.g. std::move, std::visit, inet::make_branch → Pure; inet::io_* →
// Effectful) instead of Unknown.
//
// Loom public headers (inet/*.hpp) are OPAQUE (OD-3): the function
// collector prunes system headers, the canonical Loom public-header
// directory (isInLoomPublicHeader, closeout T-304), and — inside namespace
// std/inet only — implicit instantiations, their members, and implicit
// decls, so Lane C's header implementation details never contribute
// summaries or diagnostics. Namespace membership alone prunes nothing:
// user-file declarations in namespace std/inet are collected as user code
// (the opaque lane diagnoses them LOOM-STD-012). A user file merely named
// inet/tree.hpp is fully collected.
//
// Single entry-token rule (spec §6.3 item 3, closeout T-304): inet::io_start()
// creates the entry token of the effect chain; a second EVALUATED call in the
// SAME function body, or any evaluated call inside a loop body, is diagnosed
// LOOM-EFF-005. Unevaluated mentions (noexcept operator, decltype,
// sizeof/alignof operands, requires-expressions) create no token and are
// not counted. The rule is
// per-function (distinct functions may each create their own entry token);
// dynamic single-IO-root enforcement across calls is deferred to Phase 2/3
// verification.
//
// PD-1 constraint: pure interaction nets only; no extrinsics, no native-code
// regions, no runtime_ffi, no outlining.
//
// Build integration is deferred to the consolidated CMakeLists.txt ticket.

#include "EffectSummary.h"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/ASTContext.h>
#include <clang/Frontend/FrontendAction.h>
#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/raw_ostream.h>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace loom {
namespace frontend {
namespace effects {

/// Stable diagnostic codes (spec §8.1), aligned with the proposed catalog in
/// tests/frontend_reject/README.md. Rendered as "[LOOM-CAT-NNN] message".
namespace diag {
constexpr char EffectTokenContract[] = "LOOM-EFF-002"; // token used outside its intrinsic contract
constexpr char UnapprovedExternalCall[] = "LOOM-EFF-003"; // side effect not via an approved intrinsic
constexpr char AnalysisDidNotConverge[] = "LOOM-EFF-004"; // (ext) fixpoint cap reached
constexpr char MultipleIoStart[] = "LOOM-EFF-005"; // multiple/loop io_start entry tokens (T-304)
} // namespace diag

/// Recorded contract of an approved intrinsic (spec §7: signature, purity,
/// ownership and ordering contracts are recorded per operation).
struct IntrinsicContract {
  EffectSummary Summary = EffectSummary::Effectful;
  /// True for I/O intrinsics: the call must thread an explicit linear effect
  /// token (spec §6.3). Satisfiable by a token-typed argument or return.
  bool RequiresEffectToken = false;
};

/// Registry of approved intrinsics and effect-token types.
///
/// The default constructor pre-wires Lane C's delivered inventory from
/// include/inet/intrinsics.hpp (fix attempt 1, review finding 7): the
/// effect-token type inet::IoToken and the seven approved I/O operations
/// with their contracts. The driver may extend it with registerIntrinsic /
/// registerEffectTokenType as the spec §7 inventory grows.
class IntrinsicRegistry {
public:
  IntrinsicRegistry();

  void registerIntrinsic(std::string QualifiedName, IntrinsicContract C) {
    Intrinsics.emplace_back(std::move(QualifiedName), C);
  }
  void registerEffectTokenType(std::string QualifiedTypeName) {
    EffectTokenTypeNames.push_back(std::move(QualifiedTypeName));
  }

  const IntrinsicContract *findIntrinsic(llvm::StringRef QualifiedName) const {
    for (const auto &Entry : Intrinsics)
      if (Entry.first == QualifiedName)
        return &Entry.second;
    return nullptr;
  }

  /// True if QT (desugared, references stripped by the caller) is a
  /// registered linear effect-token type.
  bool isEffectTokenType(clang::QualType QT) const;

  /// True if RD is a registered effect-token record type. Used to exempt
  /// the token type's own special members (move construction/assignment) from
  /// the LOOM-EFF-002 contract check: they are the native expression of
  /// linearity (include/inet/intrinsics.hpp contract), not a token flow into
  /// a non-approved function.
  bool isEffectTokenRecord(const clang::RecordDecl *RD) const;

private:
  std::vector<std::pair<std::string, IntrinsicContract>> Intrinsics;
  std::vector<std::string> EffectTokenTypeNames;
};

/// Bottom-up effect analyzer over one translation unit.
class EffectAnalyzer {
public:
  /// Optional provider for callee summaries outside this TU's user code —
  /// in practice opaque::makeEffectSummaryProvider(Allowlist), wiring the
  /// OD-3 allowlist purity metadata (fix attempt 1: seam connected).
  using ExternalSummaryProvider =
      std::function<std::optional<EffectSummary>(const clang::FunctionDecl *)>;

  EffectAnalyzer(clang::ASTContext &Ctx, IntrinsicRegistry &Registry)
      : Ctx(Ctx), Registry(Registry) {}

  void setExternalSummaryProvider(ExternalSummaryProvider P) {
    Provider = std::move(P);
  }
  void setRejectUnapprovedExternalCalls(bool Reject) {
    RejectUnapprovedExternalCalls = Reject;
  }

  /// Collects user functions and computes summaries to a fixpoint.
  void run();

  const EffectSummaryTable &summaries() const { return Table; }

private:
  friend class EffectBodyScanner;

  clang::ASTContext &Ctx;
  IntrinsicRegistry &Registry;
  ExternalSummaryProvider Provider;
  bool RejectUnapprovedExternalCalls = false;
  bool EmitDiagnostics = false;

  EffectSummaryTable Table;
  llvm::DenseMap<const clang::FunctionDecl *, EffectSummary> Current;
  std::vector<const clang::FunctionDecl *> Functions;

  void collectFunctions();
  EffectSummary analyzeBody(const clang::FunctionDecl *FD);
  void report(clang::SourceLocation Loc, llvm::StringRef Code,
              const std::string &Message);
  void reportNote(clang::SourceLocation Loc, llvm::StringRef Code,
                  const std::string &Message);
};

/// ASTConsumer running the analysis and exposing the resulting side table.
///
/// Fix attempt 1 (review finding 16): NO output is produced by default.
/// Summary lines ("loom-effect-summary: <name> <summary>") are printed only
/// when a stream is explicitly configured with setSummaryOutput().
class EffectAnalysisConsumer : public clang::ASTConsumer {
public:
  explicit EffectAnalysisConsumer(IntrinsicRegistry Registry =
                                      IntrinsicRegistry())
      : Registry(std::move(Registry)) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override;

  const EffectSummaryTable &summaries() const { return Table; }

  /// Configures the summary report stream. Default nullptr: no output.
  void setSummaryOutput(llvm::raw_ostream *OS) { SummaryOS = OS; }

private:
  IntrinsicRegistry Registry;
  EffectSummaryTable Table;
  llvm::raw_ostream *SummaryOS = nullptr; // nullptr -> no output (default)
};

/// Frontend action for clang::tooling::newFrontendActionFactory.
class EffectAnalysisAction : public clang::ASTFrontendAction {
public:
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI,
                    llvm::StringRef InputFile) override;
};

} // namespace effects
} // namespace frontend
} // namespace loom

#endif // LOOM_FRONTEND_EFFECTS_EFFECTANALYZER_H

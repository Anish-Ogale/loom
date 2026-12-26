//===- MetadataBuilder.h - Clang AST -> metadata side table hook -*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203). LibTooling side of the frontend
// metadata hook required by docs/01_ARCHITECTURE.md section 4.2: walks the
// semantic AST before LLVM code generation and records source locations,
// original reference interfaces, type classes, and effect summaries into the
// SideTable, so Phase 2 (RefToWirePair, LinearizeSSA) can reconstruct the
// original contract even after curated -O3 removes references through
// inlining or scalar replacement.
//
// Two injection seams keep this hook from hard-coding decisions owned by
// other tickets:
//
//   - ClassifyFn     : type classification. PRODUCTION WIRING REQUIRED — the
//                      consolidated driver must inject the single shared
//                      frontend classifier. Current reference implementation:
//                      the shared src/frontend/TypeClassification.h (hoisted by T-301a)
//                      (T-202), which the consolidated ticket hoists to a
//                      shared src/frontend/ location once Lane B's
//                      template-argument (Pack) fix lands — their classifier
//                      currently aborts on instantiated std::variant
//                      (review finding 1), so it is NOT yet wired here.
//                      Until a classifier is injected, MetadataConsumer falls
//                      back to a conservative all-Unsupported classifier
//                      (safe: Phase 2 rejects rather than mis-lowers; do not
//                      ship that fallback as the production configuration).
//                      This directory intentionally contains NO classifier of
//                      its own (a previous provisional copy was removed on
//                      review — it diverged from Lane B's reference).
//   - EffectOracleFn : callee purity/effect metadata, keyed by the callee
//                      FunctionDecl. Wire it to Lane A's (T-201) OD-3
//                      allowlist purity metadata with
//                      makeAllowlistEffectOracle() from AllowlistEffectOracle.h
//                      (follows the ExternalSummaryProvider integration
//                      contract documented in ../effects/EffectAnalyzer.h).
//                      The built-in default (defaultEffectOracle) is
//                      deliberately conservative: approved inet::io_*
//                      intrinsics are Effectful; every unresolved callee is
//                      Unknown, because missing summaries are NOT proof of
//                      purity (spec section 6.2).
//
// PD-1 note: pure interaction nets only. Nothing here relates to native-code
// regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_METADATA_METADATABUILDER_H
#define LOOM_FRONTEND_METADATA_METADATABUILDER_H

#include "SideTable.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/Frontend/FrontendAction.h"
#include "llvm/ADT/StringRef.h"

#include <functional>
#include <memory>
#include <string>

namespace loom::metadata {

/// Classifier seam (see banner). Maps a Clang type to its side-table
/// classification. In production this is the single shared frontend
/// classifier (Lane B's TypeClassification, post-hoist); see banner.
using ClassifyFn = std::function<TypeInfo(clang::QualType)>;

/// Effect oracle seam (see banner). Maps a callee FunctionDecl to the
/// summary contribution of calling it. Wire to Lane A's allowlist purity
/// metadata via makeAllowlistEffectOracle() (AllowlistEffectOracle.h).
using EffectOracleFn =
    std::function<EffectSummary(const clang::FunctionDecl *Callee)>;

/// Conservative default oracle: approved inet::io_* intrinsics (the current
/// inventory in include/inet/intrinsics.hpp) are Effectful; every unresolved
/// callee is Unknown.
EffectOracleFn defaultEffectOracle();

/// Builds the side table for one translation unit.
class MetadataBuilder {
public:
  MetadataBuilder(clang::ASTContext &Ctx, ClassifyFn Classify,
                  EffectOracleFn Oracle);

  void build(const clang::TranslationUnitDecl &TU);

  const SideTable &table() const { return Table_; }

private:
  /// Records the original interface of a parameter or return type: the
  /// reference kind and the classification of the referred-to type (for
  /// references) or of the value type itself.
  void fillInterface(clang::QualType QT, RefKind &Kind, TypeInfo &Info);

  clang::ASTContext &Ctx_;
  ClassifyFn Classify_;
  EffectOracleFn Oracle_;
  SideTable Table_;
};

/// ASTConsumer plug-in: builds the table in HandleTranslationUnit. When Out
/// is non-null the finished table is also copied there (driver hand-off).
class MetadataConsumer : public clang::ASTConsumer {
public:
  MetadataConsumer(ClassifyFn Classify = {}, EffectOracleFn Oracle = {},
                   SideTable *Out = nullptr);

  void HandleTranslationUnit(clang::ASTContext &Ctx) override;

  const SideTable &table() const { return Table_; }

private:
  ClassifyFn Classify_;
  EffectOracleFn Oracle_;
  SideTable *Out_;
  SideTable Table_;
};

/// FrontendAction plug-in for ClangTool-based drivers (src/driver/ is owned
/// by the consolidated ticket): construct with the destination table, run the
/// action over the translation unit, then serialize the table next to the
/// output artifacts.
class MetadataFrontendAction : public clang::ASTFrontendAction {
public:
  explicit MetadataFrontendAction(SideTable &Out, ClassifyFn Classify = {},
                                  EffectOracleFn Oracle = {});

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &CI, llvm::StringRef InFile) override;

private:
  SideTable &Out_;
  ClassifyFn Classify_;
  EffectOracleFn Oracle_;
};

} // namespace loom::metadata

#endif // LOOM_FRONTEND_METADATA_METADATABUILDER_H

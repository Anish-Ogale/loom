//===- loom_driver.cpp - Loom consolidated frontend driver -----------------===//
//
// Loom Phase 1, consolidated integration ticket T-301a (2026-12-25).
// Production driver wiring ALL Phase 1 lanes' checker code into one binary.
// Adapted from the verifier-executed T-205 all-lanes driver
// (artifacts/phase-1/T-205-verify/src/driver_all.cpp), which ran the full
// 96-file corpus x 6 lanes with 0 crashes; the lane wiring below is
// identical to that executed configuration.
//
// Usage:
//   ./loom-driver <lane> <file> [relaxed]
//
// Lanes:
//   subset     Lane A (T-201) SubsetCheckAction          (delivered default)
//   opaque     Lane A (T-201) OpaqueBoundaryAction       (delivered default)
//   effects    Lane A (T-201) EffectAnalyzer, wired with the shared
//              allowlist-backed ExternalSummaryProvider
//              (makeExternalSummaryProvider(makeAllowlistEffectOracle(...)))
//   effects-default  delivered default EffectAnalysisAction (parity reference)
//   ownership  Lane B (T-202) OwnershipFrontendAction, EffectTokenRegistry
//              with inet::IoToken pre-registered
//   alias      Lane B (T-202) AliasFrontendAction, same registry
//   metadata   Lane C (T-203) MetadataBuilder with the driver-injected
//              shared classifier (the hoisted src/frontend/TypeClassification.h,
//              T-301a) and the shared allowlist-backed EffectOracleFn — the
//              production wiring MetadataBuilder.h requires
//
// One OpaqueAllowlist (default Phase 1 inventory) and one oracle feed BOTH
// the effects lane and the metadata lane, per AllowlistEffectOracle.h's
// consolidated-driver contract.
//
// Tool args: the mandated driver flags (-std=c++20 -fno-exceptions -fno-rtti
// -ffp-contract=off, spec §2.1/§2.5) plus the known-good include set. The Loom public-header
// directory comes from the LOOM_INCLUDE_DIR compile definition (set by
// CMakeLists.txt); it is passed as -I (NOT -isystem) per the T-301a decision
// record — see artifacts/phase-1/T-301a/ISYSTEM-DIFF.md for the measured
// -I vs -isystem diagnostic diff. With "relaxed" the two -fno-* flags are
// dropped (informational secondary run for acceptable_native_rejection tests).
//
// Exit contract: prints "@@RC <tool-run-return>@@" on stdout and exits 0 when
// the lane completed (diagnostics are data, not process failure). If the lane
// crashes, the process dies by signal before @@RC is printed — the corpus
// runner detects that as a crash.

#include "alias/AliasChecker.h"
#include "effects/EffectAnalyzer.h"
#include "metadata/AllowlistEffectOracle.h"
#include "metadata/MetadataBuilder.h"
#include "metadata/SideTable.h"
#include "opaque/OpaqueAllowlist.h"
#include "opaque/OpaqueBoundaryChecker.h"
#include "ownership/OwnershipChecker.h"
#include "TypeClassification.h" // hoisted shared classifier (T-301a)
#include "subset/SubsetChecker.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Tooling/CompilationDatabase.h"
#include "clang/Tooling/Tooling.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifndef LOOM_INCLUDE_DIR
#define LOOM_INCLUDE_DIR "include"
#endif

namespace {

std::vector<std::string> toolArgs(bool Relaxed) {
  std::vector<std::string> Args = {"-std=c++20"};
  // spec §2.5 (Stage A 2026-12-28): float contraction is off in every mode so
  // no llvm.fmuladd is formed; explicit std::fma remains cleanly rejected.
  Args.push_back("-ffp-contract=off");
  if (!Relaxed) {
    Args.push_back("-fno-exceptions");
    Args.push_back("-fno-rtti");
  }
  const std::string LoomInclude = std::string("-I") + LOOM_INCLUDE_DIR;
  const char *Rest[] = {"-resource-dir=/usr/lib/clang/23",
                        "-isystem", "/usr/include/c++/16",
                        "-isystem", "/usr/include/c++/16/x86_64-pc-linux-gnu",
                        "-isystem", "/usr/include/c++/16/backward",
                        "-isystem", "/usr/local/include",
                        "-isystem", "/usr/include"};
  // T-301a decision-record experiment: LOOM_INET_ISYSTEM=1 passes the Loom
  // public-header directory as -isystem instead of -I, to measure the
  // diagnostic diff (artifacts/phase-1/T-301a/ISYSTEM-DIFF.md). Default
  // (unset) is -I per the approved decision; host stdlib is always -isystem.
  if (std::getenv("LOOM_INET_ISYSTEM")) {
    Args.push_back("-isystem");
    Args.push_back(LOOM_INCLUDE_DIR);
  } else {
    Args.push_back(LoomInclude);
  }
  for (const char *S : Rest)
    Args.emplace_back(S);
  return Args;
}

int runAction(clang::tooling::FrontendActionFactory *Factory, const char *File,
              bool Relaxed) {
  auto DB = std::make_unique<clang::tooling::FixedCompilationDatabase>(
      ".", toolArgs(Relaxed));
  clang::tooling::ClangTool Tool(*DB, {File});
  return Tool.run(Factory);
}

//===----------------------------------------------------------------------===//
// Simple delivered-default actions
//===----------------------------------------------------------------------===//

template <typename ActionT>
class SimpleFactory : public clang::tooling::FrontendActionFactory {
public:
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<ActionT>();
  }
};

//===----------------------------------------------------------------------===//
// Lane B actions with the T-202 driver registry configuration
//===----------------------------------------------------------------------===//

class OwnershipFactory : public clang::tooling::FrontendActionFactory {
public:
  explicit OwnershipFactory(std::shared_ptr<loom::EffectTokenRegistry> Tokens)
      : Tokens_(std::move(Tokens)) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<loom::ownership::OwnershipFrontendAction>(Tokens_);
  }

private:
  std::shared_ptr<loom::EffectTokenRegistry> Tokens_;
};

class AliasFactory : public clang::tooling::FrontendActionFactory {
public:
  explicit AliasFactory(std::shared_ptr<loom::EffectTokenRegistry> Tokens)
      : Tokens_(std::move(Tokens)) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<loom::aliasing::AliasFrontendAction>(Tokens_);
  }

private:
  std::shared_ptr<loom::EffectTokenRegistry> Tokens_;
};

//===----------------------------------------------------------------------===//
// Lane A effects, wired with the shared allowlist-backed provider
//===----------------------------------------------------------------------===//

class WiredEffectConsumer : public clang::ASTConsumer {
public:
  WiredEffectConsumer(
      loom::frontend::effects::IntrinsicRegistry Registry,
      loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider)
      : Registry_(std::move(Registry)), Provider_(std::move(Provider)) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override {
    loom::frontend::effects::EffectAnalyzer Analyzer(Ctx, Registry_);
    if (Provider_)
      Analyzer.setExternalSummaryProvider(Provider_);
    // T-302 R2-8f: LOOM-EFF-003 enabled by default in the consolidated
    // driver — the full-corpus A/B run (artifacts/phase-1/T-302/logs/
    // 05-corpus-eff003.log) showed zero regressions with it enabled
    // (67 PASS / 3 PASS-NATIVE / 0 FAIL negative, 25/25 positive, 0 crashes).
    // LOOM_EFF003=0 restores the delivered-default opt-in behavior.
    if (!std::getenv("LOOM_EFF003") || std::string(std::getenv("LOOM_EFF003")) != "0")
      Analyzer.setRejectUnapprovedExternalCalls(true);
    Analyzer.run();
    unsigned N = 0;
    for (const auto &Entry : Analyzer.summaries()) {
      (void)Entry;
      ++N;
    }
    // Print from inside the consumer: the action/consumer are destroyed when
    // the tool run ends, so evidence must be emitted here, not read back
    // through a dangling pointer afterwards.
    std::printf("@@SUMMARIES %u@@\n", N);
    std::fflush(stdout);
  }

private:
  loom::frontend::effects::IntrinsicRegistry Registry_;
  loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider_;
};

class WiredEffectAction : public clang::ASTFrontendAction {
public:
  WiredEffectAction(
      loom::frontend::effects::IntrinsicRegistry Registry,
      loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider)
      : Registry_(std::move(Registry)), Provider_(std::move(Provider)) {}

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &, llvm::StringRef) override {
    return std::make_unique<WiredEffectConsumer>(Registry_, Provider_);
  }

private:
  loom::frontend::effects::IntrinsicRegistry Registry_;
  loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider_;
};

class WiredEffectFactory : public clang::tooling::FrontendActionFactory {
public:
  WiredEffectFactory(
      loom::frontend::effects::IntrinsicRegistry Registry,
      loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider)
      : Registry_(std::move(Registry)), Provider_(std::move(Provider)) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<WiredEffectAction>(Registry_, Provider_);
  }

private:
  loom::frontend::effects::IntrinsicRegistry Registry_;
  loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider Provider_;
};

//===----------------------------------------------------------------------===//
// Lane C metadata, wired with the shared hoisted classifier + shared oracle
//===----------------------------------------------------------------------===//

loom::metadata::TypeInfo adaptClassification(const loom::LoomTypeInfo &Info,
                                             clang::QualType QT,
                                             clang::ASTContext &Ctx) {
  loom::metadata::TypeInfo T;
  switch (Info.Class) {
  case loom::LoomTypeClass::Scalar:
    T.Class = loom::metadata::TypeClass::Scalar;
    break;
  case loom::LoomTypeClass::Aggregate:
    T.Class = loom::metadata::TypeClass::Aggregate;
    break;
  case loom::LoomTypeClass::Array:
    T.Class = loom::metadata::TypeClass::Array;
    break;
  case loom::LoomTypeClass::Variant:
    T.Class = loom::metadata::TypeClass::Variant;
    break;
  case loom::LoomTypeClass::UniquePtr:
    T.Class = loom::metadata::TypeClass::UniquePtr;
    break;
  case loom::LoomTypeClass::EffectToken:
    T.Class = loom::metadata::TypeClass::EffectToken;
    break;
  case loom::LoomTypeClass::Unsupported:
    T.Class = loom::metadata::TypeClass::Unsupported;
    break;
  }
  T.Copyable = Info.Copyable;
  T.LinearOnly = Info.LinearOnly;
  T.Erasable = Info.Erasable;
  T.NetResident = Info.NetResident;
  clang::PrintingPolicy Policy(Ctx.getLangOpts());
  T.Spelling = QT.getAsString(Policy);
  return T;
}

class WiredMetadataConsumer : public clang::ASTConsumer {
public:
  WiredMetadataConsumer(loom::metadata::SideTable &Out,
                        const loom::frontend::opaque::OpaqueAllowlist &Allowlist,
                        std::shared_ptr<loom::EffectTokenRegistry> Tokens)
      : Out_(Out), Allowlist_(Allowlist), Tokens_(std::move(Tokens)) {}

  void HandleTranslationUnit(clang::ASTContext &Ctx) override {
    loom::metadata::ClassifyFn Classify =
        [&Ctx, this](clang::QualType QT) -> loom::metadata::TypeInfo {
      loom::LoomTypeInfo Info = loom::classifyLoomType(QT, Ctx, *Tokens_);
      return adaptClassification(Info, QT, Ctx);
    };
    loom::metadata::EffectOracleFn Oracle =
        loom::metadata::makeAllowlistEffectOracle(Allowlist_);
    loom::metadata::MetadataBuilder Builder(Ctx, std::move(Classify),
                                            std::move(Oracle));
    Builder.build(*Ctx.getTranslationUnitDecl());
    Out_ = Builder.table();
  }

private:
  loom::metadata::SideTable &Out_;
  const loom::frontend::opaque::OpaqueAllowlist &Allowlist_;
  std::shared_ptr<loom::EffectTokenRegistry> Tokens_;
};

class WiredMetadataAction : public clang::ASTFrontendAction {
public:
  WiredMetadataAction(loom::metadata::SideTable &Out,
                      const loom::frontend::opaque::OpaqueAllowlist &Allowlist,
                      std::shared_ptr<loom::EffectTokenRegistry> Tokens)
      : Out_(Out), Allowlist_(Allowlist), Tokens_(std::move(Tokens)) {}

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &, llvm::StringRef) override {
    return std::make_unique<WiredMetadataConsumer>(Out_, Allowlist_, Tokens_);
  }

private:
  loom::metadata::SideTable &Out_;
  const loom::frontend::opaque::OpaqueAllowlist &Allowlist_;
  std::shared_ptr<loom::EffectTokenRegistry> Tokens_;
};

class WiredMetadataFactory : public clang::tooling::FrontendActionFactory {
public:
  WiredMetadataFactory(loom::metadata::SideTable &Out,
                       const loom::frontend::opaque::OpaqueAllowlist &Allowlist,
                       std::shared_ptr<loom::EffectTokenRegistry> Tokens)
      : Out_(Out), Allowlist_(Allowlist), Tokens_(std::move(Tokens)) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<WiredMetadataAction>(Out_, Allowlist_, Tokens_);
  }

private:
  loom::metadata::SideTable &Out_;
  const loom::frontend::opaque::OpaqueAllowlist &Allowlist_;
  std::shared_ptr<loom::EffectTokenRegistry> Tokens_;
};

} // namespace

int main(int argc, const char **argv) {
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage: %s <subset|opaque|effects|effects-default|ownership|"
                 "alias|metadata> <file> [relaxed]\n",
                 argv[0]);
    return 2;
  }
  const char *Lane = argv[1];
  const char *File = argv[2];
  const bool Relaxed = argc > 3 && std::strcmp(argv[3], "relaxed") == 0;

  std::printf("@@LANE %s@@\n", Lane);
  std::printf("@@FILE %s@@\n", File);
  std::printf("@@FLAGS %s@@\n", Relaxed ? "relaxed" : "mandated");
  std::fflush(stdout);

  // Shared wiring state (consolidated-driver configuration): one allowlist,
  // one oracle feeding both the effects lane and the metadata lane, one
  // effect-token registry for the Lane B actions.
  loom::frontend::opaque::OpaqueAllowlist Allowlist;
  loom::metadata::EffectOracleFn SharedOracle =
      loom::metadata::makeAllowlistEffectOracle(Allowlist);
  auto Tokens = std::make_shared<loom::EffectTokenRegistry>();
  Tokens->registerEffectToken("inet::IoToken");

  int RC = 0;
  if (std::strcmp(Lane, "subset") == 0) {
    SimpleFactory<loom::frontend::subset::SubsetCheckAction> F;
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "opaque") == 0) {
    SimpleFactory<loom::frontend::opaque::OpaqueBoundaryAction> F;
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "effects") == 0) {
    loom::frontend::effects::IntrinsicRegistry Registry; // pre-wired inet inventory
    auto Provider = loom::metadata::makeExternalSummaryProvider(SharedOracle);
    WiredEffectFactory F(std::move(Registry), std::move(Provider));
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "effects-default") == 0) {
    // Delivered default action (no provider wiring) — parity reference for
    // the wired effects lane.
    SimpleFactory<loom::frontend::effects::EffectAnalysisAction> F;
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "ownership") == 0) {
    OwnershipFactory F(Tokens);
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "alias") == 0) {
    AliasFactory F(Tokens);
    RC = runAction(&F, File, Relaxed);
  } else if (std::strcmp(Lane, "metadata") == 0) {
    loom::metadata::SideTable Table;
    WiredMetadataFactory F(Table, Allowlist, Tokens);
    RC = runAction(&F, File, Relaxed);
    const std::string Text = Table.serialize();
    // T-301b: optionally write the full serialized side table to a path
    // (LOOM_SIDETABLE_OUT) for the IR binding-contract checker.
    if (const char *Out = std::getenv("LOOM_SIDETABLE_OUT")) {
      if (FILE *F2 = std::fopen(Out, "w")) {
        std::fwrite(Text.data(), 1, Text.size(), F2);
        std::fclose(F2);
      }
    }
    unsigned long long Hash = 1469598103934665603ULL;
    for (unsigned char C : Text) {
      Hash ^= C;
      Hash *= 1099511628211ULL;
    }
    std::printf("@@SIDETABLE functions=%zu bytes=%zu fnv1a=%016llx@@\n",
                Table.functions().size(), Text.size(), Hash);
  } else {
    std::fprintf(stderr, "unknown lane: %s\n", Lane);
    return 2;
  }

  std::printf("@@RC %d@@\n", RC);
  std::fflush(stdout);
  return 0;
}

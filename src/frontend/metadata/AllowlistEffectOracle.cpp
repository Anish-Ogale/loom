//===- AllowlistEffectOracle.cpp - EffectOracleFn <-> Lane A allowlist wiring -*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203, fix attempt 1). See AllowlistEffectOracle.h.
//
//===----------------------------------------------------------------------===//

#include "AllowlistEffectOracle.h"

#include "llvm/ADT/StringRef.h"

#include <optional>
#include <string>
#include <utility>

namespace loom::metadata {

EffectSummary mapBoundaryPurity(loom::frontend::opaque::BoundaryPurity P) {
  using loom::frontend::opaque::BoundaryPurity;
  switch (P) {
  case BoundaryPurity::Pure:
    return EffectSummary::Pure;
  case BoundaryPurity::ReadOnly:
    return EffectSummary::ReadOnly;
  case BoundaryPurity::Effectful:
    return EffectSummary::Effectful;
  }
  return EffectSummary::Unknown;
}

loom::frontend::effects::EffectSummary
mapToFrontendEffectSummary(EffectSummary S) {
  using FrontendSummary = loom::frontend::effects::EffectSummary;
  switch (S) {
  case EffectSummary::Pure:
    return FrontendSummary::Pure;
  case EffectSummary::ReadOnly:
    return FrontendSummary::ReadOnly;
  case EffectSummary::Unknown:
    return FrontendSummary::Unknown;
  case EffectSummary::Effectful:
    return FrontendSummary::Effectful;
  }
  return FrontendSummary::Unknown;
}

EffectOracleFn
makeAllowlistEffectOracle(const loom::frontend::opaque::OpaqueAllowlist &Allowlist) {
  return [&Allowlist](const clang::FunctionDecl *Callee) -> EffectSummary {
    if (Callee == nullptr)
      return EffectSummary::Unknown;

    // Approved Loom I/O intrinsics (include/inet/intrinsics.hpp inventory,
    // T-203): effectful by recorded contract. These are Loom public-header
    // symbols, not std:: roots, so Lane A's allowlist does not match them;
    // the consolidated driver may alternatively consult Lane A's
    // IntrinsicRegistry here — both must agree with the spec §7 inventory.
    const std::string QName = Callee->getQualifiedNameAsString();
    if (llvm::StringRef(QName).starts_with("inet::io_"))
      return EffectSummary::Effectful;

    // Lane A's OD-3 allowlist purity metadata (the integration contract
    // documented in ../effects/EffectAnalyzer.h): resolve the callee to an
    // allowlist entry + operation and contribute the recorded purity.
    const std::optional<loom::frontend::opaque::OperationMatch> M =
        Allowlist.matchOperation(Callee);
    if (!M.has_value() || M->Entry == nullptr || !M->OperationApproved)
      return EffectSummary::Unknown; // not proven pure (spec section 6.2)
    return mapBoundaryPurity(M->Entry->Purity);
  };
}

loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider
makeExternalSummaryProvider(EffectOracleFn Oracle) {
  return [Oracle = std::move(Oracle)](const clang::FunctionDecl *FD)
             -> std::optional<loom::frontend::effects::EffectSummary> {
    if (FD == nullptr)
      return std::nullopt;
    return mapToFrontendEffectSummary(Oracle(FD));
  };
}

} // namespace loom::metadata

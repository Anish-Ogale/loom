//===- AllowlistEffectOracle.h - wire EffectOracleFn to Lane A's allowlist -*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203, fix attempt 1). Integration adapter
// responding to the phase-1 combined review (finding 7, "unwired seams"):
// the metadata hook's EffectOracleFn seam is now wired to Lane A's (T-201)
// OD-3 Opaque-Builtin Boundary allowlist purity metadata, so allowlisted-pure
// std operations (std::move, std::visit, std::get, allowlisted
// std::unique_ptr/std::variant/std::array operations) record their allowlist
// purity instead of Unknown.
//
// Follows the integration contract Lane A documents in
// ../effects/EffectAnalyzer.h (ExternalSummaryProvider, lines 104-110):
//   provider(FD) = Allowlist.matchOperation(FD) -> mapPurity(Entry->Purity)
// This file provides that wiring for the metadata side table, plus the
// reverse adapter so the consolidated driver can share ONE oracle between
// this metadata builder and Lane A's EffectAnalyzer.
//
// Dependency note: this file includes Lane A's headers
// (../opaque/OpaqueAllowlist.h, ../effects/EffectAnalyzer.h). It is the only
// file in this directory with a cross-module include; MetadataBuilder
// itself stays decoupled behind the EffectOracleFn seam. Build integration
// (include paths, link order) belongs to the consolidated CMakeLists ticket.
//
// PD-1 note: pure interaction nets only. Nothing here relates to native-code
// regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_METADATA_ALLOWLISTEFFECTORSORACLE_H
#define LOOM_FRONTEND_METADATA_ALLOWLISTEFFECTORSORACLE_H

#include "MetadataBuilder.h"

#include "../effects/EffectAnalyzer.h" // ExternalSummaryProvider + effect lattice
#include "../opaque/OpaqueAllowlist.h" // OD-3 allowlist + BoundaryPurity

namespace loom::metadata {

/// Maps Lane A's allowlist purity metadata (OpaqueAllowlist.h
/// BoundaryPurity) onto the side-table effect lattice (SideTable.h).
EffectSummary mapBoundaryPurity(loom::frontend::opaque::BoundaryPurity P);

/// Maps the side-table effect lattice onto Lane A's effect lattice
/// (../effects/EffectSummary.h). The two enums now share the same ordering
/// (Pure < ReadOnly < Unknown < Effectful); the mapping is written out
/// explicitly so a future divergence cannot silently mis-map.
loom::frontend::effects::EffectSummary
mapToFrontendEffectSummary(EffectSummary S);

/// Builds an EffectOracleFn backed by Lane A's OpaqueAllowlist:
///   - approved inet::io_* intrinsics (include/inet/intrinsics.hpp
///     inventory)              -> Effectful (their recorded contract);
///   - allowlisted std operation with OperationApproved and recorded
///     purity                   -> that purity (std::move, std::visit,
///                                 std::get, approved std::unique_ptr /
///                                 std::variant / std::array operations
///                                 record Pure);
///   - everything else (non-std, non-allowlisted root, unapproved
///     operation of an allowlisted root, null callee)
///                             -> Unknown (missing summaries are NOT proof
///                                 of purity, spec section 6.2).
///
/// Granularity note: Lane A's inventory records std::visit as Pure "when the
/// callable is pure"; this oracle cannot see the callable argument, so visit
/// calls record Pure at this granularity. The consolidated driver refines
/// visitor-purity handling if the spec §6.5 contract requires it.
///
/// The oracle captures the allowlist by reference: the Allowlist must
/// outlive the oracle (the consolidated driver owns both).
EffectOracleFn
makeAllowlistEffectOracle(const loom::frontend::opaque::OpaqueAllowlist &Allowlist);

/// Reverse adapter: wraps an EffectOracleFn as Lane A's
/// EffectAnalyzer::ExternalSummaryProvider (../effects/EffectAnalyzer.h
/// lines 104-110), so the consolidated driver can construct one oracle
/// (e.g. makeAllowlistEffectOracle) and feed BOTH this metadata builder and
/// Lane A's EffectAnalyzer.setExternalSummaryProvider(...) from it.
loom::frontend::effects::EffectAnalyzer::ExternalSummaryProvider
makeExternalSummaryProvider(EffectOracleFn Oracle);

} // namespace loom::metadata

#endif // LOOM_FRONTEND_METADATA_ALLOWLISTEFFECTORSORACLE_H

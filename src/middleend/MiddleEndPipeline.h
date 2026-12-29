//===- MiddleEndPipeline.h - Loom Phase 2 middle-end pipeline -*- C++ -*-===//
//
// Loom Phase 2, tickets T-402/T-403/T-406 (2026-12-25).
//
// Orchestrates the Phase 2 middle-end pipeline in the mandatory order
// (docs/01_ARCHITECTURE.md section 2, kickoff invariant 6):
//
//   1. CuratedCleanup       — curated LLVM 23.1.5 -O3 cleanup (T-402 Lane A)
//   2. AllowedIRCheck       — post-cleanup allowed-IR contract (T-402 Lane A)
//   3. SingleIORootCheck    — dynamic single-IO-root across call graph
//                             (T-402 Lane A, deferred from Phase 1 T-304)
//   3b. IOEffectAnalysis    — transitive IO-effect marking threaded into
//                             NetIR (NetFunction::HasIO; Stage B CORE-1)
//   4. RefToWirePair        — T& -> (in, out) wire pairs (T-403 Lane B)
//   5. LinearizeSSA         — δ/ε insertion + Net IR construction
//                             (T-403 Lane B)
//   6. NetIRVerifier        — independent verifier (T-404 Lane C, pure C++20,
//                             runs on the serialized Net IR text)
//
// The pipeline consumes: (a) LLVM IR (llvm::Module), (b) the Phase 1
// loom-side-table v1 metadata. It produces: (a) verified Net IR
// (NetModule), (b) diagnostics for any contract violation.
//
// PD-1: pure interaction nets only. No outlining, no native regions, no
// runtime_ffi, no extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_MIDDLEENDPIPELINE_H
#define LOOM_MIDDLEEND_MIDDLEENDPIPELINE_H

#include "NetIR.h"

#include <memory>
#include <string>
#include <vector>

namespace llvm {
class Module;
class LLVMContext;
} // namespace llvm

namespace loom::metadata {
class SideTable;
} // namespace loom::metadata

namespace loom::middleend {

/// A diagnostic emitted by a middle-end pass. Carries a stable code
/// (LOOM-MIDNNN), a severity, a message, and an optional source location.
struct MiddleEndDiagnostic {
  std::string Code;    ///< e.g. "LOOM-MID-001"
  std::string Message; ///< human-readable explanation
  NetSourceLoc Loc;    ///< source location where available
  bool IsError = true; ///< false for warnings/notes

  std::string str() const;
};

/// Result of running the middle-end pipeline.
struct MiddleEndResult {
  bool Success = false;
  NetModule Module;                       ///< valid only when Success
  std::vector<MiddleEndDiagnostic> Diags; ///< all diagnostics (errors + notes)
  /// Post-cleanup LLVM IR text (populated when Options.DumpPostCleanupIR).
  std::string PostCleanupIR;

  /// Returns true if any error-severity diagnostic was emitted.
  bool hasErrors() const;
};

/// Configuration for the middle-end pipeline.
struct MiddleEndOptions {
  /// When true, the curated cleanup audit record is appended to Diags as a
  /// note (for verifier evidence capture).
  bool EmitAuditRecord = false;
  /// When true, the post-cleanup LLVM IR is captured in
  /// MiddleEndResult::PostCleanupIR (for FileCheck tests).
  bool DumpPostCleanupIR = false;
};

/// Runs the full Phase 2 middle-end pipeline on an LLVM module.
///
/// Pass order (mandatory, architecture §2):
///   curated -O3 cleanup → allowed-IR check → single-IO-root check →
///   IO-effect analysis → RefToWirePair → LinearizeSSA → (caller runs
///   NetIRVerifier on the serialized output).
///
/// The side table provides original reference interfaces, type classes, and
/// effect summaries keyed by source location (architecture §4.2). It survives
/// curated cleanup unchanged.
///
/// Returns a MiddleEndResult. On any contract violation the result has
/// Success=false and the diagnostics explain why. The pipeline NEVER emits
/// partial or unverified output presented as successful (spec §8.2).
MiddleEndResult runMiddleEndPipeline(llvm::Module &M,
                                     const loom::metadata::SideTable &SideTable,
                                     const MiddleEndOptions &Options);

/// Loads an LLVM module from a .ll file into the given context.
/// Returns nullptr and sets Error on failure.
std::unique_ptr<llvm::Module> loadLLModule(llvm::LLVMContext &Ctx,
                                           const std::string &Path,
                                           std::string &Error);

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_MIDDLEENDPIPELINE_H

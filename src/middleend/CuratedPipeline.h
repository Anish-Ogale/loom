//===- CuratedPipeline.h - Curated -O3 cleanup configuration ----*- C++ -*-===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
//
// Records the curated Clang/LLVM 23.1.5 -O3 cleanup configuration required by
// docs/01_ARCHITECTURE.md section 5.1 and the Phase 2 kickoff invariants:
//
//   - Scalar/aggregate cleanup RETAINED: mem2reg, SROA, GVN, instcombine,
//     aggressive inlining, DCE, constant folding, SimplifyCFG.
//   - Loop vectorization DISABLED (cannot leak <N x T> vectors).
//   - SLP vectorization DISABLED (same reason).
//   - LoopIdiomRecognize DISABLED (cannot introduce llvm.memcpy/llvm.memset).
//   - CFG-changing speculation GUARDED: SimplifyCFG/JumpThreading must
//     preserve reducibility and guarded evaluation (architecture §5.1, §5.8).
//   - Deterministic across repeated runs (architecture §9).
//
// This header is pure C++20 (no LLVM includes) so the configuration can be
// recorded, tested, and reviewed without a toolchain dependency. The Lane A
// runner (CuratedCleanup.cpp) translates this configuration into an actual
// llvm::PassBuilder pipeline.
//
// PD-1: pure interaction nets only. No outlining, no native regions.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_CURATEDPIPELINE_H
#define LOOM_MIDDLEEND_CURATEDPIPELINE_H

#include <string>
#include <vector>

namespace loom::middleend {

/// One entry in the curated pass pipeline. Entries are executed in order.
struct CuratedPassEntry {
  std::string PassName;   ///< LLVM pass name (e.g. "mem2reg", "sroa")
  bool Enabled;           ///< false = explicitly disabled/guarded
  std::string Rationale;  ///< why this pass is enabled/disabled (audit trail)
};

/// The curated -O3 cleanup configuration for Clang/LLVM 23.1.5.
///
/// Design rules (architecture §5.1, kickoff invariant 1):
/// 1. Scalar/aggregate cleanup passes are RETAINED.
/// 2. Loop/SLP vectorization and LoopIdiomRecognize are DISABLED so that
///    <N x T> vectors, llvm.memcpy, and llvm.memset cannot leak into
///    net-lowered code.
/// 3. Passes that could convert guarded branches into eager select or hoist
///    trapping/diverging/effectful computation across guards are either
///    disabled or followed by the AllowedIRCheck guard verification.
/// 4. The pipeline is deterministic: identical input IR + options produce
///    identical output IR across repeated runs.
class CuratedPipelineConfig {
public:
  /// Returns the curated pass list in execution order.
  static const std::vector<CuratedPassEntry> &entries();

  /// Returns the LLVM PassBuilder pipeline string for the enabled passes,
  /// suitable for PassBuilder::parsePassPipeline. Disabled passes are
  /// omitted; the AllowedIRCheck runs immediately after as a separate
  /// verification step (not part of this string).
  static std::string pipelineString();

  /// Human-readable audit record of the full configuration (enabled and
  /// disabled passes with rationale). Written to artifacts/phase-2/ logs.
  static std::string auditRecord();
};

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_CURATEDPIPELINE_H

//===- AllowedIRContract.h - Post-cleanup allowed LLVM IR contract -*- C++ -*-===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
//
// Defines the allowed post-cleanup LLVM IR subset contract required by
// docs/01_ARCHITECTURE.md section 5.2 and the Phase 2 kickoff invariants.
// The contract check runs IMMEDIATELY after curated cleanup and BEFORE
// RefToWirePair. The independent net IR verifier (Lane C) rechecks the same
// prohibitions after LinearizeSSA on the net IR.
//
// This header is pure C++20 (no LLVM includes) so the contract can be
// recorded, tested, and reviewed without a toolchain dependency. The Lane A
// checker (AllowedIRCheck.cpp) translates these rules into LLVM IR
// verification logic.
//
// PD-1: pure interaction nets only. All IR is net-lowered; no operation is
// exempt from the contract.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_ALLOWEDIRCONTRACT_H
#define LOOM_MIDDLEEND_ALLOWEDIRCONTRACT_H

#include <string>
#include <vector>

namespace loom::middleend {

/// One rule in the allowed post-cleanup IR contract. Each rule has a stable
/// identifier (used in diagnostics), a category, and a description.
struct AllowedIRRule {
  std::string RuleId;      ///< stable id, e.g. "AIR-SCALAR-001"
  std::string Category;    ///< e.g. "scalar-types", "vectors", "memory"
  std::string Description; ///< human-readable rule statement
  bool IsProhibition;      ///< true = reject on match; false = require
};

/// The allowed post-cleanup LLVM IR contract (architecture §5.2).
///
/// Categories and rules:
///
/// SCALAR TYPES: Only Phase 0 approved widths. bool (i1 legalized to n32
///   0/1), i8/u8/i16/u16/i32/u32 (n32 storage with explicit masking/
///   sign-extension), f32, f64 (boxed). REJECT: u64/i64, i128, odd widths
///   (e.g. i33), long double, vector types.
///
/// i1 PACKING: i1 allowed ONLY as a control-flow condition; must be
///   legalized to the approved Boolean representation (n32 0/1) before net
///   IR construction. Packed i1 vectors/aggregates rejected.
///
/// VECTORS: All net-resident vector types (<4 x i32> etc.) rejected.
///
/// MEMORY/PTRS: llvm.memcpy, llvm.memset, and all raw-pointer intrinsics
///   rejected. Approved aggregate operations must be scalarized (SROA) or
///   explicitly lowered before the contract check. No raw-pointer fallback.
///   range_for __begin/__end raw-pointer iterators must be eliminated by
///   mem2reg/SROA/inlining during curated cleanup; any residual raw pointer
///   is rejected with a clean diagnostic (kickoff invariant 3).
///
/// CFG SHAPE: Every function must have a reducible CFG. Irreducible CFGs
///   rejected. Cleanup must not hoist potentially trapping, diverging, or
///   effectful computation across a guard.
///
/// UNDEF/POISON/FREEZE: Live net-resident undef and poison rejected.
///   freeze rejected unless an approved legalization eliminates it. Dead
///   code containing them must be removed before verification.
///
/// SELECT: select allowed ONLY when the condition and both operands are
///   pure, non-trapping, and guaranteed-terminating, with no effect tokens
///   or potentially divergent computation. Otherwise a guarded branch is
///   required; cleanup must not convert such a branch into eager select
///   (kickoff invariant 4, architecture §5.8).
///
/// CALLS/EFFECTS: Only approved pure operations and explicit effect
///   operations (inet::io_* intrinsics) allowed. Unknown calls, speculative
///   side effects, and unevaluated-arm effects rejected.
///
/// IOTOKEN: inet::IoToken (opaque uint32 payload) must survive as a real
///   SSA value in signatures and calls. Non-duplicable, non-erasable,
///   strictly ordered — no reordering, CSE, dead-call elimination, or
///   hoisting across calls/branches (kickoff invariant 5).
class AllowedIRContract {
public:
  /// Returns all contract rules in stable order.
  static const std::vector<AllowedIRRule> &rules();

  /// Returns the subset of rules for a given category.
  static std::vector<AllowedIRRule> rulesForCategory(const std::string &Category);

  /// Human-readable audit record of the full contract.
  static std::string auditRecord();
};

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_ALLOWEDIRCONTRACT_H

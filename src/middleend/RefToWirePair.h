//===- RefToWirePair.h - Loom Stage B Core 3: T& -> (in,out) wire pairs -*-===//
//
// Stage B Core 3 (2026-12-29). Implements the full IR-level RefToWirePair
// transformation of docs/01_ARCHITECTURE.md section 5.3 steps 1-3:
//
//   1. Replace each surviving exclusive `T&` reference parameter with an
//      input value and an output value (the `(in, out)` wire pair).
//   2. Replace every normal return with a definition of every reference
//      output.
//   3. Update each call so the caller supplies the input and resumes with
//      the returned output as the unique new owner.
//
// The pass operates on post-curated-cleanup LLVM IR where reference
// parameters survive as opaque `ptr` (identified via the Phase 1 side
// table's RefKind metadata). It rewrites:
//
//   Callee:  ptr param -> value param (pointee type); loads from the ptr
//            -> uses of the value param; stores to the ptr -> tracked out
//            value; each `ret` returns a struct {orig_ret, out...}.
//   Caller:  ptr call arg (alloca) -> load of current value; call result
//            struct -> extractvalue + store-back; mem2reg then promotes
//            the alloca to SSA.
//
// `const T&` (RefKind::ReadOnly) params become value params with NO output
// wire (spec section 5.1: read-only borrow, caller retains ownership).
// Stores through a const-ref param are clean-rejected (LOOM-MID-061).
//
// Increment 1 scope (scalar pointee types, single-store callees, alloca
// call args): multi-store path-sensitive out-value tracking, reference
// forwarding (ref param passed as ref arg), and aggregate pointees are
// clean-rejected with explicit diagnostics for future increments.
//
// PD-1: pure interaction nets only. This pass performs no lowering; it
// rewrites LLVM IR so the downstream LinearizeSSA/net-construction sees
// pointer-free IR with explicit multi-value returns.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_REFTOWIREPAIR_H
#define LOOM_MIDDLEEND_REFTOWIREPAIR_H

#include "MiddleEndPipeline.h" // MiddleEndResult

#include <set>
#include <string>

namespace llvm {
class Module;
class Function;
class Value;
} // namespace llvm

namespace loom::metadata {
class SideTable;
} // namespace loom::metadata

namespace loom::middleend {

/// Computes the set of pointer-typed LLVM values that are part of a
/// side-table-declared reference interface and therefore must NOT be
/// rejected by AllowedIRCheck's raw-pointer rules (LOOM-MID-011/021).
///
/// The set includes, for every function with side-table-declared
/// Exclusive/ReadOnly reference params that survive cleanup as `ptr`:
///   - the ptr-typed Argument itself;
///   - every load/store instruction accessing through that Argument;
///   - in callers: every alloca passed as a reference argument to such a
///     function, plus the loads/stores/calls accessing through it.
///
/// Must be called AFTER curated cleanup (so the IR matches what
/// AllowedIRCheck sees) and BEFORE runAllowedIRCheck. The set is consumed
/// by AllowedIRCheck to scope its pointer rejection (architecture §5.2:
/// "the pointer rejection in this check must be scoped together with
/// RefToWirePair so that approved reference parameters survive to it").
///
/// Returns the set of allowed pointer values. Values NOT in the set are
/// still rejected by AllowedIRCheck exactly as before. Functions whose
/// ref-param analysis fails (e.g. aggregate pointees, unused params) are
/// silently skipped — their pointers are NOT exempted, so AllowedIRCheck
/// rejects them with its original diagnostics (preserving existing
/// phase-2 expectations).
std::set<const llvm::Value *>
computeRefInterfacePointers(llvm::Module &M, const loom::metadata::SideTable &ST);

/// Runs the full IR-level RefToWirePair transformation (architecture §5.3
/// steps 1-3). Must be called AFTER curated cleanup and AllowedIRCheck
/// (with the scoped pointer exemption from computeRefInterfacePointers)
/// and BEFORE LinearizeSSA.
///
/// On success: the module's LLVM IR no longer contains any pointer-typed
/// values related to side-table-declared reference interfaces; exclusive
/// `T&` params are now value params plus additional struct return fields;
/// `const T&` params are value params with no output; call sites are
/// updated; allocas used solely for reference passing are promoted to SSA.
///
/// On failure: emits a clean-reject diagnostic (LOOM-MID-06x) and returns
/// false. The module may be partially transformed; the pipeline aborts.
///
/// Post-condition (verified inline): no pointer-typed value remains in any
/// function affected by the transformation (transformed callees and
/// callers with updated call sites). Opaque inet intrinsic bodies and
/// unrelated functions are not checked here.
bool runRefToWirePairTransform(llvm::Module &M,
                               const loom::metadata::SideTable &ST,
                               MiddleEndResult &Result);

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_REFTOWIREPAIR_H

//===- RefToWirePair.cpp - Loom Stage B Core 3: T& -> (in,out) wire pairs -===//
//
// Stage B Core 3 (2026-12-29). See RefToWirePair.h for the design contract.
// Implements architecture §5.3 steps 1-3 as an LLVM IR transformation on
// post-curated-cleanup IR.
//
// Increment 1 scope (enforced by clean-reject diagnostics):
//   - Scalar pointee types only (i8/i16/i32/f32/f64/i1 via load/store
//     inference; aggregate pointees clean-reject LOOM-MID-066).
//   - Single-basic-block callee bodies (post-cleanup). Multi-BB callees
//     with ref params clean-reject LOOM-MID-065 (path-sensitive out-value
//     tracking across BBs is a future increment; note that curated cleanup
//     normalizes pure if/else to selects, so most source-level control
//     flow in ref-callees is already single-BB post-cleanup).
//   - At most one store per exclusive ref param per callee (LOOM-MID-062
//     otherwise). Zero stores = pass-through (out = in).
//   - Caller ref args must be allocas (or bitcasts of allocas). Reference
//     forwarding (ref param passed directly as ref arg) is NOT transformed:
//     the forwarded param has no load/store users, so inferPointeeType
//     fails (LOOM-MID-066, silently skipped in computeRefInterfacePointers)
//     and AllowedIRCheck rejects the un-exempted pointer with its original
//     LOOM-MID-011/021. Fail-closed; LOOM-MID-063 fires only when the
//     forwarding param DOES have load/store users but the call arg is not
//     an alloca.
//   - Aliased reference arguments (two+ ref args stripping to the same
//     alloca with at least one exclusive) clean-reject LOOM-MID-067
//     (spec §5.2 rows 1-2; the frontend alias lane is not wired into the
//     emit_ir.py gate). Two read-only refs to the same copyable object
//     remain allowed (spec §5.2 row 3).
//   - const T& params: loads only; any store clean-rejects LOOM-MID-061.
//
// PD-1: pure interaction nets only.
//
//===----------------------------------------------------------------------===//

#include "RefToWirePair.h"
#include "metadata/SideTable.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Transforms/Utils/PromoteMemToReg.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <map>
#include <set>
#include <string>
#include <vector>

using namespace llvm;

namespace loom::middleend {

namespace {

//===----------------------------------------------------------------------===//
// Side-table lookup (mirrors runRefToWirePair's file:line matching)
//===----------------------------------------------------------------------===//

const loom::metadata::FunctionRecord *findFunctionRecord(Function &F,
    const loom::metadata::SideTable &ST) {
  const DISubprogram *SP = F.getSubprogram();
  if (!SP)
    return nullptr;
  for (const loom::metadata::FunctionRecord &R : ST.functions()) {
    if (R.Loc.Line == SP->getLine() &&
        R.Loc.File.find(SP->getFilename().str()) != std::string::npos)
      return &R;
  }
  return nullptr;
}

//===----------------------------------------------------------------------===//
// Per-function reference-param analysis
//===----------------------------------------------------------------------===//

/// One surviving reference parameter identified for transformation.
struct RefParamInfo {
  unsigned ArgIndex = 0;           ///< index in F.args()
  Argument *Arg = nullptr;         ///< the ptr-typed LLVM argument
  loom::metadata::RefKind Kind = loom::metadata::RefKind::None;
  Type *PointeeTy = nullptr;       ///< inferred from load/store instructions
  LoadInst *FirstLoad = nullptr;   ///< first load through this param (if any)
  StoreInst *FirstStore = nullptr; ///< first store through this param (if any)
  unsigned StoreCount = 0;         ///< total stores through this param
};

/// Analysis result for one function: which params are surviving refs.
struct FunctionRefInfo {
  Function *F = nullptr;
  const loom::metadata::FunctionRecord *Rec = nullptr;
  std::vector<RefParamInfo> RefParams;
  bool HasExclusive = false;
  bool HasReadOnly = false;
};

/// Infers the pointee type of a ptr-typed ref param from its load/store
/// instructions. Returns nullptr if no load/store exists or types disagree.
Type *inferPointeeType(Argument *Arg, RefParamInfo &Info) {
  Type *Ty = nullptr;
  for (User *U : Arg->users()) {
    if (auto *LI = dyn_cast<LoadInst>(U)) {
      if (LI->getPointerOperand() != Arg)
        continue;
      if (!Info.FirstLoad)
        Info.FirstLoad = LI;
      if (!Ty)
        Ty = LI->getType();
      else if (Ty != LI->getType())
        return nullptr; // conflicting load types
    } else if (auto *SI = dyn_cast<StoreInst>(U)) {
      if (SI->getPointerOperand() != Arg)
        continue;
      if (!Info.FirstStore)
        Info.FirstStore = SI;
      ++Info.StoreCount;
      Type *StoredTy = SI->getValueOperand()->getType();
      if (!Ty)
        Ty = StoredTy;
      else if (Ty != StoredTy)
        return nullptr; // conflicting store types
    }
  }
  return Ty;
}

/// Analyzes one function for surviving reference params. Returns true if
/// the function has any ref params to transform; fills Info.
bool analyzeFunctionRefs(Function &F, const loom::metadata::SideTable &ST,
                         FunctionRefInfo &Info, MiddleEndResult &Result) {
  Info.F = &F;
  Info.Rec = findFunctionRecord(F, ST);
  if (!Info.Rec)
    return false;

  // Skip approved opaque intrinsics and Loom public-header functions:
  // their bodies legitimately contain pointers (spec §2.1 Opaque-Builtin
  // Boundary); they are never wire-pair transformed. Detect via the side
  // table record's source file path (canonical include/inet/ location).
  if (Info.Rec->Loc.File.find("/include/inet/") != std::string::npos ||
      Info.Rec->Loc.File.find("\\include\\inet\\") != std::string::npos)
    return false;
  // Also skip LLVM intrinsics and inet::io_* mangled names.
  if (F.getName().starts_with("llvm.") ||
      F.getName().starts_with("_ZN4inet"))
    return false;

  unsigned ArgIdx = 0;
  for (Argument &Arg : F.args()) {
    if (ArgIdx >= Info.Rec->Params.size())
      break;
    const loom::metadata::ParamRecord &P = Info.Rec->Params[ArgIdx];
    bool IsRef = (P.Kind == loom::metadata::RefKind::Exclusive ||
                  P.Kind == loom::metadata::RefKind::ReadOnly);
    if (IsRef && Arg.getType()->isPointerTy()) {
      RefParamInfo RPI;
      RPI.ArgIndex = ArgIdx;
      RPI.Arg = &Arg;
      RPI.Kind = P.Kind;
      RPI.PointeeTy = inferPointeeType(&Arg, RPI);
      if (!RPI.PointeeTy) {
        // No load/store through this param, or conflicting types. For a
        // ref param with no accesses at all, the pointee type cannot be
        // inferred from IR; clean-reject (side-table spelling parsing is
        // fragile; a structured pointee-type field is a future improvement).
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-066";
        D.Message = "cannot infer pointee type for reference parameter '" +
                    P.Name + "' of function '" + F.getName().str() +
                    "' (no load/store through the pointer, or conflicting "
                    "access types)";
        if (const DISubprogram *SP = F.getSubprogram()) {
          D.Loc.File = SP->getFilename().str();
          D.Loc.Line = SP->getLine();
        }
        Result.Diags.push_back(std::move(D));
        return false;
      }
      // Scalar pointee types only for Increment 1.
      if (!RPI.PointeeTy->isIntegerTy() && !RPI.PointeeTy->isFloatTy() &&
          !RPI.PointeeTy->isDoubleTy()) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-066";
        D.Message = "non-scalar pointee type for reference parameter '" +
                    P.Name + "' of function '" + F.getName().str() +
                    "' (aggregate/array pointees are Core 4 scope)";
        if (const DISubprogram *SP = F.getSubprogram()) {
          D.Loc.File = SP->getFilename().str();
          D.Loc.Line = SP->getLine();
        }
        Result.Diags.push_back(std::move(D));
        return false;
      }
      if (P.Kind == loom::metadata::RefKind::Exclusive)
        Info.HasExclusive = true;
      else
        Info.HasReadOnly = true;
      Info.RefParams.push_back(RPI);
    }
    ++ArgIdx;
  }
  return !Info.RefParams.empty();
}

//===----------------------------------------------------------------------===//
// Callee-side transformation
//===----------------------------------------------------------------------===//

/// Builds the new function type for a transformed callee.
/// Returns nullptr on clean-reject (diagnostic already emitted).
FunctionType *buildNewFunctionType(Function &F, const FunctionRefInfo &Info,
                                   std::vector<Type *> &OutTypes,
                                   MiddleEndResult &Result) {
  LLVMContext &Ctx = F.getContext();
  std::vector<Type *> NewParamTypes;
  OutTypes.clear();

  unsigned ArgIdx = 0;
  for (Argument &Arg : F.args()) {
    const RefParamInfo *RPI = nullptr;
    for (const RefParamInfo &R : Info.RefParams)
      if (R.ArgIndex == ArgIdx) {
        RPI = &R;
        break;
      }
    if (RPI) {
      NewParamTypes.push_back(RPI->PointeeTy);
      if (RPI->Kind == loom::metadata::RefKind::Exclusive)
        OutTypes.push_back(RPI->PointeeTy);
    } else {
      NewParamTypes.push_back(Arg.getType());
    }
    ++ArgIdx;
  }

  Type *OrigRet = F.getReturnType();
  Type *NewRet;
  if (OutTypes.empty()) {
    NewRet = OrigRet; // const refs only: return type unchanged
  } else if (OrigRet->isVoidTy()) {
    NewRet = OutTypes.size() == 1
                 ? OutTypes[0]
                 : StructType::get(Ctx, OutTypes);
  } else {
    std::vector<Type *> Fields;
    Fields.push_back(OrigRet);
    Fields.insert(Fields.end(), OutTypes.begin(), OutTypes.end());
    NewRet = StructType::get(Ctx, Fields);
  }

  return FunctionType::get(NewRet, NewParamTypes, false);
}

/// Transforms one callee: creates a new function with value params instead
/// of ptr params, rewrites loads/stores/returns, and leaves the old
/// function in place (call-site transformation + erasure happens later).
/// Returns the new function, or nullptr on clean-reject.
Function *transformCallee(Function &F, const FunctionRefInfo &Info,
                          Module &M, MiddleEndResult &Result,
                          std::vector<Type *> &OutTypes) {
  LLVMContext &Ctx = M.getContext();

  // Increment 1: single-BB callee bodies only.
  if (F.size() > 1) {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-065";
    D.Message = "reference parameter in multi-basic-block function '" +
                F.getName().str() +
                "' (path-sensitive out-value tracking across BBs is a "
                "future Core 3 increment)";
    if (const DISubprogram *SP = F.getSubprogram()) {
      D.Loc.File = SP->getFilename().str();
      D.Loc.Line = SP->getLine();
    }
    Result.Diags.push_back(std::move(D));
    return nullptr;
  }

  // Increment 1: at most one store per exclusive ref param.
  for (const RefParamInfo &RPI : Info.RefParams) {
    if (RPI.Kind == loom::metadata::RefKind::ReadOnly && RPI.StoreCount > 0) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-061";
      D.Message = "store through const T& reference parameter in function '" +
                  F.getName().str() + "' (read-only borrow violation)";
      if (const DISubprogram *SP = F.getSubprogram()) {
        D.Loc.File = SP->getFilename().str();
        D.Loc.Line = SP->getLine();
      }
      Result.Diags.push_back(std::move(D));
      return nullptr;
    }
    if (RPI.Kind == loom::metadata::RefKind::Exclusive && RPI.StoreCount > 1) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-062";
      D.Message = "multiple stores through exclusive T& parameter in "
                  "function '" + F.getName().str() +
                  "' (path-sensitive out-value tracking is a future Core 3 "
                  "increment)";
      if (const DISubprogram *SP = F.getSubprogram()) {
        D.Loc.File = SP->getFilename().str();
        D.Loc.Line = SP->getLine();
      }
      Result.Diags.push_back(std::move(D));
      return nullptr;
    }
  }

  FunctionType *NewFuncTy = buildNewFunctionType(F, Info, OutTypes, Result);
  if (!NewFuncTy)
    return nullptr;

  // Create the new function with a temporary name.
  std::string NewName = F.getName().str() + ".rtwp";
  Function *NewF = Function::Create(NewFuncTy, F.getLinkage(), NewName, &M);
  // Do NOT copy parameter/return attributes: transformed params are value
  // types now, so pointer-only attributes (nonnull, dereferenceable, align)
  // would be invalid. Function-level attributes (noinline etc.) are
  // irrelevant post-cleanup (no further inlining occurs). Debug info IS
  // copied for side-table matching in later passes.
  if (DISubprogram *SP = F.getSubprogram())
    NewF->setSubprogram(SP);
  // Preserve noinline to prevent any future inlining of the transformed
  // function (the net lowering expects the same call structure).
  if (F.hasFnAttribute(Attribute::NoInline))
    NewF->addFnAttr(Attribute::NoInline);

  // Build the argument map: old arg -> new arg.
  ValueToValueMapTy VMap;
  auto NewArgIt = NewF->arg_begin();
  for (Argument &OldArg : F.args()) {
    std::string OldName = OldArg.getName().str();
    OldArg.setName(OldName + ".old");
    NewArgIt->setName(OldName);
    VMap[&OldArg] = &*NewArgIt;
    ++NewArgIt;
  }

  // Set of ref-param Arguments for quick lookup.
  std::set<Argument *> RefArgs;
  std::set<Argument *> ExclusiveRefArgs;
  for (const RefParamInfo &RPI : Info.RefParams) {
    RefArgs.insert(RPI.Arg);
    if (RPI.Kind == loom::metadata::RefKind::Exclusive)
      ExclusiveRefArgs.insert(RPI.Arg);
  }

  // CRITICAL-1 fix (Watchdog): track the CURRENT value of each ref param
  // as instructions are cloned in program order. A load through a ref
  // param must observe the most recent store to that param (or the in-value
  // if no store precedes it), NOT unconditionally the in-value. The
  // previous code replaced every load with VMap[Arg] (the in-value),
  // silently miscompiling store-then-load shapes when cleanup's instcombine
  // could not forward the store→load pair (may-alias intervening access).
  std::map<Argument *, Value *> CurrentValue;
  for (Argument *Arg : RefArgs)
    CurrentValue[Arg] = VMap[Arg]; // initially the in-value

  // Clone the single basic block with rewrites.
  BasicBlock &OldBB = F.getEntryBlock();
  BasicBlock *NewBB = BasicBlock::Create(Ctx, OldBB.getName(), NewF);
  VMap[&OldBB] = NewBB;
  IRBuilder<> B(NewBB);

  for (Instruction &I : OldBB) {
    // Load through a ref param -> replace with the CURRENT value (the
    // in-value, or the most recent store's value if a store precedes).
    if (auto *LI = dyn_cast<LoadInst>(&I)) {
      Value *PtrOp = LI->getPointerOperand();
      if (auto *Arg = dyn_cast<Argument>(PtrOp);
          Arg && RefArgs.count(Arg)) {
        VMap[&I] = CurrentValue[Arg];
        continue;
      }
    }
    // Store through a ref param -> update the current value, skip the store.
    if (auto *SI = dyn_cast<StoreInst>(&I)) {
      Value *PtrOp = SI->getPointerOperand();
      if (auto *Arg = dyn_cast<Argument>(PtrOp);
          Arg && RefArgs.count(Arg)) {
        Value *StoredVal = SI->getValueOperand();
        // Resolve through VMap if the value was already cloned; constants
        // and not-yet-cloned values are resolved at the return.
        if (VMap.count(StoredVal))
          CurrentValue[Arg] = VMap[StoredVal];
        else
          CurrentValue[Arg] = StoredVal;
        continue;
      }
    }
    // Return -> build the new return with out values.
    if (auto *RI = dyn_cast<ReturnInst>(&I)) {
      Value *OrigRet = RI->getReturnValue();
      if (OrigRet && VMap.count(OrigRet))
        OrigRet = VMap[OrigRet];

      if (OutTypes.empty()) {
        if (OrigRet)
          B.CreateRet(OrigRet);
        else
          B.CreateRetVoid();
      } else {
        std::vector<Value *> Fields;
        if (OrigRet)
          Fields.push_back(OrigRet);
        for (const RefParamInfo &RPI : Info.RefParams) {
          if (RPI.Kind != loom::metadata::RefKind::Exclusive)
            continue;
          // The out value is the CURRENT value at the return point: the
          // most recent store's value, or the in-value if no store.
          Value *OutVal = CurrentValue[RPI.Arg];
          // Resolve through VMap if not already resolved.
          if (VMap.count(OutVal))
            OutVal = VMap[OutVal];
          Fields.push_back(OutVal);
        }
        Type *NewRetTy = NewF->getReturnType();
        if (!NewRetTy->isStructTy()) {
          // Single out value, void orig ret: return type IS the out type.
          B.CreateRet(Fields[0]);
        } else {
          // HIGH-1 fix (Watchdog): IRBuilder::CreateInsertValue
          // constant-folds the entire chain when every field is constant,
          // leaving no InsertValueInst for connectOperands to trace. Use
          // InsertValueInst::Create directly (no folding) so the
          // middle-end's insertvalue-chain tracing always finds the fields.
          Value *Agg = UndefValue::get(NewRetTy);
          for (size_t Ix = 0; Ix < Fields.size(); ++Ix) {
            InsertValueInst *IVI = InsertValueInst::Create(
                Agg, Fields[Ix], Ix, "rtwp.insert", NewBB);
            Agg = IVI;
          }
          B.CreateRet(Agg);
        }
      }
      continue;
    }
    // All other instructions: clone and remap operands.
    Instruction *NewI = I.clone();
    B.Insert(NewI);
    VMap[&I] = NewI;
    for (unsigned Op = 0; Op < NewI->getNumOperands(); ++Op) {
      Value *OldOp = NewI->getOperand(Op);
      if (VMap.count(OldOp))
        NewI->setOperand(Op, VMap[OldOp]);
    }
  }

  return NewF;
}

//===----------------------------------------------------------------------===//
// Caller-side transformation
//===----------------------------------------------------------------------===//

/// Info about a transformed callee needed at call sites.
struct TransformedCalleeInfo {
  Function *NewF = nullptr;
  std::vector<bool> IsRefParam;      ///< per original arg index
  std::vector<bool> IsExclusiveRef;  ///< per original arg index
  std::vector<Type *> PointeeTypes;  ///< per original arg index (ref params)
  std::vector<Type *> OutTypes;      ///< out types in return-struct order
  Type *OrigRetTy = nullptr;
  bool RetIsStruct = false;
  bool OrigRetVoid = false;
};

/// Transforms one call site of a transformed callee. The call's ref args
/// must be allocas (Increment 1); the current value is loaded, passed as
/// the `in` arg, and the `out` result is stored back.
bool transformCallSite(CallInst *CI, const TransformedCalleeInfo &Info,
                       MiddleEndResult &Result) {
  IRBuilder<> B(CI);
  LLVMContext &Ctx = CI->getContext();

  std::vector<Value *> NewArgs;
  // (alloca, out-field-index-in-return) for store-backs
  std::vector<std::pair<Value *, unsigned>> StoreBacks;

  unsigned OutFieldBase = Info.OrigRetVoid ? 0 : 1; // struct field of first out

  // CRITICAL-2 fix (Watchdog): detect aliased reference arguments before
  // transforming. Spec §5.2 rows 1-2 mandate REJECT for two exclusive refs
  // to the same object, or an exclusive + read-only ref to the same object.
  // The frontend alias lane implements this (LOOM-ALIAS-001/002) but is not
  // wired into the emit_ir.py gate used by the corpus runners, so the
  // transform must defend itself: store-backs execute in param order, which
  // need not match the callee's store order, silently miscompiling aliased
  // calls. Two read-only refs to the same copyable object remain ALLOWED
  // (spec §5.2 row 3).
  {
    std::map<Value *, std::vector<unsigned>> AllocaToRefIdxs;
    for (unsigned Ix = 0; Ix < CI->arg_size(); ++Ix) {
      if (Ix >= Info.IsRefParam.size() || !Info.IsRefParam[Ix])
        continue;
      Value *Stripped = CI->getArgOperand(Ix)->stripPointerCasts();
      AllocaToRefIdxs[Stripped].push_back(Ix);
    }
    for (const auto &Pair : AllocaToRefIdxs) {
      if (Pair.second.size() < 2)
        continue;
      // Multiple ref args alias the same object. Reject if any is exclusive.
      bool AnyExclusive = false;
      for (unsigned Ix : Pair.second)
        if (Ix < Info.IsExclusiveRef.size() && Info.IsExclusiveRef[Ix])
          AnyExclusive = true;
      if (AnyExclusive) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-067";
        std::string CalleeName = Info.NewF->getName().str();
        if (CalleeName.size() > 5 &&
            CalleeName.compare(CalleeName.size() - 5, 5, ".rtwp") == 0)
          CalleeName = CalleeName.substr(0, CalleeName.size() - 5);
        D.Message = "aliased reference arguments at call to '" +
                    CalleeName +
                    "': " + std::to_string(Pair.second.size()) +
                    " reference parameters alias the same object and at "
                    "least one is exclusive (spec §5.2 rows 1-2 mandate "
                    "reject; the frontend alias lane is not wired into this "
                    "pipeline stage)";
        if (CI->getDebugLoc()) {
          D.Loc.Line = CI->getDebugLoc().getLine();
          D.Loc.Column = CI->getDebugLoc().getCol();
        }
        // F3 fix: set the location file from the caller's subprogram.
        if (const DISubprogram *SP = CI->getFunction()->getSubprogram())
          D.Loc.File = SP->getFilename().str();
        Result.Diags.push_back(std::move(D));
        return false;
      }
    }
  }

  for (unsigned Ix = 0; Ix < CI->arg_size(); ++Ix) {
    Value *Arg = CI->getArgOperand(Ix);
    if (Ix < Info.IsRefParam.size() && Info.IsRefParam[Ix]) {
      // The arg must be an alloca (Increment 1: no reference forwarding).
      Value *Stripped = Arg->stripPointerCasts();
      if (!isa<AllocaInst>(Stripped)) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-063";
        // LOW-2 fix: use the original callee name, not the temporary .rtwp
        // name (the Phase 3 rename has not happened yet at this point).
        std::string CalleeName = Info.NewF->getName().str();
        if (CalleeName.size() > 5 &&
            CalleeName.compare(CalleeName.size() - 5, 5, ".rtwp") == 0)
          CalleeName = CalleeName.substr(0, CalleeName.size() - 5);
        D.Message = "reference argument passed to transformed callee '" +
                    CalleeName +
                    "' is not an alloca (reference forwarding across "
                    "function boundaries is a future Core 3 increment)";
        if (CI->getDebugLoc()) {
          D.Loc.Line = CI->getDebugLoc().getLine();
          D.Loc.Column = CI->getDebugLoc().getCol();
        }
        if (const DISubprogram *SP = CI->getFunction()->getSubprogram())
          D.Loc.File = SP->getFilename().str();
        Result.Diags.push_back(std::move(D));
        return false;
      }
      // Load the current value (the `in` wire).
      Value *CurrentVal =
          B.CreateLoad(Info.PointeeTypes[Ix], Arg, "rtwp.in");
      NewArgs.push_back(CurrentVal);
      if (Ix < Info.IsExclusiveRef.size() && Info.IsExclusiveRef[Ix]) {
        unsigned OutIdx = OutFieldBase;
        for (unsigned J = 0; J < Ix; ++J)
          if (J < Info.IsExclusiveRef.size() && Info.IsExclusiveRef[J])
            ++OutIdx;
        StoreBacks.push_back({Arg, OutIdx});
      }
    } else {
      NewArgs.push_back(Arg);
    }
  }

  CallInst *NewCI = B.CreateCall(Info.NewF, NewArgs, "rtwp.call");

  // Store back the out values.
  for (auto &SB : StoreBacks) {
    Value *OutVal;
    if (Info.OutTypes.size() == 1 && Info.OrigRetVoid) {
      // Single out, void orig ret: the call result IS the out value.
      OutVal = NewCI;
    } else {
      OutVal = B.CreateExtractValue(NewCI, SB.second, "rtwp.out");
    }
    B.CreateStore(OutVal, SB.first);
  }

  // Replace uses of the old call result.
  if (!CI->getType()->isVoidTy()) {
    if (Info.RetIsStruct) {
      Value *OrigRet = B.CreateExtractValue(NewCI, 0, "rtwp.ret");
      CI->replaceAllUsesWith(OrigRet);
    } else {
      CI->replaceAllUsesWith(NewCI);
    }
  }
  CI->eraseFromParent();
  return true;
}

} // namespace

//===----------------------------------------------------------------------===//
// Public interface
//===----------------------------------------------------------------------===//

std::set<const llvm::Value *>
computeRefInterfacePointers(llvm::Module &M,
                            const loom::metadata::SideTable &ST) {
  std::set<const llvm::Value *> Allowed;

  for (Function &F : M) {
    if (F.isDeclaration())
      continue;
    FunctionRefInfo Info;
    MiddleEndResult TmpResult;
    if (!analyzeFunctionRefs(F, ST, Info, TmpResult))
      continue;
    if (TmpResult.hasErrors())
      continue; // analysis failed; AllowedIRCheck rejects with its own
                // (original) diagnostic — expectations preserved

    // Mark the ref param Arguments and their loads/stores.
    for (const RefParamInfo &RPI : Info.RefParams) {
      Allowed.insert(RPI.Arg);
      for (User *U : RPI.Arg->users()) {
        if (isa<LoadInst>(U) || isa<StoreInst>(U))
          Allowed.insert(U);
      }
    }
  }

  // Second pass: mark caller-side allocas passed as ref args, plus their
  // loads/stores and the call instructions themselves.
  for (Function &F : M) {
    if (F.isDeclaration())
      continue;
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        auto *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (!Callee)
          continue;
        FunctionRefInfo CalleeInfo;
        MiddleEndResult TmpResult;
        if (!analyzeFunctionRefs(*Callee, ST, CalleeInfo, TmpResult))
          continue;
        if (TmpResult.hasErrors())
          continue;
        for (const RefParamInfo &RPI : CalleeInfo.RefParams) {
          if (RPI.ArgIndex >= CI->arg_size())
            continue;
          Value *Arg = CI->getArgOperand(RPI.ArgIndex);
          Value *Stripped = Arg->stripPointerCasts();
          if (isa<AllocaInst>(Stripped)) {
            Allowed.insert(Stripped);
            Allowed.insert(Arg);
            Allowed.insert(CI);
            // Mark all loads/stores through this alloca.
            for (User *U : Stripped->users()) {
              if (isa<LoadInst>(U) || isa<StoreInst>(U) || isa<CallInst>(U))
                Allowed.insert(U);
            }
          }
        }
      }
    }
  }

  return Allowed;
}

bool runRefToWirePairTransform(llvm::Module &M,
                               const loom::metadata::SideTable &ST,
                               MiddleEndResult &Result) {
  // Phase 1: analyze all functions and transform callees.
  std::map<Function *, TransformedCalleeInfo> Transformed;
  // Functions whose IR was modified (callee transform or call-site
  // transform); only these are checked for post-transform pointer freedom.
  std::set<Function *> AffectedFunctions;

  // Collect functions first (iteration order is deterministic).
  std::vector<Function *> Functions;
  for (Function &F : M)
    if (!F.isDeclaration())
      Functions.push_back(&F);

  for (Function *F : Functions) {
    FunctionRefInfo Info;
    if (!analyzeFunctionRefs(*F, ST, Info, Result))
      continue;
    if (Result.hasErrors())
      return false;

    std::vector<Type *> OutTypes;
    Function *NewF = transformCallee(*F, Info, M, Result, OutTypes);
    if (!NewF)
      return false;
    AffectedFunctions.insert(F);

    TransformedCalleeInfo TCI;
    TCI.NewF = NewF;
    TCI.OrigRetTy = F->getReturnType();
    TCI.OrigRetVoid = F->getReturnType()->isVoidTy();
    TCI.OutTypes = OutTypes;
    TCI.RetIsStruct = NewF->getReturnType()->isStructTy();
    for (Argument &Arg : F->args()) {
      bool IsRef = false, IsExcl = false;
      Type *PT = nullptr;
      for (const RefParamInfo &RPI : Info.RefParams) {
        if (RPI.Arg == &Arg) {
          IsRef = true;
          IsExcl = (RPI.Kind == loom::metadata::RefKind::Exclusive);
          PT = RPI.PointeeTy;
          break;
        }
      }
      TCI.IsRefParam.push_back(IsRef);
      TCI.IsExclusiveRef.push_back(IsExcl);
      TCI.PointeeTypes.push_back(PT);
    }
    Transformed[F] = TCI;
  }

  if (Transformed.empty())
    return true; // nothing to transform

  // Phase 2: transform all call sites of transformed callees.
  // Collect call sites first (transforming modifies the IR).
  struct CallSite {
    CallInst *CI;
    Function *OldCallee;
  };
  std::vector<CallSite> CallSites;
  for (Function &F : M) {
    if (F.isDeclaration())
      continue;
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        auto *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (Callee && Transformed.count(Callee)) {
          CallSites.push_back({CI, Callee});
          AffectedFunctions.insert(&F);
        }
      }
    }
  }

  for (const CallSite &CS : CallSites) {
    if (!transformCallSite(CS.CI, Transformed[CS.OldCallee], Result))
      return false;
  }

  // Phase 3: replace old callees with new ones (same name), erase old.
  for (auto &Pair : Transformed) {
    Function *OldF = Pair.first;
    Function *NewF = Pair.second.NewF;
    std::string Name = OldF->getName().str();
    OldF->setName(Name + ".old");
    NewF->setName(Name);
    AffectedFunctions.erase(OldF);
    AffectedFunctions.insert(NewF);
    // LOW-5 fix (Watchdog): guard the erasure with a use-empty check.
    // Call-site collection only handles CallInst; an InvokeInst/CallBr to a
    // transformed callee would be missed, leaving a dangling use. Fail
    // closed rather than crash on erasure.
    if (!OldF->use_empty()) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-068";
      D.Message = "transformed callee '" + Name +
                  "' has residual uses (non-CallInst call sites such as "
                  "invoke/callbr are not transformed)";
      Result.Diags.push_back(std::move(D));
      return false;
    }
    OldF->eraseFromParent();
  }

  // Phase 4: run mem2reg on affected functions (their ref-passing allocas
  // are now load/store-only).
  for (Function *F : AffectedFunctions) {
    if (F->isDeclaration())
      continue;
    std::vector<AllocaInst *> PromotableAllocas;
    for (BasicBlock &BB : *F) {
      for (Instruction &I : BB) {
        auto *AI = dyn_cast<AllocaInst>(&I);
        if (!AI)
          continue;
        bool OnlyLoadStore = true;
        for (User *U : AI->users()) {
          if (!isa<LoadInst>(U) && !isa<StoreInst>(U) &&
              !isa<DbgInfoIntrinsic>(U) && !isa<LifetimeIntrinsic>(U)) {
            OnlyLoadStore = false;
            break;
          }
        }
        if (OnlyLoadStore)
          PromotableAllocas.push_back(AI);
      }
    }
    if (!PromotableAllocas.empty()) {
      DominatorTree DT(*F);
      PromoteMemToReg(PromotableAllocas, DT, nullptr);
    }
  }

  // Phase 5: fail-closed post-transform pointer-freedom check on affected
  // functions only (opaque inet intrinsic bodies and unrelated functions
  // legitimately contain pointers and are NOT checked here — they are
  // covered by AllowedIRCheck's scoped rejection).
  for (Function *F : AffectedFunctions) {
    if (F->isDeclaration())
      continue;
    for (Argument &Arg : F->args()) {
      if (Arg.getType()->isPointerTy()) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-064";
        D.Message = "residual pointer-typed parameter in function '" +
                    F->getName().str() + "' after RefToWirePair";
        if (const DISubprogram *SP = F->getSubprogram()) {
          D.Loc.File = SP->getFilename().str();
          D.Loc.Line = SP->getLine();
        }
        Result.Diags.push_back(std::move(D));
        return false;
      }
    }
    for (BasicBlock &BB : *F) {
      for (Instruction &I : BB) {
        if (I.getType()->isPointerTy() && !isa<AllocaInst>(&I)) {
          MiddleEndDiagnostic D;
          D.Code = "LOOM-MID-064";
          D.Message = "residual pointer-typed instruction in function '" +
                      F->getName().str() + "' after RefToWirePair";
          if (I.getDebugLoc()) {
            D.Loc.Line = I.getDebugLoc().getLine();
            D.Loc.Column = I.getDebugLoc().getCol();
          }
          Result.Diags.push_back(std::move(D));
          return false;
        }
        if (auto *AI = dyn_cast<AllocaInst>(&I)) {
          for (User *U : AI->users()) {
            if (!isa<LoadInst>(U) && !isa<StoreInst>(U) &&
                !isa<DbgInfoIntrinsic>(U) && !isa<LifetimeIntrinsic>(U)) {
              MiddleEndDiagnostic D;
              D.Code = "LOOM-MID-064";
              D.Message = "residual alloca with non-load/store use in "
                          "function '" + F->getName().str() +
                          "' after RefToWirePair";
              Result.Diags.push_back(std::move(D));
              return false;
            }
          }
        }
      }
    }
  }

  // Phase 6: verify the module is still valid LLVM IR.
  std::string VerifyErr;
  raw_string_ostream VerifyOS(VerifyErr);
  if (verifyModule(M, &VerifyOS)) {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-064";
    D.Message = "LLVM IR verification failed after RefToWirePair: " + VerifyErr;
    Result.Diags.push_back(std::move(D));
    return false;
  }

  return true;
}

} // namespace loom::middleend

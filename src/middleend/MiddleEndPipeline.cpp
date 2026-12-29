//===- MiddleEndPipeline.cpp - Loom Phase 2 middle-end pipeline ----------===//
//
// Loom Phase 2, tickets T-402/T-403/T-406 (2026-12-25).
// Implements the mandatory pass order (architecture §2):
//   curated -O3 cleanup → allowed-IR check → single-IO-root check →
//   IO-effect analysis → RefToWirePair → LinearizeSSA → Net IR construction.
//
// PD-1: pure interaction nets only.
//
//===----------------------------------------------------------------------===//

#include "MiddleEndPipeline.h"
#include "AllowedIRContract.h"
#include "CuratedPipeline.h"
#include "NetIR.h"

#include "metadata/SideTable.h"

#include "llvm/ADT/SmallString.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"

#include <deque>
#include <map>
#include <set>
#include <sstream>

using namespace llvm;

#ifndef LOOM_INCLUDE_DIR
#define LOOM_INCLUDE_DIR "include"
#endif

namespace loom::middleend {

/// Returns true if the function name mangles to an inet::io_* intrinsic.
/// (spec §7.1 approved opaque intrinsics; their native reference
/// implementations in include/inet/intrinsics.hpp are not checked or
/// lowered — calls to them become IO intrinsic nodes at the call site.)
/// Defined at file scope so all pipeline steps share one definition.
static bool isIOIntrinsicName(llvm::StringRef Name) {
  // Exact Itanium mangled-name prefixes for approved inet::io_* intrinsics
  // (spec §7.1). NOT substring matching — user functions must not evade
  // the contract via name similarity (Watchdog F2).
  // _ZN4inet8io_startEv           inet::io_start()
  // _ZN4inet13io_print_charE...   inet::io_print_char(...)
  // _ZN4inet13io_print_byteE...   inet::io_print_byte(...)
  // _ZN4inet8io_flushE...         inet::io_flush(...)
  // _ZN4inet11io_read_byteE...    inet::io_read_byte(...)
  // _ZN4inet11io_read_charE...    inet::io_read_char(...)
  // _ZN4inet9io_finishE...        inet::io_finish(...)
  static const char *Prefixes[] = {
      "_ZN4inet8io_startEv",
      "_ZN4inet13io_print_charE",
      "_ZN4inet13io_print_byteE",
      "_ZN4inet8io_flushE",
      "_ZN4inet11io_read_byteE",
      "_ZN4inet11io_read_charE",
      "_ZN4inet9io_finishE",
  };
  for (const char *P : Prefixes)
    if (Name.starts_with(P))
      return true;
  return false;
}

/// Returns true if the function's debug info places it in the CANONICAL Loom
/// public-header directory (<LOOM_INCLUDE_DIR>/inet/). These are approved
/// opaque header internals (spec §2.1) — their native reference
/// implementations are not checked or lowered to net IR.
///
/// Watchdog N-1 (Stage A closeout, 2026-12-28): the previous trailing-
/// component match exempted ANY user path ending in
/// <dir>/include/inet/{core,tree,intrinsics}.hpp from all middle-end checks
/// (empirically demonstrated with a poisoned proj/include/inet/tree.hpp).
/// This now mirrors the frontend convention (src/frontend/
/// LoomNamespaceUtils.h): paths are canonicalized with real_path (symlinks
/// resolved) and compared as a directory prefix against the canonical
/// <LOOM_INCLUDE_DIR>/inet.
///
/// Trust model (Watchdog MEDIUM-2, recorded honestly): the check compares
/// canonicalized debug-path STRINGS, never file content — a hand-crafted .ll
/// can spoof an absolute canonical path and exempt an arbitrary body (the old
/// component match was strictly easier to spoof; this narrows but does not
/// close that class). Relative path claims are never exempt (fail-closed,
/// cwd-independent). The end-to-end pipeline is unaffected because the
/// Phase 1 frontend gates real source before any .ll exists; the exposure is
/// standalone middle-end-driver runs on hand-crafted .ll, and an exempt
/// function still cannot be called end-to-end (emitter LOOM-BE-030).
static bool isInLoomPublicHeader(const llvm::Function &F) {
  const llvm::DISubprogram *SP = F.getSubprogram();
  if (!SP)
    return false;
  llvm::SmallString<256> FilePath;
  llvm::StringRef File = SP->getFilename();
  if (File.empty())
    return false;
  if (File.starts_with("/")) {
    FilePath = File;
  } else {
    llvm::StringRef Dir = SP->getDirectory();
    FilePath = Dir;
    if (!FilePath.empty() && FilePath.back() != '/')
      FilePath.push_back('/');
    FilePath.append(File);
  }
  // Fail-closed on relative debug paths (Watchdog MEDIUM-2): a relative
  // claim cannot be verified against the canonical include directory
  // independently of the process cwd, so it is NEVER exempt — verdicts are
  // cwd-independent by construction. emit_ir.py produces absolute header
  // directories (absolute -I), so real pipeline output is unaffected;
  // hand-crafted .ll with relative claims is checked rather than exempted.
  if (!llvm::sys::path::is_absolute(FilePath))
    return false;
  namespace fs = llvm::sys::fs;
  namespace path = llvm::sys::path;
  llvm::SmallString<256> InetDir(LOOM_INCLUDE_DIR);
  path::append(InetDir, "inet");
  llvm::SmallString<256> RealFile, RealDir;
  std::error_code FileEC = fs::real_path(FilePath, RealFile);
  std::error_code DirEC = fs::real_path(InetDir, RealDir);
  // Fall back to the as-given paths (made absolute, dots removed) when
  // real_path fails; LOOM_INCLUDE_DIR is absolute in the CMake build.
  llvm::SmallString<256> AbsFile(FileEC ? FilePath : RealFile);
  llvm::SmallString<256> AbsDir(DirEC ? InetDir : RealDir);
  if (FileEC)
    fs::make_absolute(AbsFile);
  if (DirEC)
    fs::make_absolute(AbsDir);
  path::remove_dots(AbsFile, /*remove_dot_dot=*/true);
  path::remove_dots(AbsDir, /*remove_dot_dot=*/true);
  llvm::StringRef FileS(AbsFile);
  llvm::StringRef DirS(AbsDir);
  if (!FileS.starts_with(DirS))
    return false;
  llvm::StringRef Rest = FileS.drop_front(DirS.size());
  return Rest.starts_with("/") && Rest.size() > 1;
}

//===----------------------------------------------------------------------===//
// MiddleEndDiagnostic
//===----------------------------------------------------------------------===//

std::string MiddleEndDiagnostic::str() const {
  std::string S = "[" + Code + "] " + Message;
  if (Loc.valid())
    S += " (at " + Loc.str() + ")";
  return S;
}

bool MiddleEndResult::hasErrors() const {
  for (const MiddleEndDiagnostic &D : Diags)
    if (D.IsError)
      return true;
  return false;
}

//===----------------------------------------------------------------------===//
// loadLLModule
//===----------------------------------------------------------------------===//

std::unique_ptr<llvm::Module> loadLLModule(llvm::LLVMContext &Ctx,
                                           const std::string &Path,
                                           std::string &Error) {
  SMDiagnostic Err;
  std::unique_ptr<Module> M = parseIRFile(Path, Err, Ctx);
  if (!M) {
    std::string S;
    raw_string_ostream OS(S);
    Err.print("loom-middleend", OS);
    Error = S;
    return nullptr;
  }
  return M;
}

//===----------------------------------------------------------------------===//
// Step 0: Degenerate-CFG check — protect the curated cleanup pipeline
//===----------------------------------------------------------------------===//

namespace {

/// Watchdog round-2 N-3: hand-crafted (valid-but-degenerate) IR whose basic
/// block branches to itself crashes upstream LLVM 23.1.5 SimplifyCFG
/// (removeUnreachableBlocks) inside the curated cleanup, before any Loom
/// check runs — a SIGSEGV with no Loom diagnostic, violating spec §8.2
/// ("invalid input MUST NOT crash the compiler"). clang-emitted source was
/// not observed to produce this shape, but the driver accepts arbitrary .ll
/// input, so scan for self-referential blocks BEFORE cleanup and clean-reject.
/// Any such block is a loop v1 cannot lower anyway (control-flow lowering is
/// a recorded Phase 2B blocker), so the rejection is conservative-sound.
/// Note: this is a targeted mitigation for the demonstrated crash class;
/// other degenerate-but-valid shapes crashing upstream passes are unknown.
void runDegenerateCFGCheck(Module &M, MiddleEndResult &Result) {
  for (Function &F : M) {
    if (F.isDeclaration())
      continue;
    for (BasicBlock &BB : F) {
      const Instruction *Term = BB.getTerminator();
      if (!Term)
        continue;
      for (const BasicBlock *Succ : successors(Term)) {
        if (Succ == &BB) {
          MiddleEndDiagnostic D;
          D.Code = "LOOM-MID-083";
          D.Message = "degenerate CFG: basic block branches to itself in "
                      "function '" +
                      F.getName().str() +
                      "'; curated cleanup cannot process self-referential "
                      "blocks (upstream LLVM 23.1.5 SimplifyCFG crash) and "
                      "v1 control-flow lowering is not implemented — "
                      "clean-reject (spec §8.2)";
          if (const DISubprogram *SP = F.getSubprogram()) {
            D.Loc.File = SP->getFilename().str();
            D.Loc.Line = SP->getLine();
          }
          Result.Diags.push_back(std::move(D));
          return;
        }
      }
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 1: CuratedCleanup — run the curated -O3 pass pipeline
//===----------------------------------------------------------------------===//

namespace {

void runCuratedCleanup(Module &M, MiddleEndResult &Result,
                       const MiddleEndOptions &Options) {
  PassBuilder PB;
  LoopAnalysisManager LAM;
  FunctionAnalysisManager FAM;
  CGSCCAnalysisManager CGAM;
  ModuleAnalysisManager MAM;

  PB.registerModuleAnalyses(MAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerLoopAnalyses(LAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

  // Build the curated pipeline string from the configuration.
  // The configuration disables loop/SLP vectorization and LoopIdiomRecognize
  // by simply not including them (kickoff invariant 1). The pipeline string
  // already includes the module(...) wrapper with correct pass nesting
  // (verified against LLVM 23.1.5 PassBuilder).
  std::string Pipeline = CuratedPipelineConfig::pipelineString();

  if (Options.EmitAuditRecord) {
    MiddleEndDiagnostic Note;
    Note.Code = "LOOM-MID-000";
    Note.IsError = false;
    Note.Message = CuratedPipelineConfig::auditRecord();
    Result.Diags.push_back(std::move(Note));
  }

  ModulePassManager MPM;
  if (auto Err = PB.parsePassPipeline(MPM, Pipeline)) {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-001";
    D.Message = "failed to build curated pass pipeline: " +
                toString(std::move(Err));
    Result.Diags.push_back(std::move(D));
    return;
  }
  MPM.run(M, MAM);

  // Verify the module is still valid LLVM IR after cleanup.
  std::string VerifyErr;
  raw_string_ostream VOS(VerifyErr);
  if (verifyModule(M, &VOS)) {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-002";
    D.Message = "curated cleanup produced invalid LLVM IR: " + VerifyErr;
    Result.Diags.push_back(std::move(D));
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 2: AllowedIRCheck — verify post-cleanup IR against the contract
//===----------------------------------------------------------------------===//

namespace {

/// Maps an LLVM type to a NetType, or returns false if the type is not in
/// the allowed post-cleanup subset (architecture §5.2).
bool llvmTypeToNetType(Type *Ty, NetType &Out, MiddleEndDiagnostic &Diag) {
  if (Ty->isVoidTy()) {
    // void is allowed for return types; represented as empty returns list.
    // Set Out to a placeholder Bool (unused for void) to avoid the default
    // invalid type leaking into serialization.
    Out = NetType::boolean();
    return true;
  }
  if (Ty->isIntegerTy()) {
    unsigned Width = Ty->getIntegerBitWidth();
    if (Width == 1) {
      // i1: allowed only as control condition; legalized to Bool.
      Out = NetType::boolean();
      return true;
    }
    if (Width == 8 || Width == 16 || Width == 32) {
      // Signedness is not encoded in LLVM integer types; the side table
      // provides it. Default to unsigned here; RefToWirePair refines using
      // side-table metadata.
      Out = NetType::n32(Width, /*IsSigned=*/false);
      return true;
    }
    Diag.Code = "LOOM-MID-010";
    Diag.Message = "unapproved integer width i" + std::to_string(Width) +
                   " (approved: i1/i8/i16/i32; u64/i64/i128/odd rejected per "
                   "AIR-SCALAR-002/003/004)";
    return false;
  }
  if (Ty->isFloatTy()) {
    Out = NetType::f32();
    return true;
  }
  if (Ty->isDoubleTy()) {
    Out = NetType::f64();
    return true;
  }
  if (Ty->isPointerTy()) {
    Diag.Code = "LOOM-MID-011";
    Diag.Message = "raw pointer type in post-cleanup IR (AIR-MEM-003/004: "
                   "range_for __begin/__end and all raw pointers must be "
                   "eliminated by curated cleanup; no raw-pointer loophole)";
    return false;
  }
  if (Ty->isVectorTy()) {
    Diag.Code = "LOOM-MID-012";
    Diag.Message = "vector type in post-cleanup IR (AIR-VEC-001: loop/SLP "
                   "vectorization is disabled; vectors are rejected)";
    return false;
  }
  if (Ty->isArrayTy()) {
    // Fixed arrays are handled via SROA field-level read sets; a residual
    // array type means SROA did not fully scalarize.
    Diag.Code = "LOOM-MID-013";
    Diag.Message = "residual array type after SROA (AIR-MEM-002: aggregate "
                   "operations must be scalarized before the contract check)";
    return false;
  }
  if (Ty->isStructTy()) {
    // F9 FIX: residual struct types after SROA mean the aggregate was not
    // fully scalarized. Field-wise lowering is not implemented in v1 —
    // clean-reject rather than accept-and-mislower (Watchdog F9).
    Diag.Code = "LOOM-MID-015";
    Diag.Message = "residual struct type after SROA (aggregate field-wise "
                   "lowering not implemented in v1; AIR-MEM-002)";
    return false;
  }
  Diag.Code = "LOOM-MID-014";
  Diag.Message = "unsupported LLVM type in post-cleanup IR";
  return false;
}

/// Checks whether an instruction is an approved operation under the
/// post-cleanup contract.
bool checkInstruction(Instruction &I, MiddleEndResult &Result) {
  MiddleEndDiagnostic Diag;
  // DebugLoc may be invalid (e.g. for instructions introduced by cleanup);
  // guard before accessing line/col.
  if (I.getDebugLoc()) {
    Diag.Loc.Line = I.getDebugLoc().getLine();
    Diag.Loc.Column = I.getDebugLoc().getCol();
  }
  if (const DISubprogram *SP = I.getFunction()->getSubprogram())
    Diag.Loc.File = SP->getFilename().str();

  // Reject raw-pointer memory intrinsics (AIR-MEM-001).
  if (isa<MemCpyInst>(I) || isa<MemSetInst>(I) || isa<MemMoveInst>(I)) {
    Diag.Code = "LOOM-MID-020";
    Diag.Message = "llvm.memcpy/memset/memmove in net-lowered IR "
                   "(AIR-MEM-001: raw-pointer memory intrinsics rejected)";
    Result.Diags.push_back(std::move(Diag));
    return false;
  }

  // Reject all pointer-typed values (AIR-MEM-004).
  if (I.getType()->isPointerTy()) {
    Diag.Code = "LOOM-MID-021";
    Diag.Message = "pointer-typed SSA value in post-cleanup IR (AIR-MEM-004)";
    Result.Diags.push_back(std::move(Diag));
    return false;
  }

  // Reject vector-typed values (AIR-VEC-001).
  if (I.getType()->isVectorTy()) {
    Diag.Code = "LOOM-MID-022";
    Diag.Message = "vector-typed SSA value (AIR-VEC-001)";
    Result.Diags.push_back(std::move(Diag));
    return false;
  }

  // Reject live undef values (AIR-UNDEF-001).
  for (Value *Op : I.operands()) {
    if (isa<UndefValue>(Op)) {
      Diag.Code = "LOOM-MID-028";
      Diag.Message = "live undef value in net-lowered IR (AIR-UNDEF-001)";
      Result.Diags.push_back(std::move(Diag));
      return false;
    }
    if (isa<PoisonValue>(Op)) {
      Diag.Code = "LOOM-MID-029";
      Diag.Message = "live poison value in net-lowered IR (AIR-UNDEF-002)";
      Result.Diags.push_back(std::move(Diag));
      return false;
    }
  }

  // Reject unlegalized freeze (AIR-UNDEF-003).
  if (isa<FreezeInst>(I)) {
    Diag.Code = "LOOM-MID-023";
    Diag.Message = "unlegalized freeze instruction (AIR-UNDEF-003)";
    Result.Diags.push_back(std::move(Diag));
    return false;
  }

  // Check select safety (AIR-SELECT-001/002/003).
  if (SelectInst *SI = dyn_cast<SelectInst>(&I)) {
    // A select is only allowed when both operands are pure, non-trapping,
    // and guaranteed-terminating. We conservatively check: operands must be
    // constants, arguments, or results of approved pure scalar ops.
    auto IsSafeOperand = [](Value *V) -> bool {
      if (isa<Constant>(V) || isa<Argument>(V))
        return true;
      if (Instruction *VI = dyn_cast<Instruction>(V)) {
        // Comparisons and casts are pure and non-trapping.
        if (isa<ICmpInst>(VI) || isa<FCmpInst>(VI) || isa<CastInst>(VI))
          return true;
        // BinaryOperators: only non-trapping opcodes are safe. div/rem
        // (SDiv/UDiv/SRem/URem/FDiv/FRem) can trap (divide-by-zero) and
        // must NOT appear in eager select operands (AIR-SELECT-002,
        // kickoff invariant 4).
        if (auto *BO = dyn_cast<BinaryOperator>(VI)) {
          switch (BO->getOpcode()) {
          case Instruction::Add: case Instruction::FAdd:
          case Instruction::Sub: case Instruction::FSub:
          case Instruction::Mul: case Instruction::FMul:
            return true;
          default:
            return false; // div/rem/shifts/bitwise: reject
          }
        }
        // Calls, loads, PHI, select, everything else: NOT safe.
        return false;
      }
      return false;
    };
    if (!IsSafeOperand(SI->getTrueValue()) ||
        !IsSafeOperand(SI->getFalseValue())) {
      Diag.Code = "LOOM-MID-024";
      Diag.Message = "unsafe select: operand may be trapping, diverging, or "
                     "effect-bearing (AIR-SELECT-002; kickoff invariant 4)";
      Result.Diags.push_back(std::move(Diag));
      return false;
    }
  }

  // Check for calls to unknown/unapproved functions (AIR-CALL-001).
  if (CallInst *CI = dyn_cast<CallInst>(&I)) {
    Function *Callee = CI->getCalledFunction();
    if (!Callee) {
      Diag.Code = "LOOM-MID-025";
      Diag.Message = "indirect call in post-cleanup IR (AIR-CALL-001: only "
                     "approved direct calls allowed)";
      Result.Diags.push_back(std::move(Diag));
      return false;
    }
    // Allow intrinsic calls that are approved (none at this stage — all
    // memory intrinsics are rejected above). Allow direct calls to functions
    // defined in the module or declared as approved intrinsics.
    StringRef Name = Callee->getName();
    if (Callee->isDeclaration() && !Name.starts_with("llvm.")) {
      // External declaration that is not an LLVM intrinsic. Allow approved
      // inet::io_* intrinsics (spec §7.1); reject everything else.
      if (!isIOIntrinsicName(Name)) {
        Diag.Code = "LOOM-MID-026";
        Diag.Message = "call to unapproved external function '" +
                       Name.str() + "' (AIR-CALL-001)";
        Result.Diags.push_back(std::move(Diag));
        return false;
      }
    }
    // Reject LLVM intrinsics other than debug/lifetime (which are removed
    // by cleanup) — especially memory intrinsics.
    if (Name.starts_with("llvm.") &&
        !Name.starts_with("llvm.dbg") &&
        !Name.starts_with("llvm.lifetime")) {
      Diag.Code = "LOOM-MID-027";
      Diag.Message = "LLVM intrinsic '" + Name.str() +
                     "' in net-lowered IR (only dbg/lifetime allowed; "
                     "memory/vector intrinsics rejected)";
      Result.Diags.push_back(std::move(Diag));
      return false;
    }
  }

  // Check operand types are in the allowed subset.
  NetType T;
  MiddleEndDiagnostic TypeDiag;
  if (!I.getType()->isVoidTy() &&
      !llvmTypeToNetType(I.getType(), T, TypeDiag)) {
    TypeDiag.Loc = Diag.Loc;
    Result.Diags.push_back(std::move(TypeDiag));
    return false;
  }

  return true;
}

/// Checks CFG reducibility (AIR-CFG-001). A simple heuristic: reject
/// functions with indirect branches or blockaddress usage.
bool checkCFGReducible(Function &F, MiddleEndResult &Result) {
  for (BasicBlock &BB : F) {
    if (isa<IndirectBrInst>(BB.getTerminator())) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-030";
      D.Message = "indirect branch: irreducible/unsupported CFG (AIR-CFG-001)";
      if (const DISubprogram *SP = F.getSubprogram())
        D.Loc.File = SP->getFilename().str();
      D.Loc.Line = F.getSubprogram() ? F.getSubprogram()->getLine() : 0;
      Result.Diags.push_back(std::move(D));
      return false;
    }
    if (BB.hasAddressTaken()) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-031";
      D.Message = "block address taken: potentially irreducible CFG "
                  "(AIR-CFG-001)";
      Result.Diags.push_back(std::move(D));
      return false;
    }
  }
  return true;
}

void runAllowedIRCheck(Module &M, MiddleEndResult &Result) {
  for (Function &F : M) {
    if (F.isDeclaration())
      continue;
    // Skip LLVM intrinsic declarations and debug intrinsics.
    if (F.getName().starts_with("llvm."))
      continue;
    // Skip inet::io_* intrinsic bodies: these are approved opaque
    // intrinsics (spec §2.1 Opaque-Builtin Boundary, §7.1). Their native
    // reference implementations in include/inet/intrinsics.hpp use stdio
    // (fputc/fflush) and raw pointers internally; the Loom lowering treats
    // calls to them as IO intrinsic nodes, not as user code to verify.
    if (isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;

    if (!checkCFGReducible(F, Result))
      continue;

    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        // Skip debug intrinsics and lifetime markers.
        if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
          continue;
        checkInstruction(I, Result);
      }
    }

    // Check function signature types.
    for (Argument &Arg : F.args()) {
      NetType T;
      MiddleEndDiagnostic D;
      if (!llvmTypeToNetType(Arg.getType(), T, D)) {
        if (const DISubprogram *SP = F.getSubprogram())
          D.Loc.File = SP->getFilename().str();
        Result.Diags.push_back(std::move(D));
      }
    }
    NetType RT;
    MiddleEndDiagnostic RTD;
    if (!F.getReturnType()->isVoidTy() &&
        !llvmTypeToNetType(F.getReturnType(), RT, RTD)) {
      Result.Diags.push_back(std::move(RTD));
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 3: SingleIORootCheck — dynamic single-IO-root across call graph
//===----------------------------------------------------------------------===//

namespace {

/// Returns true if the function name mangles to an inet::io_start call.
/// F2 FIX: exact mangled-name match, not substring.
bool isIOStart(const Function &F) {
  return F.getName().starts_with("_ZN4inet8io_startEv");
}

/// Returns true if the function name mangles to any inet::io_* intrinsic.
/// F2 FIX: exact prefix matching via isIOIntrinsicName.
bool isIOIntrinsic(const Function &F) {
  return isIOIntrinsicName(F.getName());
}

void runSingleIORootCheck(Module &M, MiddleEndResult &Result) {
  // Build the call graph and find all functions that can reach an io_start.
  // The rule (spec §6.3 item 3, kickoff Lane A): at most one dynamic
  // io_start() root can execute across the entry path/call graph. This
  // rejects: helper-function fan-out (two helpers each calling io_start),
  // conditional double starts across calls, and recursive/re-entrant
  // io_start() paths.

  // Step 1: build the call graph and record every evaluated io_start()
  // call site. Unevaluated mentions (noexcept/decltype/sizeof/requires)
  // produce no IR call and are not counted. Opaque/approved boundaries
  // (llvm.* intrinsics, inet::io_* bodies, Loom public header internals)
  // are skipped consistently with runLinearizeSSA.
  std::map<std::string, std::set<std::string>> CallGraph; // caller -> callees
  std::map<std::string, std::vector<const CallInst *>> IOStartSites;
  // N-2 (Watchdog Stage A closeout, 2026-12-28): every direct call site,
  // callee -> [(caller, CI)], for the dynamic-execution counting in Step 2b.
  std::map<std::string, std::vector<std::pair<std::string, CallInst *>>>
      CallSites;

  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm.") ||
        isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        if (CallInst *CI = dyn_cast<CallInst>(&I)) {
          Function *Callee = CI->getCalledFunction();
          if (!Callee)
            continue;
          CallGraph[F.getName().str()].insert(Callee->getName().str());
          CallSites[Callee->getName().str()].push_back(
              {F.getName().str(), CI});
          if (isIOStart(*Callee))
            IOStartSites[F.getName().str()].push_back(CI);
        }
      }
    }
  }

  // Step 2 (Watchdog F-4 fix): every defined function is a potential entry
  // (the emitter's --entry can name any function; Loom corpus files have no
  // main), so analyze EACH function's reachable io_start call SITES. The
  // previous version analyzed one arbitrarily-chosen entry (module-order
  // dependent) and counted caller functions rather than sites, so additional
  // dynamic io_start roots escaped the check. Reject if any function can
  // reach more than one distinct evaluated io_start site.
  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm.") ||
        isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    std::set<std::string> Reachable;
    std::vector<std::string> Worklist = {F.getName().str()};
    while (!Worklist.empty()) {
      std::string Cur = Worklist.back();
      Worklist.pop_back();
      if (Reachable.count(Cur))
        continue;
      Reachable.insert(Cur);
      auto It = CallGraph.find(Cur);
      if (It != CallGraph.end())
        for (const std::string &Callee : It->second)
          Worklist.push_back(Callee);
    }
    std::set<const CallInst *> Sites;
    for (const std::string &Name : Reachable) {
      auto It = IOStartSites.find(Name);
      if (It != IOStartSites.end())
        Sites.insert(It->second.begin(), It->second.end());
    }
    if (Sites.size() > 1) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-040";
      D.Message = "dynamic single-IO-root violation (AIR-IOROOT-001, spec "
                  "§6.3 item 3): " +
                  std::to_string(Sites.size()) +
                  " distinct evaluated io_start() call sites are reachable "
                  "from function '" +
                  F.getName().str() +
                  "' (helper fan-out / conditional double start across "
                  "calls)";
      if (const DISubprogram *SP = F.getSubprogram()) {
        D.Loc.File = SP->getFilename().str();
        D.Loc.Line = SP->getLine();
      }
      Result.Diags.push_back(std::move(D));
      return;
    }
  }

  // Step 2b (Watchdog N-2, Stage A closeout 2026-12-28): static site
  // counting alone misses ONE static io_start() site executed multiple
  // times dynamically (e.g. a helper containing io_start called twice from
  // the entry — empirically benign under implicit IO threading at the pin,
  // but a spec-letter violation). Spec §6.3 item 3 requires at most one
  // DYNAMIC io_start() root across the entry path/call graph, so
  // conservatively reject every shape where a single site can execute more
  // than once:
  //   (a) an io_start-reachable function with >=2 distinct call sites
  //       inside the entry's reachable call graph;
  //   (b) a call site of an io_start-reachable function inside a loop body;
  //   (c) an io_start-reachable function on a call cycle (recursion through
  //       intermediaries; MID-042 below covers only direct io_start
  //       callers reaching themselves).
  //
  // Accepted conservatism (Watchdog LOW-1, recorded honestly): mutually
  // exclusive call shapes (e.g. `if (c) helper(); else helper();` with
  // io_start inside helper) are rejected by (a) although exactly one call
  // executes dynamically — a path-sensitive exemption requires the Phase 2B
  // control-flow structuring work and is deferred to it. Spec §6.3 item 3
  // mandates conservative checking.

  // IoReaching: functions that can reach an evaluated io_start() site
  // (reverse reachability over the call graph).
  std::map<std::string, std::set<std::string>> RevGraph; // callee -> callers
  for (const auto &[Caller, Callees] : CallGraph)
    for (const std::string &Callee : Callees)
      RevGraph[Callee].insert(Caller);
  std::set<std::string> IoReaching;
  {
    std::vector<std::string> WL;
    for (const auto &[Caller, Sites] : IOStartSites)
      WL.push_back(Caller);
    while (!WL.empty()) {
      std::string Cur = WL.back();
      WL.pop_back();
      if (IoReaching.count(Cur))
        continue;
      IoReaching.insert(Cur);
      auto It = RevGraph.find(Cur);
      if (It != RevGraph.end())
        for (const std::string &Caller : It->second)
          WL.push_back(Caller);
    }
  }

  auto rejectMID043 = [&](const std::string &Msg,
                          const Function *LocF) -> void {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-043";
    D.Message = Msg;
    if (LocF)
      if (const DISubprogram *SP = LocF->getSubprogram()) {
        D.Loc.File = SP->getFilename().str();
        D.Loc.Line = SP->getLine();
      }
    Result.Diags.push_back(std::move(D));
  };

  // (d) the io_start sites THEMSELVES (Watchdog HIGH-1, Stage A closeout
  // round 1): an evaluated io_start() call inside a loop body executes once
  // per iteration from ONE static site — the shape checks (a)/(b) cannot see,
  // because they examine call sites OF io_start-reachable functions, never
  // the io_start call instruction itself. Note (Watchdog round-2 wording
  // correction): the Phase 1 effects lane emits LOOM-EFF-005 for
  // source-level io_start-in-loop, but that lane is NOT in the emit_ir.py
  // path (metadata lane only) — this middle-end check is the operative layer
  // for real-source .ll as well as hand-crafted input, and stays live the
  // moment Phase 2B lands control-flow lowering (arch §5.9).
  for (const auto &[Caller, Sites] : IOStartSites) {
    for (const CallInst *CI : Sites) {
      if (const Function *CallerF = CI->getFunction()) {
        DominatorTree DT(*const_cast<Function *>(CallerF));
        LoopInfo LI(DT);
        if (LI.getLoopFor(CI->getParent())) {
          rejectMID043(
              "dynamic single-IO-root violation (AIR-IOROOT-001, spec §6.3 "
              "item 3): evaluated io_start() call site inside a loop body in "
              "function '" +
                  Caller +
                  "' executes once per iteration from one static site",
              CallerF);
          return;
        }
      }
    }
  }

  // (c) call cycles among io_start-reachable functions. Global (not
  // per-entry): every defined function is a potential entry (Step 2 model),
  // so any such cycle is reachable from some entry.
  for (const std::string &Start : IoReaching) {
    std::set<std::string> Visited;
    std::vector<std::string> WL = {Start};
    while (!WL.empty()) {
      std::string Cur = WL.back();
      WL.pop_back();
      auto It = CallGraph.find(Cur);
      if (It == CallGraph.end())
        continue;
      for (const std::string &Callee : It->second) {
        if (Callee == Start) {
          rejectMID043(
              "dynamic single-IO-root violation (AIR-IOROOT-001, spec §6.3 "
              "item 3): io_start-reachable function '" +
                  Start +
                  "' is on a call cycle, so one static io_start() site can "
                  "execute multiple times dynamically",
              M.getFunction(Start));
          return;
        }
        if (Visited.insert(Callee).second)
          WL.push_back(Callee);
      }
    }
  }

  // (a)+(b) per potential entry (same every-function-is-a-potential-entry
  // model as Step 2).
  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm.") ||
        isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    std::set<std::string> Reachable;
    std::vector<std::string> Worklist = {F.getName().str()};
    while (!Worklist.empty()) {
      std::string Cur = Worklist.back();
      Worklist.pop_back();
      if (Reachable.count(Cur))
        continue;
      Reachable.insert(Cur);
      auto It = CallGraph.find(Cur);
      if (It != CallGraph.end())
        for (const std::string &Callee : It->second)
          Worklist.push_back(Callee);
    }
    for (const std::string &G : Reachable) {
      if (!IoReaching.count(G))
        continue;
      auto It = CallSites.find(G);
      if (It == CallSites.end())
        continue;
      std::set<const CallInst *> InGraphSites;
      for (const auto &[Caller, CI] : It->second) {
        if (!Reachable.count(Caller))
          continue;
        InGraphSites.insert(CI);
        // (b) call site inside a loop body: the callee (and therefore the
        // io_start site it reaches) can execute once per iteration.
        if (Function *CallerF = CI->getFunction()) {
          DominatorTree DT(*CallerF);
          LoopInfo LI(DT);
          if (LI.getLoopFor(CI->getParent())) {
            rejectMID043(
                "dynamic single-IO-root violation (AIR-IOROOT-001, spec "
                "§6.3 item 3): call site of io_start-reachable function '" +
                    G + "' inside a loop body in function '" + Caller +
                    "' (reachable from entry '" + F.getName().str() +
                    "') can execute the io_start() site once per iteration",
                CallerF);
            return;
          }
        }
      }
      if (InGraphSites.size() >= 2) {
        rejectMID043(
            "dynamic single-IO-root violation (AIR-IOROOT-001, spec §6.3 "
            "item 3): io_start-reachable function '" +
                G + "' has " + std::to_string(InGraphSites.size()) +
                " distinct call sites reachable from entry '" +
                F.getName().str() +
                "', so one static io_start() site can execute multiple "
                "times dynamically",
            &F);
        return;
      }
    }
  }

  // Step 3: re-entrancy — an io_start caller that can reach itself through
  // the call graph executes io_start() multiple times dynamically from one
  // static site (recursive io_start). Reaching a DIFFERENT io_start caller
  // is already rejected by the per-function site count in Step 2 (any
  // function reaching both callers reaches two distinct sites).
  for (const auto &[Caller, Sites] : IOStartSites) {
    std::set<std::string> Visited;
    std::vector<std::string> WL = {Caller};
    while (!WL.empty()) {
      std::string Cur = WL.back();
      WL.pop_back();
      if (Visited.count(Cur))
        continue;
      Visited.insert(Cur);
      auto It = CallGraph.find(Cur);
      if (It == CallGraph.end())
        continue;
      for (const std::string &Callee : It->second) {
        if (Callee == Caller) {
          MiddleEndDiagnostic D;
          D.Code = "LOOM-MID-042";
          D.Message = "recursive io_start() path (AIR-IOROOT-001): '" +
                      Caller + "' recursively calls itself and calls "
                      "io_start()";
          Result.Diags.push_back(std::move(D));
          return;
        }
        WL.push_back(Callee);
      }
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 3b: IOEffectAnalysis — transitive IO-effect marking (Stage B CORE-1)
//===----------------------------------------------------------------------===//

namespace {

/// Computes the transitive "performs IO" marking for every function that
/// LinearizeSSA will lower to a NetFunction. The marking is threaded into
/// lowerFunctionToNet so each NetFunction carries HasIO — the single
/// normative source for the emitter's implicit IO-pair threading (the
/// emitter's local fixpoint is deleted; Stage B CORE-1).
///
/// The computation deliberately mirrors what the independent verifier
/// recomputes from the serialized NetIR alone (LOOM-VER-122): same function
/// set (the runLinearizeSSA skip set), same direct-IO definition (a call to
/// any inet::io_* intrinsic in the body — these lower 1:1 to IO node kinds),
/// same call-graph edges (direct calls to functions in the same lowerable
/// set — these lower 1:1 to NetIR Call nodes resolvable in the module).
/// Any divergence between the two computations is a verifier rejection,
/// never a silent mis-emission.
///
/// Pure analysis: emits no diagnostics, never rejects.
void runIOEffectAnalysis(Module &M, std::map<std::string, bool> &Marking) {
  std::map<std::string, std::set<std::string>> CallGraph; // caller -> callees
  for (Function &F : M) {
    // Same skip set as runLinearizeSSA: only functions that become
    // NetFunctions participate in the marking.
    if (F.isDeclaration() || F.getName().starts_with("llvm.") ||
        isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    const std::string Name = F.getName().str();
    Marking[Name] = false;
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        CallInst *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (!Callee)
          continue; // indirect calls are clean-rejected at lowering
        if (isIOIntrinsicName(Callee->getName())) {
          // Direct IO-bearing: the call lowers to an IO node kind.
          Marking[Name] = true;
          continue;
        }
        // Conservative: only direct calls to functions defined in the
        // module (same lowerable set) propagate the effect; calls to
        // declarations / opaque boundaries cannot be resolved and are
        // ignored here exactly as the verifier ignores Call nodes whose
        // callee is absent from the NetModule.
        if (Callee->isDeclaration() ||
            Callee->getName().starts_with("llvm.") ||
            isIOIntrinsicName(Callee->getName()) ||
            isInLoomPublicHeader(*Callee))
          continue;
        CallGraph[Name].insert(Callee->getName().str());
      }
    }
  }

  // Backward fixed-point propagation over the call graph (worklist;
  // mutual recursion / SCCs converge naturally). Deterministic: std::map
  // iterates in sorted name order and the fixpoint is order-independent.
  bool Changed = true;
  while (Changed) {
    Changed = false;
    for (auto &[Name, HasIO] : Marking) {
      if (HasIO)
        continue;
      auto It = CallGraph.find(Name);
      if (It == CallGraph.end())
        continue;
      for (const std::string &Callee : It->second) {
        auto MarkIt = Marking.find(Callee);
        if (MarkIt != Marking.end() && MarkIt->second) {
          HasIO = true;
          Changed = true;
          break;
        }
      }
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 4: RefToWirePair — T& -> (in, out) wire pairs
//===----------------------------------------------------------------------===//

namespace {

/// Records the reference-interface metadata for each function from the side
/// table. NOTE (Watchdog Stage A scout correction): the full IR-level
/// (in, out) wire-pair transformation of architecture §5.3 steps 1-3 is NOT
/// implemented — surviving exclusive T& parameters are clean-rejected downstream
/// (LOOM-MID-060 in lowerFunctionToNet) rather than transformed. This pass
/// validates that every surviving LLVM function boundary is consistent with
/// the side-table record and emits diagnostics for mismatches. References
/// already removed by inlining/SROA require no residual transformation but
/// their side-table records remain mandatory
/// (architecture §4.2).
void runRefToWirePair(Module &M, const loom::metadata::SideTable &ST,
                      MiddleEndResult &Result) {
  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm."))
      continue;
    if (isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue; // approved opaque intrinsics; no wire-pair transformation

    // Look up the side-table record by source location (from debug info).
    const DISubprogram *SP = F.getSubprogram();
    if (!SP)
      continue;

    // Find the matching side-table record. Match on qualified name first,
    // then verify source location.
    const loom::metadata::FunctionRecord *Rec = nullptr;
    for (const loom::metadata::FunctionRecord &R : ST.functions()) {
      // The side table uses source qualified names; the IR uses mangled
      // names. Match on source location (file:line) as the primary key.
      if (R.Loc.Line == SP->getLine() &&
          R.Loc.File.find(SP->getFilename().str()) != std::string::npos) {
        Rec = &R;
        break;
      }
    }

    if (!Rec) {
      // No side-table record. This is acceptable for compiler-generated
      // functions (e.g. inlined lambdas, template instantiations) but we
      // record a note for the audit trail.
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-050";
      D.IsError = false;
      D.Message = "no side-table record for function '" +
                  F.getName().str() + "' (compiler-generated or inlined; "
                  "original interface metadata not available)";
      if (SP) {
        D.Loc.File = SP->getFilename().str();
        D.Loc.Line = SP->getLine();
      }
      Result.Diags.push_back(std::move(D));
      continue;
    }

    // Validate: count exclusive-ref params in the side table vs. pointer
    // params in the IR. After curated cleanup, many references will have
    // been eliminated by SROA/mem2reg/inlining. The side table is the
    // authoritative record of the ORIGINAL interface (architecture §4.2).
    size_t ExclusiveRefCount = 0;
    size_t ReadOnlyRefCount = 0;
    for (const loom::metadata::ParamRecord &P : Rec->Params) {
      if (P.Kind == loom::metadata::RefKind::Exclusive)
        ++ExclusiveRefCount;
      else if (P.Kind == loom::metadata::RefKind::ReadOnly)
        ++ReadOnlyRefCount;
    }

    // Record the wire-pair plan as a note for the audit trail.
    if (ExclusiveRefCount > 0 || ReadOnlyRefCount > 0) {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-051";
      D.IsError = false;
      D.Message = "RefToWirePair plan for '" + Rec->QualifiedName + "': " +
                  std::to_string(ExclusiveRefCount) + " exclusive T& (-> "
                  "(in,out) wire pair), " +
                  std::to_string(ReadOnlyRefCount) +
                  " const T& (-> read-only borrow, no output wire)";
      D.Loc.File = Rec->Loc.File;
      D.Loc.Line = Rec->Loc.Line;
      D.Loc.Column = Rec->Loc.Column;
      Result.Diags.push_back(std::move(D));
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// Step 5: LinearizeSSA — δ/ε insertion + Net IR construction
//===----------------------------------------------------------------------===//

namespace {

/// Maps an LLVM binary operator opcode to a PrimOp.
/// F-A FIX: narrow-width (i8/i16) operations are clean-rejected here.
/// scalar-mapping.md §4 requires explicit masking/sign-extension
/// legalization for narrow types (Mask8/SignExt8 etc.); that legalization
/// is not implemented in v1. Per project convention: clean-reject rather
/// than mis-lower to unmasked 32-bit primitives.
bool mapBinaryOp(unsigned Opcode, bool IsSigned, NetTypeKind TypeKind,
                 PrimOp &Out, std::uint32_t BitWidth = 32) {
  using namespace llvm;
  // F-A: reject narrow-width integer operations (i8/i16) — masking
  // legalization not implemented (scalar-mapping §4).
  if (TypeKind == NetTypeKind::N32 && BitWidth != 32 &&
      Opcode != Instruction::Add && Opcode != Instruction::Sub &&
      Opcode != Instruction::Mul) {
    // Even add/sub/mul on narrow widths need masking per scalar-mapping §4
    // ("unmasked n32 wrap is not sufficient for narrow types"). Reject all.
    return false;
  }
  if (TypeKind == NetTypeKind::N32 && BitWidth != 32) {
    // All narrow-width binops rejected until Mask8/SignExt8 legalization.
    return false;
  }
  switch (Opcode) {
  case Instruction::Add:
    Out = (TypeKind == NetTypeKind::F32) ? PrimOp::F32Add
          : (TypeKind == NetTypeKind::F64) ? PrimOp::F64Add
                                           : PrimOp::N32Add;
    return true;
  case Instruction::FAdd:
    Out = (TypeKind == NetTypeKind::F64) ? PrimOp::F64Add : PrimOp::F32Add;
    return true;
  case Instruction::Sub:
    Out = (TypeKind == NetTypeKind::F32) ? PrimOp::F32Sub
          : (TypeKind == NetTypeKind::F64) ? PrimOp::F64Sub
                                           : PrimOp::N32Sub;
    return true;
  case Instruction::FSub:
    Out = (TypeKind == NetTypeKind::F64) ? PrimOp::F64Sub : PrimOp::F32Sub;
    return true;
  case Instruction::Mul:
    Out = (TypeKind == NetTypeKind::F32) ? PrimOp::F32Mul
          : (TypeKind == NetTypeKind::F64) ? PrimOp::F64Mul
                                           : PrimOp::N32Mul;
    return true;
  case Instruction::FMul:
    Out = (TypeKind == NetTypeKind::F64) ? PrimOp::F64Mul : PrimOp::F32Mul;
    return true;
  case Instruction::SDiv:
    // N2 FIX: SDiv is ALWAYS signed — use I32Div regardless of type
    // signedness (which is unreliable at instruction level).
    Out = PrimOp::I32Div;
    return true;
  case Instruction::UDiv:
    Out = PrimOp::N32Div;
    return true;
  case Instruction::FDiv:
    Out = (TypeKind == NetTypeKind::F64) ? PrimOp::F64Div : PrimOp::F32Div;
    return true;
  case Instruction::SRem:
    // N2 FIX: SRem is ALWAYS signed.
    Out = PrimOp::I32Rem;
    return true;
  case Instruction::URem:
    Out = PrimOp::N32Rem;
    return true;
  case Instruction::Shl:
    Out = PrimOp::N32Shl; // vi:n32:shl (wrapping_shl), pinned built-in
    return true;
  case Instruction::LShr:
    Out = PrimOp::N32Shr; // vi:n32:shr (wrapping_shr), pinned built-in
    return true;
  case Instruction::AShr:
    Out = PrimOp::I32Shr; // vi:i32:shr (wrapping_shr on i32), pinned built-in
    return true;
  case Instruction::And:
    Out = PrimOp::N32And; // vi:n32:and, pinned built-in
    return true;
  case Instruction::Or:
    Out = PrimOp::N32Or; // vi:n32:or, pinned built-in
    return true;
  case Instruction::Xor:
    Out = PrimOp::N32Xor; // vi:n32:xor, pinned built-in
    return true;
  default:
    return false;
  }
}

/// Maps an LLVM comparison predicate to a PrimOp.
/// F-A FIX: narrow-width (i8/i16) comparisons are clean-rejected.
bool mapCmpOp(CmpInst::Predicate Pred, bool IsSigned, NetTypeKind TypeKind,
              PrimOp &Out, std::uint32_t BitWidth = 32) {
  using namespace llvm;
  // F-A: reject narrow-width integer comparisons — legalization not
  // implemented (scalar-mapping §4).
  if (TypeKind == NetTypeKind::N32 && BitWidth != 32)
    return false;
  if (TypeKind == NetTypeKind::F32 || TypeKind == NetTypeKind::F64) {
    bool IsF64 = TypeKind == NetTypeKind::F64;
    switch (Pred) {
    case CmpInst::FCMP_OLT:
      Out = IsF64 ? PrimOp::F64Lt : PrimOp::F32Lt; return true;
    case CmpInst::FCMP_OLE:
      Out = IsF64 ? PrimOp::F64Le : PrimOp::F32Le; return true;
    case CmpInst::FCMP_OEQ:
      Out = IsF64 ? PrimOp::F64Eq : PrimOp::F32Eq; return true;
    case CmpInst::FCMP_OGT:
      // a > b (ordered) === b < a (ordered): exact swapped-operand lowering.
      Out = IsF64 ? PrimOp::F64Gt : PrimOp::F32Gt; return true;
    case CmpInst::FCMP_OGE:
      Out = IsF64 ? PrimOp::F64Ge : PrimOp::F32Ge; return true;
    // N3 FIX: unordered predicates (ULT/ULE/UEQ/UGT/UGE/UNE/UNO) have
    // different NaN semantics from the ordered vi:f32:*/vi:f64:* primitives.
    // Clean-reject rather than mis-lower. Same for ONE (ordered-and-unequal
    // is not the negation of OEQ under NaN).
    default: return false;
    }
  }
  switch (Pred) {
  // N2 FIX: predicate determines signedness, not the (unreliable)
  // type-level IsSigned flag. SLT/SLE are always signed; ULT/ULE always
  // unsigned.
  case CmpInst::ICMP_SLT: Out = PrimOp::I32Lt; return true;
  case CmpInst::ICMP_ULT: Out = PrimOp::N32Lt; return true;
  case CmpInst::ICMP_SLE: Out = PrimOp::I32Le; return true;
  case CmpInst::ICMP_ULE: Out = PrimOp::N32Le; return true;
  case CmpInst::ICMP_EQ: Out = PrimOp::N32Eq; return true;
  case CmpInst::ICMP_NE: Out = PrimOp::N32Neq; return true;
  // Swapped-operand comparisons: a > b === b < a (exact single primitive
  // with operands swapped at emission).
  case CmpInst::ICMP_SGT: Out = PrimOp::I32Gt; return true;
  case CmpInst::ICMP_SGE: Out = PrimOp::I32Ge; return true;
  case CmpInst::ICMP_UGT: Out = PrimOp::N32Gt; return true;
  case CmpInst::ICMP_UGE: Out = PrimOp::N32Ge; return true;
  default: return false;
  }
}

/// Shared lowering machinery for one NetFunction under construction.
///
/// Stage B Core 2 Inc 2 refactor: the state and method bodies here are
/// extracted verbatim from the original lowerFunctionToNet lambdas and
/// inline phase loops, so the flat single-BB path (lowerFunctionToNet,
/// below) and the S1-S4 region-structuring producer (FunctionStructurer)
/// share ONE implementation of instruction mapping, wire legalization
/// (scalar-mapping §4), and δ/ε insertion (architecture §5.5). The flat
/// path drives the methods in the original two-phase order, which
/// preserves its output byte-identically.
struct NetFuncBuilder {
  NetFunction &Out;
  MiddleEndResult &Result;
  NetSourceLoc FuncLoc;
  std::uint32_t NextNodeId = 0;
  std::uint32_t NextWireId = 0;
  std::map<Value *, std::uint32_t> ValueToNode; // Value* -> producer node id
  std::set<std::uint32_t> VoidCallNodes;        // call nodes with void type
  std::map<std::uint32_t, std::uint32_t> NodeToOutputWire;
  std::map<Value *, std::uint32_t> ValueToWire;
  bool LegalizationFailed = false;
  /// Structuring mode (S1-S4 producer): control-flow terminators and phi
  /// nodes are lowered by the region structurer (Branch nodes, live-out
  /// wiring), not by the flat instruction mapping.
  bool StructuringMode = false;

  NetFuncBuilder(NetFunction &O, MiddleEndResult &R, const NetSourceLoc &L)
      : Out(O), Result(R), FuncLoc(L) {}

  std::uint32_t AddNode(NetNodeKind Kind, const NetType &T,
                        const NetSourceLoc &Loc) {
    NetNode N;
    N.Id = NextNodeId++;
    N.Kind = Kind;
    N.Type = T;
    N.Loc = Loc;
    Out.Nodes.push_back(std::move(N));
    return N.Id;
  }

  NetSourceLoc locFor(Instruction &I) {
    NetSourceLoc Loc = FuncLoc;
    if (I.getDebugLoc()) {
      Loc.Line = I.getDebugLoc().getLine();
      Loc.Column = I.getDebugLoc().getCol();
    }
    return Loc;
  }

  enum class NodeResult { Created, Skipped, Rejected };

  /// Phase A for one instruction: create its node, skip deferred
  /// instructions (casts, narrow ops, deferred fcmp chains — rebuilt on
  /// demand by GetWireFor), or clean-reject. Mirrors the original inline
  /// Phase A loop body exactly, including node-id consumption order.
  NodeResult phaseANode(Instruction &I) {
    if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
      return NodeResult::Skipped;

    // Structuring mode: control-flow terminators and phis are lowered by
    // the region structurer, not here. Switch and unreachable still
    // clean-reject (multi-way / degenerate control flow is out of scope).
    if (StructuringMode) {
      if (I.getOpcode() == Instruction::UncondBr ||
          I.getOpcode() == Instruction::CondBr)
        return NodeResult::Skipped;
      if (isa<PHINode>(I))
        return NodeResult::Skipped;
      if (isa<SwitchInst>(I) || isa<UnreachableInst>(I)) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-079";
        Err.Message = std::string("unsupported control-flow terminator '") +
                      I.getOpcodeName() +
                      "' in multi-basic-block function: S1-S4 structuring "
                      "supports acyclic if/else diamonds only (loops, "
                      "switch, irreducible CFGs clean-rejected)";
        Err.Loc = locFor(I);
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
    }

    NetSourceLoc Loc = locFor(I);

    NetType T;
    MiddleEndDiagnostic D;
    if (!llvmTypeToNetType(I.getType(), T, D)) {
      D.Loc = Loc;
      Result.Diags.push_back(std::move(D));
      return NodeResult::Rejected;
    }

    // Casts carry no node of their own: GetWireFor builds the explicit
    // masking / sign-extension legalization chain on demand (scalar-mapping
    // §4). The type check above still rejects casts to unapproved types
    // (i64, pointers, vectors).
    if (isa<CastInst>(&I))
      return NodeResult::Skipped;

    // Narrow-width (i8/i16) binops and cmps are likewise deferred to
    // GetWireFor, which builds operand sign-extension + result masking
    // chains (scalar-mapping §4). These DO occur post-cleanup: instcombine
    // narrows C++'s promoted int arithmetic back to narrow binops.
    if (auto *BO = dyn_cast<BinaryOperator>(&I)) {
      if (BO->getType()->isIntegerTy() &&
          BO->getType()->getIntegerBitWidth() < 32)
        return NodeResult::Skipped;
    }
    if (auto *CI = dyn_cast<ICmpInst>(&I)) {
      if (CI->getOperand(0)->getType()->isIntegerTy() &&
          CI->getOperand(0)->getType()->getIntegerBitWidth() < 32)
        return NodeResult::Skipped;
    }
    if (auto *FC = dyn_cast<FCmpInst>(&I)) {
      // Deferred De Morgan chain lowering for unordered/ONE predicates
      // (Stage A closeout 2026-12-28, feasibility map item 8a): built on
      // demand in GetWireFor from the ordered vi:f32:*/vi:f64:* primitives.
      switch (FC->getPredicate()) {
      case CmpInst::FCMP_ULT:
      case CmpInst::FCMP_ULE:
      case CmpInst::FCMP_UGT:
      case CmpInst::FCMP_UGE:
      case CmpInst::FCMP_UNE:
      case CmpInst::FCMP_UNO:
      case CmpInst::FCMP_ONE:
      case CmpInst::FCMP_UEQ:
      case CmpInst::FCMP_ORD:
        return NodeResult::Skipped;
      default:
        break;
      }
    }

    std::uint32_t NodeId = NextNodeId;
    NetNode N;
    N.Id = NextNodeId++;
    N.Loc = Loc;
    N.Type = T;

    if (auto *BO = dyn_cast<BinaryOperator>(&I)) {
      N.Kind = NetNodeKind::PrimOpNode;
      bool IsSigned = (T.kind() == NetTypeKind::N32) && T.isSigned();
      if (!mapBinaryOp(BO->getOpcode(), IsSigned, T.kind(), N.Op,
                       T.bitWidth())) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-070";
        Err.Message =
            "unsupported binary operator: " + std::string(BO->getOpcodeName());
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
    } else if (auto *CI = dyn_cast<ICmpInst>(&I)) {
      N.Kind = NetNodeKind::PrimOpNode;
      N.Type = NetType::boolean();
      // Signedness from operand type via side table (conservative: signed).
      bool IsSigned = true;
      // F-A: pass the operand bit width for narrow-width rejection.
      std::uint32_t OpWidth = 32;
      if (CI->getOperand(0)->getType()->isIntegerTy())
        OpWidth = CI->getOperand(0)->getType()->getIntegerBitWidth();
      if (!mapCmpOp(CI->getPredicate(), IsSigned, NetTypeKind::N32, N.Op,
                    OpWidth)) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-071";
        Err.Message = "unsupported icmp predicate";
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
    } else if (auto *FC = dyn_cast<FCmpInst>(&I)) {
      N.Kind = NetNodeKind::PrimOpNode;
      N.Type = NetType::boolean();
      NetTypeKind OK = FC->getOperand(0)->getType()->isDoubleTy()
                           ? NetTypeKind::F64
                           : NetTypeKind::F32;
      if (!mapCmpOp(FC->getPredicate(), false, OK, N.Op)) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-072";
        Err.Message = "unsupported fcmp predicate";
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
    } else if (auto *CI = dyn_cast<CallInst>(&I)) {
      Function *Callee = CI->getCalledFunction();
      if (!Callee) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-073";
        Err.Message = "indirect call cannot be lowered to net IR";
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
      StringRef CN = Callee->getName();
      // F2 FIX: exact mangled-name prefix matching (same table as
      // isIOIntrinsicName). No substring matching.
      if (CN.starts_with("_ZN4inet8io_startEv")) {
        N.Kind = NetNodeKind::IOStart;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet13io_print_charE")) {
        N.Kind = NetNodeKind::IOPrintChar;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet13io_print_byteE")) {
        N.Kind = NetNodeKind::IOPrintByte;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet8io_flushE")) {
        N.Kind = NetNodeKind::IOFlush;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet11io_read_byteE")) {
        N.Kind = NetNodeKind::IOReadByte;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet11io_read_charE")) {
        N.Kind = NetNodeKind::IOReadChar;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("_ZN4inet9io_finishE")) {
        N.Kind = NetNodeKind::IOFinish;
        N.Type = NetType::effectToken();
      } else if (CN.starts_with("llvm.")) {
        return NodeResult::Skipped; // skip residual llvm intrinsics (dbg
                                    // already filtered); id consumed, as in
                                    // the original inline loop
      } else {
        N.Kind = NetNodeKind::Call;
        N.CalleeName = CN.str();
        // Void calls carry no result value: record so Phase B assigns no
        // placeholder output wire (the emitter rejects placeholder wires;
        // Phase 2B fix for the Phase 2A void-call artifact).
        if (CI->getType()->isVoidTy())
          VoidCallNodes.insert(N.Id);
      }
    } else if (dyn_cast<ReturnInst>(&I)) {
      N.Kind = NetNodeKind::Return;
      N.Type = NetType::boolean(); // void-typed; actual types from inputs
    } else if (I.getOpcode() == Instruction::UncondBr ||
               I.getOpcode() == Instruction::CondBr ||
               I.getOpcode() == Instruction::Switch) {
      // SOUNDNESS (Watchdog F-11): multi-BB CFGs are rejected above, but
      // a single-BB function can still contain a self-loop branch
      // (br label %bb) — control flow the flat dataflow lowering cannot
      // represent. Clean-reject rather than emit a Branch node the net IR
      // verifier would accept (the emitter rejects it only later).
      // (Structuring mode skips CondBr/UncondBr above; only Switch can
      // reach here there.)
      MiddleEndDiagnostic Err;
      Err.Code = "LOOM-MID-079";
      Err.Message =
          StructuringMode
              ? "switch terminator in multi-basic-block function: S1-S4 "
                "structuring supports acyclic if/else diamonds only "
                "(loops, switch, irreducible CFGs clean-rejected)"
              : "control-flow terminator (branch/switch) in a "
                "single-basic-block function: region structuring to "
                "guarded branch nets not yet implemented; flat "
                "dataflow lowering would mislower (Phase 2B blocker)";
      Err.Loc = Loc;
      Result.Diags.push_back(std::move(Err));
      return NodeResult::Rejected;
    } else if (dyn_cast<PHINode>(&I)) {
      // Phi nodes require path-sensitive ownership lowering
      // (architecture §5.5). No correct v1 lowering exists — clean-reject
      // rather than emit wrong code (F4). (Structuring mode skips phis
      // above; they lower as Branch live-outs there.)
      MiddleEndDiagnostic Err;
      Err.Code = "LOOM-MID-076";
      Err.Message = "phi node: path-sensitive ownership lowering not "
                    "implemented in v1 (architecture §5.5)";
      Err.Loc = Loc;
      Result.Diags.push_back(std::move(Err));
      return NodeResult::Rejected;
    } else if (dyn_cast<SelectInst>(&I)) {
      // Select lowering to net IR (guarded branch structure) is not
      // implemented in v1 — clean-reject rather than emit wrong code (F4).
      MiddleEndDiagnostic Err;
      Err.Code = "LOOM-MID-077";
      Err.Message = "select: net IR lowering not implemented in v1";
      Err.Loc = Loc;
      Result.Diags.push_back(std::move(Err));
      return NodeResult::Rejected;
    } else if (isa<AllocaInst>(&I) || isa<LoadInst>(&I) ||
               isa<StoreInst>(&I) || isa<GetElementPtrInst>(&I)) {
      MiddleEndDiagnostic Err;
      Err.Code = "LOOM-MID-074";
      Err.Message = "residual memory instruction after curated cleanup: " +
                    std::string(I.getOpcodeName()) +
                    " (mem2reg/SROA should have eliminated these)";
      Err.Loc = Loc;
      Result.Diags.push_back(std::move(Err));
      return NodeResult::Rejected;
    } else if (isa<UnreachableInst>(&I)) {
      return NodeResult::Skipped; // skip unreachable (id consumed, as in
                                  // the original inline loop)
    } else {
      MiddleEndDiagnostic Err;
      Err.Code = "LOOM-MID-075";
      Err.Message =
          "unsupported instruction in net lowering: " +
          std::string(I.getOpcodeName());
      Err.Loc = Loc;
      Result.Diags.push_back(std::move(Err));
      return NodeResult::Rejected;
    }

    Out.Nodes.push_back(std::move(N));
    // Track ALL instructions (including void-typed ones like io_finish)
    // so their inputs get wired in Phase B. Void instructions simply get
    // no output wire in Phase B.
    ValueToNode[&I] = NodeId;
    return NodeResult::Created;
  }

  /// Phase B first loop: assign an output wire to every value-producing
  /// node that does not have one yet. Idempotent (the OutputWires guard)
  /// so the structuring path can run it per region block; the flat path
  /// runs it once, exactly as the original code did.
  void assignOutputWires() {
    for (NetNode &N : Out.Nodes) {
      if (!N.OutputWires.empty())
        continue;
      bool ProducesValue =
          N.Kind != NetNodeKind::Return && N.Kind != NetNodeKind::IOFinish &&
          N.Kind != NetNodeKind::Erase && N.Kind != NetNodeKind::Branch &&
          !VoidCallNodes.count(N.Id);
      if (!ProducesValue)
        continue;
      std::uint32_t Wid = NextWireId++;
      N.OutputWires.push_back(Wid);
      NodeToOutputWire[N.Id] = Wid;
      NetWire W;
      W.Id = Wid;
      W.Type = N.Type;
      W.Producer = {N.Id, 0};
      W.Consumer = {UINT32_MAX, UINT32_MAX}; // set below
      Out.Wires.push_back(std::move(W));
    }
  }

  /// Rebuilds the Value* -> output wire map from ValueToNode +
  /// NodeToOutputWire (the original Phase B mapping loop; idempotent).
  void refreshValueToWire() {
    for (auto &[V, NodeId] : ValueToNode) {
      auto It = NodeToOutputWire.find(NodeId);
      if (It != NodeToOutputWire.end())
        ValueToWire[V] = It->second;
    }
  }

  // ---- Cast legalization chain builders (scalar-mapping §4) ----
  //
  // Storage invariant (Phase 2B decision, documented in
  // docs/evidence/phase-2/phase-2-summary.md): every integer value narrower
  // than 32 bits is stored ZERO-EXTENDED in its n32 cell (masked to its
  // width). Signed interpretation happens at consumption points via explicit
  // sign-extension chains, so the invariant is fully determined at IR level
  // (LLVM integer types carry no signedness, and the side table only covers
  // parameter types). Observable semantics are identical to sign-extended
  // storage with legalization at production points; differential tests
  // against clang++ -O3 verify this.

  // Creates a Const node (n32 cell) holding Value; returns its output wire.
  std::uint32_t EmitConstNode(std::uint64_t Value, const NetSourceLoc &Loc) {
    NetType CT = NetType::n32(32, /*IsSigned=*/false);
    std::uint32_t ConstNodeId = AddNode(NetNodeKind::Const, CT, Loc);
    Out.Nodes[ConstNodeId].ConstValue = Value;
    std::uint32_t Wid = NextWireId++;
    Out.Nodes[ConstNodeId].OutputWires.push_back(Wid);
    NetWire W;
    W.Id = Wid;
    W.Type = CT;
    W.Producer = {ConstNodeId, 0};
    W.Consumer = {UINT32_MAX, UINT32_MAX};
    Out.Wires.push_back(std::move(W));
    return Wid;
  }

  // Emits a 1-input 1-output PrimOp node from SrcWire; returns output wire.
  std::uint32_t EmitUnaryNode(PrimOp Op, std::uint32_t SrcWire,
                              const NetType &ResultTy,
                              const NetSourceLoc &Loc) {
    std::uint32_t NodeId = AddNode(NetNodeKind::PrimOpNode, ResultTy, Loc);
    std::uint32_t NW = NextWireId++;
    NetNode &N = Out.Nodes[NodeId];
    N.Op = Op;
    N.InputWires = {SrcWire};
    N.OutputWires = {NW};
    for (NetWire &W : Out.Wires)
      if (W.Id == SrcWire && W.Consumer.NodeId == UINT32_MAX) {
        W.Consumer = {NodeId, 0};
        break;
      }
    NetWire W;
    W.Id = NW;
    W.Type = ResultTy;
    W.Producer = {NodeId, 0};
    W.Consumer = {UINT32_MAX, UINT32_MAX};
    Out.Wires.push_back(std::move(W));
    return NW;
  }

  // Emits a 2-input 1-output PrimOp node from existing wires; returns the
  // output wire id.
  std::uint32_t EmitBinaryNode(PrimOp Op, std::uint32_t L, std::uint32_t R,
                               const NetType &ResultTy,
                               const NetSourceLoc &Loc) {
    std::uint32_t NodeId = AddNode(NetNodeKind::PrimOpNode, ResultTy, Loc);
    std::uint32_t NW = NextWireId++;
    NetNode &N = Out.Nodes[NodeId];
    N.Op = Op;
    N.InputWires = {L, R};
    N.OutputWires = {NW};
    for (NetWire &W : Out.Wires) {
      if (W.Id == L && W.Consumer.NodeId == UINT32_MAX)
        W.Consumer = {NodeId, 0};
      if (W.Id == R && W.Consumer.NodeId == UINT32_MAX)
        W.Consumer = {NodeId, 1};
    }
    NetWire W;
    W.Id = NW;
    W.Type = ResultTy;
    W.Producer = {NodeId, 0};
    W.Consumer = {UINT32_MAX, UINT32_MAX};
    Out.Wires.push_back(std::move(W));
    return NW;
  }

  // Emits a binary PrimOp node computing Op(CurWire, ConstVal) (or
  // Op(ConstVal, CurWire) when ConstFirst) with a fresh constant node;
  // returns the output wire id.
  std::uint32_t EmitConstBinop(PrimOp Op, std::uint32_t CurWire,
                               std::uint64_t ConstVal,
                               const NetSourceLoc &Loc, bool ConstFirst) {
    std::uint32_t CW = EmitConstNode(ConstVal, Loc);
    NetType NT = NetType::n32(32, /*IsSigned=*/false);
    std::uint32_t NodeId = AddNode(NetNodeKind::PrimOpNode, NT, Loc);
    std::uint32_t NW = NextWireId++;
    NetNode &N = Out.Nodes[NodeId];
    N.Op = Op;
    N.InputWires = ConstFirst ? std::vector<std::uint32_t>{CW, CurWire}
                              : std::vector<std::uint32_t>{CurWire, CW};
    N.OutputWires = {NW};
    for (NetWire &W : Out.Wires) {
      if (W.Id == CurWire && W.Consumer.NodeId == UINT32_MAX)
        W.Consumer = {NodeId, ConstFirst ? 1u : 0u};
      if (W.Id == CW)
        W.Consumer = {NodeId, ConstFirst ? 0u : 1u};
    }
    NetWire W;
    W.Id = NW;
    W.Type = NT;
    W.Producer = {NodeId, 0};
    W.Consumer = {UINT32_MAX, UINT32_MAX};
    Out.Wires.push_back(std::move(W));
    return NW;
  }

  // Emits the sign-extension chain from WS bits: (x ^ signbit) - signbit.
  std::uint32_t EmitSignExt(std::uint32_t CurWire, unsigned WS,
                            const NetSourceLoc &Loc) {
    std::uint64_t SignBit = 1ULL << (WS - 1);
    std::uint32_t W1 =
        EmitConstBinop(PrimOp::N32Xor, CurWire, SignBit, Loc, false);
    if (W1 == UINT32_MAX)
      return UINT32_MAX;
    return EmitConstBinop(PrimOp::N32Sub, W1, SignBit, Loc, false);
  }

  // Builds the legalization chain for a cast whose source wire is SrcWire.
  // Returns the output wire id, or UINT32_MAX on unsupported casts
  // (diagnostic emitted, LegalizationFailed set — callers must abort).
  std::uint32_t LegalizeCast(CastInst &CI, std::uint32_t SrcWire,
                             const NetSourceLoc &Loc) {
    Type *SrcTy = CI.getSrcTy();
    Type *DstTy = CI.getType();
    auto Fail = [&](const std::string &Msg) -> std::uint32_t {
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-078";
      D.Message = Msg;
      D.Loc = Loc;
      Result.Diags.push_back(std::move(D));
      LegalizationFailed = true;
      return UINT32_MAX;
    };
    auto IntWidth = [](Type *T) -> unsigned {
      return T->isIntegerTy() ? T->getIntegerBitWidth() : 0;
    };
    const unsigned WS = IntWidth(SrcTy);
    const unsigned WD = IntWidth(DstTy);

    switch (CI.getOpcode()) {
    case Instruction::Trunc: {
      if (!WS || !WD || WD >= WS)
        return Fail("unsupported trunc cast shape (scalar-mapping §4)");
      // Mask to WD bits (zero-extended storage invariant). WD==1 keeps bit 0.
      std::uint64_t Mask = (1ULL << WD) - 1;
      return EmitConstBinop(PrimOp::N32And, SrcWire, Mask, Loc, false);
    }
    case Instruction::ZExt: {
      if (!WS || !WD)
        return Fail("unsupported zext cast shape (scalar-mapping §4)");
      // Zero-extended storage invariant: identity.
      return SrcWire;
    }
    case Instruction::SExt: {
      if (!WS || !WD || WS >= 32)
        return Fail("unsupported sext cast shape (i64 results are rejected "
                    "upstream; scalar-mapping §4)");
      std::uint32_t W1 = EmitSignExt(SrcWire, WS, Loc);
      if (W1 == UINT32_MAX)
        return UINT32_MAX;
      if (WD < 32) {
        // Narrow destination: mask to WD bits (zero-extended storage
        // invariant). Watchdog F-1: without this mask the full 32-bit
        // sign-extended result is merely retyped to i8/i16 by GetWireFor,
        // leaking garbage high bits into narrow consumers (zext-identity,
        // narrow lshr/ashr, unsigned cmps) — silent wrong-code.
        return EmitConstBinop(PrimOp::N32And, W1, (1ULL << WD) - 1, Loc,
                              false);
      }
      return W1;
    }
    case Instruction::BitCast: {
      if (SrcTy->isFloatTy() && DstTy->isIntegerTy(32))
        return EmitUnaryNode(PrimOp::F32ToBits, SrcWire,
                             NetType::n32(32, false), Loc);
      if (SrcTy->isIntegerTy(32) && DstTy->isFloatTy())
        return EmitUnaryNode(PrimOp::F32FromBits, SrcWire, NetType::f32(),
                             Loc);
      return Fail("unsupported bitcast: only i32 <-> f32 have exact pinned "
                  "primitives (vi:f32:to_bits/from_bits); f64 bitcasts "
                  "require i64, which is rejected (scalar-mapping §2)");
    }
    case Instruction::FPTrunc: {
      if (SrcTy->isDoubleTy() && DstTy->isFloatTy())
        return EmitUnaryNode(PrimOp::F64ToF32, SrcWire, NetType::f32(), Loc);
      return Fail("unsupported fptrunc shape (only f64 -> f32)");
    }
    case Instruction::FPExt: {
      if (SrcTy->isFloatTy() && DstTy->isDoubleTy())
        return EmitUnaryNode(PrimOp::F32ToF64, SrcWire, NetType::f64(), Loc);
      return Fail("unsupported fpext shape (only f32 -> f64)");
    }
    case Instruction::FPToUI:
    case Instruction::FPToSI: {
      const bool Signed = CI.getOpcode() == Instruction::FPToSI;
      PrimOp Op;
      if (SrcTy->isFloatTy())
        Op = Signed ? PrimOp::F32ToI32 : PrimOp::F32ToN32;
      else if (SrcTy->isDoubleTy())
        Op = Signed ? PrimOp::F64ToI32 : PrimOp::F64ToN32;
      else
        return Fail("unsupported fptoui/fptosi source type");
      if (!WD)
        return Fail("unsupported fptoui/fptosi destination type");
      std::uint32_t W1 =
          EmitUnaryNode(Op, SrcWire, NetType::n32(32, false), Loc);
      if (W1 == UINT32_MAX)
        return UINT32_MAX;
      if (WD < 32) {
        // Narrow destination: mask to WD bits (zero-extended invariant).
        return EmitConstBinop(PrimOp::N32And, W1, (1ULL << WD) - 1, Loc,
                              false);
      }
      return W1;
    }
    case Instruction::UIToFP:
    case Instruction::SIToFP: {
      const bool Signed = CI.getOpcode() == Instruction::SIToFP;
      if (!WS)
        return Fail("unsupported uitofp/sitofp source type");
      const bool ToF64 = DstTy->isDoubleTy();
      if (!ToF64 && !DstTy->isFloatTy())
        return Fail("unsupported uitofp/sitofp destination type");
      std::uint32_t Cur = SrcWire;
      if (Signed && WS < 32) {
        // Source stored zero-extended; sign-extend before the signed
        // conversion primitive.
        Cur = EmitSignExt(Cur, WS, Loc);
        if (Cur == UINT32_MAX)
          return UINT32_MAX;
      }
      PrimOp Op = Signed ? (ToF64 ? PrimOp::I32ToF64 : PrimOp::I32ToF32)
                         : (ToF64 ? PrimOp::N32ToF64 : PrimOp::N32ToF32);
      return EmitUnaryNode(Op, Cur, ToF64 ? NetType::f64() : NetType::f32(),
                           Loc);
    }
    default:
      return Fail("unsupported cast opcode (ptrtoint/inttoptr/"
                  "addrspacecast and f64 bitcasts have no exact pinned "
                  "primitive; scalar-mapping §2/§4)");
    }
  }

  // Helper: get or create a wire for a Value (creating Const nodes for
  // constants).
  std::uint32_t GetWireFor(Value *V, const NetSourceLoc &Loc) {
    auto It = ValueToWire.find(V);
    if (It != ValueToWire.end())
      return It->second;
    if (auto *C = dyn_cast<Constant>(V)) {
      NetType CT;
      MiddleEndDiagnostic CD;
      if (!llvmTypeToNetType(C->getType(), CT, CD)) {
        // Watchdog F-10: the diagnostic was constructed but never pushed,
        // and the caller silently skipped the operand. Fail loudly.
        CD.Loc = Loc;
        Result.Diags.push_back(std::move(CD));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      // Only plain scalar constants are materializable as Const nodes.
      // ConstantExpr / other constant kinds would silently materialize as
      // const-0 (ConstValue unset) — Watchdog F-10. Reject cleanly.
      if (!isa<ConstantInt>(C) && !isa<ConstantFP>(C)) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-082";
        D.Message = "unsupported constant kind in net lowering (only "
                    "ConstantInt/ConstantFP are materializable; "
                    "ConstantExpr/undef/poison have no exact net lowering)";
        D.Loc = Loc;
        Result.Diags.push_back(std::move(D));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      std::uint32_t ConstNodeId = AddNode(NetNodeKind::Const, CT, Loc);
      std::uint32_t Wid = NextWireId++;
      // N1 FIX: capture the constant's actual value bits.
      if (ConstNodeId < Out.Nodes.size()) {
        if (auto *CI = dyn_cast<ConstantInt>(C)) {
          Out.Nodes[ConstNodeId].ConstValue = CI->getZExtValue();
        } else if (auto *CF = dyn_cast<ConstantFP>(C)) {
          if (C->getType()->isDoubleTy()) {
            uint64_t Bits = CF->getValueAPF().bitcastToAPInt().getZExtValue();
            Out.Nodes[ConstNodeId].ConstValue = Bits & 0xFFFFFFFFULL;
            Out.Nodes[ConstNodeId].ConstValueHigh =
                static_cast<std::uint32_t>(Bits >> 32);
          } else {
            Out.Nodes[ConstNodeId].ConstValue =
                CF->getValueAPF().bitcastToAPInt().getZExtValue();
          }
        }
        Out.Nodes[ConstNodeId].OutputWires.push_back(Wid);
      }
      NetWire W;
      W.Id = Wid;
      W.Type = CT;
      W.Producer = {ConstNodeId, 0};
      W.Consumer = {UINT32_MAX, UINT32_MAX};
      Out.Wires.push_back(std::move(W));
      ValueToWire[V] = Wid;
      NodeToOutputWire[ConstNodeId] = Wid;
      return Wid;
    }
    if (auto *CI = dyn_cast<CastInst>(V)) {
      // Cast legalization chain (scalar-mapping §4), built on demand.
      std::uint32_t SrcW = GetWireFor(CI->getOperand(0), Loc);
      if (SrcW == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t RW = LegalizeCast(*CI, SrcW, Loc);
      if (RW == UINT32_MAX)
        return UINT32_MAX;
      if (RW != SrcW) {
        // Retype the final wire (and its producer node) to the cast result
        // type. Identity legalizations (zext) keep the source wire as-is.
        NetType RT;
        MiddleEndDiagnostic TD;
        if (llvmTypeToNetType(CI->getType(), RT, TD)) {
          for (NetWire &W : Out.Wires)
            if (W.Id == RW) {
              W.Type = RT;
              break;
            }
          for (NetNode &N : Out.Nodes) {
            for (std::uint32_t Ow : N.OutputWires)
              if (Ow == RW) {
                N.Type = RT;
                break;
              }
          }
        }
      }
      ValueToWire[V] = RW;
      return RW;
    }
    if (auto *BO = dyn_cast<BinaryOperator>(V)) {
      // Deferred narrow-width binop legalization (scalar-mapping §4).
      Type *Ty = BO->getType();
      if (!Ty->isIntegerTy() || Ty->getIntegerBitWidth() >= 32)
        return UINT32_MAX; // not a deferred narrow op
      const unsigned W = Ty->getIntegerBitWidth();
      if (W == 1) {
        // i1 boolean ops (Stage B gate ticket: VER-090). Operands are already
        // boolean wires (n32 0/1); and/or/xor are closed over {0,1}, so no
        // mask is needed and the result keeps the boolean type letter — the
        // generic narrow path below would retype to n32(1) ("u1"), which the
        // netir format rejects (LOOM-VER-090). Other opcodes on i1 have no
        // defined C++ source meaning: clean-reject conservatively.
        PrimOp Op;
        switch (BO->getOpcode()) {
        case Instruction::And:
          Op = PrimOp::N32And;
          break;
        case Instruction::Or:
          Op = PrimOp::N32Or;
          break;
        case Instruction::Xor:
          Op = PrimOp::N32Xor;
          break;
        default: {
          MiddleEndDiagnostic D;
          D.Code = "LOOM-MID-070";
          D.Message = "unsupported i1 binary operator: " +
                      std::string(BO->getOpcodeName()) +
                      " (only and/or/xor are defined on booleans)";
          D.Loc = Loc;
          Result.Diags.push_back(std::move(D));
          LegalizationFailed = true;
          return UINT32_MAX;
        }
        }
        std::uint32_t L = GetWireFor(BO->getOperand(0), Loc);
        if (L == UINT32_MAX)
          return UINT32_MAX;
        std::uint32_t R = GetWireFor(BO->getOperand(1), Loc);
        if (R == UINT32_MAX)
          return UINT32_MAX;
        std::uint32_t W1 = EmitBinaryNode(Op, L, R, NetType::boolean(), Loc);
        ValueToWire[V] = W1;
        return W1;
      }
      std::uint32_t L = GetWireFor(BO->getOperand(0), Loc);
      if (L == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t R = GetWireFor(BO->getOperand(1), Loc);
      if (R == UINT32_MAX)
        return UINT32_MAX;
      const unsigned Opc = BO->getOpcode();
      // Signed-interpretation ops need sign-extended operands (storage is
      // zero-extended per the Phase 2B invariant).
      const bool SignedOp = Opc == Instruction::SDiv ||
                            Opc == Instruction::SRem ||
                            Opc == Instruction::AShr;
      if (SignedOp) {
        L = EmitSignExt(L, W, Loc);
        if (L == UINT32_MAX)
          return UINT32_MAX;
        R = EmitSignExt(R, W, Loc);
        if (R == UINT32_MAX)
          return UINT32_MAX;
      }
      PrimOp Op;
      if (!mapBinaryOp(Opc, /*IsSigned=*/false, NetTypeKind::N32, Op,
                       /*BitWidth=*/32)) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-070";
        D.Message = "unsupported narrow binary operator: " +
                    std::string(BO->getOpcodeName());
        D.Loc = Loc;
        Result.Diags.push_back(std::move(D));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      std::uint32_t W1 = EmitBinaryNode(Op, L, R, NetType::n32(32, false), Loc);
      // Mask the result to the narrow width (zero-extended storage).
      std::uint32_t W2 = EmitConstBinop(PrimOp::N32And, W1, (1ULL << W) - 1,
                                         Loc, false);
      // Retype the final wire/node to the narrow result type.
      NetType RT = NetType::n32(W, false);
      for (NetWire &Wr : Out.Wires)
        if (Wr.Id == W2) {
          Wr.Type = RT;
          break;
        }
      for (NetNode &N : Out.Nodes)
        for (std::uint32_t Ow : N.OutputWires)
          if (Ow == W2) {
            N.Type = RT;
            break;
          }
      ValueToWire[V] = W2;
      return W2;
    }
    if (auto *CI = dyn_cast<ICmpInst>(V)) {
      // Deferred narrow-width cmp legalization.
      Type *OpTy = CI->getOperand(0)->getType();
      if (!OpTy->isIntegerTy() || OpTy->getIntegerBitWidth() >= 32)
        return UINT32_MAX; // not a deferred narrow cmp
      const unsigned W = OpTy->getIntegerBitWidth();
      std::uint32_t L = GetWireFor(CI->getOperand(0), Loc);
      if (L == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t R = GetWireFor(CI->getOperand(1), Loc);
      if (R == UINT32_MAX)
        return UINT32_MAX;
      const CmpInst::Predicate Pred = CI->getPredicate();
      const bool SignedPred = Pred == CmpInst::ICMP_SLT ||
                              Pred == CmpInst::ICMP_SLE ||
                              Pred == CmpInst::ICMP_SGT ||
                              Pred == CmpInst::ICMP_SGE;
      if (W == 1 && SignedPred) {
        // Signed predicates on i1 have no C++ bool meaning. Post-cleanup
        // instcombine canonicalizes all four signed i1 predicates into exact
        // and/or/xor forms, so this guard is unreachable defense-in-depth for
        // real source; it stays as a conservative backstop for hand-crafted
        // IR. (Watchdog Stage B gate-ticket audit LOW-1: the (x^signbit)-
        // signbit identity is exact for WS=1 — the rejection reason is
        // semantic, not numerical.)
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-071";
        D.Message = "signed icmp predicate on i1 boolean operands is not "
                    "defined";
        D.Loc = Loc;
        Result.Diags.push_back(std::move(D));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      if (SignedPred) {
        L = EmitSignExt(L, W, Loc);
        if (L == UINT32_MAX)
          return UINT32_MAX;
        R = EmitSignExt(R, W, Loc);
        if (R == UINT32_MAX)
          return UINT32_MAX;
      }
      PrimOp Op;
      if (!mapCmpOp(Pred, /*IsSigned=*/false, NetTypeKind::N32, Op,
                   /*BitWidth=*/32)) {
        MiddleEndDiagnostic D;
        D.Code = "LOOM-MID-071";
        D.Message = "unsupported narrow icmp predicate";
        D.Loc = Loc;
        Result.Diags.push_back(std::move(D));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      std::uint32_t W1 = EmitBinaryNode(Op, L, R, NetType::boolean(), Loc);
      ValueToWire[V] = W1;
      return W1;
    }
    if (auto *FC = dyn_cast<FCmpInst>(V)) {
      // Deferred unordered/ONE fcmp lowering (Stage A closeout 2026-12-28,
      // feasibility map item 8a): exact De Morgan identities over the
      // ordered vi:f32:*/vi:f64:* primitives, which carry IEEE NaN semantics
      // at the pin (util/src/arithmetic.rs:107-158 @ cf0c325):
      //   ULT = ¬OGE   ULE = ¬OGT   UGT = ¬OLE   UGE = ¬OLT
      //   UNE = ¬OEQ   UNO = ¬(OLE∨OGE)   ONE = OLT∨OGT   UEQ = ¬(OLT∨OGT)
      //   ORD = OLE∨OGE (ordered iff not NaN; instcombine folds x==x to
      //   fcmp ord, so it is reachable from C++ source)
      // Ordered predicates (OLT/OLE/OEQ/OGT/OGE) are lowered by the Phase A
      // node and never reach here; FCMP_FALSE/TRUE remain clean-rejected
      // (LOOM-MID-072) — instcombine folds them before lowering in practice.
      const CmpInst::Predicate Pred = FC->getPredicate();
      const bool IsF64 = FC->getOperand(0)->getType()->isDoubleTy();
      const PrimOp Lt = IsF64 ? PrimOp::F64Lt : PrimOp::F32Lt;
      const PrimOp Le = IsF64 ? PrimOp::F64Le : PrimOp::F32Le;
      const PrimOp Eq = IsF64 ? PrimOp::F64Eq : PrimOp::F32Eq;
      const PrimOp Gt = IsF64 ? PrimOp::F64Gt : PrimOp::F32Gt;
      const PrimOp Ge = IsF64 ? PrimOp::F64Ge : PrimOp::F32Ge;
      std::uint32_t L = GetWireFor(FC->getOperand(0), Loc);
      if (L == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t R = GetWireFor(FC->getOperand(1), Loc);
      if (R == UINT32_MAX)
        return UINT32_MAX;
      auto Cmp = [&](PrimOp Op) -> std::uint32_t {
        return EmitBinaryNode(Op, L, R, NetType::boolean(), Loc);
      };
      // Boolean NOT on the n32 0/1 representation: xor with 1. The result is
      // retyped to boolean (Watchdog LOW-2): EmitConstBinop types its result
      // n32(32,false), but chain results must carry the boolean type letter
      // like direct cmp results (type-letter-sensitive positions such as
      // function returns).
      auto Not = [&](std::uint32_t W) -> std::uint32_t {
        if (W == UINT32_MAX)
          return UINT32_MAX;
        std::uint32_t NW = EmitConstBinop(PrimOp::N32Xor, W, 1, Loc, false);
        if (NW == UINT32_MAX)
          return UINT32_MAX;
        for (NetWire &Wr : Out.Wires)
          if (Wr.Id == NW) {
            Wr.Type = NetType::boolean();
            break;
          }
        for (NetNode &N : Out.Nodes)
          for (std::uint32_t Ow : N.OutputWires)
            if (Ow == NW) {
              N.Type = NetType::boolean();
              break;
            }
        return NW;
      };
      auto Or = [&](std::uint32_t A, std::uint32_t B) -> std::uint32_t {
        if (A == UINT32_MAX || B == UINT32_MAX)
          return UINT32_MAX;
        return EmitBinaryNode(PrimOp::N32Or, A, B, NetType::boolean(), Loc);
      };
      std::uint32_t Result = UINT32_MAX;
      switch (Pred) {
      case CmpInst::FCMP_ULT:
        Result = Not(Cmp(Ge));
        break;
      case CmpInst::FCMP_ULE:
        Result = Not(Cmp(Gt));
        break;
      case CmpInst::FCMP_UGT:
        Result = Not(Cmp(Le));
        break;
      case CmpInst::FCMP_UGE:
        Result = Not(Cmp(Lt));
        break;
      case CmpInst::FCMP_UNE:
        Result = Not(Cmp(Eq));
        break;
      case CmpInst::FCMP_UNO:
        Result = Not(Or(Cmp(Le), Cmp(Ge)));
        break;
      case CmpInst::FCMP_ONE:
        Result = Or(Cmp(Lt), Cmp(Gt));
        break;
      case CmpInst::FCMP_UEQ:
        Result = Not(Or(Cmp(Lt), Cmp(Gt)));
        break;
      case CmpInst::FCMP_ORD:
        Result = Or(Cmp(Le), Cmp(Ge));
        break;
      default:
        return UINT32_MAX; // not a deferred chain predicate
      }
      if (Result == UINT32_MAX)
        return UINT32_MAX;
      ValueToWire[V] = Result;
      return Result;
    }
    return UINT32_MAX;
  }

  /// Phase B second loop body for one instruction: connect its operands to
  /// producer wires (verbatim, including the F1 FIX index-based access —
  /// never hold a NetNode* across GetWireFor, which can reallocate
  /// Out.Nodes).
  void connectOperands(Instruction &I) {
    auto It = ValueToNode.find(&I);
    std::uint32_t NodeId;
    if (It != ValueToNode.end()) {
      NodeId = It->second;
    } else {
      // Deferred/skipped instruction (cast, narrow op, terminator in
      // structuring mode): no node, nothing to connect.
      return;
    }
    // F1 FIX: use index-based access. Never hold a NetNode* across
    // GetWireFor() which can push_back into Out.Nodes and reallocate.
    // Re-fetch by index after each mutation.
    if (NodeId >= Out.Nodes.size())
      return;

    for (Value *Operand : I.operands()) {
      // Skip the callee operand of call instructions.
      if (auto *CI = dyn_cast<CallInst>(&I))
        if (Operand == CI->getCalledOperand())
          continue;
      // Branch/switch terminators never have nodes (Phase A clean-rejects
      // them in flat mode; the structurer skips them); skip their label
      // operands defensively.
      if (I.getOpcode() == Instruction::UncondBr ||
          I.getOpcode() == Instruction::CondBr ||
          I.getOpcode() == Instruction::Switch)
        continue;

      // Re-fetch node index and location before GetWireFor (which can
      // mutate Out.Nodes).
      if (NodeId >= Out.Nodes.size())
        break;
      NetSourceLoc OperandLoc = Out.Nodes[NodeId].Loc;
      std::uint32_t Wid = GetWireFor(Operand, OperandLoc);
      if (Wid == UINT32_MAX)
        continue;
      // Re-fetch after GetWireFor — the vector may have reallocated.
      if (NodeId >= Out.Nodes.size())
        break;
      // Connect: set the wire's consumer to this node's next input port.
      std::uint32_t PortIdx =
          static_cast<std::uint32_t>(Out.Nodes[NodeId].InputWires.size());
      Out.Nodes[NodeId].InputWires.push_back(Wid);
      for (NetWire &W : Out.Wires) {
        if (W.Id == Wid && W.Consumer.NodeId == UINT32_MAX) {
          W.Consumer = {Out.Nodes[NodeId].Id, PortIdx};
          break;
        }
      }
    }
  }

  /// Phase C: linearity — δ/ε insertion (architecture §5.5, spec §4.2).
  /// Iterates every output wire of every node (the original code used
  /// OutputWires[0] only; single-output nodes behave identically, and
  /// multi-output Branch nodes get per-wire treatment). ε/δ decisions key
  /// on the WIRE's type (== the producer node's type for single-output
  /// nodes, so flat-path behavior is unchanged).
  bool finalizeLinearity() {
    // Count uses of each wire (as input to some node).
    std::map<std::uint32_t, std::uint32_t> WireUseCount;
    for (const NetNode &N : Out.Nodes)
      for (std::uint32_t Wid : N.InputWires)
        WireUseCount[Wid]++;

    std::vector<NetNode> ExtraNodes;
    std::vector<NetWire> ExtraWires;

    for (NetNode &N : Out.Nodes) {
      for (std::uint32_t OutWireId : N.OutputWires) {
        NetType WireTy = N.Type;
        for (const NetWire &W : Out.Wires)
          if (W.Id == OutWireId) {
            WireTy = W.Type;
            break;
          }
        std::uint32_t Uses = WireUseCount[OutWireId];

        if (Uses == 0) {
          // Zero uses: erase if erasable, reject if not.
          if (!WireTy.isErasable()) {
            MiddleEndDiagnostic D;
            D.Code = "LOOM-MID-080";
            D.Message = "zero-use non-erasable value (type " + WireTy.str() +
                        ") — spec §4.2.6";
            D.Loc = N.Loc;
            Result.Diags.push_back(std::move(D));
            return false;
          }
          // Insert ε.
          NetNode EN;
          EN.Id = NextNodeId++;
          EN.Kind = NetNodeKind::Erase;
          EN.Type = WireTy;
          EN.Loc = N.Loc;
          EN.InputWires.push_back(OutWireId);
          ExtraNodes.push_back(std::move(EN));
          std::uint32_t EraseNodeId = NextNodeId - 1;
          for (NetWire &W : Out.Wires)
            if (W.Id == OutWireId)
              W.Consumer = {EraseNodeId, 0};
        } else if (Uses >= 2) {
          // Multi-use: δ tree if copyable, reject if linear-only.
          if (!WireTy.isCopyable()) {
            MiddleEndDiagnostic D;
            D.Code = "LOOM-MID-081";
            D.Message = "multiple uses (" + std::to_string(Uses) +
                        ") of linear-only value (type " + WireTy.str() +
                        ") — spec §4.2.5";
            D.Loc = N.Loc;
            Result.Diags.push_back(std::move(D));
            return false;
          }
          // Insert a single δ node (Dup) that fans out to all users.
          // For n>2, a balanced tree would be built; v1 uses a single n-ary
          // dup node (documented simplification; the verifier checks arity
          // >= 2).
          NetNode DN;
          DN.Id = NextNodeId++;
          DN.Kind = NetNodeKind::Dup;
          DN.Type = WireTy;
          DN.Loc = N.Loc;
          DN.InputWires.push_back(OutWireId);
          ExtraNodes.push_back(std::move(DN));
          std::uint32_t DupNodeId = NextNodeId - 1;

          // Redirect the original wire to the Dup.
          for (NetWire &W : Out.Wires)
            if (W.Id == OutWireId)
              W.Consumer = {DupNodeId, 0};

          // Create new wires from Dup outputs to each former consumer.
          std::uint32_t AuxPort = 1;
          for (NetNode &Consumer : Out.Nodes) {
            for (size_t I = 0; I < Consumer.InputWires.size(); ++I) {
              if (Consumer.InputWires[I] == OutWireId) {
                std::uint32_t NewWid = NextWireId++;
                NetWire NW;
                NW.Id = NewWid;
                NW.Type = WireTy;
                NW.Producer = {DupNodeId, AuxPort};
                NW.Consumer = {Consumer.Id, static_cast<std::uint32_t>(I)};
                ExtraWires.push_back(std::move(NW));
                Consumer.InputWires[I] = NewWid;
                // Record on the Dup node.
                for (NetNode &EN2 : ExtraNodes)
                  if (EN2.Id == DupNodeId)
                    EN2.OutputWires.push_back(NewWid);
                ++AuxPort;
              }
            }
          }
        }
        // Uses == 1: direct wire, already connected.
      }
    }

    for (NetNode &N : ExtraNodes)
      Out.Nodes.push_back(std::move(N));
    for (NetWire &W : ExtraWires)
      Out.Wires.push_back(std::move(W));
    return true;
  }

  /// Sets Out.ReturnTypes from the Return node's input wire types
  /// (verbatim from the original lowering epilogue).
  void deriveReturnTypes() {
    for (const NetNode &N : Out.Nodes) {
      if (N.Kind == NetNodeKind::Return) {
        for (std::uint32_t Wid : N.InputWires) {
          for (const NetWire &W : Out.Wires) {
            if (W.Id == Wid)
              Out.ReturnTypes.push_back(W.Type);
          }
        }
      }
    }
  }
};

/// Initializes a NetFunction's identity fields from the LLVM function
/// (extracted verbatim from the original lowerFunctionToNet prologue so
/// the flat path and the S1-S4 structuring producer share one
/// implementation): qualified name, transitive IO-effect marking, source
/// location, effect summary. Returns the side-table record used for
/// argument signedness refinement (nullptr when absent).
const loom::metadata::FunctionRecord *
initNetFunctionPrologue(Function &F, const loom::metadata::SideTable &ST,
                        const std::map<std::string, bool> &IOMarking,
                        NetFunction &Out) {
  Out.QualifiedName = F.getName().str();
  // Transitive IO-effect marking from IOEffectAnalysis (Stage B CORE-1).
  // Conservative default true when the name is absent (cannot happen: the
  // analysis and this lowering share the same skip set) — true keeps the
  // emitter's IO-pair interface, and the verifier's independent
  // recomputation (LOOM-VER-122) rejects any residual mismatch.
  auto MarkIt = IOMarking.find(Out.QualifiedName);
  Out.HasIO = (MarkIt != IOMarking.end()) ? MarkIt->second : true;
  if (const DISubprogram *SP = F.getSubprogram()) {
    Out.Loc.File = SP->getFilename().str();
    Out.Loc.Line = SP->getLine();
    Out.Loc.Column = 1;
  }

  // Effect summary from side table.
  for (const loom::metadata::FunctionRecord &R : ST.functions()) {
    if (R.Loc.Line == Out.Loc.Line &&
        R.Loc.File.find(Out.Loc.File) != std::string::npos) {
      Out.EffectSummary = loom::metadata::toString(R.Effect);
      break;
    }
  }
  if (Out.EffectSummary.empty())
    Out.EffectSummary = "unknown";

  // Side-table record for signedness/reference info.
  const loom::metadata::FunctionRecord *Rec = nullptr;
  for (const loom::metadata::FunctionRecord &R : ST.functions()) {
    if (R.Loc.Line == Out.Loc.Line &&
        R.Loc.File.find(Out.Loc.File) != std::string::npos) {
      Rec = &R;
      break;
    }
  }
  return Rec;
}

/// Lowers the function's LLVM arguments to Argument nodes (extracted
/// verbatim from the original lowerFunctionToNet Phase A argument loop):
/// type mapping, side-table signedness refinement, and the exclusive-T&
/// surviving-pointer check (LOOM-MID-060).
bool lowerArgumentNodes(Function &F,
                        const loom::metadata::FunctionRecord *Rec,
                        NetFuncBuilder &B, const NetSourceLoc &FuncLoc) {
  MiddleEndResult &Result = B.Result;
  NetFunction &Out = B.Out;
  unsigned ArgIdx = 0;
  for (Argument &Arg : F.args()) {
    NetType T;
    MiddleEndDiagnostic D;
    if (!llvmTypeToNetType(Arg.getType(), T, D)) {
      D.Loc = FuncLoc;
      Result.Diags.push_back(std::move(D));
      return false;
    }
    // Refine signedness from side table.
    if (Rec && ArgIdx < Rec->Params.size()) {
      const auto &P = Rec->Params[ArgIdx];
      if (P.Type.Class == loom::metadata::TypeClass::Scalar) {
        const std::string &Sp = P.Type.Spelling;
        bool Signed = Sp.find("unsigned") == std::string::npos &&
                      Sp.find("uint") == std::string::npos &&
                      (Sp.find("int") != std::string::npos ||
                       Sp.find("char") != std::string::npos);
        if (T.kind() == NetTypeKind::N32)
          T = NetType::n32(T.bitWidth(), Signed);
      }
      // Exclusive T& surviving as pointer after cleanup = contract violation.
      if (P.Kind == loom::metadata::RefKind::Exclusive &&
          Arg.getType()->isPointerTy()) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-060";
        Err.Message = "exclusive T& parameter survived as raw pointer after "
                      "curated cleanup (AIR-MEM-003)";
        Err.Loc = FuncLoc;
        Result.Diags.push_back(std::move(Err));
        return false;
      }
    }
    std::uint32_t NodeId = B.AddNode(NetNodeKind::Argument, T, FuncLoc);
    B.ValueToNode[&Arg] = NodeId;
    Out.ParamTypes.push_back(T);
    ++ArgIdx;
  }
  return true;
}

/// Lowers one LLVM function to a NetFunction (flat single-basic-block
/// path).
///
/// Architecture (cleaner than a multi-pass mutable walk):
///   Phase A: create a net node for every Argument and every non-debug
///            instruction, recording Value* -> node id.
///   Phase B: for each node, create output wire(s) and connect input wires
///            from operand producers (creating Const nodes for constants).
///   Phase C: linearity — count uses of each output wire; insert ε for
///            zero-use erasable values, δ trees for multi-use copyable
///            values; reject zero-use non-erasable and multi-use
///            linear-only values (architecture §5.5, spec §4.2).
///
/// Multi-basic-block functions are dispatched to the S1-S4 region
/// structuring producer (FunctionStructurer) by runLinearizeSSA.
bool lowerFunctionToNet(Function &F, const loom::metadata::SideTable &ST,
                        const std::map<std::string, bool> &IOMarking,
                        NetFunction &Out, MiddleEndResult &Result) {
  const loom::metadata::FunctionRecord *Rec =
      initNetFunctionPrologue(F, ST, IOMarking, Out);
  NetSourceLoc FuncLoc = Out.Loc;

  // SOUNDNESS: the flat dataflow lowering below wires every instruction as
  // if straight-line; a multi-basic-block CFG would be silently mislowered
  // (both branch arms wired as always-executed, phi inputs merged
  // unconditionally). runLinearizeSSA dispatches multi-BB functions to the
  // S1-S4 structuring producer (FunctionStructurer), so this guard is
  // unreachable in the pipeline; it stays as defense in depth.
  if (F.size() > 1) {
    MiddleEndDiagnostic Err;
    Err.Code = "LOOM-MID-079";
    Err.Message = "multi-basic-block CFG reached the flat single-BB "
                  "lowering (internal dispatch error: runLinearizeSSA must "
                  "route multi-BB functions to the S1-S4 structuring "
                  "producer); flat dataflow lowering would mislower";
    Err.Loc = FuncLoc;
    Result.Diags.push_back(std::move(Err));
    return false;
  }

  NetFuncBuilder B(Out, Result, FuncLoc);

  // ---- Phase A: create nodes for arguments and instructions ----

  // Arguments.
  if (!lowerArgumentNodes(F, Rec, B, FuncLoc))
    return false;

  // Instructions.
  for (BasicBlock &BB : F) {
    for (Instruction &I : BB) {
      if (B.phaseANode(I) == NetFuncBuilder::NodeResult::Rejected)
        return false;
    }
  }

  // ---- Phase B: create wires connecting producers to consumers ----

  B.assignOutputWires();
  B.refreshValueToWire();

  // Second: connect each instruction node's inputs to operand wires.
  for (BasicBlock &BB : F) {
    for (Instruction &I : BB) {
      if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
        continue;
      B.connectOperands(I);
    }
  }

  // ---- Phase C: linearity — δ/ε insertion ----

  // Any failed cast legalization aborts the lowering (the diagnostic was
  // already emitted by LegalizeCast); never emit partial output.
  if (B.LegalizationFailed)
    return false;
  if (!B.finalizeLinearity())
    return false;

  // Set return types from Return node input wires.
  B.deriveReturnTypes();

  return true;
}

//===----------------------------------------------------------------------===//
// S1-S4 region structuring producer (Stage B Core 2 Increment 2)
//===----------------------------------------------------------------------===//
//
// Replaces the LOOM-MID-079 multi-BB rejection with actual if/else diamond
// structuring to NetIR Branch nodes:
//
//   S1 — Region extraction: llvm::DominatorTree + llvm::PostDominatorTree
//        find acyclic if/else diamonds. A diamond is a header H with CondBr
//        to T and E whose arms reconverge at M = immediate post-dominator
//        of H (or, when no block post-dominates H, two disjoint arm regions
//        that both end in function returns). Nested diamonds recurse.
//   S2 — Sub-net construction: each arm becomes a separate NetFunction
//        named <parent>.region<N> (per-function counter). ParamTypes =
//        live-in values (union over both arms, deterministic first-use
//        order); ReturnTypes = live-out values (phi results at the merge,
//        or the function's return types for both-return diamonds).
//   S3 — Branch node construction: InputWires = [condition, ...live-ins],
//        OutputWires = [live-outs], SubNets = [else, then] (Vine swap:
//        index 0 = else, 1 = then).
//   S4 — Per-arm linearity: every live-in is consumed exactly once per arm
//        (real use or explicit ε for dead-on-arm), every live-out produced
//        exactly once — enforced by the shared NetFuncBuilder δ/ε pass run
//        per arm sub-net.
//
// Phi lowering: a phi at merge M with inputs (v_T from the T-arm edge,
// v_E from the E-arm edge) becomes one Branch output wire; the T-arm
// sub-net returns v_T, the E-arm returns v_E, and the parent maps the phi
// Value* to the Branch output wire.
//
// Early returns: when no block post-dominates H, the regions reachable
// from T and E must be disjoint and cover every return block; each arm
// sub-net then carries the function's return types as its own returns and
// the parent's Return node consumes the Branch outputs. Asymmetric early
// returns that reconverge (one arm returning while the other continues
// into shared blocks) are cleanly rejected.
//
// IO threading (task §2.2): arm sub-nets of an IO-bearing diamond have
// HasIO=true. Arms with their own IO operations get io_start/io_finish
// MARKER nodes defining their IO portal wires, and their IO operations
// chain structurally on those wires (the LLVM token operands are ignored —
// the token cannot cross a region boundary). A pure arm of an IO diamond
// is promoted to HasIO=true with pass-through io_start/io_finish markers
// (asymmetric IO branches; VER-134 requires identical arm markings). A
// region containing an IO diamond drops its own io_start/io_finish calls
// (the entry function does not keep its own io_start/io_finish when IO is
// inside the arms) and cleanly rejects its own IO operations (IO both
// inside and outside arms is not yet representable — the emitter's IO
// context cannot continue past an IO-arm Branch).
//
// Clean rejection (LOOM-MID-079): loops, switch, indirect branches,
// invokes, irreducible CFGs, short-circuit &&/|| shapes (nested diamond
// arms escaping their region), recursion, asymmetric early returns,
// unreachable blocks, and mixed IO shapes.

/// A discovered S1 region: a single-entry block set with either a merge
/// exit (an arm of a diamond) or a function-return exit (the top-level
/// region or a both-return arm).
struct StructDiamond;

struct StructRegion {
  BasicBlock *Entry = nullptr;
  BasicBlock *Exit = nullptr; // merge block; nullptr => function-return exit
  std::set<BasicBlock *> Blocks;
  struct Item {
    BasicBlock *BB = nullptr;   // own block (plain block or diamond header)
    StructDiamond *D = nullptr; // non-null => BB is D->Header
  };
  std::vector<Item> Chain; // own-block chain in walk order
  enum class EndKind { ExitEdge, Ret, Diamond } End = EndKind::Ret;
  BasicBlock *EndBlock = nullptr;     // ExitEdge/Ret: the terminating block
  StructDiamond *EndDiamond = nullptr; // Diamond: the terminating diamond
  // Discovery-time IO analysis (block-set scans).
  bool NaturalIO = false;      // any io_* call or IO-callee call in Blocks
  bool HasOwnIOOps = false;    // io print/flush/read calls in own blocks
  bool HasOwnIOStart = false;  // io_start calls in own blocks
  bool HasOwnIOFinish = false; // io_finish calls in own blocks
  bool HasChildIODiamond = false;
  bool ThreadedIO = false;     // IO context flows through the interface pair
  bool PromotedPure = false;   // pure arm of an IO diamond (asymmetric)
  std::set<Instruction *> DroppedCalls; // own io_start/io_finish calls dropped
  // Interface: exit-merge phi slots this region must produce (arm regions).
  std::vector<PHINode *> ReturnPhis;
};

struct StructDiamond {
  BasicBlock *Header = nullptr;
  StructRegion *Then = nullptr; // true arm
  StructRegion *Else = nullptr; // false arm
  BasicBlock *Merge = nullptr;  // nullptr => both arms return
  bool BothReturn = false;
  bool IODiamond = false;       // either arm is IO-bearing
  std::vector<PHINode *> ExitPhis; // live-out slots (non-token phis at Merge)
  std::vector<Value *> LiveIns;    // union over both arms, first-use order
  std::vector<std::uint32_t> OutputWires; // filled at lowering (S3)
};

/// The S1-S4 structuring producer for one multi-basic-block LLVM function.
class FunctionStructurer {
public:
  FunctionStructurer(Function &Fn, Module &Mod,
                     const loom::metadata::SideTable &SideTable,
                     const std::map<std::string, bool> &IOMark,
                     NetModule &OutMod, std::set<std::string> &Arms,
                     MiddleEndResult &Res)
      : F(Fn), M(Mod), ST(SideTable), IOMarking(IOMark), OutModule(OutMod),
        ArmNames(Arms), Result(Res), DT(Fn), PDT(Fn) {}

  /// Runs S1-S4 for F, appending the parent NetFunction and all arm
  /// sub-nets to OutModule. Returns false on clean-reject (diagnostic
  /// emitted); the caller rolls back any partially appended functions.
  bool run() {
    ParentName = F.getName().str();
    NetFunction NF;
    Rec = initNetFunctionPrologue(F, ST, IOMarking, NF);
    FuncLoc = NF.Loc;

    if (!precheck())
      return false;
    if (!identifyTokenValues())
      return false;

    // S1: discover the top-level region (all blocks, function-return exit).
    std::set<BasicBlock *> AllBlocks;
    for (BasicBlock &BB : F)
      AllBlocks.insert(&BB);
    StructRegion *Top =
        discoverRegion(&F.getEntryBlock(), nullptr, std::move(AllBlocks),
                       /*InheritedThreaded=*/false, /*ShortcutPred=*/nullptr);
    if (!Top)
      return false;
    for (BasicBlock &BB : F) {
      if (!Visited.count(&BB)) {
        reject("basic block is not covered by any structured region "
               "(unsupported CFG shape: asymmetric early return, "
               "short-circuit, or irreducible control flow)",
               FuncLoc);
        return false;
      }
    }

    // S2-S4: lower the top-level region into the parent NetFunction.
    NetFuncBuilder B(NF, Result, FuncLoc);
    B.StructuringMode = true;
    if (!lowerRegion(Top, NF, B, /*Params=*/{}, /*ReturnSlotTypes=*/{},
                     /*IsTopLevel=*/true))
      return false;
    OutModule.Functions.push_back(std::move(NF));
    return true;
  }

private:
  Function &F;
  Module &M;
  const loom::metadata::SideTable &ST;
  const std::map<std::string, bool> &IOMarking;
  NetModule &OutModule;
  std::set<std::string> &ArmNames;
  MiddleEndResult &Result;
  DominatorTree DT;
  PostDominatorTree PDT;
  const loom::metadata::FunctionRecord *Rec = nullptr;
  NetSourceLoc FuncLoc;
  std::string ParentName;
  std::deque<StructRegion> Regions;
  std::deque<StructDiamond> Diamonds;
  std::set<Value *> TokenValues;
  std::set<BasicBlock *> Visited;
  std::uint32_t RegionCounter = 0;

  /// Emits a LOOM-MID-079 clean-reject diagnostic and returns false.
  bool reject(const std::string &Msg, const NetSourceLoc &Loc) {
    MiddleEndDiagnostic D;
    D.Code = "LOOM-MID-079";
    D.Message = Msg;
    D.Loc = Loc;
    Result.Diags.push_back(std::move(D));
    return false;
  }

  bool rejectAt(const std::string &Msg, const Instruction &I) {
    NetSourceLoc Loc = FuncLoc;
    if (I.getDebugLoc()) {
      Loc.Line = I.getDebugLoc().getLine();
      Loc.Column = I.getDebugLoc().getCol();
    }
    return reject(Msg, Loc);
  }

  // ---- prechecks ------------------------------------------------------

  bool precheck() {
    // Loops are out of scope for S1-S4 structuring.
    LoopInfo LI(DT);
    for (BasicBlock &BB : F) {
      if (LI.getLoopFor(&BB))
        return reject("loop detected in function '" + ParentName +
                          "': S1-S4 structuring supports acyclic if/else "
                          "diamonds only (loops clean-rejected)",
                      FuncLoc);
    }
    // Unsupported terminators.
    for (BasicBlock &BB : F) {
      Instruction *T = BB.getTerminator();
      if (!T)
        return reject("basic block without terminator", FuncLoc);
      if (isa<SwitchInst>(T) || isa<IndirectBrInst>(T) || isa<InvokeInst>(T) ||
          isa<CallBrInst>(T) || isa<CatchSwitchInst>(T) ||
          isa<CleanupReturnInst>(T) || isa<CatchReturnInst>(T))
        return rejectAt(std::string("unsupported control-flow terminator '") +
                            T->getOpcodeName() +
                            "': S1-S4 structuring supports acyclic if/else "
                            "diamonds only (switch/indirect/invoke "
                            "clean-rejected)",
                        *T);
    }
    // Unreachable blocks.
    std::set<BasicBlock *> Reach = reachableFrom(&F.getEntryBlock());
    for (BasicBlock &BB : F) {
      if (!Reach.count(&BB))
        return reject("unreachable basic block in function '" + ParentName +
                          "' (curated cleanup should have eliminated it)",
                      FuncLoc);
    }
    // Recursion (direct or indirect) is out of scope.
    if (onCallCycle())
      return reject("recursion (direct or indirect call cycle) involving '" +
                        ParentName +
                        "': recursion is out of scope for S1-S4 structuring",
                    FuncLoc);
    return true;
  }

  /// True if F sits on a direct/indirect call cycle over the module's
  /// lowerable call graph (same edge set as runIOEffectAnalysis).
  bool onCallCycle() {
    std::map<std::string, std::set<std::string>> CallGraph;
    for (Function &G : M) {
      if (G.isDeclaration() || G.getName().starts_with("llvm.") ||
          isIOIntrinsicName(G.getName()) || isInLoomPublicHeader(G))
        continue;
      for (BasicBlock &BB : G) {
        for (Instruction &I : BB) {
          auto *CI = dyn_cast<CallInst>(&I);
          if (!CI)
            continue;
          Function *Callee = CI->getCalledFunction();
          if (!Callee || Callee->isDeclaration() ||
              Callee->getName().starts_with("llvm.") ||
              isIOIntrinsicName(Callee->getName()) ||
              isInLoomPublicHeader(*Callee))
            continue;
          CallGraph[G.getName().str()].insert(Callee->getName().str());
        }
      }
    }
    // DFS from each callee of F; if F is reachable, F is on a cycle.
    std::set<std::string> Callees;
    auto It = CallGraph.find(ParentName);
    if (It != CallGraph.end())
      Callees = It->second;
    std::set<std::string> Seen;
    std::vector<std::string> WL(Callees.begin(), Callees.end());
    while (!WL.empty()) {
      std::string Cur = WL.back();
      WL.pop_back();
      if (Cur == ParentName)
        return true;
      if (!Seen.insert(Cur).second)
        continue;
      auto It2 = CallGraph.find(Cur);
      if (It2 != CallGraph.end())
        for (const std::string &Next : It2->second)
          WL.push_back(Next);
    }
    return false;
  }

  // ---- token identification -------------------------------------------

  /// Identifies effect-token values (results of token-returning io_*
  /// calls and phis merging only tokens) and validates that tokens are
  /// used only in token positions. Tokens cannot cross region boundaries:
  /// in threaded IO mode they are rewired structurally, and anywhere else
  /// they lower through the ordinary ValueToWire machinery.
  bool identifyTokenValues() {
    bool Changed = true;
    while (Changed) {
      Changed = false;
      for (BasicBlock &BB : F) {
        for (Instruction &I : BB) {
          if (TokenValues.count(&I))
            continue;
          if (auto *CI = dyn_cast<CallInst>(&I)) {
            Function *Callee = CI->getCalledFunction();
            if (Callee && isIOIntrinsicName(Callee->getName()) &&
                !CI->getType()->isVoidTy()) {
              TokenValues.insert(&I);
              Changed = true;
            }
          } else if (auto *P = dyn_cast<PHINode>(&I)) {
            bool AnyTok = false, AllTok = true;
            for (Value *V : P->operands()) {
              if (TokenValues.count(V))
                AnyTok = true;
              else
                AllTok = false;
            }
            if (AnyTok && !AllTok)
              return rejectAt("phi node mixing effect-token and non-token "
                              "values (token/non-token merge has no net "
                              "lowering)",
                              I);
            if (AllTok && P->getNumIncomingValues() > 0) {
              TokenValues.insert(&I);
              Changed = true;
            }
          }
        }
      }
    }
    // Token-use validation: tokens may appear only as the token operand
    // (argument 0) of io_* calls or as inputs of all-token phis.
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
          continue;
        for (unsigned Ix = 0; Ix < I.getNumOperands(); ++Ix) {
          Value *Op = I.getOperand(Ix);
          if (!TokenValues.count(Op))
            continue;
          if (auto *CI = dyn_cast<CallInst>(&I)) {
            Function *Callee = CI->getCalledFunction();
            if (Callee && isIOIntrinsicName(Callee->getName()) && Ix == 0 &&
                CI->arg_size() > 0 && Op == CI->getArgOperand(0))
              continue;
            return rejectAt("effect-token value used outside an approved "
                            "io_* token position",
                            I);
          }
          if (isa<PHINode>(I))
            continue; // all-token phi (mixed phis rejected above)
          return rejectAt("effect-token value used in a non-token position",
                          I);
        }
      }
    }
    return true;
  }

  // ---- S1: region discovery -------------------------------------------

  std::set<BasicBlock *> reachableFrom(BasicBlock *S) {
    std::set<BasicBlock *> Reach;
    std::vector<BasicBlock *> WL = {S};
    while (!WL.empty()) {
      BasicBlock *Cur = WL.back();
      WL.pop_back();
      if (!Reach.insert(Cur).second)
        continue;
      for (BasicBlock *Succ : successors(Cur))
        WL.push_back(Succ);
    }
    return Reach;
  }

  /// armBlocks(S, M) = { B : S dominates B, M post-dominates B, B != M }.
  std::set<BasicBlock *> armBlocks(BasicBlock *S, BasicBlock *M) {
    std::set<BasicBlock *> Out;
    for (BasicBlock &BB : F) {
      if (&BB == M)
        continue;
      if (DT.dominates(S, &BB) && PDT.dominates(M, &BB))
        Out.insert(&BB);
    }
    return Out;
  }

  /// True if the block set contains an io_* intrinsic call or a direct
  /// call to an IO-bearing lowerable function (IOMarking).
  bool scanNaturalIOBlocks(const std::set<BasicBlock *> &Blocks) {
    for (BasicBlock *BB : Blocks) {
      for (Instruction &I : *BB) {
        auto *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (!Callee)
          continue;
        if (isIOIntrinsicName(Callee->getName()))
          return true;
        auto It = IOMarking.find(Callee->getName().str());
        if (It != IOMarking.end() && It->second)
          return true;
      }
    }
    return false;
  }

  /// Classifies the region's OWN-block io calls (chain blocks only).
  void scanOwnIO(StructRegion *R) {
    for (auto &It : R->Chain) {
      for (Instruction &I : *It.BB) {
        auto *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (!Callee)
          continue;
        StringRef CN = Callee->getName();
        if (CN.starts_with("_ZN4inet8io_startEv"))
          R->HasOwnIOStart = true;
        else if (CN.starts_with("_ZN4inet9io_finishE"))
          R->HasOwnIOFinish = true;
        else if (isIOIntrinsicName(CN))
          R->HasOwnIOOps = true;
      }
    }
  }

  /// S1: discovers one region. Blocks is the region's block set (caller
  /// computed); Exit is the merge block or nullptr for a function-return
  /// exit; InheritedThreaded marks arms of an IO diamond; ShortcutPred is
  /// the header H for empty (shortcut) arm regions where Entry == Exit.
  StructRegion *discoverRegion(BasicBlock *Entry, BasicBlock *Exit,
                               std::set<BasicBlock *> Blocks,
                               bool InheritedThreaded,
                               BasicBlock *ShortcutPred) {
    StructRegion *R = &Regions.emplace_back();
    R->Entry = Entry;
    R->Exit = Exit;
    R->Blocks = std::move(Blocks);
    R->NaturalIO = scanNaturalIOBlocks(R->Blocks);

    // Empty shortcut arm (H branches directly to the merge on this side):
    // the region owns the H->Exit edge and returns its phi inputs.
    if (R->Blocks.empty()) {
      if (Entry != Exit || !ShortcutPred) {
        reject("internal error: empty region without shortcut edge", FuncLoc);
        return nullptr;
      }
      R->End = StructRegion::EndKind::ExitEdge;
      R->EndBlock = ShortcutPred;
      R->ThreadedIO = InheritedThreaded;
      return R;
    }

    std::set<BasicBlock *> OwnVisited;
    BasicBlock *Cur = Entry;
    while (true) {
      if (!R->Blocks.count(Cur)) {
        reject("unsupported CFG shape: control flow leaves its structured "
               "region (asymmetric early return, short-circuit &&/||, or "
               "irreducible control flow)",
               FuncLoc);
        return nullptr;
      }
      if (!OwnVisited.insert(Cur).second) {
        reject("loop back-edge during region discovery (loops are out of "
               "scope for S1-S4 structuring)",
               FuncLoc);
        return nullptr;
      }
      if (!Visited.insert(Cur).second) {
        reject("basic block reached by two structured regions (irreducible "
               "CFG)",
               FuncLoc);
        return nullptr;
      }

      Instruction *Term = Cur->getTerminator();
      if (auto *UBI = dyn_cast<UncondBrInst>(Term)) {
        BasicBlock *Succ = UBI->getSuccessor(0);
        if (Exit && Succ == Exit) {
          R->Chain.push_back({Cur, nullptr});
          R->End = StructRegion::EndKind::ExitEdge;
          R->EndBlock = Cur;
          break;
        }
        if (!R->Blocks.count(Succ)) {
          reject("unsupported CFG shape: unconditional edge leaves its "
                 "structured region",
                 FuncLoc);
          return nullptr;
        }
        if (!Succ->phis().empty()) {
          rejectAt("phi node at a block that is not a structured "
                   "diamond merge",
                   *Succ->getTerminator());
          return nullptr;
        }
        R->Chain.push_back({Cur, nullptr});
        Cur = Succ;
        continue;
      }
      if (auto *BI = dyn_cast<CondBrInst>(Term)) {
        BasicBlock *T = BI->getSuccessor(0);
        BasicBlock *E = BI->getSuccessor(1);
        if (T == E) {
          rejectAt("degenerate conditional branch with duplicate "
                   "successors",
                   *BI);
          return nullptr;
        }
        // LLVM 23 removed getImmediatePostDominator; the generic API is
        // getNode(BB)->getIDom(). The virtual root's block is nullptr, so
        // Merged == nullptr exactly when no real block post-dominates Cur
        // (the both-return diamond case).
        BasicBlock *Merged = nullptr;
        if (auto *Node = PDT.getNode(Cur))
          if (auto *IDom = Node->getIDom())
            Merged = IDom->getBlock();
        if (Merged && Merged != Cur &&
            (R->Blocks.count(Merged) || Merged == Exit)) {
          StructDiamond *D = discoverMergeDiamond(R, Cur, T, E, Merged);
          if (!D)
            return nullptr;
          R->Chain.push_back({Cur, D});
          if (Merged == Exit) {
            R->End = StructRegion::EndKind::Diamond;
            R->EndDiamond = D;
            break;
          }
          Cur = Merged;
          continue;
        }
        StructDiamond *D = discoverBothReturnDiamond(R, Cur, T, E, OwnVisited);
        if (!D)
          return nullptr;
        R->Chain.push_back({Cur, D});
        R->End = StructRegion::EndKind::Diamond;
        R->EndDiamond = D;
        break;
      }
      if (isa<ReturnInst>(Term)) {
        if (Exit) {
          rejectAt("early return inside an arm region bypassing the "
                   "diamond merge (asymmetric early return is out of scope "
                   "for S1-S4 structuring)",
                   *Term);
          return nullptr;
        }
        R->Chain.push_back({Cur, nullptr});
        R->End = StructRegion::EndKind::Ret;
        R->EndBlock = Cur;
        break;
      }
      rejectAt(std::string("unsupported control-flow terminator '") +
                   Term->getOpcodeName() + "'",
               *Term);
      return nullptr;
    }

    // Region-level IO mode finalization (after children are known).
    for (auto &It : R->Chain)
      if (It.D && It.D->IODiamond)
        R->HasChildIODiamond = true;
    R->ThreadedIO = InheritedThreaded || R->HasChildIODiamond;
    scanOwnIO(R);
    if (R->HasOwnIOOps && R->ThreadedIO &&
        (!InheritedThreaded || R->HasChildIODiamond)) {
      reject("IO operations both inside and outside branch arms in '" +
                 ParentName +
                 "' are not yet representable: the emitter's IO context "
                 "cannot continue past an IO-arm Branch (move the IO "
                 "fully into the arms or fully outside)",
             FuncLoc);
      return nullptr;
    }
    if (R->HasOwnIOStart && InheritedThreaded) {
      reject("io_start() call inside a branch arm of '" + ParentName +
                 "' (the dynamic single-IO-root check should have rejected "
                 "this upstream)",
             FuncLoc);
      return nullptr;
    }
    // Regions containing an IO diamond drop their own io_start/io_finish
    // calls: the IO context flows through the interface pair and the arms
    // carry the portal markers (task §2.2).
    if (R->ThreadedIO && R->HasChildIODiamond) {
      for (auto &It : R->Chain) {
        for (Instruction &I : *It.BB) {
          auto *CI = dyn_cast<CallInst>(&I);
          if (!CI)
            continue;
          Function *Callee = CI->getCalledFunction();
          if (!Callee)
            continue;
          StringRef CN = Callee->getName();
          if (CN.starts_with("_ZN4inet8io_startEv") ||
              CN.starts_with("_ZN4inet9io_finishE"))
            R->DroppedCalls.insert(&I);
        }
      }
    }
    return R;
  }

  /// Discovers a diamond whose arms reconverge at merge block Merged.
  StructDiamond *discoverMergeDiamond(StructRegion *R, BasicBlock *H,
                                      BasicBlock *T, BasicBlock *E,
                                      BasicBlock *Merged) {
    std::set<BasicBlock *> ThenBlocks = armBlocks(T, Merged);
    std::set<BasicBlock *> ElseBlocks = armBlocks(E, Merged);
    for (BasicBlock *B : ThenBlocks)
      if (!R->Blocks.count(B)) {
        reject("unsupported CFG shape: then-arm region escapes its parent "
               "region (short-circuit &&/|| or irreducible control flow)",
               FuncLoc);
        return nullptr;
      }
    for (BasicBlock *B : ElseBlocks)
      if (!R->Blocks.count(B)) {
        reject("unsupported CFG shape: else-arm region escapes its parent "
               "region (short-circuit &&/|| or irreducible control flow)",
               FuncLoc);
        return nullptr;
      }
    // Predecessor containment: arm blocks are entered only from the header
    // (arm entry) or from inside the same arm.
    for (BasicBlock *B : ThenBlocks)
      for (BasicBlock *P : predecessors(B))
        if (!ThenBlocks.count(P) && !(B == T && P == H)) {
          reject("unsupported CFG shape: edge into a then-arm block from "
                 "outside the arm (irreducible control flow)",
                 FuncLoc);
          return nullptr;
        }
    for (BasicBlock *B : ElseBlocks)
      for (BasicBlock *P : predecessors(B))
        if (!ElseBlocks.count(P) && !(B == E && P == H)) {
          reject("unsupported CFG shape: edge into an else-arm block from "
                 "outside the arm (irreducible control flow)",
                 FuncLoc);
          return nullptr;
        }
    // The merge's predecessors are the arm exits (plus the header itself
    // for empty shortcut arms); at a region exit, outer-region predecessors
    // are expected (nested diamond reconverging at the outer merge).
    for (BasicBlock *P : predecessors(Merged)) {
      if (ThenBlocks.count(P) || ElseBlocks.count(P) || P == H)
        continue;
      if (Merged == R->Exit)
        continue;
      reject("unsupported CFG shape: diamond merge has a predecessor "
             "outside both arms",
             FuncLoc);
      return nullptr;
    }

    StructDiamond *D = &Diamonds.emplace_back();
    D->Header = H;
    D->Merge = Merged;
    const bool ThenIO = scanNaturalIOBlocks(ThenBlocks);
    const bool ElseIO = scanNaturalIOBlocks(ElseBlocks);
    D->IODiamond = ThenIO || ElseIO;

    // Live-out slots: non-token phis at the merge. Token phis are dropped
    // in threaded mode (the IO context flows through the interface pair);
    // a token phi at a pure diamond's merge has no lowering.
    for (PHINode &P : Merged->phis()) {
      if (TokenValues.count(&P)) {
        if (!D->IODiamond) {
          rejectAt("effect-token phi at the merge of a pure diamond (no "
                   "net lowering)",
                   P);
          return nullptr;
        }
        continue;
      }
      D->ExitPhis.push_back(&P);
    }

    D->Then = discoverRegion(T, Merged, std::move(ThenBlocks), D->IODiamond,
                             T == Merged ? H : nullptr);
    if (!D->Then)
      return nullptr;
    D->Else = discoverRegion(E, Merged, std::move(ElseBlocks), D->IODiamond,
                             E == Merged ? H : nullptr);
    if (!D->Else)
      return nullptr;
    D->Then->PromotedPure = D->IODiamond && !ThenIO;
    D->Else->PromotedPure = D->IODiamond && !ElseIO;
    D->Then->ReturnPhis = D->ExitPhis;
    D->Else->ReturnPhis = D->ExitPhis;
    if (!computeDiamondLiveIns(D, T, E, Merged, Merged == R->Exit))
      return nullptr;
    return D;
  }

  /// Discovers a both-return diamond: no block post-dominates the header,
  /// so the regions reachable from T and E must be disjoint and cover
  /// every return block; each arm carries the function's return types.
  StructDiamond *discoverBothReturnDiamond(StructRegion *R, BasicBlock *H,
                                           BasicBlock *T, BasicBlock *E,
                                           std::set<BasicBlock *> &OwnVisited) {
    std::set<BasicBlock *> RT = reachableFrom(T);
    std::set<BasicBlock *> RE = reachableFrom(E);
    for (BasicBlock *B : RT) {
      if (RE.count(B)) {
        reject("unsupported CFG shape: branch arms reconverge without a "
               "common post-dominator (asymmetric early return or "
               "irreducible control flow)",
               FuncLoc);
        return nullptr;
      }
      if (!R->Blocks.count(B)) {
        reject("unsupported CFG shape: arm region escapes its parent region",
               FuncLoc);
        return nullptr;
      }
      if (OwnVisited.count(B)) {
        reject("loop back-edge during region discovery", FuncLoc);
        return nullptr;
      }
    }
    for (BasicBlock *B : RE) {
      if (!R->Blocks.count(B)) {
        reject("unsupported CFG shape: arm region escapes its parent region",
               FuncLoc);
        return nullptr;
      }
      if (OwnVisited.count(B)) {
        reject("loop back-edge during region discovery", FuncLoc);
        return nullptr;
      }
    }
    for (BasicBlock *B : R->Blocks) {
      if (isa<ReturnInst>(B->getTerminator()) && !RT.count(B) &&
          !RE.count(B)) {
        reject("unsupported CFG shape: return block not covered by either "
               "branch arm",
               FuncLoc);
        return nullptr;
      }
    }

    StructDiamond *D = &Diamonds.emplace_back();
    D->Header = H;
    D->Merge = nullptr;
    D->BothReturn = true;
    const bool ThenIO = scanNaturalIOBlocks(RT);
    const bool ElseIO = scanNaturalIOBlocks(RE);
    D->IODiamond = ThenIO || ElseIO;
    D->Then = discoverRegion(T, nullptr, std::move(RT), D->IODiamond, nullptr);
    if (!D->Then)
      return nullptr;
    D->Else = discoverRegion(E, nullptr, std::move(RE), D->IODiamond, nullptr);
    if (!D->Else)
      return nullptr;
    D->Then->PromotedPure = D->IODiamond && !ThenIO;
    D->Else->PromotedPure = D->IODiamond && !ElseIO;
    if (!computeDiamondLiveIns(D, T, E, nullptr, false))
      return nullptr;
    return D;
  }

  /// S2 live-in computation: the union over both arms of values used inside
  /// the arm regions (instruction operands, including nested-branch
  /// conditions and phi inputs) or needed at the arm's return wiring (phi
  /// inputs at the merge on the arm's edges) that are defined outside the
  /// arm. Constants are materialized per region; tokens never cross region
  /// boundaries. Order is deterministic: function block order, instruction
  /// order, operand order, first occurrence.
  bool computeDiamondLiveIns(StructDiamond *D, BasicBlock *T, BasicBlock *E,
                             BasicBlock *Merged, bool MergeIsRegionExit) {
    std::set<Value *> Seen;
    std::vector<Value *> Out;
    auto AddCandidate = [&](Value *V) {
      if (isa<Constant>(V) || isa<BasicBlock>(V) || isa<Function>(V))
        return;
      if (TokenValues.count(V))
        return;
      if (Seen.insert(V).second)
        Out.push_back(V);
    };
    const std::set<BasicBlock *> &ThenBlocks = D->Then->Blocks;
    const std::set<BasicBlock *> &ElseBlocks = D->Else->Blocks;
    auto DefinedIn = [&](Value *V, const std::set<BasicBlock *> &Blocks) {
      auto *I = dyn_cast<Instruction>(V);
      return I && Blocks.count(I->getParent());
    };
    // Instruction-operand scan over both arms in function order.
    for (BasicBlock &BB : F) {
      if (!ThenBlocks.count(&BB) && !ElseBlocks.count(&BB))
        continue;
      for (Instruction &I : BB) {
        if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
          continue;
        for (Value *Op : I.operands()) {
          if (isa<Constant>(Op) || isa<BasicBlock>(Op) || isa<Function>(Op))
            continue;
          if (TokenValues.count(Op))
            continue;
          if (DefinedIn(Op, ThenBlocks) || DefinedIn(Op, ElseBlocks))
            continue;
          AddCandidate(Op);
        }
      }
    }
    // Phi-input attribution at the merge: each incoming edge belongs to
    // the arm containing its predecessor block (or, for the header's own
    // shortcut edge H->M, to the arm whose successor is M). Values defined
    // outside the attributed arm are live-in pass-throughs.
    if (Merged) {
      for (PHINode *P : D->ExitPhis) {
        for (unsigned Ix = 0; Ix < P->getNumIncomingValues(); ++Ix) {
          BasicBlock *Pred = P->getIncomingBlock(Ix);
          Value *Val = P->getIncomingValue(Ix);
          const std::set<BasicBlock *> *Arm = nullptr;
          const std::set<BasicBlock *> *Other = nullptr;
          if (ThenBlocks.count(Pred)) {
            Arm = &ThenBlocks;
            Other = &ElseBlocks;
          } else if (ElseBlocks.count(Pred)) {
            Arm = &ElseBlocks;
            Other = &ThenBlocks;
          } else if (Pred == D->Header && T == Merged) {
            Arm = &ThenBlocks;
            Other = &ElseBlocks;
          } else if (Pred == D->Header && E == Merged) {
            Arm = &ElseBlocks;
            Other = &ThenBlocks;
          } else if (MergeIsRegionExit) {
            // Nested diamond reconverging at the region exit: inputs from
            // outside both arms belong to outer regions (the outer
            // diamond's arms) and are attributed there.
            continue;
          } else {
            return rejectAt("phi input at diamond merge from a block "
                            "outside both arms (unsupported CFG shape)",
                            *P);
          }
          if (isa<Constant>(Val) || TokenValues.count(Val))
            continue;
          if (DefinedIn(Val, *Arm))
            continue;
          if (DefinedIn(Val, *Other))
            return rejectAt("phi input at diamond merge defined in the "
                            "sibling arm (invalid SSA / unsupported CFG)",
                            *P);
          AddCandidate(Val);
        }
      }
    }
    D->LiveIns = std::move(Out);
    return true;
  }

  // ---- S2-S4: lowering -------------------------------------------------

  /// Wire type lookup helper.
  static NetType wireTypeOf(const NetFuncBuilder &B, std::uint32_t WireId) {
    for (const NetWire &W : B.Out.Wires)
      if (W.Id == WireId)
        return W.Type;
    return NetType();
  }

  /// Appends an input wire to a node and annotates the wire's consumer
  /// (mirroring NetFuncBuilder::connectOperands: only when unset — the δ
  /// pass later redirects multi-use wires).
  static void attachInput(NetFuncBuilder &B, std::uint32_t NodeId,
                          std::uint32_t WireId) {
    if (NodeId >= B.Out.Nodes.size())
      return;
    NetNode &N = B.Out.Nodes[NodeId];
    std::uint32_t PortIdx =
        static_cast<std::uint32_t>(N.InputWires.size());
    N.InputWires.push_back(WireId);
    for (NetWire &W : B.Out.Wires) {
      if (W.Id == WireId && W.Consumer.NodeId == UINT32_MAX) {
        W.Consumer = {N.Id, PortIdx};
        break;
      }
    }
  }

  /// GetWireFor with a defensive diagnostic on silent failure.
  std::uint32_t wireFor(NetFuncBuilder &B, Value *V, const NetSourceLoc &Loc) {
    std::uint32_t W = B.GetWireFor(V, Loc);
    if (W == UINT32_MAX && !B.LegalizationFailed)
      reject("internal error: no wire for value in structured lowering",
             Loc);
    return W;
  }

  /// Lowers one own block's instructions into the region's NetFunction.
  /// Phase A (node creation), wire assignment, then operand connection —
  /// with threaded-IO custom wiring for io_* calls (their LLVM token
  /// operands are ignored; the token chain is structural on the region's
  /// portal wires).
  bool lowerOwnBlock(BasicBlock *BB, NetFuncBuilder &B, StructRegion *R,
                     std::uint32_t &CurIOWire) {
    for (Instruction &I : *BB) {
      if (R->DroppedCalls.count(&I))
        continue;
      if (B.phaseANode(I) == NetFuncBuilder::NodeResult::Rejected)
        return false;
    }
    B.assignOutputWires();
    B.refreshValueToWire();
    for (Instruction &I : *BB) {
      if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
        continue;
      if (R->DroppedCalls.count(&I))
        continue;
      auto *CI = dyn_cast<CallInst>(&I);
      Function *Callee = CI ? CI->getCalledFunction() : nullptr;
      const bool IsIOCall =
          Callee && isIOIntrinsicName(Callee->getName());
      if (R->ThreadedIO && IsIOCall) {
        StringRef CN = Callee->getName();
        if (CN.starts_with("_ZN4inet8io_startEv"))
          continue; // dropped (ChildIO region) — rejected earlier for arms
        if (CN.starts_with("_ZN4inet9io_finishE")) {
          if (R->HasChildIODiamond)
            continue; // dropped (task §2.2: no own io_finish when IO is
                      // inside the arms)
          // Inherited arm with its own io_finish call: real IOFinish node
          // consuming the structural chain end.
          auto It = B.ValueToNode.find(&I);
          if (It == B.ValueToNode.end())
            return rejectAt("internal error: io_finish node missing", I);
          attachInput(B, It->second, CurIOWire);
          continue;
        }
        // io print/flush/read op: structural token chain.
        auto It = B.ValueToNode.find(&I);
        if (It == B.ValueToNode.end())
          return rejectAt("internal error: IO op node missing", I);
        std::uint32_t NodeId = It->second;
        if (CI->arg_size() > 0 &&
            !TokenValues.count(CI->getArgOperand(0)))
          return rejectAt("io_* call token operand is not an identified "
                          "effect-token value",
                          I);
        attachInput(B, NodeId, CurIOWire);
        for (unsigned Ax = 1; Ax < CI->arg_size(); ++Ax) {
          std::uint32_t W =
              wireFor(B, CI->getArgOperand(Ax), B.locFor(I));
          if (W == UINT32_MAX)
            return false;
          attachInput(B, NodeId, W);
        }
        auto OutIt = B.NodeToOutputWire.find(NodeId);
        if (OutIt == B.NodeToOutputWire.end())
          return rejectAt("internal error: IO op output wire missing", I);
        CurIOWire = OutIt->second;
        continue;
      }
      B.connectOperands(I);
    }
    return true;
  }

  /// Builds one arm sub-net function (S2) and returns its qualified name.
  bool buildArm(StructDiamond *D, StructRegion *Arm,
                const std::vector<NetType> &LiveInTypes,
                const std::vector<NetType> &SlotTypes, std::string &OutName) {
    NetFunction AF;
    AF.QualifiedName =
        ParentName + ".region" + std::to_string(RegionCounter++);
    AF.Loc = FuncLoc;
    AF.EffectSummary = "unknown";
    AF.HasIO = false; // set post-hoc by finalizeArmIOMarking (VER-122 mirror)
    ArmNames.insert(AF.QualifiedName);

    NetFuncBuilder AB(AF, Result, FuncLoc);
    AB.StructuringMode = true;
    std::vector<std::pair<Value *, NetType>> Params;
    for (size_t Ix = 0; Ix < D->LiveIns.size(); ++Ix)
      Params.push_back({D->LiveIns[Ix], LiveInTypes[Ix]});
    if (!lowerRegion(Arm, AF, AB, Params, SlotTypes, /*IsTopLevel=*/false))
      return false;
    OutName = AF.QualifiedName;
    OutModule.Functions.push_back(std::move(AF));
    return true;
  }

  /// S3: lowers one diamond into the parent region's NetFunction: condition
  /// wire, live-in wires, arm sub-nets (recursion), and the Branch node
  /// with live-out wires (phi results mapped to the Branch outputs).
  bool lowerDiamond(StructDiamond *D, NetFuncBuilder &B) {
    BasicBlock *H = D->Header;
    auto *BI = cast<CondBrInst>(H->getTerminator());
    NetSourceLoc Loc = B.locFor(*BI);

    // Condition wire (VER-133: must be Bool).
    std::uint32_t CondWire = wireFor(B, BI->getCondition(), Loc);
    if (CondWire == UINT32_MAX)
      return false;
    if (wireTypeOf(B, CondWire).kind() != NetTypeKind::Bool)
      return rejectAt("branch condition wire is not bool (VER-133)", *BI);

    // Live-in wires and types (parent side; arm ParamTypes mirror these —
    // VER-135).
    std::vector<std::uint32_t> LiveInWires;
    std::vector<NetType> LiveInTypes;
    for (Value *V : D->LiveIns) {
      std::uint32_t W = wireFor(B, V, Loc);
      if (W == UINT32_MAX)
        return false;
      LiveInWires.push_back(W);
      LiveInTypes.push_back(wireTypeOf(B, W));
    }

    // Live-out slot types (canonical): phi types at the merge, or the
    // function's return type for both-return diamonds.
    std::vector<NetType> SlotTypes;
    if (D->BothReturn) {
      if (!F.getReturnType()->isVoidTy()) {
        NetType T;
        MiddleEndDiagnostic Dg;
        if (!llvmTypeToNetType(F.getReturnType(), T, Dg))
          return reject("unsupported function return type in both-return "
                        "diamond",
                        Loc);
        SlotTypes.push_back(T);
      }
    } else {
      for (PHINode *P : D->ExitPhis) {
        NetType T;
        MiddleEndDiagnostic Dg;
        if (!llvmTypeToNetType(P->getType(), T, Dg))
          return rejectAt("unsupported phi type at diamond merge", *P);
        SlotTypes.push_back(T);
      }
    }

    // S2: arm sub-nets (else first — SubNets order [else, then]).
    std::string ElseName, ThenName;
    if (!buildArm(D, D->Else, LiveInTypes, SlotTypes, ElseName))
      return false;
    if (!buildArm(D, D->Then, LiveInTypes, SlotTypes, ThenName))
      return false;

    // S3: the Branch node.
    NetType BranchTy =
        SlotTypes.empty() ? NetType::boolean() : SlotTypes[0];
    std::uint32_t NodeId = B.AddNode(NetNodeKind::Branch, BranchTy, Loc);
    attachInput(B, NodeId, CondWire);
    for (std::uint32_t W : LiveInWires)
      attachInput(B, NodeId, W);
    if (NodeId >= B.Out.Nodes.size())
      return reject("internal error: Branch node missing", Loc);
    B.Out.Nodes[NodeId].SubNets = {ElseName, ThenName};
    for (size_t Ix = 0; Ix < SlotTypes.size(); ++Ix) {
      std::uint32_t Wid = B.NextWireId++;
      NetWire W;
      W.Id = Wid;
      W.Type = SlotTypes[Ix];
      W.Producer = {NodeId, static_cast<std::uint32_t>(Ix)};
      W.Consumer = {UINT32_MAX, UINT32_MAX};
      B.Out.Wires.push_back(std::move(W));
      B.Out.Nodes[NodeId].OutputWires.push_back(Wid);
      D->OutputWires.push_back(Wid);
    }
    // Phi lowering: the parent maps each merge phi to its Branch output
    // wire so subsequent uses read the merged value.
    if (!D->BothReturn)
      for (size_t Ix = 0; Ix < D->ExitPhis.size(); ++Ix)
        B.ValueToWire[D->ExitPhis[Ix]] = D->OutputWires[Ix];
    return true;
  }

  /// Lowers one discovered region into NF (S2-S4). Params are the
  /// interface values with their NetTypes (function arguments for the top
  /// level — lowered with side-table signedness refinement — or live-ins
  /// for arms). ReturnSlotTypes are the canonical live-out types.
  bool lowerRegion(StructRegion *R, NetFunction &NF, NetFuncBuilder &B,
                   const std::vector<std::pair<Value *, NetType>> &Params,
                   const std::vector<NetType> &ReturnSlotTypes,
                   bool IsTopLevel) {
    // io_start marker for threaded arms needing an IO anchor (own IO ops,
    // own io_finish call, or asymmetric promotion). ChildIO regions never
    // anchor (their own io calls are dropped and their ops rejected).
    std::uint32_t CurIOWire = UINT32_MAX;
    const bool NeedAnchor =
        R->ThreadedIO && !R->HasChildIODiamond &&
        (R->HasOwnIOOps || R->HasOwnIOFinish || R->PromotedPure);
    if (NeedAnchor) {
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::IOStart, NetType::effectToken(), FuncLoc);
      B.assignOutputWires();
      auto It = B.NodeToOutputWire.find(NodeId);
      if (It == B.NodeToOutputWire.end())
        return reject("internal error: io_start marker wire missing",
                      FuncLoc);
      CurIOWire = It->second;
    }

    // Interface params.
    if (IsTopLevel) {
      if (!lowerArgumentNodes(F, Rec, B, FuncLoc))
        return false;
    } else {
      for (auto &[V, T] : Params) {
        std::uint32_t NodeId = B.AddNode(NetNodeKind::Argument, T, FuncLoc);
        B.ValueToNode[V] = NodeId;
        NF.ParamTypes.push_back(T);
      }
    }
    B.assignOutputWires();
    B.refreshValueToWire();

    // Own-block chain walk (S2/S4 per block; S3 at diamond headers).
    for (auto &It : R->Chain) {
      if (!lowerOwnBlock(It.BB, B, R, CurIOWire))
        return false;
      if (It.D && !lowerDiamond(It.D, B))
        return false;
    }

    // io_finish marker closing the portal (threaded arms with an anchor
    // but no own io_finish call).
    if (NeedAnchor && !R->HasOwnIOFinish) {
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::IOFinish, NetType::effectToken(), FuncLoc);
      attachInput(B, NodeId, CurIOWire);
    }

    // Chain end: wire the region's returns.
    switch (R->End) {
    case StructRegion::EndKind::ExitEdge: {
      std::vector<std::uint32_t> RetWires;
      for (PHINode *P : R->ReturnPhis) {
        Value *V = P->getIncomingValueForBlock(R->EndBlock);
        if (!V)
          return reject("internal error: phi input missing for region exit "
                        "edge",
                        FuncLoc);
        if (TokenValues.count(V))
          return reject("internal error: token value at region exit edge",
                        FuncLoc);
        std::uint32_t W = wireFor(B, V, B.locFor(*R->EndBlock->getTerminator()));
        if (W == UINT32_MAX)
          return false;
        RetWires.push_back(W);
      }
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (std::uint32_t W : RetWires)
        attachInput(B, NodeId, W);
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    }
    case StructRegion::EndKind::Ret:
      // The Return node was created during the walk (phaseANode +
      // connectOperands wire the ret operands).
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    case StructRegion::EndKind::Diamond: {
      // The terminating diamond's Branch outputs are the region's returns
      // (merge-at-exit arms) or the function's return values (both-return).
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (std::uint32_t W : R->EndDiamond->OutputWires)
        attachInput(B, NodeId, W);
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    }
    }

    // S4: per-region linearity (δ/ε) over the finished net.
    if (B.LegalizationFailed)
      return false;
    if (!B.finalizeLinearity())
      return false;
    if (IsTopLevel)
      B.deriveReturnTypes();
    return true;
  }
};

/// Post-hoc IO-effect marking for arm sub-nets: recomputes the marking
/// from the produced NetIR alone (direct IO node kinds — including the
/// io_start/io_finish portal markers — plus Call and Branch SubNets
/// edges, backward fixed-point), mirroring the independent verifier's
/// LOOM-VER-122 recomputation exactly, and assigns it to the arm
/// functions. Top-level functions keep their LLVM-level marking.
void finalizeArmIOMarking(NetModule &Mod,
                          const std::set<std::string> &ArmNames) {
  if (ArmNames.empty())
    return;
  auto IsIOKind = [](NetNodeKind K) {
    switch (K) {
    case NetNodeKind::IOStart:
    case NetNodeKind::IOPrintChar:
    case NetNodeKind::IOPrintByte:
    case NetNodeKind::IOFlush:
    case NetNodeKind::IOReadByte:
    case NetNodeKind::IOReadChar:
    case NetNodeKind::IOFinish:
      return true;
    default:
      return false;
    }
  };
  std::map<std::string, bool> Expected;
  std::map<std::string, std::set<std::string>> CallGraph;
  for (const NetFunction &Fn : Mod.Functions) {
    bool Direct = false;
    for (const NetNode &N : Fn.Nodes) {
      if (IsIOKind(N.Kind))
        Direct = true;
      if (N.Kind == NetNodeKind::Call && !N.CalleeName.empty())
        CallGraph[Fn.QualifiedName].insert(N.CalleeName);
      if (N.Kind == NetNodeKind::Branch)
        for (const std::string &S : N.SubNets)
          if (!S.empty())
            CallGraph[Fn.QualifiedName].insert(S);
    }
    Expected[Fn.QualifiedName] = Direct;
  }
  bool Changed = true;
  while (Changed) {
    Changed = false;
    for (auto &[Name, Val] : Expected) {
      if (Val)
        continue;
      auto It = CallGraph.find(Name);
      if (It == CallGraph.end())
        continue;
      for (const std::string &Callee : It->second) {
        auto ExpIt = Expected.find(Callee);
        if (ExpIt != Expected.end() && ExpIt->second) {
          Val = true;
          Changed = true;
          break;
        }
      }
    }
  }
  for (NetFunction &Fn : Mod.Functions)
    if (ArmNames.count(Fn.QualifiedName))
      Fn.HasIO = Expected[Fn.QualifiedName];
}

void runLinearizeSSA(Module &M, const loom::metadata::SideTable &ST,
                     const std::map<std::string, bool> &IOMarking,
                     MiddleEndResult &Result) {
  std::set<std::string> ArmNames;
  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm."))
      continue;
    // Skip inet::io_* intrinsic bodies (approved opaque intrinsics; their
    // native reference implementations are not lowered to net IR — calls
    // to them become IO intrinsic nodes at the call site).
    if (isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    if (F.size() > 1) {
      // S1-S4 region structuring producer (Stage B Core 2 Inc 2): acyclic
      // if/else diamonds lower to NetIR Branch nodes with arm sub-nets.
      size_t FunctionsBefore = Result.Module.Functions.size();
      FunctionStructurer S(F, M, ST, IOMarking, Result.Module, ArmNames,
                           Result);
      if (!S.run()) {
        // Roll back any partially produced arm sub-nets; the diagnostic
        // was already emitted and no output is emitted on error.
        Result.Module.Functions.resize(FunctionsBefore);
        continue;
      }
      continue;
    }
    NetFunction NF;
    if (!lowerFunctionToNet(F, ST, IOMarking, NF, Result))
      continue;
    Result.Module.Functions.push_back(std::move(NF));
  }
  // Arm sub-net IO markings are assigned post-hoc from the produced NetIR
  // (mirroring the verifier's LOOM-VER-122 recomputation).
  finalizeArmIOMarking(Result.Module, ArmNames);
}

} // namespace

//===----------------------------------------------------------------------===//
// Pipeline entry point
//===----------------------------------------------------------------------===//

MiddleEndResult runMiddleEndPipeline(llvm::Module &M,
                                     const loom::metadata::SideTable &ST,
                                     const MiddleEndOptions &Options) {
  MiddleEndResult Result;

  // Step 0: Degenerate-CFG check (Watchdog N-3) — must run BEFORE curated
  // cleanup: self-referential blocks crash upstream SimplifyCFG.
  runDegenerateCFGCheck(M, Result);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  // Step 1: Curated cleanup.
  runCuratedCleanup(M, Result, Options);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  // Optionally dump post-cleanup IR for FileCheck tests.
  if (Options.DumpPostCleanupIR) {
    std::string S;
    raw_string_ostream OS(S);
    M.print(OS, nullptr);
    Result.PostCleanupIR = S;
  }

  // Step 2: Allowed IR contract check.
  runAllowedIRCheck(M, Result);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  // Step 3: Dynamic single-IO-root check.
  runSingleIORootCheck(M, Result);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  // Step 3b: IO-effect analysis (Stage B CORE-1) — transitive IO marking
  // threaded into NetIR construction (NetFunction::HasIO). Must run after
  // curated cleanup (Step 1) so it sees the same IR the lowering sees, and
  // before LinearizeSSA so the marking reaches NetIR. Pure analysis; emits
  // no diagnostics.
  std::map<std::string, bool> IOMarking;
  runIOEffectAnalysis(M, IOMarking);

  // Step 4: RefToWirePair (metadata validation + wire-pair plan).
  runRefToWirePair(M, ST, Result);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  // Step 5: LinearizeSSA + Net IR construction.
  runLinearizeSSA(M, ST, IOMarking, Result);
  if (Result.hasErrors()) {
    Result.Success = false;
    return Result;
  }

  Result.Success = true;
  return Result;
}

} // namespace loom::middleend

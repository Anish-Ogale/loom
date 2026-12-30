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
#include "RefToWirePair.h"

#include "metadata/SideTable.h"

#include "llvm/ADT/SmallString.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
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
#include <algorithm>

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

/// Stage B Core 3 (2026-12-29): pointer-typed LLVM values that are part of
/// a side-table-declared reference interface and are therefore exempt from
/// AllowedIRCheck's raw-pointer rejection (LOOM-MID-011/021). Populated by
/// computeRefInterfacePointers() after curated cleanup and before
/// runAllowedIRCheck; consumed by checkInstruction and the runAllowedIRCheck
/// argument loop; cleared after runRefToWirePairTransform completes.
/// (Architecture §5.2: "the pointer rejection in this check must be scoped
/// together with RefToWirePair so that approved reference parameters survive
/// to it.")
static std::set<const llvm::Value *> g_RefInterfacePointers;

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
/// ("invalid input MUST NOT crash the compiler").
///
/// Stage B Core 2 Inc 3 (Step 2.1, natural loops) refinement: the five
/// recorded crash shapes (artifacts/orchestration/reviews/round2-f11/) are
/// all SINGLE-BB functions whose ENTRY block branches to itself (unconditional
/// or duplicate-successor conditional, with or without a preceding add).
/// Legitimate clang-emitted loops are NOT affected: a real loop header is
/// never the entry block (its phis require an outside predecessor), and a
/// conditional self-loop with a distinct exit successor (the single-block
/// do-while shape) passes the curated cleanup unharmed (verified
/// empirically against the pinned LLVM 23.1.5 pipeline). This check
/// therefore still clean-rejects:
///   (a) any self-referential ENTRY block (the demonstrated crash class),
///   (b) unconditional self-branches and duplicate-successor conditional
///       self-branches anywhere (degenerate; no exit edge, no legitimate
///       lowering),
/// and lets structured conditional self-loops with a real exit through to
/// the FunctionStructurer, which lowers them as recursive sub-nets.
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
      bool SelfRef = false;
      for (const BasicBlock *Succ : successors(Term))
        if (Succ == &BB)
          SelfRef = true;
      if (!SelfRef)
        continue;
      const bool IsEntry = (&BB == &F.getEntryBlock());
      const bool UncondSelf = isa<UncondBrInst>(Term);
      bool DupSucc = false;
      if (const auto *BI = dyn_cast<CondBrInst>(Term))
        DupSucc = (BI->getSuccessor(0) == BI->getSuccessor(1));
      if (!IsEntry && !UncondSelf && !DupSucc)
        continue; // legitimate single-block loop (e.g. do-while): lower it
      MiddleEndDiagnostic D;
      D.Code = "LOOM-MID-083";
      D.Message = "degenerate CFG: basic block branches to itself in " +
                  std::string(IsEntry ? "the entry block of " : "") +
                  "function '" + F.getName().str() +
                  "'; curated cleanup cannot process self-referential entry "
                  "blocks (upstream LLVM 23.1.5 SimplifyCFG crash) and "
                  "exit-less self-loops have no structured lowering — "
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

/// Safe-select operand predicate (AIR-SELECT-001/002/003; Stage B Core 2
/// Inc 3 Step 2.4). A select may lower EAGERLY (as bit-select arithmetic
/// over n32 cells) only when both value operands are pure, non-trapping,
/// and guaranteed-terminating. Concretely: each operand is a constant, an
/// argument, or the result of a non-trapping pure scalar op (add/sub/mul/
/// and/or/xor/shl/shr, icmp/fcmp, casts). Calls, div/rem, loads, phis, and
/// nested selects are NOT safe: they may trap, diverge, or bear effects,
/// and eager evaluation would change program semantics (kickoff
/// invariant 4). Unsafe selects are clean-rejected upstream
/// (LOOM-MID-024) and never reach net lowering.
bool isSafeSelectOperand(Value *V) {
  if (isa<Constant>(V) || isa<Argument>(V))
    return true;
  if (Instruction *VI = dyn_cast<Instruction>(V)) {
    // Comparisons and casts are pure and non-trapping.
    if (isa<ICmpInst>(VI) || isa<FCmpInst>(VI) || isa<CastInst>(VI))
      return true;
    // BinaryOperators: only non-trapping opcodes are safe. div/rem
    // (SDiv/UDiv/SRem/URem/FDiv/FRem) can trap (divide-by-zero) and
    // must NOT appear in eager select operands (AIR-SELECT-002,
    // kickoff invariant 4). Bitwise and shift ops are total on the
    // pinned IVM (vi:n32:and/or/xor, wrapping shl/shr), so they are
    // safe eager operands.
    if (auto *BO = dyn_cast<BinaryOperator>(VI)) {
      switch (BO->getOpcode()) {
      case Instruction::Add: case Instruction::FAdd:
      case Instruction::Sub: case Instruction::FSub:
      case Instruction::Mul: case Instruction::FMul:
      case Instruction::And: case Instruction::Or:
      case Instruction::Xor:
      case Instruction::Shl: case Instruction::LShr:
      case Instruction::AShr:
        return true;
      default:
        return false; // div/rem: reject
      }
    }
    // Calls, loads, PHI, select, everything else: NOT safe.
    return false;
  }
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

  // Reject all pointer-typed values (AIR-MEM-004). Stage B Core 3: values
  // in g_RefInterfacePointers are part of a side-table-declared reference
  // interface and are exempt — RefToWirePair (Step 4) transforms them.
  if (I.getType()->isPointerTy() &&
      !g_RefInterfacePointers.count(&I)) {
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
    // and guaranteed-terminating (isSafeSelectOperand). Safe selects
    // lower eagerly as bit-select arithmetic (Stage B Core 2 Inc 3 Step
    // 2.4); unsafe ones clean-reject here and never reach lowering.
    if (!isSafeSelectOperand(SI->getTrueValue()) ||
        !isSafeSelectOperand(SI->getFalseValue())) {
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

  // Check operand types are in the allowed subset. Stage B Core 3: skip
  // for exempt reference-interface pointers (g_RefInterfacePointers).
  if (!g_RefInterfacePointers.count(&I)) {
    NetType T;
    MiddleEndDiagnostic TypeDiag;
    if (!I.getType()->isVoidTy() &&
        !llvmTypeToNetType(I.getType(), T, TypeDiag)) {
      TypeDiag.Loc = Diag.Loc;
      Result.Diags.push_back(std::move(TypeDiag));
      return false;
    }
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
      // Stage B Core 3: skip the type check for side-table-declared
      // reference params (exempt from pointer rejection; RefToWirePair
      // transforms them at Step 4).
      if (g_RefInterfacePointers.count(&Arg))
        continue;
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

/// Stage B Core 3 (RefToWirePair): returns true if the type is a flat
/// literal struct of scalar fields — the multi-value return shape produced
/// by the RefToWirePair LLVM IR transformation (original return type +
/// one field per exclusive T& out value). These structs are lowered to
/// multiple NetIR return wires / Call output wires, not to aggregate
/// nodes.
static bool isRTWPReturnStruct(Type *Ty) {
  auto *ST = dyn_cast<StructType>(Ty);
  if (!ST || ST->isOpaque() || ST->isPacked())
    return false;
  if (ST->getNumElements() == 0)
    return false;
  for (unsigned Ix = 0; Ix < ST->getNumElements(); ++Ix) {
    Type *El = ST->getElementType(Ix);
    if (!El->isIntegerTy() && !El->isFloatTy() && !El->isDoubleTy())
      return false;
    if (El->isIntegerTy() && El->getIntegerBitWidth() > 32)
      return false;
  }
  return true;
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
  /// Stage B Core 3 (RefToWirePair): Call node id -> struct field types
  /// for calls whose callee returns a RefToWirePair multi-value struct
  /// (flat scalar fields: original return + exclusive-ref out values).
  std::map<std::uint32_t, std::vector<NetType>> CallStructFieldTypes;
  /// Stage B Core 3: ExtractValueInst -> (call node id, field index).
  /// ExtractValue instructions carry no node of their own; GetWireFor
  /// resolves them to the producing Call node's output wire at the field
  /// index.
  std::map<Value *, std::pair<std::uint32_t, std::uint32_t>> ExtractValueMap;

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
                      "' in multi-basic-block function: structuring "
                      "supports if/else diamonds and natural loops only "
                      "(switch, irreducible CFGs clean-rejected)";
        Err.Loc = locFor(I);
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
    }

    NetSourceLoc Loc = locFor(I);

    // Stage B Core 3 (RefToWirePair): handle multi-value return shapes.
    // ExtractValueInst and InsertValueInst carry no net nodes of their own:
    // extractvalue resolves to the producing Call node's output wire at the
    // field index (GetWireFor); insertvalue chains are traced through at
    // ReturnInst lowering to wire individual fields.
    if (auto *EVI = dyn_cast<ExtractValueInst>(&I)) {
      Value *Agg = EVI->getAggregateOperand();
      auto *CI = dyn_cast<CallInst>(Agg);
      if (!CI) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-069"; // F1 fix: distinct from MID-067 (aliased refs)
        Err.Message = "extractvalue on non-call aggregate (only "
                      "RefToWirePair call-result extraction is supported)";
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
      // Defer resolution to GetWireFor (the Call node may not exist yet).
      // Record the source call + field index; phaseANode for the CallInst
      // records the struct field types.
      ExtractValueMap[&I] = {UINT32_MAX, EVI->getIndices()[0]};
      ValueToNode[&I] = UINT32_MAX; // marker: resolved via ExtractValueMap
      return NodeResult::Created;
    }
    if (isa<InsertValueInst>(&I)) {
      // No node; traced through at ReturnInst lowering.
      return NodeResult::Skipped;
    }

    NetType T;
    MiddleEndDiagnostic D;
    // Stage B Core 3: CallInst with a RefToWirePair struct return type —
    // the type check is deferred; field types are recorded below.
    bool IsRTWPReturnCall = false;
    if (auto *CI = dyn_cast<CallInst>(&I)) {
      if (isRTWPReturnStruct(CI->getType()))
        IsRTWPReturnCall = true;
    }
    if (!IsRTWPReturnCall && !llvmTypeToNetType(I.getType(), T, D)) {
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

    // Safe-select lowering (Stage B Core 2 Inc 3 Step 2.4): operand safety
    // was already enforced upstream by runAllowedIRCheck (LOOM-MID-024,
    // pipeline step 2 — it runs before LinearizeSSA and aborts on any
    // diagnostic), so every select reaching here has pure, non-trapping,
    // guaranteed-terminating operands and may lower EAGERLY.
    // Integer/bool-typed selects carry no node of their own: GetWireFor
    // builds the bit-select chain on demand (result = f ^ ((t ^ f) &
    // (0 - c)) over n32 cells — exact for wrapping arithmetic and for the
    // 0/1 boolean representation). The skip happens BEFORE node-id
    // consumption (like casts/narrow ops) so the dense node-id invariant
    // that the on-demand chain builders rely on (Out.Nodes[id] indexing)
    // is preserved. Float-typed selects stay clean-rejected: f32/f64
    // cells have no bit-select primitives (f64 is a boxed linear value),
    // and routing them through n32 bitwise ops would mistype the net.
    if (dyn_cast<SelectInst>(&I)) {
      if (T.kind() == NetTypeKind::F32 || T.kind() == NetTypeKind::F64) {
        MiddleEndDiagnostic Err;
        Err.Code = "LOOM-MID-077";
        Err.Message = "select on float-typed values: no bit-select "
                      "primitives on f32/f64 cells (integer/bool selects "
                      "only, Stage B Core 2 Inc 3 Step 2.4)";
        Err.Loc = Loc;
        Result.Diags.push_back(std::move(Err));
        return NodeResult::Rejected;
      }
      return NodeResult::Skipped;
    }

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
        // Stage B Core 3 (RefToWirePair): struct-returning call — record
        // the field types for multi-output wire assignment and use the
        // first field type as the node's placeholder type.
        if (isRTWPReturnStruct(CI->getType())) {
          auto *ST = cast<StructType>(CI->getType());
          std::vector<NetType> FieldTypes;
          for (unsigned Ix = 0; Ix < ST->getNumElements(); ++Ix) {
            NetType FT;
            MiddleEndDiagnostic FD;
            if (!llvmTypeToNetType(ST->getElementType(Ix), FT, FD)) {
              FD.Loc = Loc;
              Result.Diags.push_back(std::move(FD));
              return NodeResult::Rejected;
            }
            FieldTypes.push_back(FT);
          }
          N.Type = FieldTypes[0];
          CallStructFieldTypes[N.Id] = std::move(FieldTypes);
        }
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
              ? "switch terminator in multi-basic-block function: "
                "structuring supports if/else diamonds and natural loops "
                "only (switch, irreducible CFGs clean-rejected)"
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
      // Stage B Core 3 (RefToWirePair): struct-returning Call nodes get
      // one output wire per struct field (original return + ref out
      // values), matching the callee's multi-value ReturnTypes.
      auto StructIt = CallStructFieldTypes.find(N.Id);
      if (StructIt != CallStructFieldTypes.end() &&
          N.Kind == NetNodeKind::Call) {
        for (std::size_t Ix = 0; Ix < StructIt->second.size(); ++Ix) {
          std::uint32_t Wid = NextWireId++;
          N.OutputWires.push_back(Wid);
          NetWire W;
          W.Id = Wid;
          W.Type = StructIt->second[Ix];
          W.Producer = {N.Id, static_cast<std::uint32_t>(Ix)};
          W.Consumer = {UINT32_MAX, UINT32_MAX};
          Out.Wires.push_back(std::move(W));
        }
        NodeToOutputWire[N.Id] = N.OutputWires[0];
        continue;
      }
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
    // Stage B Core 3 (RefToWirePair): ExtractValueInst resolves to the
    // producing Call node's output wire at the field index.
    if (auto *EVI = dyn_cast<ExtractValueInst>(V)) {
      auto MapIt = ExtractValueMap.find(V);
      if (MapIt == ExtractValueMap.end())
        return UINT32_MAX;
      Value *Agg = EVI->getAggregateOperand();
      auto NodeIt = ValueToNode.find(Agg);
      if (NodeIt == ValueToNode.end() || NodeIt->second == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t CallNodeId = NodeIt->second;
      // Ensure the Call node's output wires are assigned.
      if (CallNodeId >= Out.Nodes.size())
        return UINT32_MAX;
      NetNode &CN = Out.Nodes[CallNodeId];
      if (CN.OutputWires.empty())
        assignOutputWires();
      if (CallNodeId >= Out.Nodes.size())
        return UINT32_MAX;
      NetNode &CN2 = Out.Nodes[CallNodeId];
      std::uint32_t FieldIdx = EVI->getIndices()[0];
      if (FieldIdx >= CN2.OutputWires.size())
        return UINT32_MAX;
      std::uint32_t W = CN2.OutputWires[FieldIdx];
      ValueToWire[V] = W;
      return W;
    }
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
    if (auto *SI = dyn_cast<SelectInst>(V)) {
      // Safe-select lowering (Stage B Core 2 Inc 3 Step 2.4), built on
      // demand like the cast/narrow/fcmp chains. Operand safety was
      // enforced upstream (LOOM-MID-024); phaseANode deferred
      // integer/bool-typed selects here. The eager bit-select identity
      // over n32 cells:
      //   result = f ^ ((t ^ f) & mask),  mask = 0 - c
      // with c the 0/1 boolean condition wire: c=0 -> mask=0 -> result=f;
      // c=1 -> mask=0xFFFFFFFF -> result=t. Exact for wrapping n32
      // arithmetic, narrow (zero-extended) cells, and the 0/1 boolean
      // representation; both operands are pure/non-trapping by the
      // upstream guard, so eager evaluation is semantics-preserving
      // (spec §6.8 guarded evaluation is only REQUIRED for
      // trapping/diverging/effectful arms, which the guard excludes).
      NetType STy;
      MiddleEndDiagnostic STD;
      if (!llvmTypeToNetType(SI->getType(), STy, STD) ||
          STy.kind() == NetTypeKind::F32 || STy.kind() == NetTypeKind::F64) {
        // Defensive mirror of the phaseANode type gate (float selects
        // clean-reject there; unreachable via the pipeline).
        STD.Code = "LOOM-MID-077";
        STD.Message = "select on float-typed values: no bit-select "
                      "primitives on f32/f64 cells";
        STD.Loc = Loc;
        Result.Diags.push_back(std::move(STD));
        LegalizationFailed = true;
        return UINT32_MAX;
      }
      std::uint32_t CW = GetWireFor(SI->getCondition(), Loc);
      if (CW == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t TW = GetWireFor(SI->getTrueValue(), Loc);
      if (TW == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t FW = GetWireFor(SI->getFalseValue(), Loc);
      if (FW == UINT32_MAX)
        return UINT32_MAX;
      NetType Cell = NetType::n32(32, /*IsSigned=*/false);
      // mask = 0 - c (wrapping: 0 -> 0x00000000, 1 -> 0xFFFFFFFF).
      std::uint32_t Mask =
          EmitConstBinop(PrimOp::N32Sub, CW, 0, Loc, /*ConstFirst=*/true);
      if (Mask == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t Diff = EmitBinaryNode(PrimOp::N32Xor, TW, FW, Cell, Loc);
      if (Diff == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t Masked =
          EmitBinaryNode(PrimOp::N32And, Diff, Mask, Cell, Loc);
      if (Masked == UINT32_MAX)
        return UINT32_MAX;
      std::uint32_t Res = EmitBinaryNode(PrimOp::N32Xor, FW, Masked, Cell, Loc);
      if (Res == UINT32_MAX)
        return UINT32_MAX;
      // Retype the final wire/node to the select's result type (narrow
      // widths and the boolean type letter are type-letter-sensitive
      // positions, e.g. function returns — same pattern as the narrow
      // binop and fcmp Not chains above).
      for (NetWire &Wr : Out.Wires)
        if (Wr.Id == Res) {
          Wr.Type = STy;
          break;
        }
      for (NetNode &N : Out.Nodes)
        for (std::uint32_t Ow : N.OutputWires)
          if (Ow == Res) {
            N.Type = STy;
            break;
          }
      ValueToWire[V] = Res;
      return Res;
    }
    return UINT32_MAX;
  }

  /// Phase B second loop body for one instruction: connect its operands to
  /// producer wires (verbatim, including the F1 FIX index-based access —
  /// never hold a NetNode* across GetWireFor, which can reallocate
  /// Out.Nodes).
  void connectOperands(Instruction &I) {
    // Phi nodes never carry nodes of their own: in flat mode they are
    // clean-rejected in Phase A; in structuring mode they are lowered by
    // the region structurer (diamond live-outs, loop-carried state params).
    // The structurer maps loop-carried phis into ValueToNode (as parameter
    // Argument nodes), so without this guard connectOperands would wire the
    // phi's operands into the Argument node's inputs — corrupted IR with
    // dangling wires at emission.
    if (isa<PHINode>(&I))
      return;
    // Stage B Core 3 (RefToWirePair): ExtractValueInst/InsertValueInst
    // carry no nodes; nothing to connect.
    if (isa<ExtractValueInst>(&I) || isa<InsertValueInst>(&I))
      return;
    auto It = ValueToNode.find(&I);
    std::uint32_t NodeId;
    if (It != ValueToNode.end()) {
      NodeId = It->second;
      if (NodeId == UINT32_MAX)
        return; // extractvalue marker; resolved via GetWireFor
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

    // Stage B Core 3 (RefToWirePair): ReturnInst with a struct operand
    // (built by an insertvalue chain) — trace the chain and wire each
    // field as a separate Return input.
    if (auto *RI = dyn_cast<ReturnInst>(&I)) {
      Value *RetVal = RI->getReturnValue();
      if (RetVal && isRTWPReturnStruct(RetVal->getType())) {
        // Collect field values by tracing the insertvalue chain.
        std::vector<Value *> Fields;
        Value *Cur = RetVal;
        while (auto *IVI = dyn_cast<InsertValueInst>(Cur)) {
          Fields.push_back(IVI->getInsertedValueOperand());
          Cur = IVI->getAggregateOperand();
        }
        // Fields were collected in reverse order (last insert first);
        // reverse to get field 0, 1, 2, ...
        std::reverse(Fields.begin(), Fields.end());
        for (Value *F : Fields) {
          if (NodeId >= Out.Nodes.size())
            break;
          NetSourceLoc OperandLoc = Out.Nodes[NodeId].Loc;
          std::uint32_t Wid = GetWireFor(F, OperandLoc);
          if (Wid == UINT32_MAX)
            continue;
          if (NodeId >= Out.Nodes.size())
            break;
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
        return;
      }
    }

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
// when ALL IO is inside the arms (the entry function does not keep its own
// io_start/io_finish then). Mixed IO — own IO operations both outside and
// inside branch arms in one region — is supported (Stage B Core 2 Inc 3):
// the region keeps its io_start (top) and io_finish (bottom) calls and the
// token threads sequentially through pre-branch ops -> Branch (arms thread
// CurIO->NextIO) -> post-branch ops. NetIR cannot route token wires
// through Branch nodes (LOOM-VER-131 fixes Branch arity to condition +
// arm params/returns), so the structural chain skips the Branch — the
// pre-branch token wire is consumed directly by the post-branch op — and
// the emitter maps the pre-branch wire name to the post-branch context
// (IvyEmitter IOContinuation redirects).
//
// Clean rejection (LOOM-MID-079): switch, indirect branches, invokes,
// irreducible CFGs, short-circuit &&/|| shapes (nested diamond arms
// escaping their region), asymmetric early returns, returns or io_finish
// inside loop bodies, multi-exit/multi-entry loops, unreachable blocks,
// and io_start() calls inside branch arms or loop bodies (the latter also
// rejected upstream by the dynamic single-IO-root check, LOOM-MID-043).
//
// Natural loops (Stage B Core 2 Inc 3 Step 2.1): a natural loop lowers to
// a RECURSIVE SUB-NET `<parent>.loop<N>` — params = loop-carried state
// (header phis) + loop-invariant live-ins, returns = live-out slots; back
// edges become a recursive Call to the sub-net itself (lazy ivm:graft
// recursion, the same mechanism as direct recursion) and exit edges become
// Returns of the slot values; the parent emits one Call with the initial
// state. Nested loops recurse inside outer loop bodies; break/continue
// lower to loop branches whose arms are exit-arm or continue-region
// sub-nets. Direct/mutual recursion is allowed (precheck no longer rejects
// call cycles); io_start() on call cycles stays rejected upstream
// (LOOM-MID-042/043).

/// A discovered S1 region: a single-entry block set with either a merge
/// exit (an arm of a diamond), a function-return exit (the top-level
/// region or a both-return arm), or a loop exit (a region inside a loop
/// body that ends at a back edge or a loop-exit edge).
struct StructDiamond;
struct StructLoop;
struct StructLoopBranch;

struct StructRegion {
  BasicBlock *Entry = nullptr;
  BasicBlock *Exit = nullptr; // merge block; nullptr => function-return or
                              // loop-body exit
  std::set<BasicBlock *> Blocks;
  struct Item {
    BasicBlock *BB = nullptr;       // own block (plain block or diamond header)
    StructDiamond *D = nullptr;     // non-null => BB is D->Header
    StructLoop *L = nullptr;        // non-null => BB is L->Header (whole loop
                                    // claimed as one item; BB is NOT lowered
                                    // in this region)
    StructLoopBranch *LB = nullptr; // non-null => BB is LB->Header (loop
                                    // branch inside a loop body)
  };
  std::vector<Item> Chain; // own-block chain in walk order
  enum class EndKind {
    ExitEdge,
    Ret,
    Diamond,
    /// Region inside a loop body ending at a back edge (EndBlock branches
    /// to the loop header): the region emits the recursive sub-net Call and
    /// returns its results.
    LoopBack,
    /// Region inside a loop body ending at a loop-exit edge (EndBlock
    /// branches to the loop's exit block): the region returns the live-out
    /// slot values at that edge.
    LoopExit,
    /// Region inside a loop body ending at a loop branch (EndLoopBranch).
    LoopBranch,
    /// Region ending at a loop whose exit block IS this region's Exit
    /// (EndLoop): the region returns the loop Call's output wires.
    Loop
  } End = EndKind::Ret;
  BasicBlock *EndBlock = nullptr;     // ExitEdge/Ret/LoopBack/LoopExit: the
                                     // terminating block
  StructDiamond *EndDiamond = nullptr; // Diamond: the terminating diamond
  StructLoopBranch *EndLoopBranch = nullptr; // LoopBranch: terminating branch
  StructLoop *EndLoop = nullptr;      // Loop: the terminating loop
  /// Loop context: the loop whose body this region structures (nullptr for
  /// ordinary regions). Set at discovery from the structurer's loop stack.
  StructLoop *LoopCtx = nullptr;
  // Discovery-time IO analysis (block-set scans).
  bool NaturalIO = false;      // any io_* call or IO-callee call in Blocks
  bool HasOwnIOOps = false;    // io print/flush/read calls in own blocks
  bool HasOwnIOStart = false;  // io_start calls in own blocks
  bool HasOwnIOFinish = false; // io_finish calls in own blocks
  bool HasChildIODiamond = false; // IO diamond/loop-branch/loop child
  bool ThreadedIO = false;     // IO context flows through the interface pair
  bool PromotedPure = false;   // pure arm of an IO diamond/loop (asymmetric)
  std::set<Instruction *> DroppedCalls; // own io_start/io_finish calls dropped
  // Interface: exit-merge phi slots this region must produce (arm regions).
  std::vector<PHINode *> ReturnPhis;
};

/// A discovered natural loop (Stage B Core 2 Inc 3 Step 2.1). Lowers to a
/// RECURSIVE SUB-NET `<parent>.loop<N>`: the loop body becomes a sub-net
/// taking loop-carried state (header phis) + loop-invariant live-ins as
/// parameters, evaluating the loop condition as a Branch whose "continue"
/// arm calls the sub-net itself (lazy ivm:graft recursion) and whose "exit"
/// arm returns the final state; the parent emits a single Call with the
/// initial state.
struct StructLoop {
  Loop *L = nullptr;
  BasicBlock *Header = nullptr;
  BasicBlock *Preheader = nullptr; // unique predecessor outside the loop
  BasicBlock *ExitBlock = nullptr; // unique exit-edge target outside the loop
  std::set<BasicBlock *> Blocks;
  std::string Name; // <parent>.loop<N>
  /// Loop-carried state: non-token phis at the header, in phi order.
  std::vector<PHINode *> StatePhis;
  std::vector<NetType> StateTypes;
  /// Loop-invariant live-ins (defined outside the loop, used inside),
  /// deterministic first-use order.
  std::vector<Value *> LiveIns;
  std::vector<NetType> LiveInTypes;
  /// Live-out slots (the sub-net's returns). Each slot carries the value
  /// flowing out along each exit edge.
  struct Slot {
    NetType Type;
    PHINode *ExitPhi = nullptr;   // non-null: phi at the exit block
    Value *DirectValue = nullptr; // non-null: direct live-out value
    /// exit-source block -> value flowing out along that edge
    std::map<BasicBlock *, Value *> EdgeValues;
  };
  std::vector<Slot> Slots;
  std::map<PHINode *, std::uint32_t> ExitPhiSlot; // exit phi -> slot index
  bool LoopIO = false; // any IO in the loop body (LLVM-level scan)
  StructRegion *TopRegion = nullptr; // loop-body top region (discovery)
  // Filled at lowering (parent side):
  std::vector<std::uint32_t> CallOutputWires;
  std::uint32_t CallNodeId = UINT32_MAX;
};

/// A discovered loop branch: a conditional branch inside a loop body with
/// at least one successor leaving the loop (back edge to the header or exit
/// edge to the exit block), or a multi-latch split whose arms reconverge
/// only outside the loop. Lowers to a Branch node whose arms are exit-arm
/// sub-nets (owning the leaving edge) and/or continue-region sub-nets.
struct StructLoopBranch {
  BasicBlock *Header = nullptr; // block containing the CondBr
  StructLoop *Loop = nullptr;
  struct Arm {
    enum class Kind { BackEdge, ExitEdge, Region } K = Kind::Region;
    StructRegion *Region = nullptr; // Kind::Region: continue region
    /// Values this arm needs (pre-union), deterministic order.
    std::vector<Value *> Required;
  };
  /// Arms in SubNets order: [else (cond false), then (cond true)].
  std::vector<Arm> Arms;
  std::vector<Value *> LiveIns; // union over arms (Branch inputs 1..)
  std::vector<std::uint32_t> OutputWires; // filled at lowering (slot wires)
  bool IOBranch = false; // loop is IO-bearing: arms carry IO portals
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
        ArmNames(Arms), Result(Res), DT(Fn), PDT(Fn), LI(DT) {}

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
  LoopInfo LI;
  const loom::metadata::FunctionRecord *Rec = nullptr;
  NetSourceLoc FuncLoc;
  std::string ParentName;
  std::deque<StructRegion> Regions;
  std::deque<StructDiamond> Diamonds;
  std::deque<StructLoop> Loops;
  std::deque<StructLoopBranch> LoopBranches;
  std::set<Value *> TokenValues;
  std::set<BasicBlock *> Visited;
  std::set<Loop *> ClaimedLoops;
  std::vector<StructLoop *> LoopStack; // active loop-body structuring stack
  std::uint32_t RegionCounter = 0;
  std::uint32_t LoopCounter = 0;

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
    // Unsupported terminators. (Natural loops are NO LONGER rejected here:
    // Stage B Core 2 Inc 3 Step 2.1 lowers them to recursive sub-nets.)
    for (BasicBlock &BB : F) {
      Instruction *T = BB.getTerminator();
      if (!T)
        return reject("basic block without terminator", FuncLoc);
      if (isa<SwitchInst>(T) || isa<IndirectBrInst>(T) || isa<InvokeInst>(T) ||
          isa<CallBrInst>(T) || isa<CatchSwitchInst>(T) ||
          isa<CleanupReturnInst>(T) || isa<CatchReturnInst>(T))
        return rejectAt(std::string("unsupported control-flow terminator '") +
                            T->getOpcodeName() +
                            "': structuring supports if/else diamonds and "
                            "natural loops only (switch/indirect/invoke "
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
    // Recursion (direct or indirect) is ALLOWED (Stage B Core 2 Inc 3 Step
    // 2.1): calls lower to lazy ivm:graft nodes whose recursion unfolds only
    // when executed (verified empirically on the pinned IVM). The dynamic
    // single-IO-root rules for io_start() on call cycles remain enforced
    // upstream by runSingleIORootCheck (LOOM-MID-042/043), independent of
    // this structurer.
    return true;
  }

  // ---- token identification -------------------------------------------

  /// Identifies effect-token values (results of token-returning io_*
  /// calls and phis merging only tokens) and validates that tokens are
  /// used only in token positions. Tokens cannot cross region boundaries:
  /// in threaded IO mode they are rewired structurally, and anywhere else
  /// they lower through the ordinary ValueToWire machinery.
  bool identifyTokenValues() {
    // Phase 1: token-returning io_* call results are tokens. This is
    // order-independent (a single pass), so loop-carried token phis whose
    // operands are defined in later blocks (the common loop shape) are
    // classified correctly — the previous single fixpoint loop rejected
    // such phis as "mixing" before converging (latent until loops were
    // lowerable; Stage B Core 2 Inc 3 Step 2.1).
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        if (auto *CI = dyn_cast<CallInst>(&I)) {
          Function *Callee = CI->getCalledFunction();
          if (Callee && isIOIntrinsicName(Callee->getName()) &&
              !CI->getType()->isVoidTy())
            TokenValues.insert(&I);
        }
      }
    }
    // Phase 2: token-flow analysis over phis. For each phi, compute two
    // flags by least fixpoint: CanBeToken (a token value can flow through
    // it) and CanBeNonToken (a non-token value can flow through it):
    //   - a non-phi operand that is a token (Phase 1) sets CanBeToken;
    //   - any other non-phi operand sets CanBeNonToken;
    //   - a phi operand propagates both flags from that phi.
    // The flags converge monotonically regardless of operand definition
    // order, so token-phi CYCLES classify correctly: a header phi and a
    // latch/merge phi that reference each other (the common loop shape
    // where the token bypasses an IO op on some path, e.g. conditional IO
    // inside a loop body) form a strongly-connected component whose flags
    // are uniform — an all-token SCC classifies as tokens in full, and an
    // SCC that receives both a token and a non-token source rejects as
    // mixing below. The previous defer-until-classified fixpoint
    // deadlocked on such cycles (each phi waited for the other via
    // AnyPending) and the final pass then misreported the all-token cycle
    // as "mixing" — a false rejection of legitimate subset C++ (Watchdog
    // Core 2 Inc 3 Finding 1).
    std::set<PHINode *> PhiCanBeToken;
    std::set<PHINode *> PhiCanBeNonToken;
    bool Changed = true;
    while (Changed) {
      Changed = false;
      for (BasicBlock &BB : F) {
        for (Instruction &I : BB) {
          auto *P = dyn_cast<PHINode>(&I);
          if (!P)
            continue;
          for (Value *V : P->operands()) {
            if (auto *OP = dyn_cast<PHINode>(V)) {
              if (PhiCanBeToken.count(OP) &&
                  PhiCanBeToken.insert(P).second)
                Changed = true;
              if (PhiCanBeNonToken.count(OP) &&
                  PhiCanBeNonToken.insert(P).second)
                Changed = true;
            } else if (TokenValues.count(V)) {
              if (PhiCanBeToken.insert(P).second)
                Changed = true;
            } else {
              if (PhiCanBeNonToken.insert(P).second)
                Changed = true;
            }
          }
        }
      }
    }
    // Classify and validate. A phi that can carry BOTH token and
    // non-token values merges the two — no net lowering exists for that.
    // A phi that can carry only tokens is a token value; a phi that can
    // carry no token is an ordinary value (this includes phi cycles with
    // no token source, which are ordinary loop-carried state).
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        auto *P = dyn_cast<PHINode>(&I);
        if (!P)
          continue;
        const bool CanTok = PhiCanBeToken.count(P);
        if (CanTok && PhiCanBeNonToken.count(P))
          return rejectAt("phi node mixing effect-token and non-token "
                          "values (token/non-token merge has no net "
                          "lowering)",
                          I);
        if (CanTok)
          TokenValues.insert(&I);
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
  /// or loop-body exit; InheritedThreaded marks arms of an IO diamond or
  /// regions inside an IO-bearing loop; ShortcutPred is the header H for
  /// empty (shortcut) arm regions where Entry == Exit.
  StructRegion *discoverRegion(BasicBlock *Entry, BasicBlock *Exit,
                               std::set<BasicBlock *> Blocks,
                               bool InheritedThreaded,
                               BasicBlock *ShortcutPred) {
    StructRegion *R = &Regions.emplace_back();
    R->Entry = Entry;
    R->Exit = Exit;
    R->Blocks = std::move(Blocks);
    R->NaturalIO = scanNaturalIOBlocks(R->Blocks);
    R->LoopCtx = LoopStack.empty() ? nullptr : LoopStack.back();
    // Regions inside an IO-bearing loop are threaded-IO regions; pure ones
    // are promoted (pass-through IO portals) so every arm of every loop
    // branch carries identical HasIO markings (VER-134).
    if (R->LoopCtx && R->LoopCtx->LoopIO) {
      R->ThreadedIO = true;
      R->PromotedPure = !R->NaturalIO;
    }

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
      // Natural-loop claim (Stage B Core 2 Inc 3 Step 2.1): when the walk
      // reaches the header of an unclaimed natural loop whose blocks are
      // contained in this region, the whole loop is claimed as ONE chain
      // item and lowered to a recursive sub-net; the walk continues at the
      // loop's exit block.
      if (Loop *L = LI.getLoopFor(Cur)) {
        if (L->getHeader() == Cur && !ClaimedLoops.count(L)) {
          StructLoop *SL = discoverLoop(L, R);
          if (!SL)
            return nullptr;
          R->Chain.push_back({Cur, nullptr, SL, nullptr});
          Cur = SL->ExitBlock;
          if (Cur == Exit) {
            R->End = StructRegion::EndKind::Loop;
            R->EndLoop = SL;
            break;
          }
          continue;
        }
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
        // Loop-body edges: a back edge to the loop header or an exit edge
        // to the loop's exit block terminates the region.
        if (StructLoop *Ctx = R->LoopCtx) {
          if (Succ == Ctx->Header) {
            R->Chain.push_back({Cur, nullptr});
            R->End = StructRegion::EndKind::LoopBack;
            R->EndBlock = Cur;
            break;
          }
          if (Succ == Ctx->ExitBlock) {
            R->Chain.push_back({Cur, nullptr});
            R->End = StructRegion::EndKind::LoopExit;
            R->EndBlock = Cur;
            break;
          }
        }
        if (!R->Blocks.count(Succ)) {
          reject("unsupported CFG shape: unconditional edge leaves its "
                 "structured region",
                 FuncLoc);
          return nullptr;
        }
        // A nested loop header ahead: let the top-of-walk claim handle it
        // (its phis are loop-carried state, not a diamond merge).
        if (Loop *L = LI.getLoopFor(Succ))
          if (L->getHeader() == Succ && !ClaimedLoops.count(L)) {
            R->Chain.push_back({Cur, nullptr});
            Cur = Succ;
            continue;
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
        if (StructLoop *Ctx = R->LoopCtx) {
          // Inside a loop body: successors leaving the loop must target the
          // header (back edge) or the unique exit block.
          for (BasicBlock *S : {T, E}) {
            if (S == Ctx->Header || S == Ctx->ExitBlock)
              continue;
            if (!R->Blocks.count(S)) {
              rejectAt("unsupported CFG shape: edge leaves the loop to a "
                       "block that is neither the loop header nor the loop "
                       "exit (multiple loop exits or irreducible control "
                       "flow)",
                       *BI);
              return nullptr;
            }
          }
          const bool TOut = (T == Ctx->Header || T == Ctx->ExitBlock);
          const bool EOut = (E == Ctx->Header || E == Ctx->ExitBlock);
          if (!TOut && !EOut && Merged && Merged != Cur &&
              R->Blocks.count(Merged)) {
            // Ordinary internal merge diamond (e.g. a continue-conditional
            // whose arms reconverge at the latch inside the loop).
            StructDiamond *D = discoverMergeDiamond(R, Cur, T, E, Merged);
            if (!D)
              return nullptr;
            R->Chain.push_back({Cur, D});
            Cur = Merged;
            continue;
          }
          // Loop branch: exit arms (back edge / exit edge) and/or continue
          // regions; also the multi-latch split whose arms reconverge only
          // outside the loop.
          StructLoopBranch *LB = discoverLoopBranch(R, Cur, T, E);
          if (!LB)
            return nullptr;
          R->Chain.push_back({Cur, nullptr, nullptr, LB});
          R->End = StructRegion::EndKind::LoopBranch;
          R->EndLoopBranch = LB;
          break;
        }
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
    for (auto &It : R->Chain) {
      if (It.D && It.D->IODiamond)
        R->HasChildIODiamond = true;
      if (It.LB && It.LB->IOBranch)
        R->HasChildIODiamond = true;
      if (It.L && It.L->LoopIO)
        R->HasChildIODiamond = true;
    }
    R->ThreadedIO = InheritedThreaded || R->HasChildIODiamond ||
                    (R->LoopCtx && R->LoopCtx->LoopIO);
    // Pure regions inside an IO-bearing loop are promoted (pass-through IO
    // portals) so every arm of every loop branch carries identical HasIO
    // markings (VER-134); regions with IO anywhere below mark themselves
    // through the NetIR call graph instead.
    if (R->LoopCtx && R->LoopCtx->LoopIO && !R->NaturalIO)
      R->PromotedPure = true;
    scanOwnIO(R);
    // Mixed IO (own IO ops both outside and inside branch arms) is
    // SUPPORTED (Stage B Core 2 Inc 3): the region keeps its own
    // io_start/io_finish calls and the token threads sequentially through
    // pre-branch ops -> Branch (arms thread CurIO->NextIO) -> post-branch
    // ops. NetIR cannot route token wires through Branch nodes
    // (LOOM-VER-131 fixes Branch arity), so the structural chain skips the
    // Branch and the emitter maps the pre-branch wire name to the
    // post-branch context (IvyEmitter IOContinuation).
    if (R->HasOwnIOStart && InheritedThreaded) {
      reject("io_start() call inside a branch arm of '" + ParentName +
                 "' (the dynamic single-IO-root check should have rejected "
                 "this upstream)",
             FuncLoc);
      return nullptr;
    }
    // Regions containing an IO diamond drop their own io_start/io_finish
    // calls ONLY when all IO is inside the arms (no own IO ops): the IO
    // context flows through the interface pair and the arms carry the
    // portal markers (task §2.2). Mixed regions (own IO ops both outside
    // and inside arms) KEEP their io_start/io_finish calls — the token
    // threads sequentially through pre-branch ops -> Branch arms ->
    // post-branch ops (Stage B Core 2 Inc 3).
    if (R->ThreadedIO && R->HasChildIODiamond && !R->HasOwnIOOps) {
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
    // A loop header is never a diamond merge: its phis are loop-carried
    // state, claimed by the loop discovery at the top of the region walk.
    if (Loop *L = LI.getLoopFor(Merged))
      if (L->getHeader() == Merged && !ClaimedLoops.count(L)) {
        reject("loop header reached as a diamond merge (unsupported CFG "
               "shape)",
               FuncLoc);
        return nullptr;
      }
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

  // ---- S1 loop discovery (Stage B Core 2 Inc 3 Step 2.1) -----------------
  //
  // A natural loop lowers to a RECURSIVE SUB-NET `<parent>.loop<N>`:
  //   - Params  = [loop-carried state (header phis)..., loop live-ins...]
  //   - Returns = [live-out slots...] (values flowing out along exit edges)
  //   - Body    = the loop blocks structured by the same region walk, where
  //               back edges become a recursive Call to the sub-net itself
  //               (lazy ivm:graft recursion — unfolds only when executed)
  //               and exit edges become Returns of the slot values.
  // The parent emits a single Call with the initial state and maps the
  // live-out values to the Call's output wires.

  /// Blocks reachable from S within the loop, excluding the loop header
  /// (back edges re-enter through the header, which belongs to the loop's
  /// top region).
  std::set<BasicBlock *> reachableWithin(BasicBlock *S, StructLoop *Ctx) {
    std::set<BasicBlock *> Reach;
    std::vector<BasicBlock *> WL = {S};
    while (!WL.empty()) {
      BasicBlock *Cur = WL.back();
      WL.pop_back();
      if (Cur == Ctx->Header || Reach.count(Cur))
        continue;
      if (!Ctx->Blocks.count(Cur))
        continue;
      Reach.insert(Cur);
      for (BasicBlock *Succ : successors(Cur))
        WL.push_back(Succ);
    }
    return Reach;
  }

  /// True if V is defined inside the given block set.
  static bool definedInBlocks(Value *V, const std::set<BasicBlock *> &Blocks) {
    auto *I = dyn_cast<Instruction>(V);
    return I && Blocks.count(I->getParent());
  }

  /// Discovers and validates a natural loop, computes its interface
  /// (state phis, live-ins, live-out slots), and structures its body.
  /// Returns nullptr on clean-reject (diagnostic emitted).
  ///
  /// Loop region model: LoopInfo's block list covers only CYCLE blocks — a
  /// break arm that bypasses the latch is dominated by the header but is not
  /// in LoopInfo's loop. The structuring region is therefore computed from
  /// dominance/post-dominance instead:
  ///   X      = the first block on the post-dominator idom-chain from H that
  ///            lies outside LoopInfo's loop (the loop exit: every path from
  ///            H passes through it; break arms never post-dominate H);
  ///   Region = { B != X : H dominates B and X post-dominates B }.
  /// Break arms are dominated by H and post-dominated by X, so they are IN
  /// the region; after-loop code is not post-dominated by X, so it is OUT.
  /// All edges leaving the region must target X (unique exit), and all of
  /// X's predecessors must lie inside the region.
  StructLoop *discoverLoop(Loop *L, StructRegion *ParentRegion) {
    BasicBlock *H = L->getHeader();
    // Exit block X: walk the post-dominator idom-chain from H to the first
    // block outside LoopInfo's cycle blocks.
    BasicBlock *ExitBlock = nullptr;
    {
      BasicBlock *Cur = H;
      while (Cur) {
        if (!L->contains(Cur)) {
          ExitBlock = Cur;
          break;
        }
        auto *Node = PDT.getNode(Cur);
        Cur = (Node && Node->getIDom()) ? Node->getIDom()->getBlock() : nullptr;
      }
    }
    if (!ExitBlock)
      return rejectLoop("loop has no exit block (infinite loops are not "
                         "lowerable)",
                        H);
    if (ExitBlock == H)
      return rejectLoop("internal error: loop exit block is the header", H);
    if (!DT.dominates(H, ExitBlock))
      return rejectLoop("loop exit block is reachable without passing the "
                         "loop header (unsupported CFG shape)",
                        H);
    // Region: blocks dominated by the header, post-dominated by the exit,
    // and reachable from the header WITHOUT passing through the exit.
    // The reachability condition keeps a SEQUENTIAL following loop (whose
    // header is this loop's exit block) out of this loop's region — its
    // blocks are reachable from H only through X.
    std::set<BasicBlock *> ReachNoX;
    {
      std::vector<BasicBlock *> WL = {H};
      while (!WL.empty()) {
        BasicBlock *Cur = WL.back();
        WL.pop_back();
        if (Cur == ExitBlock || ReachNoX.count(Cur))
          continue;
        ReachNoX.insert(Cur);
        for (BasicBlock *Succ : successors(Cur))
          WL.push_back(Succ);
      }
    }
    std::set<BasicBlock *> RegionBlocks;
    for (BasicBlock *B : ReachNoX) {
      if (B == ExitBlock)
        continue;
      if (DT.dominates(H, B) && PDT.dominates(ExitBlock, B))
        RegionBlocks.insert(B);
    }
    // Containment: the whole region must lie inside the current region.
    for (BasicBlock *B : RegionBlocks)
      if (!ParentRegion->Blocks.count(B))
        return rejectLoop("loop escapes its structured region (irreducible "
                           "control flow)",
                          H);
    // Single entry: exactly one predecessor outside the region.
    BasicBlock *Preheader = nullptr;
    for (BasicBlock *P : predecessors(H)) {
      if (RegionBlocks.count(P))
        continue;
      if (Preheader)
        return rejectLoop("loop header has multiple entry edges (irreducible "
                           "control flow)",
                          H);
      Preheader = P;
    }
    if (!Preheader)
      return rejectLoop("loop header has no predecessor outside the loop",
                        H);
    // Exit edges: all edges leaving the region must target X. X's
    // predecessors must lie inside the region — UNLESS X is itself the
    // header of a following (sequential) loop, whose back-edge predecessors
    // legitimately lie outside this region; in that case X's phis are the
    // following loop's state and this loop's live-outs flow into them
    // through the exit-phi slots.
    for (BasicBlock *B : RegionBlocks) {
      for (BasicBlock *Succ : successors(B)) {
        if (RegionBlocks.count(Succ))
          continue;
        if (Succ != ExitBlock)
          return rejectLoop("loop has multiple exit targets (unsupported "
                             "CFG shape)",
                            H);
      }
    }
    Loop *ExitLoop = LI.getLoopFor(ExitBlock);
    const bool ExitIsLoopHeader =
        ExitLoop && ExitLoop->getHeader() == ExitBlock;
    if (!ExitIsLoopHeader)
      for (BasicBlock *P : predecessors(ExitBlock))
        if (!RegionBlocks.count(P))
          return rejectLoop("loop exit block has a predecessor outside the "
                             "loop (unsupported CFG shape)",
                            H);
    // Rejected inside loop bodies: function returns (the sub-net returns
    // live-out slots, not function values) and io_finish calls (dynamic
    // multi-finish violates the IO contract). io_start() in a loop body is
    // already rejected upstream by the dynamic single-IO-root check
    // (LOOM-MID-043).
    for (BasicBlock *B : RegionBlocks) {
      if (isa<ReturnInst>(B->getTerminator()))
        return rejectLoop("return inside a loop body (unsupported: the loop "
                          "sub-net returns live-out slots, not function "
                          "values)",
                          B);
      for (Instruction &I : *B) {
        auto *CI = dyn_cast<CallInst>(&I);
        if (!CI)
          continue;
        Function *Callee = CI->getCalledFunction();
        if (Callee && Callee->getName().starts_with("_ZN4inet9io_finishE"))
          return rejectLoop("io_finish() call inside a loop body (dynamic "
                             "multi-finish violates the single-IO-root "
                             "contract)",
                            B);
      }
    }

    StructLoop *SL = &Loops.emplace_back();
    SL->L = L;
    SL->Header = H;
    SL->Preheader = Preheader;
    SL->ExitBlock = ExitBlock;
    SL->Blocks = std::move(RegionBlocks);
    SL->Name = ParentName + ".loop" + std::to_string(LoopCounter++);
    SL->LoopIO = scanNaturalIOBlocks(SL->Blocks);

    // Loop-carried state: non-token phis at the header (token phis are
    // excluded — effect tokens cross the sub-net boundary through the
    // structural IO portals, never as values).
    for (PHINode &P : H->phis()) {
      if (TokenValues.count(&P))
        continue;
      if (!P.getIncomingValueForBlock(Preheader))
        return rejectLoop("loop-carried phi missing an initial value on the "
                          "preheader edge",
                          H);
      NetType T;
      MiddleEndDiagnostic Dg;
      if (!llvmTypeToNetType(P.getType(), T, Dg))
        return rejectLoop("unsupported loop-carried phi type", H);
      SL->StatePhis.push_back(&P);
      SL->StateTypes.push_back(T);
    }

    // Loop-invariant live-ins: values defined outside the loop and used
    // inside it. Deterministic order: function block order, instruction
    // order, operand order, first occurrence. Phi inputs on edges from
    // OUTSIDE the loop (initial values) are excluded — they are wired at
    // the parent's initial Call, not inside the loop; phi inputs on back
    // edges are scanned (a loop-invariant next value is a genuine live-in).
    // Exit-phi inputs defined outside the loop are included (they flow out
    // through exit arms inside the sub-net).
    {
      std::set<Value *> Seen;
      auto Add = [&](Value *V) {
        if (!V || isa<Constant>(V) || isa<BasicBlock>(V) || isa<Function>(V))
          return;
        if (TokenValues.count(V))
          return;
        if (definedInBlocks(V, SL->Blocks))
          return;
        if (Seen.insert(V).second)
          SL->LiveIns.push_back(V);
      };
      for (BasicBlock &BB : F) {
        if (!SL->Blocks.count(&BB))
          continue;
        for (Instruction &I : BB) {
          if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
            continue;
          if (auto *P = dyn_cast<PHINode>(&I)) {
            for (unsigned Ix = 0; Ix < P->getNumIncomingValues(); ++Ix) {
              if (!SL->Blocks.count(P->getIncomingBlock(Ix)))
                continue; // initial value: wired at the parent Call
              Add(P->getIncomingValue(Ix));
            }
            continue;
          }
          for (Value *Op : I.operands())
            Add(Op);
        }
      }
      for (PHINode &P : ExitBlock->phis()) {
        if (TokenValues.count(&P))
          continue;
        for (unsigned Ix = 0; Ix < P.getNumIncomingValues(); ++Ix) {
          // Only inputs on edges from INSIDE the region flow out through
          // this loop's exit arms; inputs on other edges (e.g. a sequential
          // following loop's back edge into its own header) belong to that
          // loop, not to this one.
          if (!SL->Blocks.count(P.getIncomingBlock(Ix)))
            continue;
          Add(P.getIncomingValue(Ix));
        }
      }
      for (Value *V : SL->LiveIns) {
        NetType T;
        MiddleEndDiagnostic Dg;
        if (!llvmTypeToNetType(V->getType(), T, Dg))
          return rejectLoop("unsupported loop live-in type", H);
        SL->LiveInTypes.push_back(T);
      }
    }

    // Live-out slots: (a) non-token phis at the exit block (per-edge value
    // = the phi input for that edge's source); (b) direct live-outs —
    // values defined inside the loop and used outside it other than via an
    // exit phi (per-edge value = the value itself; it must dominate every
    // exit edge source so it is available at each exit arm).
    for (PHINode &P : ExitBlock->phis()) {
      if (TokenValues.count(&P))
        continue;
      NetType T;
      MiddleEndDiagnostic Dg;
      if (!llvmTypeToNetType(P.getType(), T, Dg))
        return rejectLoop("unsupported loop exit phi type", H);
      StructLoop::Slot S;
      S.Type = T;
      S.ExitPhi = &P;
      for (BasicBlock *B : predecessors(ExitBlock)) {
        Value *V = P.getIncomingValueForBlock(B);
        if (!V)
          return rejectLoop("loop exit phi missing an input for an exit "
                            "edge",
                            H);
        S.EdgeValues[B] = V;
      }
      SL->ExitPhiSlot[&P] = SL->Slots.size();
      SL->Slots.push_back(std::move(S));
    }
    {
      std::set<Value *> Seen;
      for (BasicBlock &BB : F) {
        if (SL->Blocks.count(&BB))
          continue;
        for (Instruction &I : BB) {
          if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
            continue;
          // Uses via an exit phi are covered by the exit-phi slots.
          if (auto *P = dyn_cast<PHINode>(&I))
            if (P->getParent() == ExitBlock)
              continue;
          for (Value *Op : I.operands()) {
            if (!Op || isa<Constant>(Op) || isa<BasicBlock>(Op) ||
                isa<Function>(Op))
              continue;
            if (TokenValues.count(Op))
              continue;
            if (!definedInBlocks(Op, SL->Blocks))
              continue;
            if (!Seen.insert(Op).second)
              continue;
            auto *DefI = cast<Instruction>(Op);
            for (BasicBlock *B : predecessors(ExitBlock))
              if (!DT.dominates(DefI->getParent(), B))
                return rejectLoop("loop live-out value is not available at "
                                  "every exit edge (unsupported CFG shape)",
                                  H);
            NetType T;
            MiddleEndDiagnostic Dg;
            if (!llvmTypeToNetType(Op->getType(), T, Dg))
              return rejectLoop("unsupported loop live-out type", H);
            StructLoop::Slot S;
            S.Type = T;
            S.DirectValue = Op;
            for (BasicBlock *B : predecessors(ExitBlock))
              S.EdgeValues[B] = Op;
            SL->Slots.push_back(std::move(S));
          }
        }
      }
    }

    // Structure the loop body: the top region walks the loop blocks with
    // this loop as context; back edges and exit edges terminate regions.
    ClaimedLoops.insert(L);
    LoopStack.push_back(SL);
    std::set<BasicBlock *> BodyBlocks = SL->Blocks;
    StructRegion *Top =
        discoverRegion(H, nullptr, std::move(BodyBlocks), SL->LoopIO,
                       /*ShortcutPred=*/nullptr);
    LoopStack.pop_back();
    if (!Top)
      return nullptr;
    SL->TopRegion = Top;
    for (BasicBlock *B : SL->Blocks)
      if (!Visited.count(B))
        return rejectLoop("loop body block is not covered by any structured "
                          "region (unsupported CFG shape)",
                          B);
    return SL;
  }

  /// Clean-reject helper for loop discovery (LOOM-MID-079).
  StructLoop *rejectLoop(const std::string &Msg, BasicBlock *BB) {
    NetSourceLoc Loc = FuncLoc;
    if (BB && BB->getTerminator() && BB->getTerminator()->getDebugLoc()) {
      Loc.Line = BB->getTerminator()->getDebugLoc().getLine();
      Loc.Column = BB->getTerminator()->getDebugLoc().getCol();
    }
    reject(Msg, Loc);
    return nullptr;
  }

  /// Discovers a loop branch: a conditional branch inside a loop body with
  /// a successor leaving the loop (back edge or exit edge), or a multi-latch
  /// split whose arms reconverge only outside the loop. Arms are exit-arm
  /// sub-nets (owning the leaving edge) and/or continue-region sub-nets.
  StructLoopBranch *discoverLoopBranch(StructRegion *R, BasicBlock *Cur,
                                       BasicBlock *T, BasicBlock *E) {
    StructLoop *Ctx = R->LoopCtx;
    StructLoopBranch *LB = &LoopBranches.emplace_back();
    LB->Header = Cur;
    LB->Loop = Ctx;
    LB->IOBranch = Ctx->LoopIO;
    // Arms in SubNets order: [else (cond false = E), then (cond true = T)].
    for (BasicBlock *S : {E, T}) {
      StructLoopBranch::Arm A;
      if (S == Ctx->Header) {
        A.K = StructLoopBranch::Arm::Kind::BackEdge;
        for (PHINode *P : Ctx->StatePhis) {
          Value *V = P->getIncomingValueForBlock(Cur);
          if (!V) {
            rejectAt("loop-carried phi missing an input for a back edge",
                     *P);
            return nullptr;
          }
          A.Required.push_back(V);
        }
        for (Value *V : Ctx->LiveIns)
          A.Required.push_back(V);
      } else if (S == Ctx->ExitBlock) {
        A.K = StructLoopBranch::Arm::Kind::ExitEdge;
        for (auto &Slot : Ctx->Slots) {
          auto It = Slot.EdgeValues.find(Cur);
          if (It == Slot.EdgeValues.end()) {
            rejectAt("internal error: no live-out slot value for exit edge",
                     *Cur->getTerminator());
            return nullptr;
          }
          A.Required.push_back(It->second);
        }
      } else {
        A.K = StructLoopBranch::Arm::Kind::Region;
        if (S == Cur) {
          rejectAt("self-referential block inside a loop body outside the "
                   "loop header (unsupported CFG shape)",
                   *Cur->getTerminator());
          return nullptr;
        }
        std::set<BasicBlock *> Sub = reachableWithin(S, Ctx);
        A.Region = discoverRegion(S, nullptr, std::move(Sub), Ctx->LoopIO,
                                  /*ShortcutPred=*/nullptr);
        if (!A.Region)
          return nullptr;
        if (!computeLoopRegionLiveIns(A.Region, A.Required))
          return nullptr;
      }
      LB->Arms.push_back(std::move(A));
    }
    // Union over arms (else first), deduplicated, deterministic.
    std::set<Value *> Seen;
    for (auto &A : LB->Arms)
      for (Value *V : A.Required)
        if (Seen.insert(V).second)
          LB->LiveIns.push_back(V);
    return LB;
  }

  /// Computes the values a loop-body region needs from OUTSIDE itself (its
  /// parameter list): scanned operand uses, nested loop-branch union values,
  /// nested loops' external requirements, and end-required values (recursive
  /// call arguments at back edges, slot values at exit edges). Values defined
  /// inside the region's blocks are produced there (including via nested
  /// loop Call output mappings) and are not parameters.
  bool computeLoopRegionLiveIns(StructRegion *R, std::vector<Value *> &Out) {
    StructLoop *Ctx = R->LoopCtx;
    std::set<Value *> Seen;
    auto Add = [&](Value *V) {
      if (!V || isa<Constant>(V) || isa<BasicBlock>(V) || isa<Function>(V))
        return;
      if (TokenValues.count(V))
        return;
      if (definedInBlocks(V, R->Blocks))
        return;
      if (Seen.insert(V).second)
        Out.push_back(V);
    };
    // Blocks claimed by loops nested INSIDE this loop are lowered inside
    // those loops' sub-nets; their instructions are not scanned here, but
    // the nested Call sites' requirements are added below. (Ancestor loops
    // also contain these blocks — only strict subloops of the current
    // context count.)
    auto InNestedLoop = [&](BasicBlock *B) {
      for (Loop *L : ClaimedLoops)
        if (L != Ctx->L && Ctx->L->contains(L) && L->contains(B))
          return true;
      return false;
    };
    // (1) Operand scan over the region's own blocks (function order).
    for (BasicBlock &BB : F) {
      if (!R->Blocks.count(&BB) || InNestedLoop(&BB))
        continue;
      for (Instruction &I : BB) {
        if (isa<DbgInfoIntrinsic>(I) || isa<LifetimeIntrinsic>(I))
          continue;
        if (auto *P = dyn_cast<PHINode>(&I)) {
          for (unsigned Ix = 0; Ix < P->getNumIncomingValues(); ++Ix) {
            if (!Ctx->Blocks.count(P->getIncomingBlock(Ix)))
              continue;
            Add(P->getIncomingValue(Ix));
          }
          continue;
        }
        for (Value *Op : I.operands())
          Add(Op);
      }
    }
    // (2) Chain items: nested loops' Call-site requirements and nested
    // loop-branch union values.
    for (auto &It : R->Chain) {
      if (It.L) {
        StructLoop *Nested = It.L;
        for (PHINode *P : Nested->StatePhis)
          Add(P->getIncomingValueForBlock(Nested->Preheader));
        for (Value *V : Nested->LiveIns)
          Add(V);
      }
      if (It.LB)
        for (Value *V : It.LB->LiveIns)
          Add(V);
      if (It.D)
        for (Value *V : It.D->LiveIns)
          Add(V);
    }
    // (3) End-required values.
    switch (R->End) {
    case StructRegion::EndKind::LoopBack:
      for (PHINode *P : Ctx->StatePhis)
        Add(P->getIncomingValueForBlock(R->EndBlock));
      for (Value *V : Ctx->LiveIns)
        Add(V);
      break;
    case StructRegion::EndKind::LoopExit:
      for (auto &Slot : Ctx->Slots) {
        auto It = Slot.EdgeValues.find(R->EndBlock);
        if (It != Slot.EdgeValues.end())
          Add(It->second);
      }
      break;
    case StructRegion::EndKind::ExitEdge:
      for (PHINode *P : R->ReturnPhis)
        Add(P->getIncomingValueForBlock(R->EndBlock));
      break;
    default:
      break;
    }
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
        if (CN.starts_with("_ZN4inet8io_startEv")) {
          // Dropped calls never reach here (DroppedCalls check above) and
          // arms with their own io_start were rejected at discovery. A
          // KEPT own io_start (mixed region, Stage B Core 2 Inc 3) is the
          // region's IO anchor: its output wire starts the structural
          // token chain.
          if (CurIOWire != UINT32_MAX)
            return rejectAt("internal error: duplicate io_start anchor in "
                            "threaded region",
                            I);
          auto It = B.ValueToNode.find(&I);
          if (It == B.ValueToNode.end())
            return rejectAt("internal error: io_start node missing", I);
          auto OutIt = B.NodeToOutputWire.find(It->second);
          if (OutIt == B.NodeToOutputWire.end())
            return rejectAt("internal error: io_start output wire missing",
                            I);
          CurIOWire = OutIt->second;
          continue;
        }
        if (CN.starts_with("_ZN4inet9io_finishE")) {
          if (R->HasChildIODiamond && !R->HasOwnIOOps)
            continue; // dropped (task §2.2: no own io_finish when all IO
                      // is inside the arms) — unreachable (DroppedCalls
                      // check above); defensive mirror of the discovery-
                      // time drop condition
          // Kept own io_finish (inherited arm, or mixed region): real
          // IOFinish node consuming the structural chain end.
          if (CurIOWire == UINT32_MAX)
            return rejectAt("internal error: io_finish before any io_start "
                            "anchor in threaded region",
                            I);
          auto It = B.ValueToNode.find(&I);
          if (It == B.ValueToNode.end())
            return rejectAt("internal error: io_finish node missing", I);
          attachInput(B, It->second, CurIOWire);
          continue;
        }
        // io print/flush/read op: structural token chain.
        if (CurIOWire == UINT32_MAX)
          return rejectAt("internal error: IO op before any io_start anchor "
                          "in threaded region",
                          I);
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

  // ---- Loop lowering (Stage B Core 2 Inc 3 Step 2.1) --------------------

  /// Creates a multi-output Call node (loop sub-net call or recursive
  /// back-edge call) with the given argument wires; returns the node id and
  /// fills OutputWires with fresh slot-typed wires.
  std::uint32_t addLoopCallNode(NetFuncBuilder &B, const std::string &Callee,
                                const std::vector<std::uint32_t> &ArgWires,
                                const std::vector<NetType> &SlotTypes,
                                const NetSourceLoc &Loc,
                                std::vector<std::uint32_t> &OutWires) {
    NetType CallTy = SlotTypes.empty() ? NetType::boolean() : SlotTypes[0];
    std::uint32_t NodeId = B.AddNode(NetNodeKind::Call, CallTy, Loc);
    if (NodeId >= B.Out.Nodes.size())
      return UINT32_MAX;
    B.Out.Nodes[NodeId].CalleeName = Callee;
    for (std::uint32_t W : ArgWires)
      attachInput(B, NodeId, W);
    if (SlotTypes.empty())
      B.VoidCallNodes.insert(NodeId);
    for (size_t Ix = 0; Ix < SlotTypes.size(); ++Ix) {
      std::uint32_t Wid = B.NextWireId++;
      NetWire W;
      W.Id = Wid;
      W.Type = SlotTypes[Ix];
      W.Producer = {NodeId, static_cast<std::uint32_t>(Ix)};
      W.Consumer = {UINT32_MAX, UINT32_MAX};
      B.Out.Wires.push_back(std::move(W));
      B.Out.Nodes[NodeId].OutputWires.push_back(Wid);
      OutWires.push_back(Wid);
    }
    return NodeId;
  }

  /// Builds the loop sub-net function (recursive body) and appends it to
  /// the module. ParamTypes = [state..., live-ins...]; ReturnTypes = slots.
  bool buildLoop(StructLoop *SL) {
    NetFunction NF;
    NF.QualifiedName = SL->Name;
    NF.Loc = FuncLoc;
    NF.EffectSummary = "unknown";
    NF.HasIO = false; // set post-hoc by finalizeArmIOMarking (VER-122 mirror)
    ArmNames.insert(NF.QualifiedName);

    NetFuncBuilder LB(NF, Result, FuncLoc);
    LB.StructuringMode = true;
    std::vector<std::pair<Value *, NetType>> Params;
    for (size_t Ix = 0; Ix < SL->StatePhis.size(); ++Ix)
      Params.push_back({SL->StatePhis[Ix], SL->StateTypes[Ix]});
    for (size_t Ix = 0; Ix < SL->LiveIns.size(); ++Ix)
      Params.push_back({SL->LiveIns[Ix], SL->LiveInTypes[Ix]});
    std::vector<NetType> SlotTypes;
    for (auto &Slot : SL->Slots)
      SlotTypes.push_back(Slot.Type);
    if (!lowerRegion(SL->TopRegion, NF, LB, Params, SlotTypes,
                     /*IsTopLevel=*/false))
      return false;
    OutModule.Functions.push_back(std::move(NF));
    return true;
  }

  /// Parent-side loop lowering: builds the loop sub-net, emits the initial
  /// Call with the preheader state, and maps live-out values to the Call's
  /// output wires. The structural IO token chain skips the Call (NetIR
  /// cannot route token wires through Call nodes — VER-123); the emitter
  /// redirects the pre-call wire name to the post-call context.
  bool lowerLoopCall(StructLoop *SL, NetFuncBuilder &B) {
    NetSourceLoc Loc = FuncLoc;
    if (SL->Header->getTerminator()->getDebugLoc()) {
      Loc.Line = SL->Header->getTerminator()->getDebugLoc().getLine();
      Loc.Column = SL->Header->getTerminator()->getDebugLoc().getCol();
    }
    if (!buildLoop(SL))
      return false;
    std::vector<NetType> SlotTypes;
    for (auto &Slot : SL->Slots)
      SlotTypes.push_back(Slot.Type);
    std::vector<std::uint32_t> ArgWires;
    for (PHINode *P : SL->StatePhis) {
      std::uint32_t W = UINT32_MAX;
      // Sequential loops: when this loop's header was a PREVIOUS loop's exit
      // block, the previous loop mapped this phi as one of its exit-phi
      // slots, and that slot wire carries exactly the value flowing into P
      // along the preheader edge (the previous loop's exit arm returned the
      // phi input for that edge). Prefer it over wiring the init value
      // directly — the init value itself may be internal to the previous
      // loop and have no parent wire.
      bool prevExitSlot = false;
      for (StructLoop &Prev : Loops) {
        if (&Prev != SL && Prev.ExitBlock == SL->Header &&
            Prev.CallNodeId != UINT32_MAX) {
          prevExitSlot = true;
          break;
        }
      }
      if (prevExitSlot) {
        auto It = B.ValueToWire.find(P);
        if (It != B.ValueToWire.end())
          W = It->second;
      }
      if (W == UINT32_MAX) {
        W = wireFor(B, P->getIncomingValueForBlock(SL->Preheader), Loc);
        if (W == UINT32_MAX)
          return false;
      }
      ArgWires.push_back(W);
    }
    for (Value *V : SL->LiveIns) {
      std::uint32_t W = wireFor(B, V, Loc);
      if (W == UINT32_MAX)
        return false;
      ArgWires.push_back(W);
    }
    std::uint32_t NodeId =
        addLoopCallNode(B, SL->Name, ArgWires, SlotTypes, Loc,
                        SL->CallOutputWires);
    if (NodeId == UINT32_MAX)
      return reject("internal error: loop Call node missing", Loc);
    SL->CallNodeId = NodeId;
    // Live-out mapping: exit phis and direct live-outs read the Call outputs.
    for (size_t Ix = 0; Ix < SL->Slots.size(); ++Ix) {
      if (SL->Slots[Ix].ExitPhi)
        B.ValueToWire[SL->Slots[Ix].ExitPhi] = SL->CallOutputWires[Ix];
      if (SL->Slots[Ix].DirectValue)
        B.ValueToWire[SL->Slots[Ix].DirectValue] = SL->CallOutputWires[Ix];
    }
    return true;
  }

  /// Builds one arm sub-net of a loop branch: a continue region (lowered
  /// like a diamond arm) or an exit arm owning a back edge (recursive Call
  /// + Return of its results) or an exit edge (Return of the slot values at
  /// that edge).
  bool buildLoopBranchArm(StructLoopBranch *LB, size_t ArmIx,
                          const std::vector<NetType> &LiveInTypes,
                          const std::vector<NetType> &SlotTypes,
                          std::string &OutName) {
    StructLoopBranch::Arm &A = LB->Arms[ArmIx];
    StructLoop *Ctx = LB->Loop;
    NetFunction AF;
    AF.QualifiedName =
        ParentName + ".region" + std::to_string(RegionCounter++);
    AF.Loc = FuncLoc;
    AF.EffectSummary = "unknown";
    AF.HasIO = false; // set post-hoc by finalizeArmIOMarking
    ArmNames.insert(AF.QualifiedName);

    NetFuncBuilder AB(AF, Result, FuncLoc);
    AB.StructuringMode = true;

    if (A.K == StructLoopBranch::Arm::Kind::Region) {
      std::vector<std::pair<Value *, NetType>> Params;
      for (size_t Ix = 0; Ix < LB->LiveIns.size(); ++Ix)
        Params.push_back({LB->LiveIns[Ix], LiveInTypes[Ix]});
      if (!lowerRegion(A.Region, AF, AB, Params, SlotTypes,
                       /*IsTopLevel=*/false))
        return false;
      OutName = AF.QualifiedName;
      OutModule.Functions.push_back(std::move(AF));
      return true;
    }

    // Exit arm: interface params = the branch union; body is the edge action.
    for (size_t Ix = 0; Ix < LB->LiveIns.size(); ++Ix) {
      std::uint32_t NodeId = AB.AddNode(NetNodeKind::Argument, LiveInTypes[Ix],
                                        FuncLoc);
      AB.ValueToNode[LB->LiveIns[Ix]] = NodeId;
      AF.ParamTypes.push_back(LiveInTypes[Ix]);
    }
    AB.assignOutputWires();
    AB.refreshValueToWire();
    NetSourceLoc Loc = FuncLoc;
    if (LB->Header->getTerminator()->getDebugLoc()) {
      Loc.Line = LB->Header->getTerminator()->getDebugLoc().getLine();
      Loc.Column = LB->Header->getTerminator()->getDebugLoc().getCol();
    }
    std::vector<std::uint32_t> RetWires;
    if (A.K == StructLoopBranch::Arm::Kind::BackEdge) {
      // Recursive call: next state (phi inputs for this edge) + live-ins.
      std::vector<std::uint32_t> ArgWires;
      for (PHINode *P : Ctx->StatePhis) {
        std::uint32_t W =
            wireFor(AB, P->getIncomingValueForBlock(LB->Header), Loc);
        if (W == UINT32_MAX)
          return false;
        ArgWires.push_back(W);
      }
      for (Value *V : Ctx->LiveIns) {
        std::uint32_t W = wireFor(AB, V, Loc);
        if (W == UINT32_MAX)
          return false;
        ArgWires.push_back(W);
      }
      std::uint32_t CallId =
          addLoopCallNode(AB, Ctx->Name, ArgWires, SlotTypes, Loc, RetWires);
      if (CallId == UINT32_MAX)
        return reject("internal error: recursive loop Call node missing",
                      Loc);
    } else {
      // Exit edge: return the slot values flowing out along this edge.
      for (auto &Slot : Ctx->Slots) {
        auto It = Slot.EdgeValues.find(LB->Header);
        if (It == Slot.EdgeValues.end())
          return reject("internal error: no slot value for loop exit edge",
                        Loc);
        std::uint32_t W = wireFor(AB, It->second, Loc);
        if (W == UINT32_MAX)
          return false;
        RetWires.push_back(W);
      }
    }
    // IO portals for arms of an IO-bearing loop branch: back-edge arms mark
    // themselves through the recursive Call edge (call-graph propagation);
    // exit arms are pure and get pass-through portal markers so both arms
    // carry identical HasIO markings (VER-134).
    if (LB->IOBranch &&
        A.K == StructLoopBranch::Arm::Kind::ExitEdge) {
      std::uint32_t StartId =
          AB.AddNode(NetNodeKind::IOStart, NetType::effectToken(), FuncLoc);
      AB.assignOutputWires();
      auto It = AB.NodeToOutputWire.find(StartId);
      if (It == AB.NodeToOutputWire.end())
        return reject("internal error: exit-arm io_start marker wire missing",
                      FuncLoc);
      std::uint32_t FinishId =
          AB.AddNode(NetNodeKind::IOFinish, NetType::effectToken(), FuncLoc);
      attachInput(AB, FinishId, It->second);
    }
    std::uint32_t RetId =
        AB.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
    for (std::uint32_t W : RetWires)
      attachInput(AB, RetId, W);
    AF.ReturnTypes = SlotTypes;
    if (AB.LegalizationFailed)
      return false;
    if (!AB.finalizeLinearity())
      return false;
    OutName = AF.QualifiedName;
    OutModule.Functions.push_back(std::move(AF));
    return true;
  }

  /// Lowers a loop branch into the enclosing region's net: condition wire,
  /// union live-in wires, arm sub-nets, and the Branch node with slot-typed
  /// output wires.
  bool lowerLoopBranch(StructLoopBranch *LB, NetFuncBuilder &B) {
    BasicBlock *H = LB->Header;
    auto *BI = cast<CondBrInst>(H->getTerminator());
    NetSourceLoc Loc = B.locFor(*BI);

    std::uint32_t CondWire = wireFor(B, BI->getCondition(), Loc);
    if (CondWire == UINT32_MAX)
      return false;
    if (wireTypeOf(B, CondWire).kind() != NetTypeKind::Bool)
      return rejectAt("branch condition wire is not bool (VER-133)", *BI);

    std::vector<std::uint32_t> LiveInWires;
    std::vector<NetType> LiveInTypes;
    for (Value *V : LB->LiveIns) {
      std::uint32_t W = wireFor(B, V, Loc);
      if (W == UINT32_MAX)
        return false;
      LiveInWires.push_back(W);
      LiveInTypes.push_back(wireTypeOf(B, W));
    }
    std::vector<NetType> SlotTypes;
    for (auto &Slot : LB->Loop->Slots)
      SlotTypes.push_back(Slot.Type);

    // Arm sub-nets (SubNets order [else, then] = Arms[0], Arms[1]).
    std::string ArmName[2];
    for (size_t Ix = 0; Ix < 2; ++Ix)
      if (!buildLoopBranchArm(LB, Ix, LiveInTypes, SlotTypes, ArmName[Ix]))
        return false;

    NetType BranchTy = SlotTypes.empty() ? NetType::boolean() : SlotTypes[0];
    std::uint32_t NodeId = B.AddNode(NetNodeKind::Branch, BranchTy, Loc);
    attachInput(B, NodeId, CondWire);
    for (std::uint32_t W : LiveInWires)
      attachInput(B, NodeId, W);
    if (NodeId >= B.Out.Nodes.size())
      return reject("internal error: loop Branch node missing", Loc);
    B.Out.Nodes[NodeId].SubNets = {ArmName[0], ArmName[1]};
    for (size_t Ix = 0; Ix < SlotTypes.size(); ++Ix) {
      std::uint32_t Wid = B.NextWireId++;
      NetWire W;
      W.Id = Wid;
      W.Type = SlotTypes[Ix];
      W.Producer = {NodeId, static_cast<std::uint32_t>(Ix)};
      W.Consumer = {UINT32_MAX, UINT32_MAX};
      B.Out.Wires.push_back(std::move(W));
      B.Out.Nodes[NodeId].OutputWires.push_back(Wid);
      LB->OutputWires.push_back(Wid);
    }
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
    // io_start marker for threaded regions needing an IO anchor (own IO
    // ops, own io_finish call, or asymmetric promotion). Discovery-time
    // drop mirror: own io_start/io_finish calls are dropped only when all
    // IO is inside the arms (no own IO ops). A KEPT own io_start call
    // (mixed region) is itself the anchor — no marker node then (the
    // emitter allows at most one io_start node per net). Arms never keep
    // an own io_start (rejected at discovery).
    std::uint32_t CurIOWire = UINT32_MAX;
    const bool DropOwnIOCalls =
        R->ThreadedIO && R->HasChildIODiamond && !R->HasOwnIOOps;
    const bool KeepOwnIOStart = R->HasOwnIOStart && !DropOwnIOCalls;
    const bool NeedAnchor =
        R->ThreadedIO && !DropOwnIOCalls && !KeepOwnIOStart &&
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

    // Own-block chain walk (S2/S4 per block; S3 at diamond headers, loop
    // calls at loop headers, loop branches at loop-branch headers).
    for (auto &It : R->Chain) {
      if (It.L) {
        // Loop item: the whole loop lowers to a recursive sub-net plus one
        // Call here; the header block itself is NOT lowered in this region.
        if (!lowerLoopCall(It.L, B))
          return false;
        continue;
      }
      if (!lowerOwnBlock(It.BB, B, R, CurIOWire))
        return false;
      if (It.D && !lowerDiamond(It.D, B))
        return false;
      if (It.LB && !lowerLoopBranch(It.LB, B))
        return false;
    }

    // Loop-back regions emit their recursive Call HERE — before the
    // io_finish portal marker — so the emitter processes the call while the
    // IO context is still open (the marker then closes the post-call
    // context via the IO-continuation redirect).
    std::vector<std::uint32_t> LoopBackRetWires;
    if (R->End == StructRegion::EndKind::LoopBack) {
      StructLoop *Ctx = R->LoopCtx;
      NetSourceLoc Loc = B.locFor(*R->EndBlock->getTerminator());
      std::vector<NetType> SlotTypes;
      for (auto &Slot : Ctx->Slots)
        SlotTypes.push_back(Slot.Type);
      std::vector<std::uint32_t> ArgWires;
      for (PHINode *P : Ctx->StatePhis) {
        Value *V = P->getIncomingValueForBlock(R->EndBlock);
        if (!V)
          return reject("internal error: loop-carried phi input missing for "
                        "back edge",
                        Loc);
        std::uint32_t W = wireFor(B, V, Loc);
        if (W == UINT32_MAX)
          return false;
        ArgWires.push_back(W);
      }
      for (Value *V : Ctx->LiveIns) {
        std::uint32_t W = wireFor(B, V, Loc);
        if (W == UINT32_MAX)
          return false;
        ArgWires.push_back(W);
      }
      if (addLoopCallNode(B, Ctx->Name, ArgWires, SlotTypes, Loc,
                          LoopBackRetWires) == UINT32_MAX)
        return reject("internal error: recursive loop Call node missing",
                      Loc);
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
    case StructRegion::EndKind::LoopBack: {
      // The recursive Call (emitted above) returns the final live-out
      // values from the deeper iterations; the region returns them.
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (std::uint32_t W : LoopBackRetWires)
        attachInput(B, NodeId, W);
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    }
    case StructRegion::EndKind::LoopExit: {
      // Return the live-out slot values flowing out along this exit edge.
      StructLoop *Ctx = R->LoopCtx;
      NetSourceLoc Loc = B.locFor(*R->EndBlock->getTerminator());
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (auto &Slot : Ctx->Slots) {
        auto It = Slot.EdgeValues.find(R->EndBlock);
        if (It == Slot.EdgeValues.end())
          return reject("internal error: no slot value for loop exit edge",
                        Loc);
        std::uint32_t W = wireFor(B, It->second, Loc);
        if (W == UINT32_MAX)
          return false;
        attachInput(B, NodeId, W);
      }
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    }
    case StructRegion::EndKind::LoopBranch: {
      // The terminating loop branch's Branch outputs are the region's
      // returns (slot-typed live-out values).
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (std::uint32_t W : R->EndLoopBranch->OutputWires)
        attachInput(B, NodeId, W);
      if (!IsTopLevel)
        NF.ReturnTypes = ReturnSlotTypes;
      break;
    }
    case StructRegion::EndKind::Loop: {
      // The region ends at a loop whose exit block is this region's Exit:
      // the merge phis read the loop Call's output wires.
      StructLoop *SL = R->EndLoop;
      std::uint32_t NodeId =
          B.AddNode(NetNodeKind::Return, NetType::boolean(), FuncLoc);
      for (PHINode *P : R->ReturnPhis) {
        auto It = SL->ExitPhiSlot.find(P);
        if (It == SL->ExitPhiSlot.end())
          return reject("internal error: region return phi is not a loop "
                        "exit slot",
                        FuncLoc);
        attachInput(B, NodeId, SL->CallOutputWires[It->second]);
      }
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

//===----------------------------------------------------------------------===//
// Step 5a: SwitchChainLowering — multi-way switch -> chained binary branches
// (Stage B Core 2 Inc 3 Step 2.3)
//===----------------------------------------------------------------------===//

namespace {

/// Lowers one SwitchInst to an equivalent chain of binary conditional
/// branches:
///
///   switch (c) { case v1: A1; ... case vN: AN; default: D }
///     ≡
///   if (c == v1) A1 else if (c == v2) A2 ... else if (c == vN) AN else D
///
/// DESIGN CHOICE (documented per task): CHAINED BINARY BRANCHES rather
/// than an N+1-arm multi-way net node. The NetIR Branch node is binary
/// (two arm sub-nets; LOOM-VER-131 fixes its arity to condition + arm
/// params/returns), so a native N+1-arm switch node would require a new
/// NetNodeKind, new verifier rules, and new emitter support. The chain
/// reuses the existing S1-S4 diamond structuring UNCHANGED — an else-if
/// chain is exactly a nested diamond chain — so case arms (including
/// IO-bearing arms, guarded/lazy evaluation, and phi merges at the
/// common merge block) lower through the same machinery as if/else
/// diamonds. Cost: N icmp+CondBr pairs and O(N) nesting depth for N
/// cases; acceptable for the curated subset. No new NetIR node shapes
/// are introduced, so no new verifier arity rules are needed.
///
/// KNOWN LIMITATION (Watchdog Core 2 Inc 3 Finding 2): this composition
/// holds for switch inside DIAMOND regions (including a switch in a
/// diamond arm) but NOT inside LOOP bodies — a SwitchInst in a loop body
/// clean-rejects (LOOM-MID-079). The loop-context region walk requires
/// the post-dominator merge to be inside the region and lacks the
/// non-loop path's `|| Merged == Exit` escape, so the else-if chain
/// tail's inner comparisons (whose merge sits at the arm region's exit
/// block) are misclassified as loop branches and rejected at the
/// phi/merge checks. Switch-in-loop is not yet supported; do not claim
/// otherwise.
///
/// The rewrite runs at the top of runLinearizeSSA: every contract and
/// analysis step (AllowedIRCheck, single-IO-root, IO-effect analysis,
/// RefToWirePair) has already validated the ORIGINAL IR, and the
/// FunctionStructurer builds fresh DominatorTree/PostDominatorTree/
/// LoopInfo after the rewrite, so no stale analysis is possible.
///
/// Conservative bail-out (returns false, leaves the switch untouched so
/// it clean-rejects downstream exactly as before, LOOM-MID-079):
///   - condition type outside the approved i1/i8/i16/i32 subset;
///   - a case whose destination is the default block (the chain would
///     emit a duplicate-successor branch — a degenerate shape);
///   - a self-referential successor (degenerate N-3 shape);
///   - ambiguous phi edge attribution at a direct successor: the number
///     of phi entries incoming from the switch block differs from the
///     switch's edge count to that successor, or those entries carry
///     different values (with duplicate edges the entry-to-edge
///     attribution is not recoverable).
bool lowerOneSwitch(SwitchInst &SI) {
  BasicBlock *BB = SI.getParent();
  Function *F = BB->getParent();
  LLVMContext &Ctx = F->getContext();
  Value *Cond = SI.getCondition();
  Type *CondTy = Cond->getType();
  if (!CondTy->isIntegerTy())
    return false;
  const unsigned W = CondTy->getIntegerBitWidth();
  if (W != 1 && W != 8 && W != 16 && W != 32)
    return false;

  // Snapshot the case list up front (value + destination per case).
  // NOTE: SwitchInst::getSuccessor(0) is the DEFAULT destination (cases
  // are successors 1..N), so all case access goes through this snapshot
  // taken via the case iterators — never through getSuccessor indexing.
  struct CaseInfo {
    ConstantInt *Value;
    BasicBlock *Dest;
  };
  std::vector<CaseInfo> Cases;
  for (auto It = SI.case_begin(), End = SI.case_end(); It != End; ++It)
    Cases.push_back({It->getCaseValue(), It->getCaseSuccessor()});
  const unsigned N = static_cast<unsigned>(Cases.size());
  BasicBlock *Default = SI.getDefaultDest();

  // Unique successors in deterministic order (case order, then default)
  // with their original edge multiplicities from BB.
  std::vector<BasicBlock *> Succs;
  std::vector<unsigned> EdgeCount;
  auto NoteSucc = [&](BasicBlock *S) {
    auto It = std::find(Succs.begin(), Succs.end(), S);
    if (It == Succs.end()) {
      Succs.push_back(S);
      EdgeCount.push_back(1);
    } else {
      ++EdgeCount[It - Succs.begin()];
    }
  };
  for (const CaseInfo &C : Cases)
    NoteSucc(C.Dest);
  NoteSucc(Default);

  // Validation pass (no mutation yet): self-edges, default-sharing cases,
  // and phi attribution.
  for (const CaseInfo &C : Cases)
    if (C.Dest == Default)
      return false; // case shares the default target: the chain would
                    // emit a duplicate-successor branch (degenerate
                    // shape); leave the switch for the existing
                    // clean-reject path
  for (size_t S = 0; S < Succs.size(); ++S) {
    if (Succs[S] == BB)
      return false; // self-referential switch: degenerate, clean-reject
    for (PHINode &P : Succs[S]->phis()) {
      unsigned FromBB = 0;
      Value *V = nullptr;
      bool SameValue = true;
      for (unsigned I = 0; I < P.getNumIncomingValues(); ++I) {
        if (P.getIncomingBlock(I) != BB)
          continue;
        ++FromBB;
        if (!V)
          V = P.getIncomingValue(I);
        else if (P.getIncomingValue(I) != V)
          SameValue = false;
      }
      if (!FromBB)
        continue;
      if (!SameValue || FromBB != EdgeCount[S])
        return false; // ambiguous edge attribution: clean-reject instead
    }
  }

  // Mutation pass. New else-blocks else_1..else_{N-1} (appended in
  // deterministic order); the comparison for case i lives in BB (i==1)
  // or else_{i-1} (i>=2); the default edge leaves the last chain block
  // (BB itself when N<=1).
  std::vector<BasicBlock *> ElseBlocks;
  for (unsigned I = 1; I < N; ++I)
    ElseBlocks.push_back(BasicBlock::Create(Ctx, "sw.else", F));
  auto CaseSrc = [&](unsigned I) -> BasicBlock * {
    return (I == 0) ? BB : ElseBlocks[I - 1];
  };
  BasicBlock *DefaultSrc = (N <= 1) ? BB : ElseBlocks[N - 2];

  // Precompute the phi-repair plan (successor -> new source blocks, in
  // edge order) BEFORE erasing the switch: the repair pass runs after
  // eraseFromParent and must not touch SI again.
  std::vector<std::vector<BasicBlock *>> SuccSrcs(Succs.size());
  for (size_t S = 0; S < Succs.size(); ++S) {
    for (unsigned I = 0; I < N; ++I)
      if (Cases[I].Dest == Succs[S])
        SuccSrcs[S].push_back(CaseSrc(I));
    if (Default == Succs[S])
      SuccSrcs[S].push_back(DefaultSrc);
  }
  // Also snapshot each successor's phi values incoming from BB (the
  // repair rewrites them after the terminator is gone).
  struct PhiFix {
    PHINode *P;
    Value *V;
    size_t SuccIx;
  };
  std::vector<PhiFix> Fixes;
  for (size_t S = 0; S < Succs.size(); ++S)
    for (PHINode &P : Succs[S]->phis()) {
      Value *V = nullptr;
      for (unsigned I = 0; I < P.getNumIncomingValues(); ++I)
        if (P.getIncomingBlock(I) == BB) {
          V = P.getIncomingValue(I);
          break;
        }
      if (V)
        Fixes.push_back({&P, V, S});
    }

  IRBuilder<> B(Ctx);
  B.SetCurrentDebugLocation(SI.getDebugLoc());
  if (N == 0) {
    // Degenerate default-only switch: a plain unconditional branch.
    B.SetInsertPoint(&SI);
    B.CreateBr(Default);
    SI.eraseFromParent();
    return true;
  }
  for (unsigned I = 0; I < N; ++I) {
    BasicBlock *Cur = CaseSrc(I);
    BasicBlock *FalseDest = (I + 1 < N) ? ElseBlocks[I] : Default;
    if (I == 0)
      B.SetInsertPoint(&SI); // before the old terminator
    else
      B.SetInsertPoint(Cur); // fresh empty block: append
    Value *Cmp = B.CreateICmpEQ(Cond, Cases[I].Value, "sw.cmp");
    B.CreateCondBr(Cmp, Cases[I].Dest, FalseDest);
  }
  SI.eraseFromParent();

  // Phi repair: redistribute entries that were incoming from the switch
  // block to the new source blocks (one per rewritten edge, in edge
  // order). Entries for other predecessors are untouched.
  for (const PhiFix &Fix : Fixes) {
    PHINode *P = Fix.P;
    for (unsigned I = P->getNumIncomingValues(); I > 0; --I)
      if (P->getIncomingBlock(I - 1) == BB)
        P->removeIncomingValue(I - 1, /*DeleteIfDead=*/false);
    for (BasicBlock *Src : SuccSrcs[Fix.SuccIx])
      P->addIncoming(Fix.V, Src);
  }
  return true;
}

/// Rewrites every lowerable SwitchInst in the module to a binary-branch
/// chain (see lowerOneSwitch). Functions outside the lowering set
/// (declarations, LLVM intrinsics, approved io_* opaque intrinsics and
/// Loom public-header bodies) are skipped exactly as in runLinearizeSSA.
void lowerSwitchChains(Module &M) {
  for (Function &F : M) {
    if (F.isDeclaration() || F.getName().starts_with("llvm."))
      continue;
    if (isIOIntrinsicName(F.getName()) || isInLoomPublicHeader(F))
      continue;
    std::vector<SwitchInst *> Switches;
    for (BasicBlock &BB : F)
      if (auto *SI = dyn_cast<SwitchInst>(BB.getTerminator()))
        Switches.push_back(SI);
    for (SwitchInst *SI : Switches)
      lowerOneSwitch(*SI);
  }
}

} // namespace

void runLinearizeSSA(Module &M, const loom::metadata::SideTable &ST,
                     const std::map<std::string, bool> &IOMarking,
                     MiddleEndResult &Result) {
  // Step 5a: lower multi-way switches to chained binary branches before
  // any lowering dispatch (Stage B Core 2 Inc 3 Step 2.3). All contract
  // and analysis steps above validated the original IR; the structurer
  // builds fresh dominator/post-dominator/loop analyses after this
  // rewrite. Switches that do not fit the approved subset are left
  // untouched and clean-reject downstream exactly as before.
  lowerSwitchChains(M);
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
  // Stage B Core 3: compute the set of pointer-typed values that belong to
  // side-table-declared reference interfaces BEFORE the check, so the
  // raw-pointer rejection (LOOM-MID-011/021) is scoped to exempt them
  // (architecture §5.2 ordering reconciliation). RefToWirePair (Step 4)
  // transforms them; the post-transform check fail-closed rejects any
  // residual pointer.
  g_RefInterfacePointers = computeRefInterfacePointers(M, ST);
  runAllowedIRCheck(M, Result);
  if (Result.hasErrors()) {
    g_RefInterfacePointers.clear();
    Result.Success = false;
    return Result;
  }

  // Step 3: Dynamic single-IO-root check.
  runSingleIORootCheck(M, Result);
  if (Result.hasErrors()) {
    g_RefInterfacePointers.clear(); // LOW-1 fix: clear on ALL error paths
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

  // Step 4: RefToWirePair (metadata validation + wire-pair plan, then the
  // full IR-level transformation — Stage B Core 3, 2026-12-29).
  runRefToWirePair(M, ST, Result);
  if (Result.hasErrors()) {
    g_RefInterfacePointers.clear();
    Result.Success = false;
    return Result;
  }
  // Full IR-level T& -> (in,out) wire-pair transformation (architecture
  // §5.3 steps 1-3). Rewrites surviving reference params to value params
  // plus struct return fields, updates call sites, and promotes ref-passing
  // allocas to SSA. Fail-closed: any residual pointer post-transform
  // rejects (LOOM-MID-064).
  if (!runRefToWirePairTransform(M, ST, Result)) {
    g_RefInterfacePointers.clear();
    Result.Success = false;
    return Result;
  }
  g_RefInterfacePointers.clear();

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

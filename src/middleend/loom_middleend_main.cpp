//===- loom_middleend_main.cpp - Loom Phase 2 middle-end CLI driver ------===//
//
// Loom Phase 2, ticket T-406 (CLI integration, 2026-12-25).
//
// Usage:
//   loom-middleend <input.ll> <input.sidetable> [-o <output.netir>]
//                  [--dump-post-cleanup-ir] [--verify-only]
//
// Runs the full Phase 2 middle-end pipeline (architecture §2):
//   curated -O3 cleanup → allowed-IR check → single-IO-root check →
//   RefToWirePair → LinearizeSSA → Net IR construction
// then the independent NetIRVerifier on the serialized output.
//
// Exit codes:
//   0 = pipeline succeeded AND verifier passed; .netir written
//   1 = pipeline or verifier failed; diagnostics on stderr; NO output
//       artifact presented as successful (spec §8.2)
//   2 = usage error / file not found
//
// PD-1: pure interaction nets only.
//
//===----------------------------------------------------------------------===//

#include "MiddleEndPipeline.h"
#include "NetIRVerifier.h"
#include "metadata/SideTable.h"

#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

using namespace loom::middleend;

namespace {

std::string readFile(const std::string &Path) {
  std::ifstream In(Path);
  if (!In)
    return "";
  std::ostringstream SS;
  SS << In.rdbuf();
  return SS.str();
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    std::cerr << "usage: loom-middleend <input.ll> <input.sidetable> "
                 "[-o <output.netir>] [--dump-post-cleanup-ir] "
                 "[--verify-only]\n";
    return 2;
  }

  std::string LLPath = argv[1];
  std::string STPath = argv[2];
  std::string OutPath;
  bool DumpPostCleanup = false;
  bool VerifyOnly = false;

  for (int I = 3; I < argc; ++I) {
    std::string Arg = argv[I];
    if (Arg == "-o" && I + 1 < argc) {
      OutPath = argv[++I];
    } else if (Arg == "--dump-post-cleanup-ir") {
      DumpPostCleanup = true;
    } else if (Arg == "--verify-only") {
      VerifyOnly = true;
    } else {
      std::cerr << "unknown argument: " << Arg << "\n";
      return 2;
    }
  }

  // --- Verify-only mode: just run the independent verifier on a .netir ---
  if (VerifyOnly) {
    std::string Text = readFile(LLPath);
    if (Text.empty()) {
      std::cerr << "error: cannot read " << LLPath << "\n";
      return 2;
    }
    VerifierResult R = verifyNetIRText(Text);
    if (R.Valid) {
      std::cout << "VALID\n";
      return 0;
    }
    for (const auto &D : R.Diags)
      std::cerr << D.str() << "\n";
    std::cerr << "INVALID\n";
    return 1;
  }

  // --- Load side table ---
  std::string STText = readFile(STPath);
  if (STText.empty()) {
    std::cerr << "error: cannot read side table " << STPath << "\n";
    return 2;
  }
  loom::metadata::SideTable ST;
  std::string STErr;
  if (!loom::metadata::SideTable::parse(STText, ST, STErr)) {
    std::cerr << "error: side table parse failed: " << STErr << "\n";
    return 2;
  }

  // --- Load LLVM IR ---
  llvm::LLVMContext Ctx;
  std::string LErr;
  std::unique_ptr<llvm::Module> M = loadLLModule(Ctx, LLPath, LErr);
  if (!M) {
    std::cerr << "error: failed to load LLVM IR: " << LErr << "\n";
    return 2;
  }

  // --- Run the pipeline ---
  MiddleEndOptions Opts;
  Opts.DumpPostCleanupIR = DumpPostCleanup;
  MiddleEndResult Result = runMiddleEndPipeline(*M, ST, Opts);

  // Print all diagnostics (notes + errors) to stderr.
  for (const MiddleEndDiagnostic &D : Result.Diags)
    std::cerr << D.str() << "\n";

  if (DumpPostCleanup && !Result.PostCleanupIR.empty()) {
    std::cout << "; --- post-cleanup LLVM IR ---\n";
    std::cout << Result.PostCleanupIR;
    std::cout << "; --- end post-cleanup LLVM IR ---\n";
  }

  if (!Result.Success) {
    std::cerr << "PIPELINE FAILED\n";
    return 1;
  }

  // --- Serialize net IR ---
  std::string NetIRText = Result.Module.serialize();

  // --- Run the independent verifier on the serialized output ---
  VerifierResult VR = verifyNetIRText(NetIRText);
  if (!VR.Valid) {
    std::cerr << "INDEPENDENT VERIFIER REJECTED PIPELINE OUTPUT:\n";
    for (const auto &D : VR.Diags)
      std::cerr << "  " << D.str() << "\n";
    std::cerr << "PIPELINE FAILED (verifier)\n";
    return 1;
  }

  // --- Write output ---
  if (!OutPath.empty()) {
    std::ofstream Out(OutPath);
    if (!Out) {
      std::cerr << "error: cannot write " << OutPath << "\n";
      return 2;
    }
    Out << NetIRText;
  } else {
    std::cout << NetIRText;
  }

  std::cerr << "OK: pipeline + independent verifier passed\n";
  return 0;
}

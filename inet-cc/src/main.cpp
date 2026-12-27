#include "lower.h"
#include "net.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/SourceMgr.h"
#include "mlir/Dialect/DLTI/DLTI.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Target/LLVMIR/Dialect/All.h"
#include "mlir/Target/LLVMIR/Import.h"
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>

namespace cl = llvm::cl;
static cl::OptionCategory cat("inetcc options");
static cl::opt<std::string> input(cl::Positional, cl::Required, cl::desc("<file.cpp>"), cl::cat(cat));
static cl::list<std::string> progArgs(cl::Positional, cl::desc("[-- arguments]"), cl::cat(cat));
static cl::opt<std::string> fn("fn", cl::Required, cl::desc("Function to compile and run"), cl::cat(cat));
static cl::opt<std::string> emitKind("emit", cl::desc("Print one stage and stop: llvm, mlir, trees, closed, linear, net"),
                                     cl::cat(cat));
static cl::opt<bool> inlining("inline", cl::desc("Inline small functions first; removes many references, e.g. std::max"),
                              cl::cat(cat));
static cl::opt<bool> stats("count", cl::desc("Print interaction counts to stderr"), cl::cat(cat));
static cl::opt<unsigned> threads("cores", cl::init(1), cl::desc("Run the net with this many threads"), cl::cat(cat));
static cl::opt<uint64_t> maxNodes("max-nodes", cl::init(1u << 27), cl::desc("Arena limit, 16 bytes per node"),
                                  cl::cat(cat));

static void runTool(const std::string &tool, std::vector<std::string> args) {
  const char *env = std::getenv("INETCC_LLVM_BIN");
  std::string path = std::string(env ? env : INETCC_LLVM_BIN) + "/" + tool;
  args.insert(args.begin(), path);
  std::vector<llvm::StringRef> refs(args.begin(), args.end());
  std::string err;
  int rc = llvm::sys::ExecuteAndWait(path, refs, std::nullopt, {}, 0, 0, &err);
  if (rc) fatal(tool + " failed" + (err.empty() ? "" : ": " + err));
}

static std::vector<std::string> temps; // removed at exit, including after fatal()

static std::string tempFile(const char *suffix) {
  llvm::SmallString<128> p;
  if (llvm::sys::fs::createTemporaryFile("inetcc", suffix, p)) fatal("cannot create a temporary file");
  if (temps.empty())
    std::atexit([] {
      for (auto &t : temps) llvm::sys::fs::remove(t);
    });
  temps.push_back(p.str().str());
  return temps.back();
}

int main(int argc, char **argv) {
  llvm::InitLLVM init(argc, argv);
  cl::HideUnrelatedOptions(cat);
  cl::ParseCommandLineOptions(argc, argv, "C++ to interaction nets (numbers, arrays, vectors and strings)\n");
  std::string e = emitKind;
  if (!e.empty() && e != "llvm" && e != "mlir" && e != "trees" && e != "closed" && e != "linear" && e != "net")
    fatal("unknown stage '" + e + "' for --emit");

  // C++ -> LLVM IR. -disable-llvm-passes keeps the code as written; sroa and
  // mem2reg then move local variables out of memory, which creates the phis.
  std::string raw = tempFile("raw.ll"), marked = tempFile("marked.ll"), ll = tempFile("ll");
  runTool("clang++", {"-std=c++20", "-O1", "-Xclang", "-disable-llvm-passes", "-fno-exceptions",
                      "-ffp-contract=off", "-gline-tables-only", "-isystem", INETCC_INCLUDE, "-S", "-emit-llvm", "-o", raw, input});
  llvm::LLVMContext llctx;
  llvm::SMDiagnostic diag;
  { // Functions that return a pointer or reference only work inlined, and the small
    // helpers of the standard library hide which object a reference belongs to.
    // Lambdas (_ZZ) keep references to what they capture.
    auto m = llvm::parseIRFile(raw, diag, llctx);
    if (!m) fatal("cannot read LLVM IR: " + diag.getMessage().str());
    for (llvm::Function &f : *m)
      if (auto n = f.getName(); !f.isDeclaration() && (f.getReturnType()->isPointerTy() || n.starts_with("_ZNSt") ||
                                                       n.starts_with("_ZNKSt") || n.starts_with("_ZSt") || n.starts_with("_ZZ"))) {
        f.removeFnAttr(llvm::Attribute::NoInline);
        f.removeFnAttr(llvm::Attribute::OptimizeNone);
        f.addFnAttr(llvm::Attribute::AlwaysInline);
      }
    std::error_code ec;
    llvm::raw_fd_ostream os(marked, ec);
    if (ec) fatal("cannot write a temporary file");
    m->print(os, nullptr);
  }
  runTool("opt", {std::string("-passes=always-inline,") + (inlining ? "function(sroa),cgscc(inline)," : "") +
                      "function(sroa,instsimplify,mem2reg)",
                  "-S", "-o", ll, marked});

  auto llmod = llvm::parseIRFile(ll, diag, llctx);
  if (!llmod) fatal("cannot read LLVM IR: " + diag.getMessage().str());
  if (e == "llvm") {
    llmod->print(llvm::outs(), nullptr);
    return 0;
  }

  // LLVM IR -> MLIR: phis become block arguments.
  mlir::DialectRegistry reg;
  mlir::registerAllFromLLVMIRTranslations(reg);
  mlir::MLIRContext ctx(reg);
  ctx.loadDialect<mlir::DLTIDialect, mlir::LLVM::LLVMDialect>();
  auto module = mlir::translateLLVMIRToModule(std::move(llmod), &ctx);
  if (!module) fatal("cannot import LLVM IR into MLIR");
  if (e == "mlir") {
    module->print(llvm::outs());
    return 0;
  }

  // Report problems as file:line, without MLIR's full location.
  ctx.getDiagEngine().registerHandler([](mlir::Diagnostic &d) {
    std::string at;
    d.getLocation()->walk([&](mlir::Location l) {
      if (auto f = mlir::dyn_cast<mlir::FileLineColLoc>(l); f && f.getLine())
        at = f.getFilename().str() + ":" + std::to_string(f.getLine()) + ": ";
      return at.empty() ? mlir::WalkResult::advance() : mlir::WalkResult::interrupt();
    });
    std::cerr << at << "error: " << d.str() << "\n";
    return mlir::success();
  });

  // Local objects become values and arrays become trees, with their own phis.
  ctx.allowUnregisteredDialects();
  floatsToBits(*module);
  prepareModule(*module, fn);
  if (e == "trees") {
    module->print(llvm::outs());
    return 0;
  }

  Program prog = lowerModule(*module, fn);
  if (e == "closed") return print(prog, std::cout), 0;
  mergeBlocks(prog);
  linearize(prog);
  if (e == "linear") print(prog, std::cout);
  verifyLinear(prog);
  if (e == "linear") return 0;
  Book book = buildNets(prog);
  if (e == "net") return print(book, std::cout), 0;

  if (progArgs.size() != prog.argWidths.size())
    fatal("'" + fn + "' takes " + std::to_string(prog.argWidths.size()) + " arguments, got " +
          std::to_string(progArgs.size()));
  std::vector<int64_t> args;
  for (size_t i = 0; i < progArgs.size(); i++) {
    llvm::StringRef s = progArgs[i];
    if (prog.argFloats[i]) {
      char *end;
      double v = std::strtod(progArgs[i].c_str(), &end);
      if (s.empty() || *end) fatal("'" + progArgs[i] + "' is not a number");
      args.push_back(prog.argWidths[i] == 64 ? std::bit_cast<int64_t>(v)
                                             : std::bit_cast<int32_t>(std::strtof(progArgs[i].c_str(), nullptr)));
      continue;
    }
    int64_t sv;
    uint64_t uv;
    if (!s.getAsInteger(0, sv)) uv = (uint64_t)sv;
    else if (s.getAsInteger(0, uv)) fatal("'" + progArgs[i] + "' is not a 64-bit integer");
    if (prog.argWidths[i] == 1) uv = uv != 0; // bool: any nonzero value is true, as in C++
    args.push_back(canon(uv, prog.argWidths[i]));
  }

  Stats st;
  for (auto &t : temps) llvm::sys::fs::remove(t); // threads may stop the program without atexit
  temps.clear();
  bool forceParallel = std::getenv("INETCC_PARALLEL"); // to compare the two on one thread
  auto t0 = std::chrono::steady_clock::now();
  if (threads < 1 || threads > 256) fatal("--cores must be between 1 and 256");
  int64_t r = threads == 1 && !forceParallel ? run(book, args, maxNodes, st) : runParallel(book, args, maxNodes, threads, st);
  double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  if (prog.retWidth == 1) r &= 1;
  if (prog.retFloat) { // enough digits to tell any two numbers apart
    if (prog.retWidth == 64) std::printf("%.17g\n", std::bit_cast<double>(r));
    else std::printf("%.9g\n", std::bit_cast<float>((int32_t)r));
    std::fflush(stdout);
  } else if (prog.retWidth) std::cout << r << "\n";
  if (stats)
    std::cerr << "interactions " << st.total() << " (expand " << st.expand << ", dup "
              << st.dup << ", erase " << st.erase << ", op " << st.op << ", switch " << st.swi << ", tree " << st.tree << ")\npeak nodes "
              << st.peakNodes << ", peak stack " << st.peakStack << "\ntime " << sec << " s, "
              << st.total() / sec / 1e6 << " M interactions/s\n";
}

//===- CuratedPipeline.cpp - Curated -O3 cleanup configuration -----------===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25). See CuratedPipeline.h.
//
//===----------------------------------------------------------------------===//

#include "CuratedPipeline.h"

#include <sstream>

namespace loom::middleend {

const std::vector<CuratedPassEntry> &CuratedPipelineConfig::entries() {
  // Clang/LLVM 23.1.5 curated -O3 cleanup (architecture §5.1).
  // Order matters: mem2reg/SROA first to eliminate allocas and raw-pointer
  // temporaries (including range_for __begin/__end iterators), then GVN/
  // instcombine for scalar cleanup, then inlining, then DCE/simplifycfg.
  static const std::vector<CuratedPassEntry> Entries = {
      // --- Scalar/aggregate cleanup: RETAINED ---
      {"mem2reg", true,
       "Promote allocas to SSA registers; eliminates raw-pointer "
       "temporaries including range_for __begin/__end iterator allocas."},
      {"sroa", true,
       "Scalar replacement of aggregates; computes field-level read sets "
       "before LinearizeSSA (architecture §5.4)."},
      {"argpromotion", true,
       "Argument promotion: transform pointer arguments into value "
       "arguments where the pointee is only loaded/stored (supports "
       "RefToWirePair by eliminating reference parameters that survive "
       "as pointers after mem2reg)."},
      {"instcombine", true,
       "Canonicalize scalar operations; folds constants and redundant "
       "casts. Runs before contract check so legalized forms are visible."},
      {"gvn", true,
       "Global value numbering; removes redundant scalar computations."},
      {"simplifycfg", true,
       "CFG canonicalization. GUARDED: must preserve reducibility and "
       "guarded evaluation; AllowedIRCheck re-verifies post-cleanup "
       "(architecture §5.1, §5.8)."},
      {"early-cse", true,
       "Common subexpression elimination on scalars."},
      {"reassociate", true,
       "Reassociation for scalar arithmetic where C++ semantics permit."},
      {"dce", true,
       "Dead code elimination; removes dead undef/poison before contract "
       "check (architecture §5.2)."},
      {"dse", true,
       "Dead store elimination."},
      {"always-inline", true,
       "Aggressive inlining of always-inline functions; exposes scalar "
       "bodies for cleanup."},
      {"inline", true,
       "Cost-based inlining; removes call overhead and reference "
       "boundaries where profitable. Original T& interfaces are preserved "
       "in the side table regardless (architecture §4.2)."},
      {"sroa", true,
       "Second SROA pass after inlining exposes new aggregate temporaries."},
      {"mem2reg", true,
       "Second mem2reg after inlining/SROA."},
      {"instcombine", true,
       "Second instcombine after inlining."},
      {"gvn", true,
       "Second GVN after inlining."},
      {"simplifycfg", true,
       "Final CFG canonicalization. GUARDED as above."},
      {"dce", true,
       "Final dead code elimination."},
      {"adce", true,
       "Aggressive DCE; removes dead side-effect-free computations."},

      // --- Vectorization: DISABLED (kickoff invariant 1) ---
      {"loop-vectorize", false,
       "DISABLED: cannot leak <N x T> vector types into net-lowered code "
       "(architecture §5.1, §5.2 vectors row)."},
      {"slp-vectorize", false,
       "DISABLED: same reason as loop-vectorize."},
      {"loop-idiom", false,
       "DISABLED: LoopIdiomRecognize can introduce llvm.memcpy/llvm.memset "
       "which are rejected by the post-cleanup contract (architecture "
       "§5.1, §5.2 memory row)."},

      // --- Speculation / hoisting: GUARDED ---
      {"licm", false,
       "DISABLED by default: loop-invariant code motion can hoist "
       "potentially trapping or diverging computation across guards "
       "(architecture §5.8). AllowedIRCheck rejects any residual hoisting."},
      {"jump-threading", false,
       "DISABLED by default: can duplicate blocks and obscure guard "
       "structure. simplifycfg covers the safe subset of CFG cleanup."},
      {"speculative-execution", false,
       "DISABLED: must not convert guarded branches into eager select or "
       "hoist effectful computation (spec §6.8, architecture §5.8)."},
  };
  return Entries;
}

std::string CuratedPipelineConfig::pipelineString() {
  // Build a PassBuilder pipeline string from the enabled entries.
  // LLVM 23.1.5 pass nesting (verified against PassBuilder::parsePassPipeline):
  //   - always-inline: MODULE-level pass
  //   - inline:        CGSCC-level pass (cgscc(inline))
  //   - mem2reg/sroa/etc: FUNCTION-level passes (function(...))
  // Disabled entries are omitted. The full structure is:
  //   module( always-inline,
  //           function(<cleanup passes>),
  //           cgscc(inline),
  //           function(<post-inline cleanup passes>) )
  std::ostringstream OS;
  OS << "module(";

  // Module-level passes.
  bool FirstMod = true;
  for (const CuratedPassEntry &E : entries()) {
    if (!E.Enabled || E.PassName != "always-inline")
      continue;
    if (!FirstMod)
      OS << ",";
    OS << E.PassName;
    FirstMod = false;
  }

  // Pre-inline function-level cleanup.
  OS << ",function(";
  bool First = true;
  for (const CuratedPassEntry &E : entries()) {
    if (!E.Enabled || E.PassName == "always-inline" || E.PassName == "inline" ||
        E.PassName == "argpromotion")
      continue;
    // Post-inline passes (second sroa/mem2reg/instcombine/gvn/simplifycfg/
    // dce/adce) go in the post-inline block below. We distinguish by
    // position: entries after "inline" in the list are post-inline.
    if (First)
      First = false;
    else
      OS << ",";
    OS << E.PassName;
    // Stop pre-inline block at the inline entry.
    if (E.PassName == "dse")
      break;
  }
  OS << ")";

  // CGSCC-level passes: argpromotion (pointer arg -> value arg) + inlining.
  OS << ",cgscc(argpromotion,inline)";

  // Post-inline function-level cleanup.
  OS << ",function(";
  First = true;
  bool PostInline = false;
  for (const CuratedPassEntry &E : entries()) {
    if (E.PassName == "inline") {
      PostInline = true;
      continue;
    }
    if (!PostInline || !E.Enabled)
      continue;
    if (E.PassName == "always-inline" || E.PassName == "argpromotion")
      continue;
    if (First)
      First = false;
    else
      OS << ",";
    OS << E.PassName;
  }
  OS << "))";
  return OS.str();
}

std::string CuratedPipelineConfig::auditRecord() {
  std::ostringstream OS;
  OS << "Loom curated -O3 cleanup configuration (Clang/LLVM 23.1.5)\n";
  OS << "Ticket T-401, 2026-12-25. Architecture §5.1.\n";
  OS << "PD-1: pure interaction nets only; no outlining, no native regions.\n\n";
  for (const CuratedPassEntry &E : entries()) {
    OS << (E.Enabled ? "  [ENABLED]  " : "  [DISABLED] ") << E.PassName << "\n";
    OS << "             " << E.Rationale << "\n";
  }
  OS << "\nPipeline string: " << pipelineString() << "\n";
  return OS.str();
}

} // namespace loom::middleend

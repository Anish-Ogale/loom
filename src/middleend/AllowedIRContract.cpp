//===- AllowedIRContract.cpp - Post-cleanup allowed LLVM IR contract -----===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25). See AllowedIRContract.h.
//
//===----------------------------------------------------------------------===//

#include "AllowedIRContract.h"

#include <sstream>

namespace loom::middleend {

const std::vector<AllowedIRRule> &AllowedIRContract::rules() {
  static const std::vector<AllowedIRRule> Rules = {
      // --- Scalar types (architecture §5.2, scalar-mapping.md §2) ---
      {"AIR-SCALAR-001", "scalar-types",
       "Only approved scalar widths allowed: bool (n32 0/1), i8/u8/i16/u16/"
       "i32/u32 (n32 storage), f32, f64 (boxed).", false},
      {"AIR-SCALAR-002", "scalar-types",
       "Reject u64/i64 as native scalars (LOOM-SCALAR-001).", true},
      {"AIR-SCALAR-003", "scalar-types",
       "Reject i128, __int128, long double.", true},
      {"AIR-SCALAR-004", "scalar-types",
       "Reject odd integer widths (e.g. i33) unless an explicit "
       "semantics-preserving legalization to an approved width has already "
       "occurred; implicit truncation is forbidden.", true},
      {"AIR-SCALAR-005", "scalar-types",
       "i8/u8/i16/u16 operations must preserve exact widening, masking, and "
       "sign-extension semantics (scalar-mapping.md §4); i32 arithmetic "
       "wraps mod 2^32.", false},

      // --- i1 and packing ---
      {"AIR-I1-001", "i1-packing",
       "i1 is not a general net scalar; allowed only as a control-flow "
       "condition and must be legalized to n32 0/1 (Bool) before net IR "
       "construction.", false},
      {"AIR-I1-002", "i1-packing",
       "Reject packed i1 vectors, aggregates, and implicit bit packing "
       "without an explicit legalization rule.", true},

      // --- Vectors ---
      {"AIR-VEC-001", "vectors",
       "Reject all net-resident vector types (<N x T>). Loop/SLP "
       "vectorization is disabled in the curated pipeline.", true},

      // --- Memory and pointers ---
      {"AIR-MEM-001", "memory",
       "Reject llvm.memcpy, llvm.memset, and all raw-pointer memory "
       "intrinsics in net-lowered IR.", true},
      {"AIR-MEM-002", "memory",
       "Approved aggregate operations must be scalarized (SROA) or "
       "explicitly lowered before the contract check; no raw-pointer "
       "fallback is permitted.", false},
      {"AIR-MEM-003", "memory",
       "range_for raw-pointer __begin/__end iterators must be eliminated by "
       "curated cleanup (mem2reg/SROA/inlining). Any residual raw pointer, "
       "getelementptr on pointers, or pointer-typed SSA value is rejected "
       "with a clean source-located diagnostic — no general raw-pointer "
       "loophole (kickoff invariant 3).", true},
      {"AIR-MEM-004", "memory",
       "Reject all pointer-typed values (ptr) in net-lowered IR after "
       "cleanup. The only approved 'pointer-like' construct is "
       "std::unique_ptr<T> which lowers to owned net structure, not a raw "
       "pointer.", true},

      // --- CFG shape ---
      {"AIR-CFG-001", "cfg",
       "Every net-lowered function must have a reducible CFG. Irreducible "
       "CFGs are rejected before net lowering.", true},
      {"AIR-CFG-002", "cfg",
       "Cleanup must not hoist potentially trapping, diverging, or "
       "effectful computation across a guard (architecture §5.8).", true},

      // --- undef / poison / freeze ---
      {"AIR-UNDEF-001", "undef-poison",
       "Reject live net-resident undef values.", true},
      {"AIR-UNDEF-002", "undef-poison",
       "Reject live net-resident poison values.", true},
      {"AIR-UNDEF-003", "undef-poison",
       "Reject freeze unless an approved legalization eliminates it while "
       "preserving defined C++20 behavior.", true},
      {"AIR-UNDEF-004", "undef-poison",
       "Dead code containing undef/poison/freeze must be removed (DCE/ADCE) "
       "before verification.", false},

      // --- select / guarded evaluation ---
      {"AIR-SELECT-001", "select",
       "select is allowed ONLY when the condition and both operands are "
       "pure, non-trapping, and guaranteed-terminating, with no effect "
       "tokens or potentially divergent computation (kickoff invariant 4).",
       false},
      {"AIR-SELECT-002", "select",
       "Forbid folding potentially diverging (recursive), trapping "
       "(div/rem), or effect-bearing arms into eager select.", true},
      {"AIR-SELECT-003", "select",
       "Forbid hoisting potentially trapping/diverging/effectful "
       "computation across branch guards. && and || right-hand operands "
       "must remain guarded (spec §6.8, architecture §5.8).", true},

      // --- Calls and effects ---
      {"AIR-CALL-001", "calls-effects",
       "Only approved pure operations and explicit effect operations "
       "(inet::io_* intrinsics) are allowed. Unknown calls are rejected.",
       true},
      {"AIR-CALL-002", "calls-effects",
       "Reject speculative side effects and unevaluated-arm effects.", true},

      // --- IoToken preservation (kickoff invariant 5) ---
      {"AIR-IOTOK-001", "iotoken",
       "inet::IoToken (opaque uint32 payload) must survive curated cleanup "
       "as a real SSA value in signatures and calls.", false},
      {"AIR-IOTOK-002", "iotoken",
       "IoToken is non-duplicable: reject any δ/@inet.dup on an IoToken "
       "wire.", true},
      {"AIR-IOTOK-003", "iotoken",
       "IoToken is non-erasable: reject any ε/@inet.erase on an IoToken "
       "wire. Zero-use IoToken is a diagnostic, not an erase.", true},
      {"AIR-IOTOK-004", "iotoken",
       "IoToken is strictly ordered: no reordering, CSE, dead-call "
       "elimination, or hoisting of io_* calls across calls or branches.",
       true},

      // --- Single IO root (kickoff Lane A, deferred from Phase 1 T-304) ---
      {"AIR-IOROOT-001", "io-root",
       "Dynamic single-IO-root check: reject programs where more than one "
       "dynamic io_start() root can execute across the entry path/call "
       "graph, including helper-function fan-out, conditional double starts "
       "across calls, and recursive/re-entrant io_start() paths (spec "
       "§6.3 item 3; mandatory Phase 2 check deferred from T-304).", true},
  };
  return Rules;
}

std::vector<AllowedIRRule>
AllowedIRContract::rulesForCategory(const std::string &Category) {
  std::vector<AllowedIRRule> Out;
  for (const AllowedIRRule &R : rules())
    if (R.Category == Category)
      Out.push_back(R);
  return Out;
}

std::string AllowedIRContract::auditRecord() {
  std::ostringstream OS;
  OS << "Loom allowed post-cleanup LLVM IR contract (architecture §5.2)\n";
  OS << "Ticket T-401, 2026-12-25. PD-1: all IR is net-lowered; no exemptions.\n\n";
  std::string LastCat;
  for (const AllowedIRRule &R : rules()) {
    if (R.Category != LastCat) {
      OS << "[" << R.Category << "]\n";
      LastCat = R.Category;
    }
    OS << "  " << R.RuleId << " " << (R.IsProhibition ? "REJECT" : "REQUIRE")
       << ": " << R.Description << "\n";
  }
  return OS.str();
}

} // namespace loom::middleend

// Loom Phase 3 differential test: unordered fcmp De Morgan chains
// (Stage A closeout 2026-12-28, feasibility map item 8a — these predicates
// were previously clean-rejected as LOOM-MID-072). C++ `!=` lowers to fcmp
// une, negated comparisons (!(a < b) etc.) lower to uge/ugt/ule/ult after
// instcombine, `x == x` folds to fcmp ord, and its negation to fcmp uno —
// so ULT/ULE/UGT/UGE/UNE/UNO/ORD all fire from this one source file (verified
// in the post-cleanup IR census recorded in the Stage A evidence addendum).
// Loom lowers each as an exact De Morgan chain over the ordered vi:f64:*
// primitives (ULT=¬OGE, ULE=¬OGT, UGT=¬OLE, UGE=¬OLT, UNE=¬OEQ,
// UNO=¬(OLE∨OGE), ORD=OLE∨OGE). The ONE/UEQ chains are implemented in the
// same lowering but are unreachable from C++ source post-cleanup (no C++
// operator produces fcmp one/ueq); they are validated by the hand-crafted-.ll
// probe recorded in the Stage A evidence addendum, same honesty class as the
// narrow sdiv/srem note in signed_narrow.cpp.
//
// NaN is produced at runtime as z/z with entry arg z=0.0 (IEEE 0/0=NaN;
// the pinned vi:f64:div is plain a/b and native clang++ -O3
// -ffp-contract=off agrees), so the NaN semantics of every chain are
// differentially validated byte-for-byte. Straight-line subset only.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(double z, double w, double a, double b) {
  inet::IoToken io = inet::io_start();
  double nanv = z / z; // NaN (z == 0.0)
  double onev = w / w; // 1.0 (w == 2.0)
  // fcmp une (C++ !=): true whenever either operand is NaN.
  bool v0 = nanv != a;  // une(NaN, 1.5)   = true
  bool v1 = onev != a;  // une(1.0, 1.5)   = true
  bool v2 = a != b;     // une(1.5, -2.0)  = true
  bool v3 = !(nanv == nanv); // ¬(oeq(NaN,NaN)) → une chain: true
  // Negated comparisons → unordered predicates (instcombine canonicalizes
  // !(fcmp olt) to fcmp uge, etc.).
  bool v4 = !(nanv < a);   // uge(NaN, 1.5)  = ¬OLT = true
  bool v5 = !(nanv <= a);  // ugt(NaN, 1.5)  = ¬OLE = true
  bool v6 = !(nanv > a);   // ule(NaN, 1.5)  = ¬OGT = true
  bool v7 = !(nanv >= a);  // ult(NaN, 1.5)  = ¬OGE = true
  bool v8 = !(onev < a);   // uge(1.0, 1.5)  = ¬OLT = false
  bool v9 = !(onev >= a);  // ult(1.0, 1.5)  = ¬OGE = true
  bool v10 = !(a < b);     // uge(1.5, -2.0) = ¬OLT = true
  bool v11 = !(a >= b);    // ult(1.5, -2.0) = ¬OGE = false
  // Ordered controls (pre-existing direct lowering).
  bool v12 = nanv == nanv; // oeq(NaN, NaN) = false
  bool v13 = onev < a;     // olt(1.0, 1.5) = true
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v2));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v3));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v4));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v5));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v6));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v7));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v9));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v10));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v11));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v12));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v13));
  inet::io_finish(std::move(io));
}

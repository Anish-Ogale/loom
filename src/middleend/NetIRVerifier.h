//===- NetIRVerifier.h - Independent linear net IR verifier ----*- C++ -*-===//
//
// Loom Phase 2, ticket T-404 (Lane C, 2026-12-25).
//
// Standalone verifier for the Linear Net IR, cleanly decoupled from
// LinearizeSSA (must NOT share lowering logic with the pass it audits).
// Operates on the serialized "loom-net-ir v1" text — it parses the text
// independently and verifies every invariant from
// docs/01_ARCHITECTURE.md sections 5.2, 5.6, 5.8, and 6:
//
//   - Exact use-count-1 linearity on every wire (architecture §6.1, §6.3)
//   - Zero leaked/dangling wires (every wire connects exactly two ports)
//   - Balanced δ trees (architecture §5.5: ceil(n/2)/floor(n/2) splits)
//   - No δ/ε on linear-only or IoToken wires (spec §4.2.5, §4.2.6)
//   - Allowed opcodes and scalar widths only (architecture §5.2)
//   - Zero raw-pointer intrinsics (AIR-MEM-001/003/004)
//   - Safe select guards (architecture §5.8, kickoff invariant 4)
//   - Single-IO-root consistency (spec §6.3 item 3)
//   - Deterministic canonical serialization (architecture §9)
//   - Every exclusive reference has one input and one defined output per
//     normal return (architecture §5.3, §5.6)
//
// Rejects malformed/corrupted net IR with crisp diagnostic errors and
// non-zero exit codes (never crashing, never emitting partial success
// output — spec §8.2).
//
// PD-1: pure interaction nets only.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_NETIRVERIFIER_H
#define LOOM_MIDDLEEND_NETIRVERIFIER_H

#include "NetIR.h"

#include <string>
#include <vector>

namespace loom::middleend {

/// One verification diagnostic.
struct VerifierDiagnostic {
  std::string Code;    ///< e.g. "LOOM-VER-001"
  std::string Message; ///< human-readable explanation
  std::string Context; ///< e.g. function name, node id

  std::string str() const;
};

/// Result of verifying a NetModule.
struct VerifierResult {
  bool Valid = false;
  std::vector<VerifierDiagnostic> Diags;

  bool hasErrors() const {
    return !Diags.empty();
  }
};

/// Verifies a parsed NetModule against every Linear Net IR invariant.
/// Returns a VerifierResult; Valid=true only when zero diagnostics.
VerifierResult verifyNetModule(const NetModule &M);

/// Convenience: parse + verify a "loom-net-ir v1" text. Returns Valid=true
/// only when both parsing and verification succeed.
VerifierResult verifyNetIRText(std::string_view Text);

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_NETIRVERIFIER_H

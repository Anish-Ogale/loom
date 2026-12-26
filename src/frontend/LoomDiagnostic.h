//===- LoomDiagnostic.h - Stable Loom diagnostic emission -------*- C++ -*-===//
//
// Loom Phase 1. Shared diagnostic-emission utility for ALL frontend
// checkers (src/frontend/ subset/, effects/, opaque/, alias/, ownership/).
// Hoisted from src/frontend/ownership/ to the shared src/frontend/ location
// by consolidated ticket T-301a (2026-12-25), per the header's own
// PROVISIONAL HOME note and the STATE.md coordination item.
//
// Spec contract (docs/00_LANGUAGE_SPEC.md section 8.1):
//   "Every rejection MUST include a stable machine-readable diagnostic code,
//    primary source location, and a concise explanation. Relevant secondary
//    locations SHOULD identify both sides of an alias or ownership conflict."
//
// Emission shape produced by this header:
//
//   error: [LOOM-<MODULE>-<NNN>] <concise explanation>   <- primary location
//   note:  [LOOM-<MODULE>-<NNN>] <secondary explanation> <- secondary location
//
// The bracketed code is embedded in the message text so that it is stable,
// human-readable, and machine-greppable without requiring Diagnostic.td
// registration. The consolidated Phase 1 diagnostic-catalog ticket (which
// owns the serialized docs/00_LANGUAGE_SPEC.md section 8.3 catalog) may later
// hoist these codes into a central registry; the code strings themselves are
// the stable contract and MUST NOT be renumbered once tests reference them.
//
// HOME: this header lives in the shared src/frontend/ directory since
// consolidated ticket T-301a (2026-12-25); all lanes include it from there.
//
// PD-1 note: pure interaction nets only. Nothing in this header relates to
// native-code regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_LOOMDIAGNOSTIC_H
#define LOOM_FRONTEND_LOOMDIAGNOSTIC_H

#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/SourceLocation.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"

#include <string>

namespace loom {

/// Returns the custom diagnostic ID for Loom errors. The format string is
/// simply "%0": the full "[CODE] message" text is passed as the single
/// argument, which keeps the machine-readable code in a fixed position.
inline unsigned loomErrorDiagID(clang::DiagnosticsEngine &Diags) {
  return Diags.getCustomDiagID(clang::DiagnosticsEngine::Error, "%0");
}

/// Returns the custom diagnostic ID for Loom secondary-location notes.
inline unsigned loomNoteDiagID(clang::DiagnosticsEngine &Diags) {
  return Diags.getCustomDiagID(clang::DiagnosticsEngine::Note, "%0");
}

/// Emits a Loom error diagnostic at the primary source location.
///
/// \param Code    Stable machine-readable code, e.g. "LOOM-OWN-001".
/// \param Message Concise human-readable explanation (without the code).
inline void emitLoomError(clang::DiagnosticsEngine &Diags,
                          clang::SourceLocation PrimaryLoc,
                          llvm::StringRef Code, const llvm::Twine &Message) {
  std::string Text = ("[" + Code + "] " + Message).str();
  Diags.Report(PrimaryLoc, loomErrorDiagID(Diags)) << Text;
}

/// Emits a Loom note diagnostic at a secondary source location. Secondary
/// notes carry the SAME code as the primary error so machine consumers can
/// group both sides of an alias/ownership conflict under one code.
inline void emitLoomNote(clang::DiagnosticsEngine &Diags,
                         clang::SourceLocation SecondaryLoc,
                         llvm::StringRef Code, const llvm::Twine &Message) {
  std::string Text = ("[" + Code + "] " + Message).str();
  Diags.Report(SecondaryLoc, loomNoteDiagID(Diags)) << Text;
}

} // namespace loom

#endif // LOOM_FRONTEND_LOOMDIAGNOSTIC_H

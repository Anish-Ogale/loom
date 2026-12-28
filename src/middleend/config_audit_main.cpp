//===- config_audit_main.cpp - Middle-end configuration audit printer ----===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
// Prints the curated pipeline configuration and allowed-IR contract audit
// records to stdout. Used by ctest (exit 0 = configuration is well-formed)
// and by the verifier to capture the audit text into artifacts/phase-2/.
//
//===----------------------------------------------------------------------===//

#include "AllowedIRContract.h"
#include "CuratedPipeline.h"

#include <iostream>

int main() {
  std::cout << loom::middleend::CuratedPipelineConfig::auditRecord() << "\n";
  std::cout << loom::middleend::AllowedIRContract::auditRecord() << "\n";
  return 0;
}

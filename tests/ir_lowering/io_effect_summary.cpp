// Loom positive conformance test: effectful summaries propagate bottom-up through callers
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §6.2 (purity computed from body and callee summaries; missing summaries are not proof of purity); 00_LANGUAGE_SPEC.md §6.3 (I/O through approved intrinsics is an observable effect)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §6.2: purity is computed bottom-up from function bodies and callee
// summaries. A function performing I/O through approved intrinsics is
// effectful, and so is every caller. ACCEPT assertion: zero Loom diagnostics;
// the summary obligation (effectful, not pure) is verified via the Phase 1
// exit criteria, not by a source-level assertion.
int effectful_callee() {
  inet::IoToken io = inet::io_start();
  io = inet::io_print_char(std::move(io), 65);
  inet::io_finish(std::move(io));
  return 0;
}

int effectful_caller() {
  return effectful_callee() + 1;  // caller inherits the effectful summary
}

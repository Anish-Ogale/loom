// Loom frontend positive test: unevaluated io_start() mentions create no
// effect token and are not counted by the single entry-token rule
// Ticket T-304 (Phase 1 closeout, 2026-12-25; regression test for the
// closeout Watchdog re-audit finding 1). Derived from
// docs/00_LANGUAGE_SPEC.md §6.3 item 3 (single entry-token rule: at most one
// EVALUATED io_start() call per function body; unevaluated mentions — noexcept
// operator, decltype, sizeof/alignof operands, requires-expressions — create
// no token and are not counted; violations are LOOM-EFF-005).
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd.
#include <utility>
#include <inet/intrinsics.hpp>

int io_start_unevaluated_demo() {
  bool nx = noexcept(inet::io_start());       // unevaluated operand: no token
  using Tok = decltype(inet::io_start());     // unevaluated operand: no token
  unsigned sz = sizeof(inet::io_start());     // unevaluated operand: no token
  bool rq = requires { inet::io_start(); };   // requires-expression: no token
  (void)nx; (void)sz; (void)rq;
  inet::IoToken io = inet::io_start();        // the single EVALUATED entry token
  io = inet::io_print_char(std::move(io), 65);
  inet::io_finish(std::move(io));
  return 0;
}

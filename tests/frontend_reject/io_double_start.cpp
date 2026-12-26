// Loom frontend test: double io_start (two independent effect-token chains)
// Ticket T-303 (authored), T-304 (implemented, 2026-12-25). Spec reference:
// docs/00_LANGUAGE_SPEC.md §6.3 (I/O uses an explicit linear effect token so
// ordering is represented in the net; single entry-token rule).
// Status: PROPOSED (2026-12-25). Closeout T-304 implemented the single
// entry-token rule in the effects lane: a second inet::io_start() call in
// the same function body is diagnosed LOOM-EFF-005 (executed-verified at
// 15:21). Dynamic single-IO-root enforcement across function calls remains
// deferred to Phase 2/3 verification (see manifest.json notes).
#include <utility>
#include <inet/intrinsics.hpp>

void f() {
  inet::IoToken a = inet::io_start();
  inet::IoToken b = inet::io_start();  // second independent chain
  a = inet::io_print_char(std::move(a), 65);
  b = inet::io_print_char(std::move(b), 66);
  inet::io_finish(std::move(a));
  inet::io_finish(std::move(b));
}

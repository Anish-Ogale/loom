// Loom frontend rejection test: io_start() inside a loop body
// Ticket T-304 (Phase 1 closeout, 2026-12-25). Derived from
// docs/00_LANGUAGE_SPEC.md §6.3 (observable I/O only through approved
// intrinsics; the explicit linear effect token puts ordering in the net —
// a single entry token per effect chain).
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// An io_start() call inside a loop body creates a FRESH entry token on
// every iteration, i.e. unbounded independent effect chains; the effects
// lane diagnoses LOOM-EFF-005 (single entry-token rule, closeout T-304).
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative).
#include <utility>
#include <inet/intrinsics.hpp>

void f() {
  for (int i = 0; i < 3; ++i) {
    inet::IoToken t = inet::io_start(); // @expect LOOM-EFF-005 primary 17:23
    inet::io_finish(std::move(t));
  }
}

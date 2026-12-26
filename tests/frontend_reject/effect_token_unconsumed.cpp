// Loom frontend rejection test: unconsumed effect token at scope exit
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative). See README.md
// for the proposed diagnostic code catalog and runner requirements.
// Spec: 00_LANGUAGE_SPEC.md §4.2.6 (an effect token MUST be consumed by an approved intrinsic or returned under its contract; MUST NOT be connected to ε); include/inet/intrinsics.hpp (io_finish is the approved program-end consumer)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §4.2.6: an effect token MUST be consumed by an approved intrinsic or
// returned under its contract; it MUST NOT be connected to ε. The canonical
// chain is left unfinished: the final token reaches scope exit unconsumed
// (missing inet::io_finish).
void f() {  // @expect LOOM-OWN-003 primary 16:10
  inet::IoToken io = inet::io_start();  // @expect LOOM-OWN-003 secondary 17:3
  io = inet::io_print_char(std::move(io), 65);  // canonical pattern; io reinitialized before any read
  // missing: inet::io_finish(std::move(io));
}

// Loom positive conformance test: explicit I/O ordering via the linear effect-token chain
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §6.3 (observable I/O only through approved intrinsics; explicit linear effect token puts ordering in the net); 00_LANGUAGE_SPEC.md §4.2.6 (token consumed by approved intrinsics); include/inet/intrinsics.hpp (ownership and ordering contract)
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

// Explicit I/O ordering (spec §6.3): observable effects are totally ordered
// by the linear effect-token chain, so ordering is represented in the net
// rather than left to thread scheduling. Canonical native pattern
// (include/inet/intrinsics.hpp):
//   io = inet::io_print_char(std::move(io), ...);
// Each operation consumes its input token and produces the next one.
int io_ordering_demo() {
  inet::IoToken io = inet::io_start();           // entry token (call exactly once)
  io = inet::io_print_char(std::move(io), 72);    // 'H'
  io = inet::io_print_char(std::move(io), 105);   // 'i'
  io = inet::io_print_byte(std::move(io), 33);    // '!'
  io = inet::io_flush(std::move(io));
  inet::io_finish(std::move(io));                 // approved program-end consumer
  return 0;
}

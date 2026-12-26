// Loom positive conformance test: I/O read operations with exclusive reference out-parameters
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §5.1 (exclusive T& is an (in, out) wire pair); include/inet/intrinsics.hpp (read ops return the value through an exclusive out-parameter)
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

// Read operations return the value through an EXCLUSIVE reference
// out-parameter (spec §5.1: an (in, out) wire pair), keeping the token
// itself out of aggregate returns (include/inet/intrinsics.hpp contract).
int io_read_demo() {
  inet::IoToken io = inet::io_start();
  std::uint32_t out = 0;
  io = inet::io_read_byte(std::move(io), out);  // EOF -> 0xFFFFFFFF sentinel
  bool first_eof = (out == 0xFFFFFFFFu);
  io = inet::io_read_char(std::move(io), out);  // EOF -> 0xFFFFFFFF, malformed UTF-8 -> 0xFFFD
  inet::io_finish(std::move(io));
  return (first_eof ? 1 : 0) + static_cast<int>(out & 0xFFu);
}

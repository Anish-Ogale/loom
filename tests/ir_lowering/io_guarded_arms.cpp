// Loom positive conformance test: guarded evaluation of arms containing effect tokens
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation; unselected arms are not evaluated); 01_ARCHITECTURE.md §5.8 (an inactive arm containing an effect token must never be constructed or connected to an active evaluation path); 00_LANGUAGE_SPEC.md §4.1 (path-sensitive ownership)
#include <utility>
#include <inet/intrinsics.hpp>

// spec §6.8 / architecture §5.8: an inactive arm containing an effect token
// must NEVER be constructed or connected to an active evaluation path.
// These functions MUST be accepted; the effectful arm remains guarded, and
// path-sensitive ownership (spec §4.1) holds on every path.

int guarded_print(bool c) {
  inet::IoToken io = inet::io_start();
  if (c) {
    io = inet::io_print_char(std::move(io), 65);  // effect only on the taken arm
  }
  inet::io_finish(std::move(io));                  // every path consumes exactly once
  return c ? 1 : 0;
}

int guarded_ternary(bool c) {
  inet::IoToken io = inet::io_start();
  // Path-sensitive ownership (spec §4.1): exactly one arm evaluates, so the
  // token is consumed exactly once on every path. A static use counter would
  // false-positive here; the spec requires path-sensitive acceptance.
  io = c ? inet::io_print_char(std::move(io), 65)
         : inet::io_flush(std::move(io));
  inet::io_finish(std::move(io));
  return c ? 1 : 0;
}

int guarded_switch(int x) {
  inet::IoToken io = inet::io_start();
  switch (x) {
    case 0:
      io = inet::io_print_char(std::move(io), 65);
      break;
    default:
      io = inet::io_flush(std::move(io));
      break;
  }
  inet::io_finish(std::move(io));
  return x;
}

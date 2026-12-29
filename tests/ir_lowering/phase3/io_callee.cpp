// Loom Phase 3 differential test: IO-callee graft path (Stage B CORE-1,
// Watchdog round 1 finding 4 coverage). The entry performs NO direct IO; it
// calls an IO-bearing helper that owns the module's only io_start, so the
// call site must thread the implicit IO context through the graft's leading
// slot — with the decision source now being NetFunction::HasIO (the
// middle-end marking) instead of the deleted emitter-local fixpoint.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

static void emit_byte(std::uint32_t v) {
  inet::IoToken io = inet::io_start();
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v));
  inet::io_finish(std::move(io));
}

void phase3_entry(std::uint32_t x) {
  emit_byte(x + 5u);
}

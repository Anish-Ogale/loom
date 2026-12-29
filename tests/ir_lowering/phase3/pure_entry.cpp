// Loom Phase 3 differential test: fully pure module with a pure designated
// entry (Stage B CORE-1, Watchdog round 1 finding 2 coverage).
//
// The entry keeps the IO-root pair via the entry default (the pinned runner
// contract requires it — a no-pair pure entry panics at the pin). With no
// io_start and an untouched context the emitter emits the Watchdog F-7
// interface pass-through: a legitimate bare `fN = fM` link that the
// structural gate must NOT flag. The pure helpers also cover edge interface
// shapes: 0-param/0-return (eraser interface and graft) and 0-param/1-return
// (bare-wire interface and graft).
#include <cstdint>

static std::uint32_t helper0() { return 42u; }   // 0-param, 1-return pure
static void noop() {}                            // 0-param, 0-return pure
static std::uint32_t helper1(std::uint32_t a) { return a + 1u; }

std::uint32_t phase3_entry(std::uint32_t x) {
  noop();
  return helper0() + helper1(x);
}

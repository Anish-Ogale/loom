// Loom Phase 3 differential test: f64 ε (vi:f64:drop) coverage
// (Watchdog Stage A round 1 finding F-3 — the drop paths were implemented
// but never executed end-to-end). Two drop paths are exercised:
//  - a zero-use f64 parameter inside a noinline callee (in-function Erase
//    node -> ivm:ext:split[vi:f64:drop](ivm:eraser ivm:eraser));
//  - an f64 entry return value erased at the iv:main boundary (wrapper
//    drop path; the IVM has no return-value channel, LOOM-BE-064).
// The callee's call result is used, so the call (and the f64 argument)
// survives curated cleanup; the curated pipeline runs no dead-argument
// elimination, so the unused parameter reaches net construction.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

__attribute__((noinline)) std::int32_t pick(std::int32_t a, double unused) {
  return a; // 'unused' is a zero-use f64 param -> ε (vi:f64:drop) in pick
}

double phase3_entry(std::int32_t i, std::uint32_t u) {
  inet::IoToken io = inet::io_start();
  double d = static_cast<double>(i) * 1.5;
  std::int32_t p = pick(i, d); // d flows into pick's zero-use f64 param
  std::uint32_t v0 = static_cast<std::uint32_t>(p);
  std::uint32_t v1 = u;
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 8));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 16));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v0 >> 24));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1));
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(v1 >> 8));
  inet::io_finish(std::move(io));
  return d; // f64 entry return -> erased at iv:main via vi:f64:drop
}

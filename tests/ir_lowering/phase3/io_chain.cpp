// Loom Phase 3 differential test: explicit multi-step I/O ordering with
// computed values — print_char / print_byte / flush interleaved with
// arithmetic on params, verifying the IoToken chain order end-to-end on
// the pinned IVM against native stdout.
#include <cstdint>
#include <utility>
#include <inet/intrinsics.hpp>

void phase3_entry(std::uint32_t base, std::uint32_t step) {
  inet::IoToken io = inet::io_start();
  std::uint32_t c0 = base + 1u;
  std::uint32_t c1 = base + step;
  std::uint32_t c2 = c1 * 2u;
  io = inet::io_print_char(std::move(io), c0);          // computed char
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(c1));
  io = inet::io_flush(std::move(io));                   // mid-chain flush
  io = inet::io_print_char(std::move(io), c2 & 0x7Fu);  // masked char
  io = inet::io_print_byte(std::move(io), static_cast<std::uint8_t>(c0 + c2));
  io = inet::io_print_char(std::move(io), 10u);         // '\n'
  inet::io_finish(std::move(io));
}

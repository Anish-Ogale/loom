// Loom frontend positive test: range-based for over std::array
// Ticket T-303 (consolidated verification). Derived from
// docs/00_LANGUAGE_SPEC.md §6.4 (structured for loops allowed when all values
// conform). Executed 2026-12-25: all lanes emit zero Loom diagnostics on this
// input (the desugared iterator operations do not trip the subset rules on
// this host standard library); recorded as ACCEPT with that executed evidence.
#include <array>

int sum_array() {
  std::array<int, 4> a{1, 2, 3, 4};
  int total = 0;
  for (int x : a) {
    total += x;
  }
  return total;
}

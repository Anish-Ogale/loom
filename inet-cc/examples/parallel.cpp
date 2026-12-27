// Programs whose nets have independent parts. Try --cores=1 and --cores=8.
#include <vector>
#define NOINLINE __attribute__((noinline))

int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

NOINLINE std::vector<int> merge(const std::vector<int> &a, const std::vector<int> &b) {
  std::vector<int> r;
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) r.push_back(b[j] < a[i] ? b[j++] : a[i++]);
  while (i < a.size()) r.push_back(a[i++]);
  while (j < b.size()) r.push_back(b[j++]);
  return r;
}
// Sorts n pseudo-random numbers; the two halves do not depend on each other.
std::vector<int> sorted(unsigned seed, int n) {
  if (n == 1) return {(int)(seed * 2654435761u >> 12)};
  return merge(sorted(seed, n / 2), sorted(seed + n / 2, n - n / 2));
}
int mergeSort(int n) {
  std::vector<int> v = sorted(1, n);
  int wrong = 0;
  unsigned h = 0;
  for (int i = 0; i < n; i++) wrong += i && v[i] < v[i - 1], h = h * 31 + v[i];
  return wrong ? -1 : h % 1000000;
}

int inARow(int n) { // each step needs the one before: more cores cannot help
  unsigned x = 1;
  for (int i = 0; i < n; i++) x = x * 1664525 + 1013904223;
  return x >> 8;
}

// Blocks run as one step on registers. These programs mix that with values that are
// not there yet (results of calls), and check what must not be computed early.
#include <cstdint>
#include <vector>
#define NOINLINE __attribute__((noinline))

NOINLINE int64_t later(int64_t x) { return x; } // its result arrives after the caller's block has run
NOINLINE int twice(int x) { return 2 * x; }

// Several results from one block, some known at once and some not.
int64_t manyResults(int64_t n) { int64_t a = later(n), b = n * 3, c = a ^ b, d = b - 7, e = a * a, f = c & d; return a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f + (b << 3) + (d | 1); }
int64_t wideNumbers(int64_t n) { uint64_t a = 0x9e3779b97f4a7c15ull * n, b = later(a), c = ~a; for (int i = 0; i < 5; i++) a ^= b >> 7, b = later(b * 31 + c), c = a - b; return a ^ b ^ c; }
int64_t limits(int64_t n) { int64_t lo = INT64_MIN + n, hi = later(INT64_MAX - n); return (lo ^ hi) + (lo / 3) - (hi % 1000003) + (uint64_t(lo) >> 60) + (lo < hi) + (uint64_t(lo) < uint64_t(hi)); }
int narrowWidths(int n) { int8_t a = n * 77; uint8_t b = later(n * 99); int16_t c = a * b; uint16_t d = twice(c); bool e = d & 4; return a + b * 3 + c * 5 + d * 7 + e + (int8_t)(b << 1) + (uint8_t)(a >> 1); }

// The division must not run on the other way, whether the condition is known or not.
int guarded(int a, int b) { return b == 0 ? -1 : a / b + a % b; }
int guardedLater(int a, int b) { int c = later(b), d = later(a); if (c != 0 && d / c > 2) return d / c; return c ? d % c : -5; }
int guardedLoop(int n) { int s = 0; for (int i = -3; i <= n; i++) { int k = later(i); if (!k) continue; s += 1000 / k + 1000 / i; } return s; }
int guardedIndex(int i) { int a[4] = {5, 6, 7, 8}; int k = later(i); return k >= 0 && k < 4 ? a[k] : -1; }

// Arguments change places all at once.
int rotate(int n) { int a = 1, b = 2, c = 3, d = 4; while (n-- > 0) { int t = a; a = b; b = c; c = d; d = t; if (n % 3 == 0) { t = b; b = d; d = t; } } return a * 1000 + b * 100 + c * 10 + d; }
int rotateLater(int n) { int a = later(1), b = 2, c = later(3); while (n-- > 0) { int t = a; a = b + c; b = c; c = t; } return a * 100 + b * 10 + c; }
NOINLINE int nine(int a, int b, int c, int d, int e, int f, int g, int h, int i) { if (a <= 0) return b + 2 * c + 3 * d + 4 * e + 5 * f + 6 * g + 7 * h + 8 * i; return nine(a - 1, i, b, c, d, e, f, g, h) + (a == 3 ? twice(i) : 0); }
int manyArguments(int n) { return nine(n, 1, 2, 3, 4, 5, 6, 7, 8); }

int loopOverCalls(int n) { unsigned s = 0; for (int i = 0; i < n; i++) s = s * 31 + twice(i); return s >> 1; }
int unusedResults(int n) { int a[3] = {n, 1, 2}; twice(n); int k = twice(n + 1), u = later(k); (void)u; a[1] = twice(a[0]); return n > 2 ? 7 : a[1]; }
int nestedCalls(int n) { return n < 2 ? n + 1 : twice(nestedCalls(n - 1)) - nestedCalls(n - 2) + twice(n); }
int switchLater(int n) { int s = 0; for (int i = 0; i < n; i++) switch (later(i * 7) % 6) { case 0: s += 1; break; case 1: s *= 3; [[fallthrough]]; case 2: s -= 5; break; case 4: s ^= twice(i); break; default: s += i; } return s; }
int selectLater(int n) { int a = later(n), b = twice(n); int m = a > b ? a : b; int k = n & 1 ? later(m) : 4; return (a < 0 ? b : k) + 10 * m; }
int infiniteUntilFound(int n) { for (int i = 0;; i++) if (later(i) * i > n) return i; }

// An index or an element that is not there yet.
int treeWaits(int n) { std::vector<int> v(8); for (int i = 0; i < 8; i++) v[later(i * 3 % 8)] = twice(i); int s = 0; for (int i = 0; i < 8; i++) { v[i] += v[later((i + n) % 8)]; s = s * 7 + v[i]; } std::vector<int> w = v; w[twice(1)] = later(9); return s + w[2] * 3 + v[2]; }

// Loops that run far ahead of a result they need.
NOINLINE std::vector<int> filled(int n) { std::vector<int> v; for (int i = 0; i < n; i++) v.push_back(twice(i) ^ 5); return v; }
int readsAhead(int n) { std::vector<int> v = filled(n), w = filled(n + 1); unsigned s = 0; for (int i = 0; i < n; i++) s = s * 31 + v[i] + w[i + 1]; return s >> 1; }
int callsAfterReading(int n) { std::vector<int> v = filled(n); unsigned s = 0; for (int i = 0; i < n; i++) s = s * 7 + v[i]; for (int i = 0; i < n; i++) s ^= twice(v[n - 1 - i] + s % 9); return s >> 1; }
// Around the sizes where a tree gets another level.
int sizes(int n) { std::vector<int> v(n, 3), e; for (int i = 0; i < n; i += 2) v[i] = i; for (int i = n; i-- > 0;) e.push_back(v[i]); auto c = e; c.resize(n + 9, -1); c[n / 2] = 77; c.erase(c.begin()); unsigned s = c.size(); for (int x : e) s = s * 31 + x; for (int x : c) s = s * 31 + x; return s >> 1; }
// Two pairs of trees change places in one jump.
int twoSwaps(int n) { std::vector<int> a = {1, 2}, b = {n}, c = {4}, d = {5, 6, 7}; for (int i = 0; i <= n; i++) if (b[0] < 9) { std::swap(a, b); std::swap(c, d); } unsigned s = 0; for (int x : a) s = s * 7 + x; for (int x : b) s = s * 7 + x; for (int x : c) s = s * 7 + x; for (int x : d) s = s * 7 + x; return s; }

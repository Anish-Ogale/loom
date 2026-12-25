#include <cstdint>
#include <algorithm>

int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
int sum(int n) { int s = 0; for (int i = 0; i < n; i++) s += i; return s; }
int gcd(int a, int b) { while (b) { int t = a % b; a = b; b = t; } return a; }
int answer() { return 42; }
int callsAnswer(int x) { return answer() + x; }
int64_t fact(int n) { return n <= 1 ? 1 : n * fact(n - 1); }
int ack(int m, int n) { return m == 0 ? n + 1 : n == 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)); }

bool isOdd(int n);
bool isEven(int n) { return n == 0 ? true : isOdd(n - 1); }
bool isOdd(int n) { return n == 0 ? false : isEven(n - 1); }

int primes(int n) { // nested loop, break
  int c = 0;
  for (int i = 2; i < n; i++) {
    bool p = true;
    for (int j = 2; j * j <= i; j++) if (i % j == 0) { p = false; break; }
    c += p;
  }
  return c;
}
int collatz(uint64_t n) { int k = 0; while (n != 1) { n = n & 1 ? 3 * n + 1 : n / 2; k++; } return k; }
int classify(int x) {
  switch (x) {
  case -1: return 10;
  case 0: case 1: x += 5; [[fallthrough]];
  case 7: return x * 2;
  case 100: return -3;
  default: return x;
  }
}
int swapPhi(int n) { int a = 1, b = 2; while (n--) { int t = a; a = b; b = t; } return a * 10 + b; }
uint64_t hash(uint64_t x) { // full 64-bit values, stored outside the port
  x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; return x ^ x >> 33;
}
uint8_t wrap8(uint8_t a, uint8_t b) { return a * b + 200; }
int narrow(int x) { return (int8_t)x + (uint8_t)x + (int16_t)x; }
bool flag(int a, unsigned b) { return a < 0 && b > 3u; }
int absMin(int a, int b) { return a < 0 ? -a : std::min(a, b); }
static void nothing(int) {}
int voidCall(int x) { nothing(x); return x; }
int constantBranch(int x) { if (true) return x + 1; return 0; }
static int sumTree(int lo, int hi) { return hi - lo == 1 ? lo : sumTree(lo, (lo + hi) / 2) + sumTree((lo + hi) / 2, hi); }
int treeSum(int n) { return sumTree(0, n); }

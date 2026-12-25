#include <cstdint>
#include <utility>

int arraySum(int n) { int a[8]; for (int i = 0; i < 8; i++) a[i] = i * n; int s = 0; for (int i = 0; i < 8; i++) s += a[i]; return s; }
int sameIndex(int i, int j) { int a[10] = {}; a[i] = 5; a[j] = 7; return a[i] * 100 + a[j]; } // i may equal j
int writeInBranch(int c, int k) { int a[3] = {1, 2, 3}; if (c) a[0] = 50; else a[1] = 70; return a[k]; }
int oneSideOnly(int c) { int a[3] = {1, 2, 3}; if (c > 2) a[c % 3] = 9; if (c > 5) return a[0]; return a[1] + a[2]; }
int initList(int n) { int a[4] = {1, 2, 3, 4}; a[n & 3] = 9; return a[0] + a[1] * 10 + a[2] * 100 + a[3] * 1000; }
int partInit(int n) { int a[20] = {4, 5}; return a[n] + a[0]; }
int byteTail(int n) { uint8_t m[13] = {1, 2}; return m[n]; }
int structList(int n) { struct { int x, y; } m[3] = {{1, 2}, {3, 4}, {5, 6}}; return m[n].x * 10 + m[2 - n].y; }
int minusOne(int n) { int memo[9]; __builtin_memset(memo, -1, sizeof memo); memo[4] = 6; return memo[n]; }
int text(int n) { char s[] = "hello"; s[0] = 'j'; int h = 0; for (int i = 0; s[i]; i++) h = h * 31 + s[i]; return h + n; }
int constantIndex(int n) { int a[4] = {5, 6, 7, 8}; a[1] += n; return a[1] * a[2] - a[3]; }
int single(int n) { int a[1]; a[n - n] = n; return a[0]; }
int unusedArray(int n) { int a[6] = {n, n}; a[n & 1]++; return n; }

int reverseArray(int n) {
  int a[7];
  for (int i = 0; i < 7; i++) a[i] = i * i + n;
  for (int i = 0, j = 6; i < j; i++, j--) { int t = a[i]; a[i] = a[j]; a[j] = t; }
  int h = 0;
  for (int x : a) h = h * 7 + x; // walks a pointer
  return h;
}
unsigned bubbleSort(unsigned seed) {
  unsigned a[13];
  for (auto &x : a) { seed = seed * 1103515245u + 12345u; x = seed >> 16; }
  for (int i = 0; i < 13; i++)
    for (int j = 0; j + 1 < 13 - i; j++)
      if (a[j] > a[j + 1]) { unsigned t = a[j]; a[j] = a[j + 1]; a[j + 1] = t; }
  unsigned h = 0;
  for (int i = 0; i < 13; i++) { if (i && a[i - 1] > a[i]) return 0; h = h * 31 + a[i]; }
  return h;
}
int sieve(int n) { // n <= 200
  bool composite[200] = {};
  int c = 0;
  for (int i = 2; i < n; i++) {
    if (composite[i]) continue;
    c++;
    for (int j = i * i; j < n; j += i) composite[j] = true;
  }
  return c;
}
int matrix(int n) {
  int a[3][4], b[4][3], c[3][3] = {};
  for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) { a[i][j] = i * n + j; b[j][i] = i - j; }
  for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) for (int k = 0; k < 4; k++) c[i][j] += a[i][k] * b[k][j];
  return c[0][0] + 3 * c[1][2] + 7 * c[2][1];
}
int64_t knapsack(int cap) { // cap < 50
  int w[] = {3, 4, 5, 9, 14}, v[] = {3, 4, 4, 10, 15};
  int64_t best[50] = {};
  for (int i = 0; i < 5; i++) for (int c = cap; c >= w[i]; c--) best[c] = best[c] > best[c - w[i]] + v[i] ? best[c] : best[c - w[i]] + v[i];
  return best[cap];
}
int pointerWalk(int n) {
  short a[9], *p = a;
  while (p != a + 9) *p++ = n++;
  int s = 0;
  while (p > a) s = s * 3 + *--p;
  return s;
}
int choosePointer(int c) { int a[4] = {1, 2, 3, 4}; int *p = c ? &a[1] : &a[3]; *p += 10; return a[1] * 100 + a[3]; }
int freshEachTime(int n) { int s = 0; for (int i = 0; i < n; i++) { int a[3] = {}; a[i % 3] += i; s += a[0] - a[1]; } return s; }
int recursiveArray(int n) { int a[4] = {n, 1, 2, 3}; if (n <= 0) return a[1]; a[2] = recursiveArray(n - 1); return a[0] + a[2]; }
uint64_t wide(uint64_t x) { uint64_t a[3] = {x, ~x, x * 0x9e3779b97f4a7c15ull}; a[1] ^= a[2]; return a[0] + a[1]; }
int bigSparse(int i) { static_assert(sizeof(int) == 4); int a[1000000] = {}; a[i] = 3; a[999999 - i] += 4; return a[i] + a[0]; }
int breakOut(int n) { int a[5] = {4, 8, 15, 16, 23}; int i; for (i = 0; i < 5; i++) { if (a[i] == n) break; a[i] = 0; } return i * 100 + a[0] + a[4]; }

// These need --inline: the object or array is passed by address.
class Stack {
  int data[16];
  int n = 0;
public:
  void push(int x) { data[n++] = x; }
  int pop() { return data[--n]; }
  bool empty() const { return n == 0; }
};
unsigned stackObject(int n) { Stack s; for (int i = 0; i < n; i++) s.push(i * i); unsigned h = 0; while (!s.empty()) h = h * 3 + s.pop(); return h; }
static void insertionSort(int *a, int n) {
  for (int i = 1; i < n; i++) { int x = a[i], j = i; for (; j > 0 && a[j - 1] > x; j--) a[j] = a[j - 1]; a[j] = x; }
}
int sortHelper(int s) { int a[6] = {s, 3, -s, 7, 0, 5}; insertionSort(a, 6); int h = 0; for (int x : a) h = h * 11 + x; return h; }
int stdSwap(int i, int j) { int a[5] = {1, 2, 3, 4, 5}; std::swap(a[i], a[j]); return a[0] + 10 * a[1] + 100 * a[2] + 1000 * a[3] + 10000 * a[4]; }
struct Point { int x, y; };
int structArray(int n) { Point p[5]; for (int i = 0; i < 5; i++) { p[i].x = i; p[i].y = n - i; } int s = 0; for (int i = 0; i < 5; i++) s += p[i].x * p[i].y; return s; }

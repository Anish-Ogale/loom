#include <algorithm>
#include <cstdint>
#include <vector>
using std::vector;
#define NOINLINE __attribute__((noinline))

template <class T> NOINLINE int64_t digest(const vector<T> &v) { int64_t h = v.size(); for (const T &x : v) h = (h * 31 + x) % 1000003; return h; }

int64_t pushAndRead(int n) { vector<int> v; for (int i = 0; i < n; i++) v.push_back(i * i - n); int64_t s = v.size(); for (size_t i = 0; i < v.size(); i++) s = s * 3 % 100003 + v[i]; return s; }
int64_t constructors(int n) { vector<int> a(n), b(n, 7), c{3, n, 5}, d(c), e(c.begin() + 1, c.end()); d[0] = 9; return digest(a) + 2 * digest(b) + 3 * digest(c) + 5 * digest(d) + 7 * digest(e); }
int64_t copyIsSeparate(int n) { vector<int> a{1, 2, 3}, b = a; b[1] = n; a.push_back(4); return digest(a) * 10 + digest(b); }
int64_t assignments(int n) { vector<int> a{1, 2}, b{n, 4, 5, 6}; a = b; b = {8}; a = a; b.assign(3, n); a[0]++; vector<int> c; c = std::move(a); a.clear(); a.push_back(1); return digest(a) + 3 * digest(b) + 5 * digest(c); }
int64_t swapped(int n) { vector<int> a{1, n}, b{7, 8, 9}; a.swap(b); std::swap(a, b); std::swap(a, b); std::swap(a[0], a[2]); return digest(a) * 7 + digest(b); }
int64_t shrinkAndGrow(int n) { vector<int> v(6, 5); v.resize(2); v.resize(5); v.pop_back(); v.back() = n; v.front() += n; v.emplace_back(3); return digest(v); }
int64_t insertErase(int n) { vector<int> v{1, 2, 3, 4, 5}; v.insert(v.begin() + 2, n); v.insert(v.end(), 8); v.erase(v.begin()); v.erase(v.begin() + 1, v.begin() + 3); return digest(v) + (v.end() - v.begin()); }
int64_t backwards(int n) { vector<short> v{1, 2, (short)n}; int64_t h = 0; for (auto it = v.rbegin(); it != v.rend(); ++it) h = h * 100 + *it; return h; }
int compare(int n) { vector<int> a{1, 2, 3}, b{1, 2, n}; return (a == b) + 2 * (a != b) + 4 * (a < b); }
int64_t kinds(int n) { vector<char> c; vector<uint8_t> u; vector<int64_t> l; vector<bool> b(4); for (int i = 0; i < 9; i++) { c.push_back(i * n); u.push_back(i * n); l.push_back((int64_t)i << (n + 30)); } b[n % 4] = true; int bits = 0; for (size_t i = 0; i < b.size(); i++) if (b[i]) bits += i + 1; return digest(c) + digest(u) + digest(l) + bits; }

NOINLINE void quick(vector<int> &v, int lo, int hi) {
  if (lo >= hi) return;
  int p = v[(lo + hi) / 2], i = lo, j = hi;
  while (i <= j) { while (v[i] < p) i++; while (v[j] > p) j--; if (i <= j) std::swap(v[i++], v[j--]); }
  quick(v, lo, j);
  quick(v, i, hi);
}
NOINLINE vector<int> merge(const vector<int> &a, const vector<int> &b) {
  vector<int> out;
  size_t i = 0, j = 0;
  while (i < a.size() || j < b.size())
    if (j == b.size() || (i < a.size() && a[i] <= b[j])) out.push_back(a[i++]); else out.push_back(b[j++]);
  return out;
}
NOINLINE vector<int> mergeSort(vector<int> v) {
  if (v.size() < 2) return v;
  auto mid = v.begin() + v.size() / 2;
  return merge(mergeSort(vector<int>(v.begin(), mid)), mergeSort(vector<int>(mid, v.end())));
}
NOINLINE vector<int> randoms(int n, unsigned seed) { vector<int> v; while (n--) { seed = seed * 1103515245u + 12345u; v.push_back((int)(seed >> 16) % 1000 - 300); } return v; }
int64_t quickSort(int n) { auto v = randoms(n, n); quick(v, 0, n - 1); for (int i = 1; i < n; i++) if (v[i - 1] > v[i]) return -1; return digest(v); }
int64_t mergeSorted(int n) { return digest(mergeSort(randoms(n, 99))); }

NOINLINE void addInto(vector<int> &to, const vector<int> &from) { size_t n = from.size(); for (size_t i = 0; i < n; i++) to.push_back(from[i] + 1); }
int64_t sameVectorTwice(int n) { vector<int> v{n, 2}; addInto(v, v); vector<int> w; addInto(w, v); return digest(v) * 3 + digest(w); }
NOINLINE int byValue(vector<int> v, int x) { v.push_back(x); v[0] = 100; return v[0] + v.back() + v.size(); }
int64_t passByValue(int n) { vector<int> v{n}; int r = byValue(v, 5); return r * 1000 + digest(v); }
NOINLINE void bump(int &x, int by) { x += by; }
int64_t elementReference(int n) { vector<int> v{1, 2, 3}; int y = 5; bump(v[n], 10); bump(y, n); int &r = v[2 - n]; r *= 3; return digest(v) * 10 + y; }

int64_t knap(int cap) { vector<int> w{3, 4, 5, 9, 14}, v{3, 4, 4, 10, 15}; vector<int> best(cap + 1); for (size_t i = 0; i < w.size(); i++) for (int c = cap; c >= w[i]; c--) best[c] = std::max(best[c], best[c - w[i]] + v[i]); return best[cap]; }
int primeCount(int n) { vector<bool> no(n + 1, false); int c = 0; for (int i = 2; i <= n; i++) { if (no[i]) continue; c++; for (int j = i * i; j <= n; j += i) no[j] = true; } return c; }
int longestRise(int n) { auto v = randoms(n, 5); vector<int> best(v.size(), 1); int top = 0; for (size_t i = 0; i < v.size(); i++) { for (size_t j = 0; j < i; j++) if (v[j] < v[i]) best[i] = std::max(best[i], best[j] + 1); top = std::max(top, best[i]); } return top; }
int64_t breadthFirst(int n) { vector<int> from, to, dist(n, -1), queue; for (int i = 1; i < n; i++) { from.push_back((i - 1) / 2); to.push_back(i); from.push_back(i); to.push_back(i * 7 % n); } dist[0] = 0; queue.push_back(0); for (size_t h = 0; h < queue.size(); h++) { int u = queue[h]; for (size_t e = 0; e < from.size(); e++) if (from[e] == u && dist[to[e]] < 0) { dist[to[e]] = dist[u] + 1; queue.push_back(to[e]); } } return digest(dist); }

struct Point { int x, y; int norm() const { return x * x + y * y; } };
int64_t structs(int n) { vector<Point> v; for (int i = 0; i < 5; i++) v.push_back({i, n - i}); v[1] = v[4]; v[2].y = 50; Point p = v[2]; p.x = 1; int64_t s = 0; for (auto &q : v) s = s * 5 + q.norm(); return s + p.norm(); }
class Account { // different sizes, and methods that are not inlined
  int64_t total = 0; int count = 0; vector<int> log; short last = 0;
public:
  NOINLINE void add(int x) { total += x; count++; log.push_back(x); last = x; }
  NOINLINE int undo() { int x = log.back(); log.pop_back(); total -= x; count--; return x; }
  NOINLINE int64_t report() const { return total * 100 + count * 10 + log.size() + last; }
};
int64_t object(int n) { Account a; a.add(n); a.add(20); a.add(-3); Account b = a; int u = a.undo(); b.add(1); return a.report() * 7 + b.report() * 3 + u; }
NOINLINE Point middle(Point a, Point b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }
int smallStructs(int n) { Point m = middle({n, 4}, {10, n * 2}); return m.x * 100 + m.y; }
NOINLINE void insertionSort(int *a, int n) { for (int i = 1; i < n; i++) { int x = a[i], j = i; for (; j > 0 && a[j - 1] > x; j--) a[j] = a[j - 1]; a[j] = x; } }
int64_t arrayToFunction(int n) { int a[6] = {n, 3, -n, 7, 0, 5}, b[3] = {9, n, 1}; insertionSort(a, 6); insertionSort(b, 3); vector<int> v{4, 2, n}; insertionSort(v.data(), 3); insertionSort(a + 1, 2); return digest(v) + a[0] + 11 * a[5] + 100 * b[1]; }
NOINLINE int sumFrom(const int *p, int n) { return n == 0 ? 0 : *p + sumFrom(p + 1, n - 1); } // a new offset each call
int recursivePointer(int n) { int a[30]; for (int i = 0; i < 30; i++) a[i] = i * n; return sumFrom(a, 30); }
int constantTable(int n) { static const int days[] = {31, 28, 31, 30, 31, 30}; int s = 0; for (int i = 0; i < n; i++) s += days[i]; return s; }
template <class F> NOINLINE int64_t each(const vector<int> &v, F f) { int64_t s = 0; for (int x : v) s += f(x); return s; }
int64_t lambdas(int n) { vector<int> v{1, 2, 3}; return each(v, [n](int x) { return x * n; }) + each(v, [](int x) { return x + 1; }); }
int64_t minMax(int n) { vector<int> v{4, n, 6}; int lo = v[0], hi = v[0]; for (int x : v) { lo = std::min(lo, x); hi = std::max(hi, x); } v[0] = std::max(v[1], std::min(v[2], 5)); return lo * 100 + hi * 10 + v[0]; }
int64_t sorting(int n) { auto v = randoms(n, 3), w = v; std::sort(v.begin(), v.end()); std::sort(w.begin(), w.end(), [](int a, int b) { return a > b; }); int k = 7; std::sort(w.begin(), w.begin() + n / 2, [k](int a, int b) { return a * k < b * k; }); int a[5] = {5, n, 3, 9, 1}; std::sort(a, a + 5); return digest(v) + 3 * digest(w) + a[0] * 10 + a[4]; }
int64_t searching(int n) { vector<int> v{4, n, 7, n, 2}; auto it = std::find(v.begin(), v.end(), 7); int64_t r = it - v.begin(); r = r * 10 + std::count(v.begin(), v.end(), n); r = r * 100 + *std::max_element(v.begin(), v.end()); r = r * 10 + (std::min_element(v.begin(), v.end()) - v.begin()); std::reverse(v.begin(), v.end()); std::fill(v.begin(), v.begin() + 2, 6); return r * 1000 + digest(v) % 1000 + (std::find(v.begin(), v.end(), 99) == v.end()); }

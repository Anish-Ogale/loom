// Vectors inside vectors, strings and structs, and recursion over them.
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
using std::pair; using std::string; using std::vector;
using Grid = vector<vector<int>>;
#define NOINLINE __attribute__((noinline))

NOINLINE unsigned digest(const Grid &g) { unsigned h = g.size(); for (const auto &r : g) { h = h * 31 + r.size(); for (int x : r) h = h * 31 + x; } return h; }
NOINLINE unsigned digest(const vector<string> &v) { unsigned h = v.size(); for (const auto &s : v) { h = h * 31 + s.size(); for (char c : s) h = h * 31 + c; } return h; }
int out(unsigned h) { return h >> 1; }

// ---- rows ----
int fill(int n) { Grid g(n, vector<int>(n + 1, 2)); for (int i = 0; i < n; i++) for (int j = 0; j <= n; j++) g[i][j] += i * j; return out(digest(g)); }
int ragged(int n) { Grid g; for (int i = 0; i < n; i++) { g.push_back({}); for (int j = 0; j < i; j++) g.back().push_back(i ^ j); } g.emplace_back(3, 9); g.resize(n + 3); return out(digest(g)); }
int literalGrid(int n) { Grid g = {{1, 2, 3}, {}, {n, 5}, {6}}; g[1] = {7, 8}; g[3].insert(g[3].begin(), n); return out(digest(g)); }
int rowCopies(int n) { Grid g = {{1, 2}, {3}, {4, 5, 6}}; g.push_back(g[0]); vector<int> r = g[2]; g[2][0] = n; r.push_back(g[2][0]); g[0] = r; g[1] = g[1]; Grid h = g; h[1][0] = 50; h[0].clear(); g = h; g.push_back(g.back()); return out(digest(g) * 7 + digest(h) + r.size()); }
int rowMoves(int n) { Grid g = {{1, n}, {3}, {4, 5, 6}, {}}; std::swap(g[0], g[2]); g[1].swap(g[3]); vector<int> t = std::move(g[0]); g[0] = {8}; g.push_back(std::move(t)); std::reverse(g.begin(), g.end()); return out(digest(g)); }
int rowInsertErase(int n) { Grid g; for (int i = 0; i < 6; i++) g.insert(g.begin() + i / 2, vector<int>(i, n)); g.erase(g.begin() + 1); g.erase(g.begin() + 2, g.begin() + 4); g[1].erase(g[1].begin()); g.pop_back(); return out(digest(g)); }
int rowCompare(int n) { Grid a = {{1, 2}, {3, 4}}, b = a; b[1][1] = n; return (a == b) + 2 * (a != b) + 4 * (a < b) + 8 * (a[0] == b[0]) + 16 * (a[1] < b[1]); }
int rowIterators(int n) { Grid g(5, {1, 2, 3}); int s = 0; for (auto r = g.rbegin(); r != g.rend(); ++r) for (auto p = r->rbegin(); p != r->rend(); ++p) s = s * 3 + (*p += n); for (auto r = g.begin(); r != g.end(); r += 1) for (auto p = r->begin(); p != r->end(); p++) s ^= *p * int(p - r->begin() + 1) * int(r - g.begin() + 1); return s & 0xfffffff; }
int sortRows(int n) { Grid g; unsigned x = n; for (int i = 0; i < 12; i++) { vector<int> r; for (int j = 0; j < int(x % 4); j++) r.push_back((x >> j) % 5); g.push_back(r); x = x * 1103515245 + 12345 + (x >> 16); } std::sort(g.begin(), g.end()); unsigned h = digest(g); std::sort(g.begin(), g.end(), [](const vector<int> &a, const vector<int> &b) { return a.size() > b.size(); }); return out(h + 3 * digest(g)); }
int cube(int n) { vector<Grid> c(2, Grid(3, vector<int>(2, 1))); c[1][2][0] = n; c[0] = c[1]; c[0][1].push_back(4); c[1][0] = c[0][1]; std::swap(c[0][0], c[1][2]); return out(digest(c[0]) * 5 + digest(c[1])); }
int bits(int n) { vector<vector<bool>> g(n, vector<bool>(n)); for (int i = 0; i < n; i++) g[i][i * 3 % n] = true; int s = 0; for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) s = (s * 2 + g[j][i]) % 1000003; return s; }
int wide(int n) { vector<vector<int64_t>> g(3); g[2].push_back(INT64_MIN + n); g[0].push_back(g[2][0] - 1); g[1] = g[0]; g[1].push_back(~0ll << 61); return (g[1][0] ^ g[1][1]) % 1000003; }
int many(int n) { Grid g; for (int i = 0; i < n; i++) g.push_back({i, i + 1}); int s = 0; for (int i = n - 1; i >= 0; i -= 7) s += g[i][i & 1]; return s; }

// ---- rows as arguments ----
NOINLINE void addTo(vector<int> &r, int x) { for (int &v : r) v += x; r.push_back(x); }
NOINLINE int dot(const vector<int> &a, const vector<int> &b) { int s = 0; for (size_t i = 0; i < a.size() && i < b.size(); i++) s += a[i] * b[i]; return s; }
NOINLINE void setAt(int &x, int v) { x = v; }
NOINLINE vector<int> column(const Grid &g, int j) { vector<int> c; for (const auto &r : g) c.push_back(r[j]); return c; }
int rowArguments(int n) { Grid g = {{1, 2, 3}, {4, 5, 6}, {7, 8, n}}; addTo(g[1], n); addTo(g[n % 3], 1); setAt(g[2][1], 40); int s = dot(g[0], g[2]) * 100 + dot(g[1], g[1]); g[0] = column(g, 1); std::sort(g[2].begin(), g[2].end()); return out(s + digest(g)); }
Grid times(const Grid &a, const Grid &b) { Grid c(a.size(), vector<int>(b[0].size())); for (size_t i = 0; i < a.size(); i++) for (size_t j = 0; j < b[0].size(); j++) for (size_t k = 0; k < b.size(); k++) c[i][j] = (c[i][j] + int64_t(a[i][k]) * b[k][j]) % 10007; return c; }
NOINLINE Grid power(const Grid &a, int e) { if (e == 0) { Grid one(a.size(), vector<int>(a.size())); for (size_t i = 0; i < a.size(); i++) one[i][i] = 1; return one; } Grid h = power(times(a, a), e / 2); return e % 2 ? times(h, a) : h; }
int matrixPower(int n) { return out(digest(power({{1, 1, 0}, {1, 0, 2}, {0, 3, 1}}, n))); }

// ---- recursion ----
NOINLINE int reach(const Grid &next, vector<int> &seen, int at) { if (seen[at]) return 0; seen[at] = 1; int s = 1; for (int to : next[at]) s += reach(next, seen, to); return s; }
int graph(int n) { Grid next(n); for (int i = 0; i < n; i++) { next[i].push_back(i * 2 % n); if (i % 3) next[i].push_back((i + 3) % n); } vector<int> seen(n); int a = reach(next, seen, 1), b = 0; for (int i = 0; i < n; i++) if (!seen[i]) b++, reach(next, seen, i); return a * 100 + b; }
NOINLINE void flood(vector<string> &map, int r, int c) { if (r < 0 || c < 0 || r >= int(map.size()) || c >= int(map[r].size()) || map[r][c] != '.') return; map[r][c] = '~'; flood(map, r + 1, c); flood(map, r - 1, c); flood(map, r, c + 1); flood(map, r, c - 1); }
int islands(int n) { vector<string> map = {"..#..#", ".##.#.", "#...#.", "..#.##", ".#...."}; map[n % 5][n % 6] = '#'; int k = 0; for (size_t r = 0; r < map.size(); r++) for (size_t c = 0; c < map[r].size(); c++) if (map[r][c] == '.') k++, flood(map, r, c); return out(digest(map) + k); }
NOINLINE void subsets(const vector<int> &v, size_t i, vector<int> &now, Grid &all) { if (i == v.size()) { all.push_back(now); return; } subsets(v, i + 1, now, all); now.push_back(v[i]); subsets(v, i + 1, now, all); now.pop_back(); }
int allSubsets(int n) { vector<int> v, now; for (int i = 0; i < n; i++) v.push_back(i * i); Grid all; subsets(v, 0, now, all); return out(digest(all)); }
NOINLINE void permute(vector<int> v, size_t k, Grid &all) { if (k == v.size()) all.push_back(v); for (size_t i = k; i < v.size(); i++) { std::swap(v[k], v[i]); permute(v, k + 1, all); } }
int permutations(int n) { vector<int> v; for (int i = 1; i <= n; i++) v.push_back(i); Grid all; permute(v, 0, all); return out(digest(all)); }
NOINLINE int queens(vector<string> &board, int row) { int n = board.size(), found = 0; if (row == n) return 1; for (int c = 0; c < n; c++) { bool ok = true; for (int r = 0; r < row && ok; r++) for (int d = -1; d <= 1; d++) { int at = c + d * (row - r); if (at >= 0 && at < n && board[r][at] == 'Q') ok = false; } if (!ok) continue; board[row][c] = 'Q'; found += queens(board, row + 1); board[row][c] = '.'; } return found; }
int nQueens(int n) { vector<string> board(n, string(n, '.')); return queens(board, 0); }
NOINLINE int paths(Grid &memo, int r, int c) { if (r == 0 || c == 0) return 1; int &m = memo[r][c]; if (m == 0) m = (paths(memo, r - 1, c) + paths(memo, r, c - 1)) % 1000007; return m; }
int gridPaths(int n) { Grid memo(n + 1, vector<int>(n + 1)); return paths(memo, n, n); }
NOINLINE Grid pascal(int n) { if (n == 0) return {{1}}; Grid g = pascal(n - 1); vector<int> r = {1}; for (size_t i = 1; i < g.back().size(); i++) r.push_back(g.back()[i - 1] + g.back()[i]); r.push_back(1); g.push_back(r); return g; }
int triangle(int n) { return out(digest(pascal(n))); }
NOINLINE bool isOdd(const Grid &g, size_t i);
NOINLINE bool isEven(const Grid &g, size_t i) { return i == g.size() ? true : isOdd(g, i + g[i].size()); }
NOINLINE bool isOdd(const Grid &g, size_t i) { return i == g.size() ? false : isEven(g, i + g[i].size()); }
int mutual(int n) { Grid g(n, vector<int>(1)); return isEven(g, 0) * 2 + isOdd(g, 0); }
NOINLINE void hanoi(vector<vector<int>> &peg, int n, int a, int b, int c, unsigned &h) { if (!n) return; hanoi(peg, n - 1, a, c, b, h); peg[c].push_back(peg[a].back()); peg[a].pop_back(); h = h * 7 + peg[c].back() + peg[c].size(); hanoi(peg, n - 1, b, a, c, h); }
int towers(int n) { Grid peg(3); for (int i = n; i > 0; i--) peg[0].push_back(i); unsigned h = 0; hanoi(peg, n, 0, 1, 2, h); return out(h + digest(peg)); }

// ---- strings, pairs and structs as elements ----
vector<string> split(const string &s, char at) { vector<string> v(1); for (char c : s) if (c == at) v.push_back(""); else v.back() += c; return v; }
int words(int n) { vector<string> w = split("the quick brown fox jumps over the lazy dog", ' '); w[n % 9] += "ly"; std::sort(w.begin(), w.end()); string s; for (auto &x : w) s += x + ","; vector<string> t(w.begin() + 2, w.begin() + 5); t.push_back(s.substr(3, 9)); std::swap(t[0], t[3]); return out(digest(w) + 3 * digest(t) + (std::find(w.begin(), w.end(), "fox") - w.begin())); }
int pairs(int n) { vector<pair<int, int>> v; for (int i = 0; i < 9; i++) v.push_back({i * n % 5, i}); v.emplace_back(2, -1); std::sort(v.begin(), v.end()); int h = 0; for (auto &p : v) h = h * 7 + p.first * 3 + p.second; auto w = v; w[0].second = 9; for (auto [a, b] : w) h ^= a * 5 + b; return h & 0xfffffff; }
struct Person { string name; int age = 0; vector<int> scores; int total() const { int s = 0; for (int x : scores) s += x; return s; } };
NOINLINE void grade(Person &p, int x) { p.scores.push_back(x); p.name += '+'; }
int people(int n) { vector<Person> v; for (int i = 0; i < 4; i++) { Person p; p.name = string(i + 1, 'a' + i); p.age = 60 - i * n; v.push_back(p); } for (int i = 0; i < 9; i++) grade(v[i * i % 4], i); Person q = v[1]; q.name = "copy"; v.push_back(q); v[0] = v[2]; vector<Person> w = v; w[1].scores.clear(); std::sort(v.begin(), v.end(), [](const Person &a, const Person &b) { return a.age < b.age; }); unsigned h = 0; for (auto &p : v) { h = h * 31 + p.age + p.total() * 5; for (char c : p.name) h = h * 31 + c; } return out(h + w[1].total() + w[3].total()); }
struct Node { int value; vector<int> kids; };
NOINLINE int addUp(const vector<Node> &t, int at, int depth) { int s = t[at].value * depth; for (int k : t[at].kids) s += addUp(t, k, depth + 1); return s; }
int tree(int n) { vector<Node> t; t.push_back({1, {}}); for (int i = 1; i < n; i++) { t.push_back({i * 3, {}}); t[(i - 1) / 2].kids.push_back(i); } return addUp(t, 0, 1); }
class Table { Grid cells; public: Table(int r, int c) : cells(r, vector<int>(c)) {} int &at(int r, int c) { return cells[r][c]; } const vector<int> &row(int r) const { return cells[r]; } void addRow() { cells.push_back(vector<int>(cells[0].size(), 1)); } int rows() const { return cells.size(); } };
int classes(int n) { Table t(3, 4); t.at(1, 2) = n; t.at(2, 3) = t.at(1, 2) * 2; t.addRow(); Table u = t; u.at(0, 0) = 5; int s = 0; for (int i = 0; i < t.rows(); i++) for (int x : t.row(i)) s = s * 3 + x; return (s ^ u.at(0, 0)) & 0xfffffff; }

// ---- plain arrays of mixed structs ----
struct Mixed { int n; char c; int a[3]; int64_t big; };
int mixedArray(int n) { Mixed m[5]; for (int i = 0; i < 5; i++) { m[i].n = i * n; m[i].c = 'a' + i; for (int &x : m[i].a) x = i - n; m[i].big = int64_t(n) << 40; } Mixed t = m[n % 5]; t.a[1] = 9; m[0] = t; m[1].a[n % 3] = 4; int64_t s = 0; for (const Mixed &x : m) { s = s * 3 + x.n + x.c + (x.big >> 38); for (int y : x.a) s = s * 5 + y; } return s % 1000003; }
int zeroMixed(int n) { Mixed m[9] = {}; m[n].a[2] = 5; m[n + 1].big = -1; int64_t s = 0; for (auto &x : m) s = s * 2 + x.a[2] + x.big + x.n + x.c + x.a[0]; return s % 1000003; }
int tableOfStructs(int n) { static const struct { int id; char name[6]; short w; } t[4] = {{3, "three", 30}, {1, "one", 10}, {4, "four", 40}, {9, "nine", 90}}; int s = 0; for (int i = 0; i < 6; i++) s = s * 7 + t[(n + i) % 4].name[i % 4] + t[i % 4].id * t[n].w; return s & 0xfffffff; }
int arrayOfVectors(int n) { vector<int> a[4]; string s[2]; for (int i = 0; i < 10; i++) a[i * n % 4].push_back(i); s[n % 2] = "odd"; s[0] += "x"; a[3] = a[1]; unsigned h = s[1].size() * 10 + s[0].size(); for (auto &v : a) for (int x : v) h = h * 11 + x; return out(h); }
int swapGrids(int n) { Grid a = {{9, 2}, {}}, b = {{1}}; if (n) std::swap(a, b); return out(digest(a) * 3 + digest(b)); }
struct Gaps { char a; int b; short c; int64_t d; char e[3]; };
NOINLINE Gaps next(Gaps g) { g.a++; g.b *= -3; g.d = g.b - g.d; return g; }
int structBytes(int n) { Gaps g[3] = {{'x', n, 2, 3, {1, 2, 3}}, {'y', -1, 5, -6, {4, 5, 6}}, {}}; g[2] = g[n % 2]; Gaps t = next(g[0]); g[0] = g[1]; g[1] = t; int64_t s = 0; for (const Gaps &x : g) s = s * 7 + x.a + x.b * 3 + x.c + x.d + x.e[1] * x.e[2]; return s % 1000003; }
NOINLINE int add(vector<int> &a, const vector<int> &b) { if (&a == &b) return -1; for (int x : b) a.push_back(x); return a.size(); }
int sameOrOther(int n) { Grid g = {{1}, {2, 3}}; vector<int> v = {4, 5, 6}; return add(g[0], g[n]) * 100 + add(g[n], v) * 10 + add(v, v); }

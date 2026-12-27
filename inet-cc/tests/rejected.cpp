#pragma clang diagnostic ignored "-Wvla-cxx-extension"
int table[4];
int readsArray(int i) { return table[i]; }
int usesFloat(int x) { _Float16 h = x; return (int)(h * h); }
int viaPointer(int *p) { return *p; }
int divides(int a, int b) { return a / b; }

int outOfRange(int i) { int a[4] = {1, 2, 3, 4}; return a[i]; }
int writeOutOfRange(int i) { int a[4] = {1, 2, 3, 4}; a[i] = 1; return a[0]; }
int readsUnset(int i) { int a[4]; a[1] = 5; return a[i]; }
int staleInLoop(int n) { int s = 0; for (int i = 0; i < n; i++) { int a[2]; if (i == 0) a[n % 2] = 1; s += a[n % 2]; } return s; }
int halfArray(int i) { _Float16 a[4] = {}; a[i] = 1; return a[0] > 0; }
int tooBigForInt(int n) { double d = n; return (int)(d * d); }
int nanToInt(int n) { double d = n; return (int)(d / d); }
int runtimeSize(int n) { int a[n]; a[0] = 1; return a[0]; }
int twoArrays(int c) { int a[2] = {1, 2}, b[2] = {3, 4}; int *p = c ? a : b; return p[1]; }
int otherType(int n) { int a[2] = {n, n}; return *(short *)&a[n]; }

#include <vector>
int pastTheEnd(int i) { std::vector<int> v{1, 2, 3}; return v[i]; }
int popEmpty(int n) { std::vector<int> v; if (n) v.push_back(1); v.pop_back(); return v.size(); }
int shrunk(int n) { std::vector<int> v{1, 2, 3}; v.pop_back(); return v[n]; }
int bothOf(int c) { std::vector<int> a{1}, b{2}; std::vector<int> &r = c ? a : b; r.push_back(3); return a.size(); }

#include <string>
int pastString(int i) { std::string s = "abc"; return s.at(i); }
int trapped(int n) { if (n > 2) __builtin_trap(); return n; }
int badNumber(int) { return std::stoi("abc"); }
int tooBig(int) { return std::stoi("2147483648"); }
int badSubstr(int n) { std::string s = "abc"; return s.substr(n).size(); }

__attribute__((noinline)) int arrives(int x) { return x; }
int divideLater(int a, int b) { return 100 / arrives(b) + a; }
int indexLater(int i) { int a[3] = {1, 2, 3}; return a[arrives(i)]; }
int trapLater(int n) { if (arrives(n) > 2) __builtin_trap(); return n; }

int badRow(int i) { std::vector<std::vector<int>> g(3, std::vector<int>(2)); return g[i][0]; }
int badColumn(int j) { std::vector<std::vector<int>> g(3, std::vector<int>(2)); g[1].push_back(1); return g[2][j]; }
struct Uneven { long long n; int a[3]; };
int badElement(int i) { Uneven u[3] = {}; u[i].a[1] = 1; return u[0].a[1]; }
int unsetRow(int i) { Uneven u[3]; u[1].a[1] = 1; return u[i].a[1]; }

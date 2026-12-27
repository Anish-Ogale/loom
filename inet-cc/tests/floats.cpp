#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#define NOINLINE __attribute__((noinline))

double arithmetic(double a, double b) { return (a + b) * (a - b) / (b * b + 0.1) - -a; }
float single(float a, float b) { return (a + b) * (a - b) / (b * b + 0.1f) - -a; }
float mixed(int n, float x) { double d = n * 0.1; return d + x * n; }
int compares(double a, double b) { return (a < b) + 2 * (a <= b) + 4 * (a > b) + 8 * (a >= b) + 16 * (a == b) + 32 * (a != b); }
int notCompares(double a, double b) { return !(a < b) + 2 * !(a <= b) + 4 * !(a > b) + 8 * !(a >= b) + 16 * (a < b || a > b) + 32 * std::isunordered(a, b); }
int notANumber(double z) { double n = z / z; return compares(n, 1) + 64 * compares(n, n) + 4096 * notCompares(n, 2); }
int zeros(double z) { return (z == -z) + 2 * std::signbit(-z) + 4 * std::signbit(z) + 8 * (1 / -z < 0); }
int kinds(double x) { return std::isnan(x) + 2 * std::isinf(x) + 4 * std::isfinite(x) + 8 * std::isnormal(x) + 16 * std::signbit(x); }
int kindsSingle(float x) { return std::isnan(x) + 2 * std::isinf(x) + 4 * std::isfinite(x) + 8 * std::isnormal(x) + 16 * std::signbit(x); }
long long toInt(double x) { return (long long)x * 7 + (int)(x / 3) + (short)(x / 9) + (long long)(float)x; }
unsigned long long toUnsigned(double x) { return (unsigned long long)x + (unsigned)(x / 1e10) + (unsigned char)(x / 1e18); }
double fromInt(long long n) { return n * 0.5 + (int)n * 0.25 + (float)n + (signed char)n; }
double fromUnsigned(unsigned long long n) { return (double)n + (float)(unsigned)n + (unsigned char)n + (n > 5); }
double rounding(double x) { return std::floor(x) + 3 * std::ceil(x) + 5 * std::trunc(x) + 7 * std::round(x) + 11 * std::rint(x) + std::lround(x) + std::llrint(x); }
double functions(double x) {
  return std::sqrt(x) + std::cbrt(x) + std::sin(x) + std::cos(x) + std::tan(x) + std::atan(x) + std::exp(-x) + std::log(x) +
         std::log2(x) + std::log10(x) + std::tanh(x) + std::sinh(x) + std::cosh(x) + std::asin(1 / (x + 1)) + std::acos(1 / (x + 1)) + std::expm1(-x) + std::log1p(x);
}
float functionsSingle(float x) { return std::sqrt(x) + std::cbrt(x) + std::sin(x) + std::exp(-x) + std::log(x) + std::pow(x, 1.5f) + std::hypot(x, 2.f) + std::fmod(x, .7f); }
double twoOperands(double a, double b) { return std::pow(a, b) + std::atan2(a, b) + std::hypot(a, b) + std::fmod(a, b) + std::fmin(a, b) * 3 + std::fmax(a, b) + std::copysign(a, -b) + std::fabs(-a) + std::max(a, b) + std::min(a, b); }
long long bits(double x) { return std::bit_cast<long long>(x); }
double fromBits(long long n) { return std::bit_cast<double>(n); }
int bitsSingle(float x) { return std::bit_cast<int>(x); }

double newton(double x) { double r = x; for (int i = 0; i < 60 && std::fabs(r * r - x) > 1e-12 * x; i++) r = (r + x / r) / 2; return r; }
double pi(int n) { double s = 0; for (int i = 0; i < n; i++) s += (i % 2 ? -4.0 : 4.0) / (2 * i + 1); return s; }
NOINLINE double power(double x, int n) { return n == 0 ? 1 : n % 2 ? x * power(x, n - 1) : power(x * x, n / 2); }
double recursion(double x) { return power(x, 21) + power(1 / x, 5); }
double mean(int n) { double a[8] = {1.5, 2.5}; float f[3] = {}; for (int i = 0; i < 8; i++) a[(i * 5 + n) % 8] += i * 0.3; f[n % 3] = 2.5f; double s = 0; for (double x : a) s += x; return s / 8 + f[1]; }
double table(int i) { static const double t[5] = {0.1, -0.2, 1e300, 5e-324, 3}; static const float f[4] = {.1f, .2f}; return t[i] + f[i % 4]; }

NOINLINE double total(const std::vector<double> &v) { double s = 0; for (double x : v) s += x; return s; }
NOINLINE void scale(std::vector<double> &v, double k) { for (double &x : v) x *= k; }
double vectors(int n) { std::vector<double> v; for (int i = 0; i < n; i++) v.push_back(i * 0.1); scale(v, 1.7); v.resize(n + 2, -0.5); return total(v) + v.size(); }
double sorted(int n) { std::vector<float> v; unsigned h = n; for (int i = 0; i < n; i++) h = h * 1664525 + 1013904223, v.push_back((int)h / 1000.f); std::sort(v.begin(), v.end()); double s = 0; for (int i = 0; i < n; i++) s = s * 0.9 + v[i]; return s; }
double matrix(int n) {
  std::vector<std::vector<double>> a(n, std::vector<double>(n)), r(n, std::vector<double>(n));
  for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) a[i][j] = 1.0 / (i + j + 1);
  for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) for (int k = 0; k < n; k++) r[i][j] += a[i][k] * a[k][j];
  double s = 0;
  for (auto &row : r) s = s / 3 + total(row);
  return s;
}
struct Body { double x, v; int id; float mass; };
NOINLINE void step(std::vector<Body> &b, double dt) { for (Body &p : b) { p.v -= p.x * dt / p.mass; p.x += p.v * dt; } }
double bodies(int n) {
  std::vector<Body> b;
  for (int i = 0; i < 3; i++) b.push_back({i + 0.5, 0, i, 1.f + i});
  for (int i = 0; i < n; i++) step(b, 0.01);
  double s = 0;
  for (Body &p : b) s += p.x * p.mass + p.v * p.id;
  return s;
}
double limits(int n) { double m = std::numeric_limits<double>::infinity(), top = std::numeric_limits<double>::lowest(); for (int i = 1; i <= n; i++) m = std::min(m, i * 1.5), top = std::max(top, -1.0 / i); return m + top; }
// Operands that are the results of calls, so that the operations wait in the net.
NOINLINE double arrives(double x) { return x; }
double later(double a, double b) { return arrives(a) * 3 + arrives(b) / arrives(a) - std::sqrt(arrives(b)) + (arrives(a) < arrives(b) ? arrives(a) : 2) + (int)arrives(b); }
double fibd(int n) { return n < 2 ? n * 0.5 : fibd(n - 1) + fibd(n - 2); }
bool isTrue(float x) { return x; }

#include <cstdint>

int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int sum(int n) {
  int s = 0;
  for (int i = 0; i < n; i++) s += i;
  return s;
}

int gcd(int a, int b) {
  while (b) {
    int t = a % b;
    a = b;
    b = t;
  }
  return a;
}

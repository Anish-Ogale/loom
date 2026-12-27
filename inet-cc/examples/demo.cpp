#include <algorithm>
#include <string>
#include <vector>

int square(int x) { return x * x + 1; }

int swapTwo(int n) { // an array
  int a[2] = {n, 7};
  std::swap(a[0], a[1]);
  return a[0] * 10 + a[1];
}

int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int sortNumbers(int n) { // a vector: 52914 -> 12459
  std::vector<int> v;
  for (; n > 0; n /= 10) v.push_back(n % 10);
  std::sort(v.begin(), v.end());
  int r = 0;
  for (int x : v) r = r * 10 + x;
  return r;
}

int countVowels(int n) { // a string
  std::string s = "interaction nets";
  for (int i = 0; i < n; i++) s += " are fun";
  int k = 0;
  for (char c : s)
    if (std::string("aeiou").find(c) != std::string::npos) k++;
  return k;
}

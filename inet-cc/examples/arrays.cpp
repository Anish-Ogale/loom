// Local arrays become trees; see --emit=trees and --emit=linear.
int writeRead(int i, int j) {
  int a[4] = {};
  a[i] = 5;
  a[j] = 7;
  return a[i]; // 7 if i == j, otherwise 5
}

int sieve(int n) { // number of primes below n, n <= 1000
  bool composite[1000] = {};
  int count = 0;
  for (int i = 2; i < n; i++) {
    if (composite[i]) continue;
    count++;
    for (int j = i * i; j < n; j += i) composite[j] = true;
  }
  return count;
}

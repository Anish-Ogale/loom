#include <algorithm>
#include <vector>

// Takes the vector's size and tree, and returns the new ones.
void quickSort(std::vector<int> &v, int lo, int hi) {
  if (lo >= hi) return;
  int pivot = v[(lo + hi) / 2], i = lo, j = hi;
  while (i <= j) {
    while (v[i] < pivot) i++;
    while (v[j] > pivot) j--;
    if (i <= j) std::swap(v[i++], v[j--]);
  }
  quickSort(v, lo, j);
  quickSort(v, i, hi);
}

int median(int n) { // of n made-up numbers
  std::vector<int> v;
  for (int i = 0; i < n; i++) v.push_back(i * 7919 % 1009);
  quickSort(v, 0, n - 1);
  return v[n / 2];
}

int pushTwo(int n) {
  std::vector<int> v;
  v.push_back(n);
  v.push_back(n + 1);
  return v[1];
}

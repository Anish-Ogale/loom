#include <algorithm>
#include <string>
#include <vector>
using Grid = std::vector<std::vector<int>>;

// Graph search: which places can be reached from `at`?
__attribute__((noinline)) void visit(const Grid &next, std::vector<int> &seen, int at) {
  if (seen[at]) return;
  seen[at] = 1;
  for (int to : next[at]) visit(next, seen, to);
}
int reachable(int n) { // even places are joined to even ones, odd to odd ones
  Grid next(n);
  for (int i = 0; i + 2 < n; i++) next[i].push_back(i + 2), next[i + 2].push_back(i);
  std::vector<int> seen(n);
  visit(next, seen, 0);
  return std::count(seen.begin(), seen.end(), 1);
}

// Backtracking: place n queens that do not attack each other.
__attribute__((noinline)) int place(std::vector<std::string> &board, int row) {
  int n = board.size(), found = 0;
  if (row == n) return 1;
  for (int c = 0; c < n; c++) {
    bool ok = true;
    for (int r = 0; r < row; r++)
      for (int d = -1; d <= 1; d++) {
        int at = c + d * (row - r);
        if (at >= 0 && at < n && board[r][at] == 'Q') ok = false;
      }
    if (!ok) continue;
    board[row][c] = 'Q';
    found += place(board, row + 1);
    board[row][c] = '.';
  }
  return found;
}
int queens(int n) {
  std::vector<std::string> board(n, std::string(n, '.'));
  return place(board, 0);
}

int matrix(int n) { // the sum of all elements of a * a
  Grid a(n, std::vector<int>(n)), c = a;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) a[i][j] = (i * j) % 10;
  int sum = 0;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) {
      for (int k = 0; k < n; k++) c[i][j] += a[i][k] * a[k][j];
      sum += c[i][j];
    }
  return sum;
}

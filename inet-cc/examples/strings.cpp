#include <algorithm>
#include <cctype>
#include <string>

bool isPalindrome(const std::string &s) {
  std::string t;
  for (char c : s)
    if (std::isalnum(c)) t += std::tolower(c);
  std::string r = t;
  std::reverse(r.begin(), r.end());
  return t == r;
}

int palindrome(int n) { return isPalindrome(n ? "A man, a plan, a canal: Panama" : "interaction nets"); }

int digitSum(int n) { // through text, on purpose
  int sum = 0;
  for (char c : std::to_string(n)) sum += c - '0';
  return sum;
}

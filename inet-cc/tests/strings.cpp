#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>
using std::string;
#define NOINLINE __attribute__((noinline))

NOINLINE int64_t digest(const string &s) { int64_t h = s.size(); for (char c : s) h = (h * 131 + (unsigned char)c) % 1000000007; return h; }
int sign(int x) { return (x > 0) - (x < 0); }

int64_t build(int n) { string s = "hello"; s += ' '; s += "world"; s.push_back('!'); s = s + " x" + '-' + s; s = "<" + s; s.append(3, '.').append("abcdef", 2); s[0] = 'A' + n; return digest(s); }
int64_t constructors(int n) { string a, b(n, 'z'), c("abc\0def", 7), d(c, 2), e(c, 1, 3), f(c.begin() + 1, c.end()), g{'x', 'y'}, h(b); h += a; b = 'q'; a = "new"; a.assign(c); return digest(a) + 2 * digest(b) + 3 * digest(c) + 5 * digest(d) + 7 * digest(e) + 11 * digest(f) + 13 * digest(g) + 17 * digest(h); }
int64_t choose(int n) { string s = n > 3 ? "yes" : "nope"; const char *names[1]; (void)names; const char *t = n % 3 == 0 ? "zero" : n % 3 == 1 ? "one" : "two"; return digest(s) * 3 + digest(string(t) + s); }
int64_t editing(int n) { string s = "interaction nets"; s.insert(5, "--"); s.insert(0, s); s.insert(s.begin() + 1, 'Q'); s.erase(3, 4); s.erase(s.begin()); s.erase(s.end() - 2, s.end()); s.replace(2, 3, "REPLACED"); s.replace(0, n, s); s.insert(2, n, '*'); s.resize(s.size() + 2, '+'); s.pop_back(); return digest(s); }
int64_t searching(int n) {
  string s = "the cat sat on the mat"; int64_t h = 0;
  auto add = [&](size_t x) { h = (h * 31 + (x == string::npos ? 77 : x)) % 1000000007; };
  add(s.find("the")); add(s.find("the", n)); add(s.find('t', n)); add(s.find("dog")); add(s.find("")); add(s.find("", 100)); add(s.find(string("mat")));
  add(s.rfind("the")); add(s.rfind("the", 5)); add(s.rfind('t')); add(s.rfind('t', n)); add(s.rfind("")); add(s.rfind('z'));
  add(s.find_first_of("xyzo")); add(s.find_first_not_of("the ")); add(s.find_last_of("aeiou")); add(s.find_last_not_of("tam")); add(s.find_first_not_of('t')); add(s.find_last_of("a", n)); add(string().rfind('a')); add(string().find_last_not_of("a"));
  return h;
}
int comparing(int n) { string a = "apple", b = n ? "apples" : "apple", c = "\xff"; int r = 0; for (bool x : {a == b, a != b, a < b, a > b, a <= b, a >= b, a == "apple", "apple" == b, a < "b", "b" < a, c > a, a.starts_with("app"), a.ends_with("ple"), a.ends_with('x'), b.starts_with(a), a.starts_with("apple pie")}) r = r * 2 + x; return r * 10 + sign(a.compare(b)) + 3 * sign(b.compare("apple")) + sign(a.compare(1, 2, "pp")); }
int64_t numbers(int64_t n) { string s = std::to_string(n) + "," + std::to_string((unsigned)n) + "," + std::to_string(-7) + "," + std::to_string(0) + "," + std::to_string((uint64_t)n); return digest(s); }
int64_t parsing(int n) { size_t end = 0; int64_t r = std::stoi("  -123abc", &end); r = r * 100 + end; r += std::stoi(std::to_string(n)) + std::stoi("ff", nullptr, 16) + std::stoi("0x1F", nullptr, 0) + std::stoll("-9223372036854775808") / 1000 + std::stoi("+2147483647") + std::stoi("-2147483648"); return r + (int64_t)std::stoul("101", nullptr, 2); }
int64_t characters(int n) { int64_t h = 0; for (int c = 0; c < 128; c += 1 + n) { int m = !!isdigit(c) + 2 * !!isalpha(c) + 4 * !!isspace(c) + 8 * !!ispunct(c) + 16 * !!std::isupper(c) + 32 * !!isxdigit(c) + 64 * !!isalnum(c) + 128 * !!iscntrl(c); h = (h * 31 + m + std::tolower(c) + toupper(c)) % 1000003; } return h; }

NOINLINE bool palindrome(const string &s) { string t; for (char c : s) if (std::isalnum(c)) t += std::tolower(c); return std::equal(t.begin(), t.begin() + t.size() / 2, t.rbegin()); }
int palindromes(int n) { return palindrome("A man, a plan, a canal: Panama") + 2 * palindrome("not one") + 4 * palindrome("") + 8 * palindrome(string(n, 'a') + "b" + string(n, 'a')); }
NOINLINE string caesar(string s, int k) { for (char &c : s) if (islower(c)) c = 'a' + (c - 'a' + k + 26) % 26; return s; }
int64_t cipher(int n) { string s = "attack at dawn", t = caesar(s, n); return digest(t) * 2 + (caesar(t, -n) == s); }
int64_t sortLetters(int n) { string s = "interaction"; s += 'a' + n; std::sort(s.begin(), s.end()); std::reverse(s.begin(), s.begin() + 4); std::swap(s[0], s[5]); return digest(s) + std::count(s.begin(), s.end(), 'i'); }
int64_t bigFactorial(int n) { string r = "1"; for (int f = 2; f <= n; f++) { int carry = 0; for (int i = r.size() - 1; i >= 0; i--) { int x = (r[i] - '0') * f + carry; r[i] = '0' + x % 10; carry = x / 10; } while (carry) { r.insert(r.begin(), '0' + carry % 10); carry /= 10; } } return digest(r); }
int commonLength(int n) { string a = "interaction", b = "integration" + string(n, 'n'); std::vector<int> row(b.size() + 1); for (char c : a) { int last = 0; for (size_t j = 1; j <= b.size(); j++) { int keep = row[j]; row[j] = c == b[j - 1] ? last + 1 : std::max(row[j], row[j - 1]); last = keep; } } return row[b.size()]; }
int words(int n) { string s = "  one two   three " + string(n, 'x'); int count = 0; size_t i = 0, longest = 0; while ((i = s.find_first_not_of(' ', i)) != string::npos) { size_t e = s.find(' ', i); if (e == string::npos) e = s.size(); longest = std::max(longest, s.substr(i, e - i).size()); count++; i = e; } return count * 100 + longest; }
struct Parser { // recursive, by reference
  const string s; size_t at = 0;
  explicit Parser(const string &t) : s(t) {}
  NOINLINE int factor() { if (s[at] == '(') { at++; int v = sum(); at++; return v; } int v = 0; while (isdigit(s[at])) v = v * 10 + (s[at++] - '0'); return v; }
  NOINLINE int product() { int v = factor(); while (s[at] == '*' || s[at] == '/') { char op = s[at++]; int w = factor(); v = op == '*' ? v * w : v / w; } return v; }
  NOINLINE int sum() { int v = product(); while (s[at] == '+' || s[at] == '-') { char op = s[at++]; int w = product(); v = op == '+' ? v + w : v - w; } return v; }
};
int calculate(int n) { Parser p("2*(3+" + std::to_string(n) + ")-10/(4-2)"); return p.sum(); }
NOINLINE int vowels(const char *s) { int k = 0; for (; *s; s++) k += string("aeiou").find(*s) != string::npos; return k; }
int literals(int n) { using namespace std::string_literals; string s = "queue"; return vowels("education") * 100 + vowels(s.c_str()) * 10 + ("a\0b"s).size() + n; }
int64_t moves(int n) { string a = "first", b = "second"; std::swap(a, b); string c = std::move(a); a = "again"; a.swap(b); c += c; b = b; return digest(a) + 3 * digest(b) + 5 * digest(c) + n; }
int terminator(int n) { string s = "abc"; s += 'd'; s.pop_back(); s.pop_back(); int k = 0; while (s[k]) k++; return k * 10 + s.c_str()[2] + s[s.size()] + n; }

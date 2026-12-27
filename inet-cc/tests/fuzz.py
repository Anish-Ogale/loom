"""Generate random integer programs without undefined behaviour and compare with native C++."""
import argparse, os, random, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from common import native, net
ap = argparse.ArgumentParser()
ap.add_argument("inetcc"); ap.add_argument("--count", type=int, default=40); ap.add_argument("--seed", type=int, default=1)
ap.add_argument("--arrays", action="store_true", help="also use local arrays")
ap.add_argument("--vectors", action="store_true", help="also use std::vector, and pass vectors to functions")
ap.add_argument("--strings", action="store_true", help="also use std::string")
ap.add_argument("--nested", action="store_true", help="also use vectors of vectors and of strings")
ap.add_argument("--floats", action="store_true", help="also use float and double")
o = ap.parse_args()
R = random.Random(o.seed)
TYPES = ["uint8_t", "int8_t", "uint16_t", "int16_t", "uint32_t", "int32_t", "uint64_t", "int64_t", "bool"]

HELPERS = """#include <vector>
#include <algorithm>
#define N template <class T> __attribute__((noinline))
N void poke(std::vector<T> &v, T x) { v[(uint64_t)x % v.size()] += x; if (x & 1) v.push_back(x); }
N std::vector<T> turned(std::vector<T> v) { for (size_t i = 0, j = v.size() - 1; i < j; i++, j--) std::swap(v[i], v[j]); return v; }
N void join(std::vector<T> &to, const std::vector<T> &from) { if (to.size() > 30) to.resize(2); size_t n = from.size(); for (size_t i = 0; i < n && i < 9; i++) to.push_back(from[i]); }
"""

TEXT = """#include <string>
#define O __attribute__((noinline))
O std::string shout(std::string s, size_t k) { for (size_t i = k; i < s.size(); i += 2) s[i] = std::toupper(s[i]); return s + "!"; }
O uint64_t number(const std::string &s) { size_t i = s.find_first_of("0123456789"); return i == std::string::npos ? s.size() : std::stoull(s.substr(i, 9)); }
"""

NESTED = """#include <string>
#include <vector>
#include <algorithm>
#define O __attribute__((noinline))
using Row = std::vector<int>; using Grid = std::vector<Row>; using Words = std::vector<std::string>;
O void bump(Row &r, int x) { for (int &v : r) v ^= x; if (r.size() < 9) r.push_back(x); }
O void mix(Grid &g, Row &r, size_t k) { size_t i = k % g.size(); if (&r != &g[i]) r = g[i]; if (r.size()) r[k % r.size()]++; }
O Grid flip(Grid g) { std::reverse(g.begin(), g.end()); for (auto &r : g) if (r.size() > 2) std::swap(r[0], r[2]); return g; }
O uint64_t walk(const Grid &g, size_t i, int depth) { if (!depth) return i; uint64_t s = i; for (int x : g[i]) s = s * 5 + walk(g, (unsigned)x % g.size(), depth - 1); return s; }
O void fold(Grid &g, size_t i) { if (i + 1 >= g.size()) return; if (g[i].size() < 9) g[i].push_back(g[i + 1].size()); fold(g, i + 1); g[i + 1].insert(g[i + 1].begin(), i); if (g[i + 1].size() > 9) g[i + 1].resize(4); }
O std::string glue(const Words &w, size_t i) { return i >= w.size() ? std::string() : w[i].substr(0, 5) + glue(w, i + 1); }
"""

# NaN has many bit patterns, and C++ does not say which one comes out: key() sees only one.
FLOATS = """#include <bit>
#include <cmath>
#include <vector>
#define F __attribute__((noinline))
inline uint64_t key(double x) { return x != x ? 7 : std::bit_cast<uint64_t>(x); }
inline uint64_t whole(double x) { return x > -9e18 && x < 9e18 ? (int64_t)x : x > 0 && x < 1.8e19 ? (uint64_t)x : 5; }
F double blend(double a, float b) { return a * 0.75 + b; }
F void smooth(std::vector<double> &v, double k) { for (size_t i = 1; i < v.size(); i++) v[i] = (v[i] + v[i - 1]) * k; }
F double power(double x, unsigned n) { return n ? x * power(x, n - 1) : 1; }
"""

class Gen:
    def __init__(self, k): self.k, self.n, self.arr, self.vec, self.str, self.grid = k, 0, [], [], [], []
    def item(self, vs, d): # an element, always in range
        a, n = R.choice(self.arr)
        if n is None: n = f"{a}.size()" # vectors never become empty
        return f"{a}[(uint64_t)({self.expr(vs, d)}) % {n}]"
    def decls(self):
        for i in range(R.randint(1, 3) if o.arrays else 0):
            t, n = R.choice(TYPES[:8]), R.choice([1, 2, 3, 5, 8, 13, 40])
            init = ", ".join(f"({t}){R.getrandbits(64)}ull" for _ in range(R.choice([0, 1, n])))
            yield f"  {t} m{i}[{n}] = {{{init}}};"
            self.arr.append((f"m{i}", n))
        self.vec = []
        for i in range(R.randint(1, 3) if o.vectors else 0):
            t = R.choice(TYPES[:8] if not self.vec or R.random() < .4 else [self.vec[0][1]])
            init = ", ".join(f"({t}){R.getrandbits(64)}ull" for _ in range(R.randint(1, 9)))
            yield f"  std::vector<{t}> w{i} = {{{init}}};"
            self.vec.append((f"w{i}", t))
            self.arr.append((f"w{i}", None))
        self.str = [f"s{i}" for i in range(R.randint(2, 3) if o.strings else 0)]
        for s in self.str: yield f"  std::string {s} = {self.text()};"
        self.grid = [f"g{i}" for i in range(R.randint(1, 2) if o.nested else 0)]
        for g in self.grid: yield f"  Grid {g} = {{{', '.join(self.row() for _ in range(R.randint(1, 4)))}}};"
        if self.grid: yield "  Words t = {" + ", ".join(self.text() for _ in range(R.randint(1, 4))) + "};"
    def row(self): return "Row{" + ", ".join(str(R.randint(-9, 99)) for _ in range(R.randint(0, 5))) + "}"
    def nested_op(self, vs):
        g, h = R.choice(self.grid), R.choice(self.grid)
        num = lambda: f"(uint64_t)({self.expr(vs, 1)})"
        row = lambda g: f"{g}[{num()} % {g}.size()]" # grids and t never become empty
        e, a, b, s, u = f"(int)({self.expr(vs, 1)})", row(g), row(h), row("t"), row("t")
        return R.choice([f"{{ Row &r1 = {a}; if (r1.size()) r1[{num()} % r1.size()] = {e}; }}", f"{{ Row &r1 = {a}; if (r1.size()) r = r * 31 + r1[{num()} % r1.size()]; }}",
                         f"{a} = {b};", f"std::swap({a}, {b});", f"{a} = std::move({b}); {a}.push_back(1);" if g != h else f"{a}.clear();", f"{g} = {h};", f"{g} = flip({h});", f"std::swap({g}, {h});",
                         f"{g}.push_back({b});", f"{g}.push_back({self.row()});", f"{g}.insert({g}.begin() + {num()} % {g}.size(), {b});", f"if ({g}.size() > 1) {g}.erase({g}.begin() + {num()} % {g}.size());",
                         f"{g}.resize({R.randint(1, 6)}, {b});", f"bump({a}, {e});", f"mix({h}, {a}, {num()});", f"fold({g}, 0);", f"r += walk({g}, {num()} % {g}.size(), 2);",
                         f"std::sort({g}.begin(), {g}.end());", f"{{ Row &r1 = {a}; std::sort(r1.begin(), r1.end()); }}", f"for (auto &r1 : {g}) for (int &x : r1) x = x * 3 + (int)r;",
                         f"r = r * 5 + ({a} == {b}) + 2 * ({a} < {b}) + 4 * ({g} == {h});", f"{{ Grid z({g}.begin(), {g}.begin() + {num()} % {g}.size()); z.push_back({a}); {h} = z; }}",
                         f"{s} += {u};", f"{s} = {self.text()};", f"std::swap({s}, {u});", f"t.push_back({s} + {self.text()});", f"if (t.size() > 1) t.erase(t.begin() + {num()} % t.size());",
                         f"std::sort(t.begin(), t.end());", f"{s} = glue(t, 0);", f"{{ std::string &q = {s}; if (q.size()) q[{num()} % q.size()] = '#'; }}", f"r = r * 7 + ({s} < {u}) + {s}.size();"]) + \
            f" while ({g}.size() > 9) {g}.pop_back(); while (t.size() > 7) t.pop_back(); for (auto &q : t) if (q.size() > 30) q.resize(5); for (auto &q : {g}) if (q.size() > 20) q.resize(4);"
    def text(self): return '"' + "".join(R.choice("aab b1,") for _ in range(R.randint(0, 7))) + '"'
    def string_op(self, vs):
        s, t = R.choice(self.str), R.choice(self.str)
        num = lambda: f"(uint64_t)({self.expr(vs, 1)})"
        at = f"({num()} % ({s}.size() + 1))"
        ch = f"\"ab 1,\"[{num()} % 5]"
        what = R.choice([t, self.text(), ch])
        where = R.choice([what, f"{what}, {at}"])
        find = R.choice(["find", "rfind", "find_first_of", "find_last_of", "find_first_not_of", "find_last_not_of"])
        return R.choice([f"{s} += {what};", f"{s} = {t} + {what};", f"{s} = {self.text()} + {t};", f"{s}.insert({at}, {R.choice([t, self.text()])});",
                         f"{s}.erase({at}, {num()} % 5);", f"{s}.replace({at}, {num()} % 5, {R.choice([t, self.text()])});", f"{s} = {t}.substr({num()} % ({t}.size() + 1), {num()} % 9);",
                         f"r = r * 31 + {s}.{find}({where});", f"r = r * 31 + {s}.{find}({where});", f"r = r * 3 + ({s} < {t}) + 2 * ({s} == {what if what != ch else t});",
                         f"{s} += std::to_string({num()});", f"if (!{s}.empty()) {s}.pop_back();", f"{s} = shout({t}, {num()} % 7);", f"for (char &c : {s}) if (c == {ch}) c = 'z';",
                         f"{s} = {num()} & 1 ? {self.text()} : {self.text()};", f"std::swap({s}, {t});", f"{s}.resize({num()} % 12, {ch});", f"r += number({s});"]) + f" if ({s}.size() > 60) {s}.resize(9);"
    def vector_op(self, vs):
        v, t = R.choice(self.vec)
        w = R.choice([x for x, u in self.vec if u == t])
        e = f"({t})({self.expr(vs, 1)})"
        return R.choice([f"{v}.push_back({e});", f"{v}.push_back({v}[0]);", f"if ({v}.size() > 1) {v}.pop_back();", f"{v} = {w};",
                         f"poke({v}, {e});", f"{v} = turned({w});", f"join({v}, {w});", f"{v}.resize({R.randint(1, 12)}, {e});",
                         f"{v}.insert({v}.begin() + {v}.size() / 2, {e});", f"if ({v}.size() > 2) {v}.erase({v}.begin() + 1);",
                         f"for (auto &x : {v}) x = x * 3 + {e};", f"{v}[0] = std::max({v}[0], {v}.back());",
                         f"{{ std::vector<{t}> z({v}); z.push_back({e}); {v}.swap(z); }}", f"if ({v}.size() > 40) {v}.resize(3);"])
    def expr(self, vs, d):
        if self.arr and R.random() < .15: return f"((uint64_t){self.item(vs, max(d - 1, 0))})"
        if d == 0 or R.random() < .15:
            return R.choice(vs) if R.random() < .75 else f"{R.choice([0, 1, 2, 7, 255, 65535, 2**31, 2**63, 2**64 - 1, R.getrandbits(64)])}ull"
        e = lambda: self.expr(vs, d - 1)
        s = lambda: f"(int64_t)({e()})"
        c = R.randrange(9)
        if c < 3: return f"((uint64_t)({e()}) {R.choice('+-*&|^')} (uint64_t)({e()}))"
        if c == 3: return f"((uint64_t)({e()}) {R.choice(['<<', '>>'])} (({e()}) & 63))"
        if c == 4: return f"((uint64_t)({e()}) {R.choice('/%')} ((uint64_t)({e()}) | 1))"
        if c == 5: return f"({s()} {R.choice('/%')} (int64_t)((({e()}) & 15) + 1))"
        if c == 6: return f"(({s()} {R.choice(['<', '<=', '>', '>=', '==', '!='])} {s()}) ? {e()} : {e()})"
        if c == 7: return f"(uint64_t)({R.choice(TYPES)})({e()})"
        return f"((int32_t)({e()}) >> (({e()}) & 31))"
    def real(self, vs, d):
        if d == 0 or R.random() < .15:
            return R.choice([f"(double)({R.choice(TYPES)})({self.expr(vs, 0)})", f"(float)({R.choice(TYPES)})({self.expr(vs, 0)})", "d", "d", "e", "e", "q[0]", f"q[(uint64_t)({self.expr(vs, 0)}) % q.size()]", f"p[(uint64_t)({self.expr(vs, 0)}) % 5]",
                             R.choice(["0.0", "-0.0", "0.1", "1e-310", "3.5f", "1e30f", "-2.5", "1e308"])])
        e = lambda: self.real(vs, d - 1)
        return R.choice([f"({e()} {R.choice('+-*/')} {e()})", f"({e()} {R.choice('+-*/')} {e()})", f"((float){e()} {R.choice('+-*/')} (float){e()})", f"(-{e()})",
                         f"std::{R.choice(['floor', 'ceil', 'trunc', 'round', 'rint', 'fabs', 'sqrt', 'cbrt', 'sin', 'atan', 'exp'])}({e()})", f"(double)std::{R.choice(['sqrt', 'floor', 'cos'])}((float){e()})",
                         f"({e()} {R.choice(['<', '<=', '>', '>=', '==', '!='])} {e()} ? {e()} : {e()})", f"(!({e()} {R.choice(['<', '<=', '>', '>='])} {e()}) ? {e()} : {e()})",
                         f"std::{R.choice(['fmod', 'hypot', 'copysign'])}((double){e()}, (double){e()})", f"blend({e()}, {e()})", f"power({e()}, (uint64_t)({self.expr(vs, 0)}) % 6)"])
    def float_op(self, vs):
        e = self.real(vs, 2)
        return R.choice([f"d = {e};", f"e = {e};", f"d += {e};", f"e *= {e};", f"r = r * 31 + key({e});", f"r += whole({e});", f"p[(uint64_t)({self.expr(vs, 1)}) % 5] = {e};", f"q[(uint64_t)({self.expr(vs, 1)}) % q.size()] = {e};",
                         f"q.push_back({e}); if (q.size() > 9) q.resize(3);", f"smooth(q, {e});", f"for (double &x : q) x = x / 2 + {e};", f"if ({e} < {self.real(vs, 1)}) r ^= 77; else d = 1.5;"])
    def block(self, vs, d, loops, ind):
        out, vs = [], list(vs)
        p = "  " * ind
        for _ in range(R.randint(1, 4)):
            if o.floats and R.random() < .5:
                out.append(p + self.float_op(vs))
                continue
            if o.strings and self.str and R.random() < .35:
                out.append(p + self.string_op(vs))
                continue
            if self.grid and R.random() < .4:
                out.append(p + self.nested_op(vs))
                continue
            if self.arr and self.vec and R.random() < .3:
                out.append(p + self.vector_op(vs))
                continue
            if self.arr and R.random() < .35:
                out.append(f"{p}{self.item(vs, 1)} = {self.expr(vs, 2)};")
                continue
            c = R.randrange(8)
            if c < 3:
                v = f"v{self.n}"; self.n += 1
                out.append(f"{p}{R.choice(TYPES)} {v} = {self.expr(vs, 2)};"); vs.append(v)
            elif c < 5: out.append(f"{p}{R.choice([v for v in vs if v[0] != 'i'])} = {self.expr(vs, 3)};")
            elif d and c == 5:
                out += [f"{p}if (({self.expr(vs, 2)}) & 1) {{", *self.block(vs, d - 1, loops, ind + 1), f"{p}}} else {{", *self.block(vs, d - 1, loops, ind + 1), f"{p}}}"]
            elif d and c == 6 and loops < 2:
                i = f"i{self.n}"; self.n += 1
                esc = f"{p}  if ((({self.expr(vs + [i], 1)}) & 7) == 3) {R.choice(['break', 'continue'])};"
                out += [f"{p}for (int {i} = 0; {i} < {R.randint(1, 6)}; {i}++) {{", esc, *self.block(vs + [i], d - 1, loops + 1, ind + 1), f"{p}}}"]
            elif d and c == 7:
                out.append(f"{p}switch (({self.expr(vs, 2)}) % 5) {{")
                for q in R.sample(range(5), 3):
                    out += [f"{p}case {q}: {{", *self.block(vs, d - 1, loops, ind + 1), f"{p}}} {R.choice(['break;', '[[fallthrough]];'])}"]
                out += [f"{p}default: break;", f"{p}}}"]
            elif self.k and loops == 0:
                out.append(f"{p}{R.choice([v for v in vs if v[0] != 'i'])} = f{R.randrange(self.k)}({self.expr(vs, 1)}, {self.expr(vs, 1)});")
        return out
    def fn(self):
        decls = list(self.decls())
        if o.floats: decls.append("  double d = a; float e = b; float p[5] = {1, 0.1f}; std::vector<double> q = {0.5, d, e};")
        body = decls + self.block(["a", "b", "r"], 3, 0, 1)
        body += [f"  for (int i = 0; i < (int){n or a + '.size()'}; i++) r = r * 31 + (uint64_t){a}[i];" for a, n in self.arr]
        body += [f"  r = r * 31 + {s}.size(); for (char c : {s}) r = r * 31 + (unsigned char)c;" for s in self.str]
        body += [f"  for (auto &q : {g}) {{ r = r * 31 + q.size(); for (int x : q) r = r * 31 + x; }}" for g in self.grid]
        if self.grid: body.append("  for (auto &q : t) { r = r * 31 + q.size(); for (char x : q) r = r * 31 + x; }")
        if o.floats: body.append("  r = r * 31 + key(d) + 3 * key(e); for (double x : q) r = r * 31 + key(x); for (float x : p) r = r * 31 + key(x);")
        t = lambda: R.choice(TYPES)
        return "\n".join([f"{t()} f{self.k}({t()} a, {t()} b) {{", "  uint64_t r = 0;", *body, "  return r ^ a ^ ((uint64_t)b << 1);", "}"])

with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, "fuzz.cpp")
    with open(src, "w") as fh: fh.write("#pragma clang diagnostic ignored \"-Weverything\"\n#include <cstdint>\n" + (HELPERS if o.vectors else "") + (TEXT if o.strings else "") + (NESTED if o.nested else "") + (FLOATS if o.floats else "") + "\n".join(Gen(k).fn() for k in range(o.count)))
    calls = [(f"f{k}", [R.choice([0, 1, 200, R.getrandbits(63), -R.getrandbits(62)]) for _ in "ab"]) for k in range(o.count) for _ in range(3)]
    want, bad = native(src, calls, tmp), 0
    with ThreadPoolExecutor(4) as pool:
        got = list(pool.map(lambda c: net(o.inetcc, src, *c, "--max-nodes=20000000"), calls))
    for (f, a), w, (rc, out, err) in zip(calls, want, got):
        if rc or out != w:
            bad += 1
            print(f"FAIL seed {o.seed} {f}{tuple(a)}: native {w}, net {out or [l[-200:] for l in err.splitlines() if 'error:' in l]}")
print(f"seed {o.seed}: {len(calls) - bad} of {len(calls)} passed")
sys.exit(bool(bad))

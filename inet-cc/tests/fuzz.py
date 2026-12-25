"""Generate random integer programs without undefined behaviour and compare with native C++."""
import argparse, os, random, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from common import native, net
ap = argparse.ArgumentParser()
ap.add_argument("inetcc"); ap.add_argument("--count", type=int, default=40); ap.add_argument("--seed", type=int, default=1)
ap.add_argument("--arrays", action="store_true", help="also use local arrays")
o = ap.parse_args()
R = random.Random(o.seed)
TYPES = ["uint8_t", "int8_t", "uint16_t", "int16_t", "uint32_t", "int32_t", "uint64_t", "int64_t", "bool"]

class Gen:
    def __init__(self, k): self.k, self.n, self.arr = k, 0, []
    def item(self, vs, d): # an element, always in range
        a, n = R.choice(self.arr)
        return f"{a}[(uint64_t)({self.expr(vs, d)}) % {n}]"
    def decls(self):
        for i in range(R.randint(1, 3) if o.arrays else 0):
            t, n = R.choice(TYPES[:8]), R.choice([1, 2, 3, 5, 8, 13, 40])
            init = ", ".join(f"({t}){R.getrandbits(64)}ull" for _ in range(R.choice([0, 1, n])))
            yield f"  {t} m{i}[{n}] = {{{init}}};"
            self.arr.append((f"m{i}", n))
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
    def block(self, vs, d, loops, ind):
        out, vs = [], list(vs)
        p = "  " * ind
        for _ in range(R.randint(1, 4)):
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
        body = decls + self.block(["a", "b", "r"], 3, 0, 1)
        body += [f"  for (int i = 0; i < {n}; i++) r = r * 31 + (uint64_t){a}[i];" for a, n in self.arr]
        t = lambda: R.choice(TYPES)
        return "\n".join([f"{t()} f{self.k}({t()} a, {t()} b) {{", "  uint64_t r = 0;", *body, "  return r ^ a ^ ((uint64_t)b << 1);", "}"])

with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, "fuzz.cpp")
    with open(src, "w") as fh: fh.write("#pragma clang diagnostic ignored \"-Weverything\"\n#include <cstdint>\n" + "\n".join(Gen(k).fn() for k in range(o.count)))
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

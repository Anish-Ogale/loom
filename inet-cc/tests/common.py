import os, subprocess
CXX = os.environ.get("CXX", "clang++")
HARNESS = """
#include <cstdio>
#include <cstdlib>
#include <type_traits>
template <class T> void show(T v) {
  if constexpr (std::is_same_v<T, bool>) std::printf("%d\\n", (int)v);
  else if constexpr (std::is_same_v<T, double>) std::printf("%.17g\\n", v);
  else if constexpr (std::is_same_v<T, float>) std::printf("%.9g\\n", v);
  else std::printf("%lld\\n", (long long)(std::make_signed_t<T>)v);
}
"""

def native(src, calls, tmp):
    """Compile `src` normally and return the result of every (function, args) call."""
    lit = lambda a: f"std::strtod(\"{a!r}\", nullptr)" if isinstance(a, float) else f"(decltype(0ll))({a}ull)" if a >= 0 else f"(-{-a}ll)"
    main = "".join(f"  show({f}({', '.join(map(lit, a))}));\n" for f, a in calls)
    cpp, exe = os.path.join(tmp, "h.cpp"), os.path.join(tmp, "h")
    with open(cpp, "w") as fh:
        fh.write(f'#include "{os.path.abspath(src)}"\n{HARNESS}int main() {{\n{main}}}\n')
    subprocess.run([CXX, "-std=c++20", "-O1", "-ffp-contract=off", "-w", "-o", exe, cpp], check=True)
    out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
    assert len(out) == len(calls)
    return out

CORES = os.environ.get("INETCC_CORES") # e.g. 4: also run on that many, and compare the interaction counts

if CORES: os.environ.setdefault("INETCC_SHARE", "1") # small programs would not share work otherwise

def net(inetcc, src, fn, args, *flags):
    def go(*more):
        r = subprocess.run([inetcc, src, "--fn", fn, *flags, *more, "--", *map(str, args)],
                           capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout.strip(), r.stderr.strip()
    if not CORES: return go()
    one, many = go("--count"), go("--count", f"--cores={CORES}")
    counts = [next((l for l in (x[1] + "\n" + x[2]).splitlines() if l.startswith("interactions")), "") for x in (one, many)]
    if "ThreadSanitizer" in many[2]: return 99, "", many[2]
    if one[0] == 0 and (many[0] != 0 or counts[0] != counts[1] or not counts[0]):
        return 98, "", f"{CORES} cores differ from one: {counts} {many[2][:200]}"
    return many[0], many[1].split("\n")[0], many[2]

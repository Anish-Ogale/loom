import os, subprocess
CXX = os.environ.get("CXX", "clang++")
HARNESS = """
#include <cstdio>
#include <type_traits>
template <class T> void show(T v) {
  if constexpr (std::is_same_v<T, bool>) std::printf("%d\\n", (int)v);
  else std::printf("%lld\\n", (long long)(std::make_signed_t<T>)v);
}
"""

def native(src, calls, tmp):
    """Compile `src` normally and return the result of every (function, args) call."""
    lit = lambda a: f"(decltype(0ll))({a}ull)" if a >= 0 else f"(-{-a}ll)"
    main = "".join(f"  show({f}({', '.join(map(lit, a))}));\n" for f, a in calls)
    cpp, exe = os.path.join(tmp, "h.cpp"), os.path.join(tmp, "h")
    with open(cpp, "w") as fh:
        fh.write(f'#include "{os.path.abspath(src)}"\n{HARNESS}int main() {{\n{main}}}\n')
    subprocess.run([CXX, "-std=c++20", "-O1", "-w", "-o", exe, cpp], check=True)
    out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
    assert len(out) == len(calls)
    return out

def net(inetcc, src, fn, args, *flags):
    r = subprocess.run([inetcc, src, "--fn", fn, *flags, "--", *map(str, args)],
                       capture_output=True, text=True, timeout=120)
    return r.returncode, r.stdout.strip(), r.stderr.strip()

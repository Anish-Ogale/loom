"""Run each program through the net and natively, and compare the results."""
import os, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from common import native, net
here = os.path.dirname(os.path.abspath(__file__))
inetcc = sys.argv[1]
B = 2**63
CASES = {
    "fib": [[0], [1], [18]], "sum": [[0], [-3], [1000]], "gcd": [[1071, 462], [0, 5], [-12, 18]],
    "answer": [[]], "callsAnswer": [[1]], "fact": [[0], [20]], "ack": [[2, 3]],
    "isEven": [[10], [7]], "primes": [[200]], "collatz": [[27], [837799]],
    "classify": [[-1], [0], [1], [7], [100], [55]], "swapPhi": [[0], [5], [6]],
    "hash": [[0], [1], [123456789012345678], [B - 1]], "wrap8": [[250, 3], [255, 255]],
    "narrow": [[-1], [200], [40000]], "flag": [[-1, 4], [-1, 3], [1, 9], [-5, 4294967295]],
    "voidCall": [[9]], "constantBranch": [[4]], "treeSum": [[1000]],
}
INLINE = {"absMin": [[-5, 2], [7, 2], [1, 2]]}  # std::min takes references
ARRAYS = {
    "arraySum": [[3], [-1]], "sameIndex": [[2, 2], [2, 9], [9, 0]], "writeInBranch": [[c, k] for c in (0, 1) for k in (0, 1, 2)],
    "oneSideOnly": [[0], [3], [4], [6], [8]], "initList": [[0], [1], [2], [3]], "partInit": [[1], [19]],
    "byteTail": [[0], [1], [12]], "structList": [[0], [1], [2]], "minusOne": [[4], [8]], "text": [[1]], "constantIndex": [[3]], "single": [[5]], "unusedArray": [[3]], "reverseArray": [[0], [-9]],
    "bubbleSort": [[1], [42], [4294967295]], "sieve": [[2], [30], [200]], "matrix": [[2], [-5]], "knapsack": [[0], [17], [49]],
    "pointerWalk": [[5]], "freshEachTime": [[0], [10]], "recursiveArray": [[0], [6]],
    "wide": [[0], [123456789012345678]], "bigSparse": [[0], [777777]], "breakOut": [[4], [16], [99]], "structArray": [[7]],
}
ARRAYS_PLAIN = {"choosePointer": [[0], [1]]}  # inlining splits this array into separate variables
ARRAYS_INLINE = {"stackObject": [[0], [16]], "sortHelper": [[4], [-20]], "stdSwap": [[0, 4], [2, 2]]}
REJECT = [("readsArray", [1], "global variables"), ("usesFloat", [1], "not supported"),
          ("viaPointer", [0], "not supported"), ("divides", [1, 0], "division by zero"),
          ("outOfRange", [4], "index 4 is out of range"), ("outOfRange", [-1], "index -1 is out of range"),
          ("writeOutOfRange", [7], "out of range"), ("readsUnset", [2], "read before it is written"),
          ("staleInLoop", [2], "read before it is written"), ("floatArray", [1], "not supported"),
          ("runtimeSize", [3], "only known at run time"), ("twoArrays", [1], "not supported"),
          ("copies", [1], "copying one array"), ("otherType", [1], "different type"), ("passes", [1], "--inline")]

def equal(job):
    src, f, a, flags, w = job
    rc, out, err = net(inetcc, src, f, a, *flags)
    return None if rc == 0 and out == w else f"FAIL {f}{tuple(a)} {flags}: native {w}, net {out or err[:300]}"
def rejects(job):
    f, a, msg = job
    rc, out, err = net(inetcc, os.path.join(here, "rejected.cpp"), f, a)
    return None if rc == 1 and msg in err else f"FAIL {f}: expected an error containing '{msg}', got exit {rc}: {out} {err[:300]}"

jobs = []
for name, both, plain, inline in [("programs.cpp", CASES, {}, INLINE), ("arrays.cpp", ARRAYS, ARRAYS_PLAIN, ARRAYS_INLINE)]:
    src = os.path.join(here, name)
    calls = [(f, a, ()) for f, xs in {**both, **plain}.items() for a in xs]
    calls += [(f, a, ("--inline",)) for f, xs in {**both, **inline}.items() for a in xs]
    with tempfile.TemporaryDirectory() as tmp:
        want = native(src, [(f, a) for f, a, _ in calls], tmp)
    jobs += [(src, *c, w) for c, w in zip(calls, want)]
with ThreadPoolExecutor(4) as pool:
    results = [*pool.map(equal, jobs), *pool.map(rejects, REJECT)]
fails = [r for r in results if r]
print(*fails, f"{len(results) - len(fails)} of {len(results)} passed", sep="\n")
sys.exit(bool(fails))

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
    "absMin": [[-5, 2], [7, 2], [1, 2]], "voidCall": [[9]], "constantBranch": [[4]], "treeSum": [[1000]],
}
ARRAYS = {
    "arraySum": [[3], [-1]], "sameIndex": [[2, 2], [2, 9], [9, 0]], "writeInBranch": [[c, k] for c in (0, 1) for k in (0, 1, 2)],
    "oneSideOnly": [[0], [3], [4], [6], [8]], "initList": [[0], [1], [2], [3]], "partInit": [[1], [19]],
    "byteTail": [[0], [1], [12]], "structList": [[0], [1], [2]], "minusOne": [[4], [8]], "text": [[1]], "constantIndex": [[3]], "single": [[5]], "unusedArray": [[3]], "reverseArray": [[0], [-9]],
    "bubbleSort": [[1], [42], [4294967295]], "sieve": [[2], [30], [200]], "matrix": [[2], [-5]], "knapsack": [[0], [17], [49]],
    "pointerWalk": [[5]], "freshEachTime": [[0], [10]], "recursiveArray": [[0], [6]],
    "wide": [[0], [123456789012345678]], "bigSparse": [[0], [777777]], "breakOut": [[4], [16], [99]], "structArray": [[7]],
}
ARRAYS_PLAIN = {"choosePointer": [[0], [1]]}  # inlining splits this array into separate variables
ARRAYS.update({"stackObject": [[0], [16]], "sortHelper": [[4], [-20]], "stdSwap": [[0, 4], [2, 2]]})
VECTORS = {
    "pushAndRead": [[0], [1], [40]], "constructors": [[0], [6]], "copyIsSeparate": [[9]], "assignments": [[4]], "swapped": [[5]],
    "shrinkAndGrow": [[7]], "insertErase": [[6]], "backwards": [[3]], "compare": [[2], [3], [4]], "kinds": [[3], [21]],
    "quickSort": [[1], [2], [60]], "mergeSorted": [[0], [1], [50]], "sameVectorTwice": [[8]], "passByValue": [[3]],
    "elementReference": [[0], [1]], "knap": [[0], [31]], "primeCount": [[1], [150]], "longestRise": [[40]], "breadthFirst": [[1], [20]],
    "structs": [[4]], "object": [[6]], "smallStructs": [[3]], "arrayToFunction": [[2]], "recursivePointer": [[2]],
    "constantTable": [[0], [6]], "lambdas": [[5]], "minMax": [[1], [9]], "sorting": [[0], [1], [45]], "searching": [[9]],
}
STRINGS = {
    "build": [[2]], "constructors": [[0], [4]], "choose": [[1], [6]], "editing": [[0], [3]], "searching": [[0], [6], [30]],
    "comparing": [[0], [1]], "numbers": [[0], [-9], [-2**63], [1234567890123]], "parsing": [[-42]], "characters": [[0]],
    "palindromes": [[3]], "cipher": [[5]], "sortLetters": [[3]], "bigFactorial": [[1], [20]], "commonLength": [[0], [2]],
    "words": [[0], [9]], "calculate": [[4]], "literals": [[1]], "moves": [[0]], "terminator": [[0]],
}
BLOCKS = {
    "manyResults": [[5], [-3]], "wideNumbers": [[1], [-77]], "limits": [[0], [12345]], "narrowWidths": [[1], [-55], [1000]],
    "guarded": [[17, 0], [17, 5], [-17, 5]], "guardedLater": [[17, 0], [17, 5], [3, 5]], "guardedLoop": [[-1], [9]], "guardedIndex": [[-1], [3], [4]],
    "rotate": [[0], [1], [10]], "rotateLater": [[7]], "manyArguments": [[0], [1], [13]], "loopOverCalls": [[0], [3000]], "unusedResults": [[1], [5]],
    "nestedCalls": [[12]], "switchLater": [[0], [40]], "selectLater": [[-4], [7]], "infiniteUntilFound": [[1000]], "treeWaits": [[0], [3]],
    "readsAhead": [[1], [700]], "twoSwaps": [[0], [1]], "callsAfterReading": [[300]], "sizes": [[1], [8], [9], [64], [65], [513]],
}
NESTED = {
    "fill": [[1], [6]], "ragged": [[0], [9]], "literalGrid": [[2], [5]], "rowCopies": [[2], [5]], "rowMoves": [[2], [5]],
    "rowInsertErase": [[2], [5]], "rowCompare": [[4], [5]], "rowIterators": [[2], [5]], "sortRows": [[1], [77]], "cube": [[2], [5]],
    "bits": [[7]], "wide": [[2], [5]], "many": [[3], [700]], "rowArguments": [[2], [5]], "matrixPower": [[0], [13]], "graph": [[2], [30]], "islands": [[0], [8]], "allSubsets": [[0], [5]], "permutations": [[1], [4]], "nQueens": [[1], [6]], "gridPaths": [[9]],
    "triangle": [[0], [8]], "mutual": [[5], [6]], "towers": [[6]], "words": [[0], [3]], "pairs": [[2], [5]], "people": [[2], [5]],
    "tree": [[1], [40]], "classes": [[2], [5]], "mixedArray": [[2], [8]], "zeroMixed": [[0], [7]], "tableOfStructs": [[0], [3]],
    "swapGrids": [[0], [1]], "structBytes": [[2], [9]], "sameOrOther": [[0], [1]], "arrayOfVectors": [[1], [2]],
}
inf, nan = float("inf"), float("nan")
PAIRS = [[1.5, 2.25], [-3.0, 0.1], [1e300, 1e-300], [2.0, 2.0], [0.0, -0.0], [inf, 1.0], [nan, 1.0]]
FLOATS = {
    "arithmetic": PAIRS[:5], "single": PAIRS[:2] + PAIRS[3:5], "mixed": [[3, 0.1], [-7, 1e10]], "compares": PAIRS, "notCompares": PAIRS,
    "notANumber": [[0.0]], "zeros": [[0.0], [-0.0], [1.0]], "kinds": [[1.0], [-inf], [nan], [5e-324], [-0.0]], "kindsSingle": [[1.0], [-inf], [nan], [1e-45], [-0.0]],
    "toInt": [[0.0], [-1.99], [123456.75]], "toUnsigned": [[0.5], [1.8e19]], "fromInt": [[3], [-12345678901], [2**53 + 1]], "fromUnsigned": [[3], [-1], [2**63 + 1025]],
    "rounding": [[0.5], [2.5], [-2.5], [-0.2], [1e6 + 0.7]], "functions": [[0.3], [2.0], [11.7]], "functionsSingle": [[0.3], [9.9]], "twoOperands": [[1.5, 2.25], [3.0, -2.0], [7.7, 0.3]],
    "bits": [[1.0], [-0.1], [-0.0]], "fromBits": [[4607182418800017408], [1]], "bitsSingle": [[1.0], [-0.1]],
    "newton": [[2.0], [12345.678]], "pi": [[0], [1000]], "recursion": [[1.1], [-0.7]], "mean": [[0], [1], [5]], "table": [[0], [1], [2], [3], [4]],
    "vectors": [[0], [1], [30]], "sorted": [[0], [1], [60]], "matrix": [[1], [6]], "bodies": [[0], [50]], "limits": [[0], [9]],
    "later": [[1.5, 2.25], [9.0, 4.0]], "fibd": [[15]], "isTrue": [[0.0], [-0.0], [0.5], [nan]],
}
REJECT = [("readsArray", [1], "global variables"), ("usesFloat", [1], "not supported"),
          ("viaPointer", [0], "cannot take anything else"), ("divides", [1, 0], "division by zero"),
          ("outOfRange", [4], "index 4 is out of range"), ("outOfRange", [-1], "index -1 is out of range"),
          ("writeOutOfRange", [7], "out of range"), ("readsUnset", [2], "read before it is written"),
          ("staleInLoop", [2], "read before it is written"), ("halfArray", [1], "not supported"), ("tooBigForInt", [50000], "does not fit in an integer of 32 bits"), ("nanToInt", [0], "does not fit"),
          ("runtimeSize", [3], "only known at run time"), ("twoArrays", [1], "not supported"), ("otherType", [1], "different type"),
          ("pastTheEnd", [3], "index 3 is out of range for size 3"), ("pastTheEnd", [-1], "index -1 is out of range"),
          ("popEmpty", [0], "out of range"), ("shrunk", [2], "index 2 is out of range for size 2"),
          ("bothOf", [1], "different objects"), ("pastString", [3], "index 3 is out of range for size 3"),
          ("trapped", [3], "must not run"), ("badNumber", [0], "failed std::stoi"), ("tooBig", [0], "failed std::stoi"), ("badSubstr", [4], "out of range"),
          ("divideLater", [1, 0], "division by zero"), ("indexLater", [3], "index 3 is out of range"), ("trapLater", [3], "must not run"),
          ("badRow", [3], "index 3 is out of range for size 3"), ("badRow", [-1], "out of range"), ("badColumn", [2], "index 2 is out of range for size 2"),
          ("badElement", [3], "index 3 is out of range"), ("badElement", [-1], "index -1 is out of range"), ("unsetRow", [2], "read before it is written")]

def equal(job):
    src, f, a, flags, w = job
    rc, out, err = net(inetcc, src, f, a, *flags)
    return None if rc == 0 and out == w else f"FAIL {f}{tuple(a)} {flags}: native {w}, net {out or err[:300]}"
def rejects(job):
    f, a, msg = job
    rc, out, err = net(inetcc, os.path.join(here, "rejected.cpp"), f, a)
    return None if rc == 1 and msg in err else f"FAIL {f}: expected an error containing '{msg}', got exit {rc}: {out} {err[:300]}"

jobs = []
for name, both, plain in [("programs.cpp", CASES, {}), ("arrays.cpp", ARRAYS, ARRAYS_PLAIN), ("vectors.cpp", VECTORS, {}), ("strings.cpp", STRINGS, {}), ("blocks.cpp", BLOCKS, {}), ("nested.cpp", NESTED, {}), ("floats.cpp", FLOATS, {})]:
    src = os.path.join(here, name)
    calls = [(f, a, ()) for f, xs in {**both, **plain}.items() for a in xs]
    calls += [(f, a, ("--inline",)) for f, xs in both.items() for a in xs]
    with tempfile.TemporaryDirectory() as tmp:
        want = native(src, [(f, a) for f, a, _ in calls], tmp)
    jobs += [(src, *c, w) for c, w in zip(calls, want)]
with ThreadPoolExecutor(4) as pool:
    results = [*pool.map(equal, jobs), *pool.map(rejects, REJECT)]
fails = [r for r in results if r]
print(*fails, f"{len(results) - len(fails)} of {len(results)} passed", sep="\n")
sys.exit(bool(fails))

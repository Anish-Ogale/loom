#!/usr/bin/env python3
"""Loom Phase 3 negative-test gate (Stage B Core 2 Inc 3, Watchdog
Core 2 Inc 3 Finding 4).

The Phase 3 NEGATIVE tests (io_start_in_arm_reject.cpp,
negative_irreducible.cpp, negative_io_start_in_loop.cpp,
negative_degenerate_selfloop.cpp, select_unsafe_reject.cpp) are
deliberately absent from tests/ir_lowering/phase3/manifest.json — the
corpus runner only executes manifest entries, and these translation units
must never reach execution: each must CLEAN-REJECT in the middle-end.
This script wires them into an automated fail-closed gate:

For each negative test:
  1. Emit .ll + .sidetable via scripts/emit_ir.py (Phase 1 frontend gate).
  2. Run build-w1/loom-middleend-driver and assert a CLEAN rejection:
     - exit code exactly 1 (a crash, signal, or abort is a FAIL, not a
       pass — clean-reject means rc=1 with a diagnostic);
     - the expected LOOM-MID-* diagnostic code appears in stderr;
     - no .netir output artifact is written.

Schema gate (fail-closed, mirroring the phase2 expectation gate): any
file in tests/ir_lowering/phase3/ matching the negative naming patterns
("negative_*.cpp", "*_reject.cpp") that is NOT listed in NEGATIVE_TESTS
below fails the gate — a new negative test must never be silently
ignored.

Usage:
    python3 scripts/run_phase3_negative.py <out-dir> [test.cpp ...]

Exit 0 if every negative test clean-rejects as expected; 1 otherwise
(2 for usage errors). Raw logs and artifacts land in <out-dir>
(gitignored artifacts/ tree).
"""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVER = ROOT / "build-w1" / "loom-middleend-driver"
EMIT_IR = ROOT / "scripts" / "emit_ir.py"
TEST_DIR = ROOT / "tests" / "ir_lowering" / "phase3"

# file name -> acceptable LOOM-MID-* diagnostic codes (any one may fire;
# the alternates are documented in each file's header comment).
NEGATIVE_TESTS = {
    "io_start_in_arm_reject.cpp": ["LOOM-MID-079", "LOOM-MID-043"],
    "negative_irreducible.cpp": ["LOOM-MID-079"],
    "negative_io_start_in_loop.cpp": ["LOOM-MID-043"],
    "negative_degenerate_selfloop.cpp": ["LOOM-MID-083"],
    "select_unsafe_reject.cpp": ["LOOM-MID-024", "LOOM-MID-077"],
    "ref_alias_reject.cpp": ["LOOM-MID-067"],
}

NEGATIVE_PATTERNS = ("negative_*.cpp", "*_reject.cpp")


def run(cmd, cwd=ROOT):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)


def main() -> int:
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    out_dir = Path(args[0])
    out_dir.mkdir(parents=True, exist_ok=True)

    if len(args) > 1:
        files = [Path(f) for f in args[1:]]
    else:
        # Schema gate: every negative-pattern file in the test directory
        # must be listed in NEGATIVE_TESTS (fail closed on unlisted files).
        found = set()
        for pat in NEGATIVE_PATTERNS:
            found.update(p.name for p in TEST_DIR.glob(pat))
        unlisted = sorted(found - set(NEGATIVE_TESTS))
        if unlisted:
            print(f"FAIL schema gate: negative test file(s) not listed in "
                  f"NEGATIVE_TESTS: {', '.join(unlisted)}")
            return 1
        missing = sorted(set(NEGATIVE_TESTS) - found)
        if missing:
            print(f"FAIL schema gate: listed negative test file(s) missing "
                  f"from {TEST_DIR}: {', '.join(missing)}")
            return 1
        files = [TEST_DIR / name for name in sorted(NEGATIVE_TESTS)]

    passed = 0
    failed = 0
    for src in files:
        name = src.name
        expected = NEGATIVE_TESTS.get(name)
        if expected is None:
            print(f"FAIL {name} (not listed in NEGATIVE_TESTS)")
            failed += 1
            continue
        emit_dir = out_dir / "emit"
        emit_dir.mkdir(exist_ok=True)
        r_emit = run([sys.executable, str(EMIT_IR), str(emit_dir), str(src)])
        ll = emit_dir / f"{src.stem}.ll"
        st = emit_dir / f"{src.stem}.sidetable"
        if r_emit.returncode != 0 or not ll.exists() or not st.exists():
            print(f"FAIL {name} (IR emission failed — Phase 1 frontend "
                  f"gate): {r_emit.stdout.strip()[:200]} "
                  f"{r_emit.stderr.strip()[:200]}")
            failed += 1
            continue
        netir = out_dir / f"{src.stem}.netir"
        if netir.exists():
            netir.unlink()  # stale artifact must not mask a write
        r = run([str(DRIVER), str(ll), str(st), "-o", str(netir)])
        diag = (r.stderr + r.stdout).strip()
        # F2 fix (Watchdog round 2): check ALL LOOM-MID codes in the output,
        # not just the first. Informational notes (e.g. LOOM-MID-050/051
        # RefToWirePair plan notes) can fire before the actual error code;
        # the first-code check let those notes mask what the test pins.
        # Semantics: at least one expected code must appear in the output.
        codes = re.findall(r"LOOM-MID-\d+", diag)
        problems = []
        if r.returncode != 1:
            problems.append(
                f"rc={r.returncode} (expected exactly 1; a crash/signal "
                f"is not a clean reject)")
        if not any(c in expected for c in codes):
            problems.append(
                f"no expected diagnostic in {expected}; found {codes}")
        if netir.exists():
            problems.append(".netir artifact written on rejection")
        if problems:
            print(f"FAIL {name}: {'; '.join(problems)}")
            print(f"  diag: {diag[:300]}")
            failed += 1
            continue
        matched = next(c for c in codes if c in expected)
        print(f"OK   {name} (clean-reject rc=1 {matched}, no artifact)")
        passed += 1

    print(f"\nPhase 3 negative gate: {passed} PASS / {failed} FAIL / "
          f"{passed + failed} total")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

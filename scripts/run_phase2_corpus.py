#!/usr/bin/env python3
"""Loom Phase 2 end-to-end corpus runner (T-405/T-406, 2026-12-25;
expectation gate added Stage A 2026-12-28).

For each Phase 1 positive corpus file (tests/ir_lowering/*.cpp):
  1. Emit .ll + .sidetable via scripts/emit_ir.py (Phase 1 T-301b contract).
  2. Run build-w1/loom-middleend-driver on the pair (full Phase 2 pipeline
     + independent verifier).
  3. Determinism check: run the pipeline twice, require byte-identical
     .netir output.

Expectation gate (Stage A 2026-12-28; fail-closed per Watchdog MEDIUM-1):
tests/ir_lowering/phase2-expectations.json records the documented steady
state per file — "pass" (full pipeline + verifier + determinism succeed) or
"reject" (pipeline clean-rejects with a [LOOM-...] diagnostic; the expected
diagnostic code must appear in stderr). In FULL-CORPUS mode (no explicit
file arguments) the gate is fail-closed in both directions: a corpus file
missing from the JSON, a JSON entry with no corpus file, or any status/diagnostic
deviation exits 1. The gate is ACTIVE on every invocation whenever the JSON
exists — including explicit file lists — so an explicit list cannot masquerade
as a full-corpus gate run (Watchdog round-2 LOW). Any explicit file list is
treated as a gate run; use `--probe` for ad-hoc or subset runs (it disables
the gate: legacy behavior, exit 1 if any pipeline FAIL). All corpus files are
Phase-1-positive, so an emit_ir failure is always a gate failure. Without the
expectations file the runner falls back to the original behavior.

Usage:
    python3 scripts/run_phase2_corpus.py <out-dir> [--probe] [file.cpp ...]

Per-file status is printed as OK/FAIL/SKIP plus EXPECT-OK/EXPECT-FAIL when
the expectation gate is active. Raw results land in <out-dir>/results.json.
"""

import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVER = ROOT / "build-w1" / "loom-middleend-driver"
EMIT_IR = ROOT / "scripts" / "emit_ir.py"
CORPUS_DIR = ROOT / "tests" / "ir_lowering"
EXPECTATIONS = CORPUS_DIR / "phase2-expectations.json"


def emit_ir(src: Path, out_dir: Path) -> tuple[Path, Path] | None:
    """Run emit_ir.py for one file; return (ll_path, st_path) or None."""
    r = subprocess.run(
        [sys.executable, str(EMIT_IR), str(out_dir), str(src)],
        capture_output=True, text=True, cwd=ROOT,
    )
    if r.returncode != 0:
        return None
    stem = src.stem
    ll = out_dir / f"{stem}.ll"
    st = out_dir / f"{stem}.sidetable"
    if not ll.exists() or not st.exists():
        return None
    return ll, st


def run_pipeline(ll: Path, st: Path, out_netir: Path) -> tuple[int, str]:
    """Run loom-middleend-driver; return (returncode, stderr)."""
    r = subprocess.run(
        [str(DRIVER), str(ll), str(st), "-o", str(out_netir)],
        capture_output=True, text=True, cwd=ROOT,
    )
    return r.returncode, r.stderr


def main() -> int:
    args = [a for a in sys.argv[1:] if a != "--probe"]
    probe_mode = len(args) != len(sys.argv) - 1
    if not args:
        print(__doc__)
        return 2
    out_dir = Path(args[0])
    out_dir.mkdir(parents=True, exist_ok=True)

    if len(args) > 1:
        files = [Path(f) for f in args[1:]]
    else:
        files = sorted(CORPUS_DIR.glob("*.cpp"))

    expectations = None
    if EXPECTATIONS.exists() and not probe_mode:
        expectations = json.loads(EXPECTATIONS.read_text())["tests"]
        print(f"expectation gate: ACTIVE ({EXPECTATIONS.name}, "
              f"{len(expectations)} entries)")
    elif EXPECTATIONS.exists():
        print("expectation gate: PROBE MODE (--probe flag; legacy exit "
              "behavior, gate disabled)")
    else:
        print("expectation gate: inactive (no phase2-expectations.json; "
              "legacy exit behavior)")

    passed = 0
    failed = 0
    skipped = 0
    gate_failures = []
    results = []

    for src in files:
        name = src.name
        emit_dir = out_dir / "emit"
        emit_dir.mkdir(exist_ok=True)
        exp = expectations.get(name) if expectations else None
        if expectations and exp is None:
            # Fail closed (Watchdog MEDIUM-1): a corpus file missing from the
            # expectations JSON must fail the gate, not be silently ignored —
            # this is exactly the situation the gate exists to catch (a new
            # corpus file added without updating the JSON).
            print(f"EXPECT-FAIL {name} (no entry in {EXPECTATIONS.name})")
            gate_failures.append(f"{name}: missing from expectations JSON")
            results.append((name, "EXPECT-FAIL", "unlisted corpus file"))
            continue

        pair = emit_ir(src, emit_dir)
        if pair is None:
            # Every corpus file is Phase-1-positive (manifest.json): an emit
            # failure is a Phase 1 regression, never an expected reject.
            print(f"FAIL {name} (IR emission failed — Phase 1 frontend "
                  f"regression or codegen issue)")
            failed += 1
            gate_failures.append(f"{name}: emit_ir failed")
            results.append((name, "EMIT-FAIL", "emit failed"))
            continue
        ll, st = pair

        netir1 = out_dir / f"{src.stem}.run1.netir"
        netir2 = out_dir / f"{src.stem}.run2.netir"

        rc1, diag1 = run_pipeline(ll, st, netir1)
        if rc1 != 0:
            clean = rc1 > 0 and "[LOOM-" in diag1
            if exp and exp.get("expect") == "reject" and clean:
                want = exp.get("diag")
                if want and f"[{want}]" not in diag1:
                    print(f"EXPECT-FAIL {name} (rejected, but expected diag "
                          f"{want} not in stderr)")
                    gate_failures.append(
                        f"{name}: expected diag {want} missing")
                    results.append((name, "EXPECT-FAIL", diag1.strip()[:200]))
                    continue
                print(f"OK   {name} (expected clean-reject "
                      f"{diag1.strip().splitlines()[0][:80] if diag1.strip() else ''})")
                passed += 1
                results.append((name, "OK", "expected clean-reject"))
                continue
            print(f"FAIL {name} (pipeline rc={rc1}): "
                  f"{diag1.strip().splitlines()[:3]}")
            failed += 1
            if exp:
                gate_failures.append(
                    f"{name}: unexpected pipeline reject (rc={rc1})")
            results.append((name, "FAIL", diag1.strip()[:200]))
            continue

        rc2, diag2 = run_pipeline(ll, st, netir2)
        if rc2 != 0:
            print(f"FAIL {name} (pipeline run 2 rc={rc2}): "
                  f"{diag2.strip().splitlines()[:3]}")
            failed += 1
            if exp:
                gate_failures.append(f"{name}: run 2 rejected")
            results.append((name, "FAIL", diag2.strip()[:200]))
            continue

        # Determinism: byte-identical output across runs.
        b1 = netir1.read_bytes()
        b2 = netir2.read_bytes()
        if b1 != b2:
            print(f"FAIL {name} (DETERMINISM: run1 != run2)")
            failed += 1
            if exp:
                gate_failures.append(f"{name}: non-deterministic output")
            results.append((name, "FAIL", "non-deterministic output"))
            continue

        if exp and exp.get("expect") != "pass":
            print(f"EXPECT-FAIL {name} (passed, but expectation is "
                  f"{exp.get('expect')})")
            gate_failures.append(f"{name}: unexpected pass")
            results.append((name, "EXPECT-FAIL", "unexpected pass"))
            continue

        print(f"OK   {name} ({len(b1)} bytes netir, deterministic)")
        passed += 1
        results.append((name, "OK", f"{len(b1)} bytes"))

    print()
    print(f"Phase 2 corpus: {passed} PASS / {failed} FAIL / {skipped} SKIP "
          f"/ {len(files)} total")
    if expectations:
        # Fail closed on stale expectation entries too (file removed from the
        # corpus but still listed in the JSON — drift in the other direction).
        listed = {f.name for f in files}
        explicit = len(args) > 1
        for stale in sorted(set(expectations) - listed):
            if explicit:
                gate_failures.append(
                    f"{stale}: in expectations JSON but not in the explicit "
                    f"file list (any explicit list is a gate run; use "
                    f"--probe for ad-hoc subset runs)")
            else:
                gate_failures.append(
                    f"{stale}: expectation entry has no corpus file")
        if gate_failures:
            print(f"EXPECTATION GATE: FAIL ({len(gate_failures)} deviations)")
            for g in gate_failures:
                print(f"  - {g}")
        else:
            print("EXPECTATION GATE: PASS (all files match expectations)")

    # Write results JSON.
    results_path = out_dir / "results.json"
    with open(results_path, "w") as f:
        json.dump({
            "passed": passed, "failed": failed, "skipped": skipped,
            "total": len(files),
            "gate_failures": gate_failures,
            "results": [{"file": n, "status": s, "detail": d}
                        for n, s, d in results],
        }, f, indent=2)

    if expectations:
        return 0 if not gate_failures else 1
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

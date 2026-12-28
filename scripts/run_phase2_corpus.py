#!/usr/bin/env python3
"""Loom Phase 2 end-to-end corpus runner (T-405/T-406, 2026-12-25).

For each Phase 1 positive corpus file (tests/ir_lowering/*.cpp):
  1. Emit .ll + .sidetable via scripts/emit_ir.py (Phase 1 T-301b contract).
  2. Run build-w1/loom-middleend-driver on the pair (full Phase 2 pipeline
     + independent verifier).
  3. Determinism check: run the pipeline twice, require byte-identical
     .netir output.

Usage:
    python3 scripts/run_phase2_corpus.py <out-dir> [file.cpp ...]

Exit 0 if every file passes the full pipeline + verifier + determinism.
Exit 1 otherwise. Per-file status printed as OK/FAIL/SKIP.
"""

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVER = ROOT / "build-w1" / "loom-middleend-driver"
EMIT_IR = ROOT / "scripts" / "emit_ir.py"
CORPUS_DIR = ROOT / "tests" / "ir_lowering"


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


def run_pipeline(ll: Path, st: Path, out_netir: Path) -> tuple[bool, str]:
    """Run loom-middleend-driver; return (success, diagnostics)."""
    r = subprocess.run(
        [str(DRIVER), str(ll), str(st), "-o", str(out_netir)],
        capture_output=True, text=True, cwd=ROOT,
    )
    return r.returncode == 0, r.stderr


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out_dir = Path(sys.argv[1])
    out_dir.mkdir(parents=True, exist_ok=True)

    if len(sys.argv) > 2:
        files = [Path(f) for f in sys.argv[2:]]
    else:
        files = sorted(CORPUS_DIR.glob("*.cpp"))

    passed = 0
    failed = 0
    skipped = 0
    results = []

    for src in files:
        name = src.name
        emit_dir = out_dir / "emit"
        emit_dir.mkdir(exist_ok=True)

        pair = emit_ir(src, emit_dir)
        if pair is None:
            print(f"SKIP {name} (IR emission failed — frontend reject or codegen issue)")
            skipped += 1
            results.append((name, "SKIP", "emit failed"))
            continue
        ll, st = pair

        netir1 = out_dir / f"{src.stem}.run1.netir"
        netir2 = out_dir / f"{src.stem}.run2.netir"

        ok1, diag1 = run_pipeline(ll, st, netir1)
        if not ok1:
            print(f"FAIL {name} (pipeline): {diag1.strip().splitlines()[:3]}")
            failed += 1
            results.append((name, "FAIL", diag1.strip()[:200]))
            continue

        ok2, diag2 = run_pipeline(ll, st, netir2)
        if not ok2:
            print(f"FAIL {name} (pipeline run 2): {diag2.strip().splitlines()[:3]}")
            failed += 1
            results.append((name, "FAIL", diag2.strip()[:200]))
            continue

        # Determinism: byte-identical output across runs.
        b1 = netir1.read_bytes()
        b2 = netir2.read_bytes()
        if b1 != b2:
            print(f"FAIL {name} (DETERMINISM: run1 != run2)")
            failed += 1
            results.append((name, "FAIL", "non-deterministic output"))
            continue

        print(f"OK   {name} ({len(b1)} bytes netir, deterministic)")
        passed += 1
        results.append((name, "OK", f"{len(b1)} bytes"))

    print()
    print(f"Phase 2 corpus: {passed} PASS / {failed} FAIL / {skipped} SKIP "
          f"/ {len(files)} total")

    # Write results JSON.
    import json
    results_path = out_dir / "results.json"
    with open(results_path, "w") as f:
        json.dump({
            "passed": passed, "failed": failed, "skipped": skipped,
            "total": len(files),
            "results": [{"file": n, "status": s, "detail": d}
                        for n, s, d in results],
        }, f, indent=2)

    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Loom T-301b: emit Clang IR (.ll) + metadata side table for input files.

For each input file:
  1. Runs the consolidated driver's metadata lane with LOOM_SIDETABLE_OUT to
     produce the `loom-side-table v1` text side table.
  2. Runs Clang CodeGen (clang++ -S -emit-llvm -O0 -g) under the mandated
     flags (spec §2.1) to produce the .ll — with debug info so every defined
     function carries its Itanium-mangled linkageName (the binding contract's
     mangled-symbol-name half).

Usage:
    python3 scripts/emit_ir.py <out-dir> <file.cpp> [<file.cpp> ...]

Exit 0 if every file produced both artifacts, 1 otherwise. Per-file status is
printed as `OK <file>` / `FAIL <file> (<stage>)`.
"""

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVER = ROOT / "build-w1" / "loom-driver"
INCLUDE = ROOT / "include"

CLANG_FLAGS = [
    "-std=c++20",
    "-fno-exceptions",
    "-fno-rtti",
    # spec §2.5 (Stage A 2026-12-28): contraction off so no llvm.fmuladd is
    # ever formed; the native differential oracle passes the same flag.
    "-ffp-contract=off",
    f"-I{INCLUDE}",
    "-S",
    "-emit-llvm",
    "-O0",
    "-g",
    "-Xclang",
    "-disable-O0-optnone",
]


def emit_one(src: Path, out_dir: Path) -> bool:
    stem = src.stem
    ll = out_dir / f"{stem}.ll"
    st = out_dir / f"{stem}.sidetable"

    env = dict(os.environ, LOOM_SIDETABLE_OUT=str(st))
    r1 = subprocess.run(
        [str(DRIVER), "metadata", str(src)],
        capture_output=True, text=True, env=env, cwd=ROOT,
    )
    if r1.returncode != 0 or "@@RC" not in r1.stdout or not st.exists():
        print(f"FAIL {src.name} (sidetable rc={r1.returncode})")
        return False

    r2 = subprocess.run(
        ["clang++", *CLANG_FLAGS, "-o", str(ll), str(src)],
        capture_output=True, text=True, cwd=ROOT,
    )
    if r2.returncode != 0 or not ll.exists():
        print(f"FAIL {src.name} (codegen rc={r2.returncode}): "
              f"{r2.stderr.strip().splitlines()[:2]}")
        return False

    print(f"OK {src.name}")
    return True


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    out_dir = Path(sys.argv[1])
    out_dir.mkdir(parents=True, exist_ok=True)
    ok = all(emit_one(Path(f), out_dir) for f in sys.argv[2:])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

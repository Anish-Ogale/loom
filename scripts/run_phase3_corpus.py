#!/usr/bin/env python3
"""Loom Phase 3 differential corpus runner (Stage B, 2026-12-27).

For each test in tests/ir_lowering/phase3/manifest.json:
  1. Emit .ll + .sidetable via scripts/emit_ir.py (Phase 1 frontend gate).
  2. Run build-w1/loom-middleend-driver (full Phase 2 pipeline +
     independent verifier) -> .netir.
  3. Resolve the entry function's mangled name from the .netir source
     location (manifest entry_line).
  4. Run build-w1/loom-ivy-emitter -> .iv (twice; byte-identical required).
  5. Run the pinned IVM (VineLang/vine @ cf0c325, workers=0 sequential) on
     the .iv (twice; identical stdout required); assert exit 0 and balanced
     Allocated/Freed memory from the IVM stats.
  6. Build a native reference (clang++ -O3) from a generated main that
     #includes the test file and calls phase3_entry with the manifest's
     args_cpp; run it; compare stdout byte-for-byte with the IVM output.

Usage:
    python3 scripts/run_phase3_corpus.py <out-dir> [test.cpp ...]

Exit 0 if every test passes end-to-end; 1 otherwise. Raw logs and
artifacts land in <out-dir> (gitignored artifacts/ tree).

Pin provenance (Watchdog F-6): before running, the harness verifies (a) the
vine checkout HEAD equals the pin and (b) the IVM binary matches the
provenance stamp <ivm>.provenance.json (vine_head + ivm_sha256 recorded at
build time), so a stale binary built from a different commit cannot pass.
Vine checkout resolution (Stage A 2026-12-28): $LOOM_VINE_DIR if set, else
third_party/vine when promoted, else artifacts/phase-0/T-002/vine; the IVM
binary is $LOOM_IVM if set, else <vine>/../target/debug/ivm. Rebuild +
restamp with:
    cd artifacts/phase-0/T-002/vine
    CARGO_TARGET_DIR=../target cargo build -p vine-cli --no-default-features --bin ivm
    python3 - <<'EOF'
import hashlib, json, subprocess, datetime, pathlib
vine = pathlib.Path("artifacts/phase-0/T-002/vine")
ivm = pathlib.Path("artifacts/phase-0/T-002/target/debug/ivm")
stamp = {
    "vine_head": subprocess.run(["git", "rev-parse", "HEAD"], cwd=vine,
                                 capture_output=True, text=True).stdout.strip(),
    "ivm_sha256": hashlib.sha256(ivm.read_bytes()).hexdigest(),
    "built_at": datetime.datetime.now(datetime.timezone.utc).isoformat(),
    "command": "CARGO_TARGET_DIR=../target cargo build -p vine-cli "
               "--no-default-features --bin ivm",
}
(ivm.parent / (ivm.name + ".provenance.json")).write_text(json.dumps(stamp, indent=2))
EOF
"""

import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVER = ROOT / "build-w1" / "loom-middleend-driver"
EMITTER = ROOT / "build-w1" / "loom-ivy-emitter"
VERIFIER = ROOT / "build-w1" / "netir-verify"
EMIT_IR = ROOT / "scripts" / "emit_ir.py"
TEST_DIR = ROOT / "tests" / "ir_lowering" / "phase3"
VINE_PIN = "cf0c325834d5bf4c8d43aa36f7fb76faf2496988"


def resolve_vine_dir() -> Path:
    """Stage A (2026-12-28) LOOM_VINE_DIR resolution: explicit env override
    first, then prefer a promoted third_party/vine checkout, then fall back
    to the gitignored artifacts/phase-0/T-002/vine pin checkout. The exact
    commit hash is verified against VINE_PIN on every run (below)."""
    env = os.environ.get("LOOM_VINE_DIR")
    candidates = []
    if env:
        candidates.append(Path(env))
    candidates.append(ROOT / "third_party" / "vine")
    candidates.append(ROOT / "artifacts" / "phase-0" / "T-002" / "vine")
    for c in candidates:
        if (c / "cli").is_dir() and (c / "ivm").is_dir():
            return c
    return candidates[-1]


VINE_DIR = resolve_vine_dir()
# IVM binary: env override, else the cargo target dir sibling of the vine
# checkout (<vine>/../target/debug/ivm — matches the documented build with
# CARGO_TARGET_DIR=../target).
IVM = Path(os.environ.get(
    "LOOM_IVM", str(VINE_DIR.parent / "target" / "debug" / "ivm")))


def run(cmd, cwd=ROOT, text=True, **kw):
    return subprocess.run(cmd, capture_output=True, text=text, cwd=cwd, **kw)


def find_entry_mangled(netir_text: str, entry_line: int, src_name: str):
    """Find the function whose source location matches entry_line."""
    pat = re.compile(r'function "([^"]+)" "([^"]+):(\d+):\d+"')
    for m in pat.finditer(netir_text):
        mangled, file, line = m.group(1), m.group(2), int(m.group(3))
        if line == entry_line and file.endswith(src_name):
            return mangled
    return None


def ivm_run(iv_path: Path):
    r = run([str(IVM), "run", str(iv_path)], text=False)
    err = r.stderr.decode("utf-8", "replace")
    # IVM stats use digit separators for large values (e.g. "1_440 B").
    alloc = re.search(r"Allocated\s+([\d_]+) B", err)
    freed = re.search(r"Freed\s+([\d_]+) B", err)
    balanced = bool(
        alloc and freed
        and alloc.group(1).replace("_", "") == freed.group(1).replace("_", ""))
    return r.returncode, r.stdout, err, balanced


def sha256_file(path: Path) -> str:
    import hashlib
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out_dir = Path(sys.argv[1])
    out_dir.mkdir(parents=True, exist_ok=True)

    manifest = json.loads((TEST_DIR / "manifest.json").read_text())
    only = [Path(a).name for a in sys.argv[2:]] if len(sys.argv) > 2 else None

    # Verify the pinned vine checkout before running anything.
    r = run(["git", "rev-parse", "HEAD"], cwd=VINE_DIR)
    pin_ok = r.stdout.strip() == VINE_PIN
    print(f"vine pin: {'OK ' + VINE_PIN if pin_ok else 'MISMATCH ' + r.stdout.strip()}")
    if not pin_ok:
        return 1

    # Watchdog F-6: the pin check above covers the source checkout only;
    # also verify the IVM BINARY was built from that pin via its provenance
    # stamp (vine_head + ivm_sha256 recorded at build time).
    stamp_path = IVM.parent / (IVM.name + ".provenance.json")
    if not stamp_path.exists():
        print(f"ivm provenance: MISSING stamp {stamp_path} — rebuild and "
              f"restamp the IVM (see this script's docstring)")
        return 1
    stamp = json.loads(stamp_path.read_text())
    actual = sha256_file(IVM)
    if stamp.get("vine_head") != VINE_PIN or stamp.get("ivm_sha256") != actual:
        print("ivm provenance: MISMATCH (binary not built from the pinned "
              "checkout, or stamp is stale) — rebuild and restamp")
        return 1
    print(f"ivm provenance: OK (sha256 {actual[:16]}…, vine_head {VINE_PIN[:12]}…)")

    results = []
    n_pass = 0
    for name, spec in sorted(manifest.items()):
        if only and name not in only:
            continue
        src = TEST_DIR / name
        log = {"file": name, "steps": []}
        ok = True

        def step(s, good, detail=""):
            nonlocal ok
            log["steps"].append({"step": s, "ok": good, "detail": detail})
            if not good:
                ok = False
            return good

        # 1. IR emission (Phase 1 frontend gate).
        emit_dir = out_dir / "emit"
        emit_dir.mkdir(exist_ok=True)
        r = run([sys.executable, str(EMIT_IR), str(emit_dir), str(src)])
        ll = emit_dir / (src.stem + ".ll")
        st = emit_dir / (src.stem + ".sidetable")
        if not step("emit_ir", r.returncode == 0 and ll.exists() and st.exists(),
                    (r.stdout + r.stderr).strip()[:300]):
            results.append(log)
            print(f"FAIL {name} (emit_ir)")
            continue

        # 2. Middle-end pipeline + independent verifier.
        netir = out_dir / (src.stem + ".netir")
        r = run([str(DRIVER), str(ll), str(st), "-o", str(netir)])
        if not step("middleend", r.returncode == 0, r.stderr.strip()[:300]):
            results.append(log)
            print(f"FAIL {name} (middleend): {r.stderr.strip()[:200]}")
            continue
        rv = run([str(VERIFIER), str(netir)])
        if not step("verifier", rv.returncode == 0, rv.stderr.strip()[:300]):
            results.append(log)
            print(f"FAIL {name} (verifier)")
            continue

        # 3. Entry resolution.
        netir_text = netir.read_text()
        mangled = find_entry_mangled(netir_text, spec["entry_line"], name)
        if not step("entry", mangled is not None,
                    f"entry_line={spec['entry_line']}"):
            results.append(log)
            print(f"FAIL {name} (entry not found)")
            continue

        # 4. Emit Ivy (twice; determinism).
        iv1 = out_dir / (src.stem + ".run1.iv")
        iv2 = out_dir / (src.stem + ".run2.iv")
        args = ",".join(spec["args_ivy"])
        r1 = run([str(EMITTER), str(netir), "-o", str(iv1),
                  "--entry", mangled, "--entry-args", args])
        r2 = run([str(EMITTER), str(netir), "-o", str(iv2),
                  "--entry", mangled, "--entry-args", args])
        if not step("emit", r1.returncode == 0 and r2.returncode == 0,
                    (r1.stderr + r2.stderr).strip()[:300]):
            results.append(log)
            print(f"FAIL {name} (emitter): {r1.stderr.strip()[:200]}")
            continue
        if not step("determinism", iv1.read_bytes() == iv2.read_bytes()):
            results.append(log)
            print(f"FAIL {name} (non-deterministic .iv)")
            continue

        # 5. Pinned IVM execution (twice) + memory balance.
        rc1, out1, err1, bal1 = ivm_run(iv1)
        rc2, out2, err2, bal2 = ivm_run(iv2)
        if not step("ivm_exit", rc1 == 0 and rc2 == 0,
                    f"rc={rc1},{rc2} err={err1.strip()[-200:]}"):
            results.append(log)
            print(f"FAIL {name} (ivm exit {rc1})")
            continue
        if not step("ivm_determinism", out1 == out2):
            results.append(log)
            print(f"FAIL {name} (ivm non-deterministic stdout)")
            continue
        if not step("memory_balance", bal1 and bal2):
            results.append(log)
            print(f"FAIL {name} (unbalanced memory)")
            continue

        # 6. Native reference.
        main_cpp = out_dir / (src.stem + "_native_main.cpp")
        main_cpp.write_text(
            f'#include "{src}"\n'
            f"int main() {{ phase3_entry({', '.join(spec['args_cpp'])}); "
            f"return 0; }}\n")
        native_bin = out_dir / (src.stem + "_native")
        rn = run(["clang++", "-std=c++20", "-O3", "-fno-exceptions",
                  "-fno-rtti", "-ffp-contract=off",
                  f"-I{ROOT / 'include'}",
                  str(main_cpp), "-o", str(native_bin)])
        if not step("native_build", rn.returncode == 0,
                    rn.stderr.strip()[:300]):
            results.append(log)
            print(f"FAIL {name} (native build)")
            continue
        rnat = run([str(native_bin)], text=False)
        if not step("native_exit", rnat.returncode == 0,
                    f"rc={rnat.returncode}"):
            results.append(log)
            print(f"FAIL {name} (native exit {rnat.returncode})")
            continue
        if not step("differential", rnat.stdout == out1,
                    f"native={rnat.stdout!r} ivm={out1!r}"):
            results.append(log)
            print(f"FAIL {name} (DIFFERENTIAL: native={rnat.stdout!r} "
                  f"ivm={out1!r})")
            continue

        log["stdout"] = out1.decode("utf-8", "replace")
        log["ok"] = True
        results.append(log)
        n_pass += 1
        print(f"OK   {name} (stdout={out1!r}, balanced, deterministic)")

    total = len([r for r in results])
    print()
    print(f"Phase 3 differential corpus: {n_pass} PASS / {total - n_pass} FAIL "
          f"/ {total} total")
    (out_dir / "results.json").write_text(json.dumps(
        {"passed": n_pass, "total": total, "results": results}, indent=2))
    return 0 if n_pass == total and total > 0 else 1


if __name__ == "__main__":
    sys.exit(main())

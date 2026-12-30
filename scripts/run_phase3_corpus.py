#!/usr/bin/env python3
"""Loom Phase 3 differential corpus runner (Stage B, 2026-12-27).

For each test in tests/ir_lowering/phase3/manifest.json:
  1. Emit .ll + .sidetable via scripts/emit_ir.py (Phase 1 frontend gate).
  2. Run build-w1/loom-middleend-driver (full Phase 2 pipeline +
     independent verifier) -> .netir.
  3. Resolve the entry function's mangled name from the .netir source
     location (manifest entry_line).
  4. For EACH argset in the manifest's "argsets" array (Stage B Core 2
     Inc 3 multi-argument-set schema: "argsets" is a non-empty array of
     {"args_cpp": [...], "args_ivy": [...]} objects, replacing the old
     single "args_cpp"/"args_ivy" pair): run build-w1/loom-ivy-emitter
     -> .iv (twice; byte-identical required) with that argset's
     args_ivy as --entry-args.
  4b. Structural .iv assertions (Stage B CORE-1; Watchdog round 1 fixes):
      pure non-entry functions' interface chains contain no IO pair slot;
      IO-bearing functions and the entry keep exactly one; every graft's
      mirror tree shape EXACTLY equals the callee's emitted interface shape
      (graft decisions key on CalleeKeepIO = HasIO || is-entry); bare
      `fN = fM` links are legitimate only as a KeepIO function's own F-7
      interface pass-through or the isolated inert pair for a pure-entry
      callee; fail-closed on unparseable headers / empty marking.
  5. Run the pinned IVM (VineLang/vine @ cf0c325, workers=0 sequential) on
     the .iv (twice; identical stdout required); assert exit 0 and balanced
     Allocated/Freed memory from the IVM stats.
  6. Build a native reference (clang++ -O3) from a generated main that
     #includes the test file and calls phase3_entry with the argset's
     args_cpp; run it; compare stdout byte-for-byte with the IVM output.

Steps 4-6 run once PER ARGSET; all argsets must pass for the test to
pass (a test with N argsets runs the emit -> IVM -> native -> differential
pipeline N times, once per argument set).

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


def ivy_safe_name(name: str) -> str:
    """Mirror of NetEmitter::ivySafeName (src/backend/IvyEmitter.cpp).

    The pinned Ivy lexer accepts ':'-separated [A-Za-z0-9_:] names as-is;
    any other byte is deterministically encoded as _xHH_ (uppercase hex).
    Must stay in sync with the emitter — the structural check maps .netir
    function names to .iv net block names through this function."""
    def is_hex(c: str) -> bool:
        return c in "0123456789ABCDEFabcdef"

    asis = len(name) > 0 and all(
        ("a" <= c <= "z") or ("A" <= c <= "Z") or ("0" <= c <= "9")
        or c == "_" or c == ":"
        for c in name)
    if asis:
        # An as-is name must not contain an escape token (_xHH_).
        for i in range(len(name) - 4):
            if (name[i] == "_" and name[i + 1] == "x"
                    and is_hex(name[i + 2]) and is_hex(name[i + 3])
                    and name[i + 4] == "_"):
                asis = False
                break
    if asis:
        return name
    return "".join("_x%02X_" % b for b in name.encode("utf-8"))


def parse_netir_io_marking(netir_text: str):
    """Extract the serialized IO-effect marking and Call nodes from .netir.

    Returns (marking, calls, header_errors):
      marking:       function name -> hasio bool
      calls:         function name -> [(node_id, callee_name)] by node id
      header_errors: failure strings for `function "` lines that fail the
                     strict header regex. FAIL-CLOSED (Watchdog round 1,
                     finding 3): header-regex drift must never silently
                     disable the structural step — any unparseable header
                     line or an empty marking is a structural failure.
    """
    marking = {}
    calls = {}
    header_errors = []
    cur = None
    header_re = re.compile(r'function "([^"]+)" "[^"]*" effect "[^"]*" '
                           r'hasio (true|false)$')
    for line in netir_text.splitlines():
        if line.startswith('function "'):
            m = header_re.match(line)
            if not m:
                header_errors.append(
                    f"unparseable function header line: {line!r}")
                cur = None
                continue
            cur = m.group(1)
            marking[cur] = m.group(2) == "true"
            calls[cur] = []
            continue
        m = re.match(r'  node (\d+) @inet\.call : \S+ callee "([^"]+)"', line)
        if m and cur is not None:
            calls[cur].append((int(m.group(1)), m.group(2)))
    for c in calls.values():
        c.sort()
    return marking, calls, header_errors


def parse_iv_tree(text: str):
    """Parse an emitted ivm tree text into a nested shape tuple.

    Leaves: ('wire',) for w/f-named wires, ('eraser',) for ivm:eraser.
    Nodes:  ('x', left, right) for ivm:x(left right).
    Raises ValueError on anything else — fail-closed: unparseable emitted
    text is itself a structural failure (Watchdog round 1)."""
    text = text.strip()
    if text == "ivm:eraser":
        return ("eraser",)
    if re.fullmatch(r"[wf]\d+", text):
        return ("wire",)
    if text.startswith("ivm:x(") and text.endswith(")"):
        inner = text[len("ivm:x("):-1]
        depth = 0
        for i, ch in enumerate(inner):
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            elif ch == " " and depth == 0:
                return ("x", parse_iv_tree(inner[:i]),
                        parse_iv_tree(inner[i + 1:]))
        raise ValueError(f"x node without top-level split: {text!r}")
    raise ValueError(f"unparseable tree text: {text!r}")


def check_structural_iv(netir_text: str, iv_text: str, entry_mangled: str):
    """Stage B CORE-1 structural assertions on the emitted .iv text.

    Proves, from the serialized marking + the emitted text alone:
      - pure non-entry functions' interface chains contain NO IO pair slot;
      - IO-bearing functions and the entry keep EXACTLY ONE IO pair slot
        (it is always the first interface slot, itself an ivm:x tree, so
        its presence is exactly the head pattern `^ = ivm:x(ivm:x(` —
        param portals are bare w-names and the returns tree never opens
        with a nested x at the head position);
      - INVARIANT (Watchdog round 1, finding 1): every graft's mirror tree
        shape EXACTLY equals the callee's emitted interface tree shape
        (parsed and compared structurally, wire identities ignored);
      - graft leading-slot assertions keyed on CalleeKeepIO =
        callee.HasIO || (callee is the designated entry) — the same
        condition that shaped the callee's interface;
      - bare `fN = fM` link lines are legitimate ONLY as (a) a KeepIO
        function's own Watchdog F-7 interface pass-through (left wire
        appears in the block's interface line) or (b) the isolated inert
        pair mirroring a pure designated entry called from a pure
        non-entry caller (link immediately precedes a graft whose callee
        keeps the IO pair). Anything else — notably the pre-CORE-1
        pure-callee isolated pair before a graft to a pure non-entry
        callee — is a failure (Watchdog round 1, finding 2);
      - fail-closed (Watchdog round 1, finding 3): unparseable function
        header lines, an empty marking, or .iv net blocks without a
        marking entry are failures, never vacuous passes.

    Returns a list of failure strings (empty = pass)."""
    failures = []
    marking, calls, header_errors = parse_netir_io_marking(netir_text)
    failures.extend(header_errors)
    if not marking:
        failures.append("no hasio marking extracted from .netir (header "
                        "regex drift would silently disable this step)")
        return failures

    # safe name -> raw qualified name (emitter ivySafeName mirror).
    safe_to_raw = {ivy_safe_name(n): n for n in marking}

    def callee_keep_io(raw_name: str) -> bool:
        """CalleeKeepIO: the callee's emitted interface keeps the IO pair."""
        return marking.get(raw_name, False) or raw_name == entry_mangled

    # Split the .iv into per-net blocks (:loom:<safe-name> { ... }).
    blocks = {}
    cur = None
    for line in iv_text.splitlines():
        m = re.match(r':loom:(\S+) \{$', line)
        if m:
            cur = m.group(1)
            blocks[cur] = []
            continue
        if cur is not None:
            if line == "}":
                cur = None
                continue
            blocks[cur].append(line)

    for safe in blocks:
        if safe not in safe_to_raw:
            failures.append(f"net block {safe!r} has no marking entry")

    # Interface tree text per block (for graft/interface shape equality).
    iface_tree = {}
    for safe, lines in blocks.items():
        iface = next((l.strip() for l in lines
                      if l.strip().startswith("^ = ")), None)
        if iface is not None:
            iface_tree[safe] = iface[len("^ = "):]

    for name, hasio in marking.items():
        safe = ivy_safe_name(name)
        if safe not in blocks:
            failures.append(f"net block missing for function {name!r}")
            continue
        lines = blocks[safe]
        iface = next((l.strip() for l in lines
                      if l.strip().startswith("^ = ")), None)
        if iface is None:
            failures.append(f"no interface line in net {name!r}")
            continue
        keep_io = hasio or (name == entry_mangled)
        n_pair = iface.count("ivm:x(ivm:x(")
        if keep_io and n_pair != 1:
            failures.append(f"{name}: expected exactly one IO pair slot, "
                            f"found {n_pair}: {iface!r}")
        if not keep_io and n_pair != 0:
            failures.append(f"{name}: pure non-entry function has an IO "
                            f"pair slot: {iface!r}")

        # Bare fresh-wire link lines (fN = fM): legitimate ONLY as the
        # F-7 interface pass-through or the isolated inert pair for a
        # KeepIO callee (see docstring).
        for i, line in enumerate(lines):
            m = re.match(r'\s*(f\d+) = (f\d+)\s*$', line)
            if not m:
                continue
            left = m.group(1)
            if re.search(r'(?<![A-Za-z0-9_])' + left + r'(?![A-Za-z0-9_])',
                         iface):
                continue  # (a) this block's own F-7 interface pass-through
            nxt = lines[i + 1].strip() if i + 1 < len(lines) else ""
            gm = re.match(r'ivm:graft\[:loom:(\S+)\] = ', nxt)
            if gm:
                raw = safe_to_raw.get(gm.group(1))
                if raw is not None and callee_keep_io(raw):
                    continue  # (b) isolated inert pair for a KeepIO callee
            failures.append(f"{name}: illegitimate pass-through link line: "
                            f"{line.strip()!r}")

        # Call sites: graft lines appear in node-id order, 1:1 with the
        # function's Call nodes (every Call node emits exactly one graft).
        grafts = [l.strip() for l in lines
                  if l.strip().startswith("ivm:graft[:loom:")]
        call_nodes = calls.get(name, [])
        if len(grafts) != len(call_nodes):
            failures.append(f"{name}: {len(grafts)} graft lines vs "
                            f"{len(call_nodes)} call nodes")
            continue
        for (nid, callee), gline in zip(call_nodes, grafts):
            if callee not in marking:
                failures.append(f"{name} node {nid}: call to callee "
                                f"{callee!r} absent from the module")
                continue
            mirror = gline.split("= ", 1)[1] if "= " in gline else ""
            head = mirror.startswith("ivm:x(ivm:x(")
            if callee_keep_io(callee) and not head:
                failures.append(f"{name} node {nid}: graft to IO-pair-keeping "
                                f"callee {callee!r} lost its leading IO "
                                f"slot: {gline!r}")
            if not callee_keep_io(callee) and head:
                failures.append(f"{name} node {nid}: graft to pure non-entry "
                                f"callee {callee!r} carries an IO pair "
                                f"slot: {gline!r}")
            # Graft/interface shape equality (Watchdog round 1, finding 1).
            cs = ivy_safe_name(callee)
            if cs not in iface_tree:
                failures.append(f"{name} node {nid}: no interface tree for "
                                f"callee {callee!r}")
                continue
            try:
                gshape = parse_iv_tree(mirror)
                ishape = parse_iv_tree(iface_tree[cs])
            except ValueError as e:
                failures.append(f"{name} node {nid}: unparseable tree ({e})")
                continue
            if gshape != ishape:
                failures.append(f"{name} node {nid}: graft shape != callee "
                                f"{callee!r} interface shape: "
                                f"graft={mirror!r} iface={iface_tree[cs]!r}")
    return failures


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    if sys.argv[1].startswith("-"):
        # Watchdog round 1, finding 5: never treat a flag-like argument as
        # the output directory (a `--help` invocation once created a
        # `--help/` residue directory in the repo root).
        print(f"error: output directory must not start with '-' "
              f"(got {sys.argv[1]!r})", file=sys.stderr)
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
    n_argsets_pass = 0
    n_argsets_total = 0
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

        # Manifest schema (Stage B Core 2 Inc 3): each test carries
        # "argsets" — a non-empty array of {"args_cpp", "args_ivy"}
        # objects with equal-length arrays. Fail-closed: a missing or
        # malformed argsets array is a test failure, never a silent skip.
        argsets = spec.get("argsets")
        if (not isinstance(argsets, list) or not argsets
                or any(not isinstance(a, dict)
                       or not isinstance(a.get("args_cpp"), list)
                       or not isinstance(a.get("args_ivy"), list)
                       or len(a["args_cpp"]) != len(a["args_ivy"])
                       for a in argsets)):
            step("manifest", False,
                 "entry must have a non-empty 'argsets' array of "
                 "{'args_cpp': [...], 'args_ivy': [...]} objects with "
                 "equal-length arrays")
            results.append(log)
            print(f"FAIL {name} (manifest schema: missing/malformed "
                  f"'argsets')")
            continue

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

        # 4-6. Per argset: Ivy emit (twice; determinism) -> structural
        # assertions -> pinned IVM (twice) + memory balance -> native
        # reference -> differential compare. ALL argsets must pass for
        # the test to pass; a failing argset fails the test but the
        # remaining argsets still run (full diagnostics).
        for ai, argset in enumerate(argsets):
            tag = f"#{ai}"

            # 4. Emit Ivy (twice; determinism).
            iv1 = out_dir / f"{src.stem}.a{ai}.run1.iv"
            iv2 = out_dir / f"{src.stem}.a{ai}.run2.iv"
            args = ",".join(argset["args_ivy"])
            r1 = run([str(EMITTER), str(netir), "-o", str(iv1),
                      "--entry", mangled, "--entry-args", args])
            r2 = run([str(EMITTER), str(netir), "-o", str(iv2),
                      "--entry", mangled, "--entry-args", args])
            if not step(f"emit{tag}",
                        r1.returncode == 0 and r2.returncode == 0,
                        (r1.stderr + r2.stderr).strip()[:300]):
                print(f"FAIL {name}{tag} (emitter): "
                      f"{r1.stderr.strip()[:200]}")
                continue
            if not step(f"determinism{tag}",
                        iv1.read_bytes() == iv2.read_bytes()):
                print(f"FAIL {name}{tag} (non-deterministic .iv)")
                continue

            # 4b. Structural .iv assertions (Stage B CORE-1).
            structural_failures = check_structural_iv(
                netir_text, iv1.read_text(), mangled)
            if not step(f"structural{tag}", not structural_failures,
                        "; ".join(structural_failures)[:300]):
                print(f"FAIL {name}{tag} (structural): "
                      f"{structural_failures[0][:200]}")
                continue

            # 5. Pinned IVM execution (twice) + memory balance.
            rc1, out1, err1, bal1 = ivm_run(iv1)
            rc2, out2, err2, bal2 = ivm_run(iv2)
            if not step(f"ivm_exit{tag}", rc1 == 0 and rc2 == 0,
                        f"rc={rc1},{rc2} err={err1.strip()[-200:]}"):
                print(f"FAIL {name}{tag} (ivm exit {rc1})")
                continue
            if not step(f"ivm_determinism{tag}", out1 == out2):
                print(f"FAIL {name}{tag} (ivm non-deterministic stdout)")
                continue
            if not step(f"memory_balance{tag}", bal1 and bal2):
                print(f"FAIL {name}{tag} (unbalanced memory)")
                continue

            # 6. Native reference.
            main_cpp = out_dir / f"{src.stem}_a{ai}_native_main.cpp"
            main_cpp.write_text(
                f'#include "{src}"\n'
                f"int main() {{ phase3_entry("
                f"{', '.join(argset['args_cpp'])}); return 0; }}\n")
            native_bin = out_dir / f"{src.stem}_a{ai}_native"
            rn = run(["clang++", "-std=c++20", "-O3", "-fno-exceptions",
                      "-fno-rtti", "-ffp-contract=off",
                      f"-I{ROOT / 'include'}",
                      str(main_cpp), "-o", str(native_bin)])
            if not step(f"native_build{tag}", rn.returncode == 0,
                        rn.stderr.strip()[:300]):
                print(f"FAIL {name}{tag} (native build)")
                continue
            rnat = run([str(native_bin)], text=False)
            if not step(f"native_exit{tag}", rnat.returncode == 0,
                        f"rc={rnat.returncode}"):
                print(f"FAIL {name}{tag} (native exit {rnat.returncode})")
                continue
            if not step(f"differential{tag}", rnat.stdout == out1,
                        f"native={rnat.stdout!r} ivm={out1!r}"):
                print(f"FAIL {name}{tag} (DIFFERENTIAL: "
                      f"native={rnat.stdout!r} ivm={out1!r})")
                continue

            n_argsets_pass += 1
            log.setdefault("argset_stdout", []).append(
                out1.decode("utf-8", "replace"))
            print(f"OK   {name}{tag} (stdout={out1!r}, balanced, "
                  f"deterministic)")

        n_argsets_total += len(argsets)
        results.append(log)
        if ok:
            log["ok"] = True
            n_pass += 1
        else:
            print(f"FAIL {name} (one or more argsets failed; see steps)")

    total = len([r for r in results])
    print()
    print(f"Phase 3 differential corpus: {n_pass} PASS / {total - n_pass} FAIL "
          f"/ {total} total "
          f"({n_argsets_pass}/{n_argsets_total} argsets passed)")
    (out_dir / "results.json").write_text(json.dumps(
        {"passed": n_pass, "total": total,
         "argsets_passed": n_argsets_pass,
         "argsets_total": n_argsets_total,
         "results": results}, indent=2))
    return 0 if n_pass == total and total > 0 else 1


if __name__ == "__main__":
    sys.exit(main())

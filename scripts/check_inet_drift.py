#!/usr/bin/env python3
"""Loom inet-name drift check (consolidated ticket T-301a, 2026-12-25;
reverse coverage direction added in closeout T-304, 2026-12-25).

The frontend hardcodes `inet::` qualified names as string literals (effect-token
registries, the opaque allowlist inventory, intrinsic prefix matching). Those
strings can silently drift from the real declarations in include/inet/*.hpp —
a build system cannot see this semantic coupling (re-review item R2-7 notes).

This script checks BOTH directions of the coupling:

  1. FORWARD (src -> headers), original T-301a direction: every hardcoded
     `inet::` name in a string literal under src/frontend/ and src/driver/
     must be declared in include/inet/*.hpp (or be the inet::detail
     namespace / an inet:: prefix pattern).
  2. REVERSE (headers -> allowlist), added T-304: every top-level name
     declared in namespace inet in include/inet/*.hpp (detail-namespace
     internals excluded) must appear as an "inet::<name>" string literal in
     src/frontend/opaque/OpaqueAllowlist.cpp, i.e. must be on the
     Opaque-Builtin Boundary allowlist inventory. A header symbol without an
     allowlist entry is either an inventory omission (spec §7.1/§2.1) or an
     intentional non-public declaration — either way it must be a deliberate,
     reviewed decision, not silent drift.

Declaration parsing is heuristic (regex over comment-stripped text, collecting
only names declared directly at namespace-inet top level so function-local
aliases and comment prose are not mistaken for inventory symbols; braces
inside string/char literals are not expected in these headers).

Run via CTest (`ctest -R inet-drift`) or directly:

    python3 scripts/check_inet_drift.py

Exit codes: 0 = no drift, 1 = drift detected, 2 = usage/IO error.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADERS = sorted((ROOT / "include" / "inet").glob("*.hpp"))
SCAN_DIRS = [ROOT / "src" / "frontend", ROOT / "src" / "driver"]
ALLOWLIST_SRC = ROOT / "src" / "frontend" / "opaque" / "OpaqueAllowlist.cpp"

DECL_PATTERNS = [
    re.compile(r"\bclass\s+(\w+)"),
    re.compile(r"\bstruct\s+(\w+)"),
    re.compile(r"\busing\s+(\w+)\s*="),
    re.compile(r"\binline\s+constexpr\s+[\w:<>]+\s+(\w+)\s*="),
    re.compile(r"\binline\s+[^;(]*?(\w+)\s*\("),
]


def strip_comments(text: str) -> str:
    """Remove // and /* */ comments (replacing them with spaces so line
    structure and match offsets are preserved)."""
    text = re.sub(r"/\*.*?\*/", lambda m: " " * len(m.group(0)), text, flags=re.S)
    text = re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)
    return text


def depth_map(text: str):
    """Brace depth at each character index (depth before the char)."""
    depths = [0] * len(text)
    depth = 0
    for i, ch in enumerate(text):
        depths[i] = depth
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
    return depths


def names_at_top_level(text: str, target_depth: int):
    """Declaration names whose match starts at the given brace depth
    (1 = directly inside an enclosing `namespace X {` block still present
    in the text; 0 = directly inside an extracted block whose opening
    brace was consumed)."""
    depths = depth_map(text)
    names = set()
    for pattern in DECL_PATTERNS:
        for m in pattern.finditer(text):
            if m.start() < len(depths) and depths[m.start()] == target_depth:
                names.add(m.group(1))
    return names


def declared_names(path: Path):
    """Return (top_level_names, detail_names, has_detail_namespace).

    Top-level names are declarations directly inside namespace inet;
    detail names are declarations directly inside namespace inet::detail.
    """
    text = strip_comments(path.read_text(encoding="utf-8"))
    names, detail_names = set(), set()
    has_detail = "namespace detail" in text
    # Split off the detail block so its names are attributed correctly.
    detail_text = ""
    m = re.search(r"namespace\s+detail\s*\{", text)
    if m:
        depth = 1
        i = m.end()
        while i < len(text) and depth:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        detail_text = text[m.end() : i - 1]
        text = text[: m.start()] + text[i:]
    # The remaining text still contains the enclosing `namespace inet {`
    # block, so its direct children sit at brace depth 1; the detail block
    # content was extracted with its opening brace consumed, so its direct
    # children sit at depth 0.
    names |= names_at_top_level(text, 1)
    detail_names |= names_at_top_level(detail_text, 0)
    return names, detail_names, has_detail


def main() -> int:
    if not HEADERS:
        print("error: no headers found under include/inet/", file=sys.stderr)
        return 2

    declared, detail_names, has_detail = set(), set(), False
    declared_by_header = {}
    for header in HEADERS:
        n, d, hd = declared_names(header)
        declared |= n
        detail_names |= d
        has_detail = has_detail or hd
        declared_by_header[header.name] = n

    # Collect hardcoded inet:: tokens from string literals in the frontend.
    literal_re = re.compile(r'"([^"\n]*)"')
    token_re = re.compile(r"inet::(\w+)(?:::(\w+))?")
    drift = []
    checked = 0
    for scan_dir in SCAN_DIRS:
        if not scan_dir.is_dir():
            continue
        for src in sorted(scan_dir.rglob("*")):
            if src.suffix not in (".h", ".cpp"):
                continue
            for lineno, line in enumerate(
                src.read_text(encoding="utf-8").splitlines(), start=1
            ):
                for literal in literal_re.findall(line):
                    for seg, sub in token_re.findall(literal):
                        checked += 1
                        where = f"{src.relative_to(ROOT)}:{lineno}"
                        if seg == "detail":
                            if not has_detail:
                                drift.append(f"{where}: 'inet::detail' but no detail namespace in headers")
                            elif sub and sub not in detail_names:
                                drift.append(f"{where}: 'inet::detail::{sub}' not declared in headers")
                        elif seg.endswith("_"):
                            # Prefix pattern, e.g. starts_with("inet::io_").
                            if not any(n.startswith(seg) for n in declared):
                                drift.append(f"{where}: prefix 'inet::{seg}' matches no declared name")
                        elif seg not in declared:
                            drift.append(f"{where}: 'inet::{seg}' not declared in include/inet/*.hpp")

    # REVERSE direction (T-304): every top-level declared inet name must be
    # on the Opaque-Builtin Boundary allowlist inventory, i.e. appear as an
    # "inet::<name>" string literal in OpaqueAllowlist.cpp.
    allowlist_text = ALLOWLIST_SRC.read_text(encoding="utf-8")
    allowlisted = set()
    for literal in literal_re.findall(allowlist_text):
        for seg, _sub in token_re.findall(literal):
            if seg != "detail" and not seg.endswith("_"):
                allowlisted.add(seg)
    reverse_checked = 0
    for header_name, names in sorted(declared_by_header.items()):
        for name in sorted(names):
            reverse_checked += 1
            if name not in allowlisted:
                drift.append(
                    f"include/inet/{header_name}: declared 'inet::{name}' has no "
                    f"allowlist entry in {ALLOWLIST_SRC.relative_to(ROOT)} "
                    f"(reverse coverage, spec §7.1/§2.1)"
                )

    print(f"inet drift check: {checked} hardcoded inet:: tokens checked against "
          f"{len(declared)} declared names (+{len(detail_names)} detail); "
          f"reverse: {reverse_checked} declared names checked against "
          f"{len(allowlisted)} allowlist literals")
    if drift:
        print("DRIFT DETECTED:")
        for item in drift:
            print(f"  {item}")
        return 1
    print("no drift")
    return 0


if __name__ == "__main__":
    sys.exit(main())

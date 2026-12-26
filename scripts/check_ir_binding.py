#!/usr/bin/env python3
"""Loom T-301b: side-table <-> LLVM IR binding-contract checker (v2).

Binding contract (normative for Phase 2, per ticket T-301b):

  Scope: every `loom-side-table v1` function record whose source location is
  in the translation unit's MAIN file (user functions). Records located in
  headers (allowlisted inet/std facilities) are out of binding scope —
  Phase 2 consumes those through the allowlist, not per-function IR binding.

  For each in-scope record:
  1. MANGLED SYMBOL NAME: the record binds to exactly one emitted `define`,
     matched via the define's !dbg DISubprogram by (function name [template
     args stripped on both sides], file basename, line). The define's mangled
     name MUST equal that DISubprogram's `linkageName` (Itanium mangling
     consistency). Template instantiations that share name+line are
     disambiguated by parameter count and scalar parameter type spellings
     (C++ spelling -> LLVM type map below).
  2. PARAMETER INDICES: the define's parameter count must equal the side
     table's parameter count plus one when the record has an implicit object
     parameter (`object` refkind != none). Side-table parameter index i maps
     to IR parameter index i (+1 with an object parameter).
  3. REFERENCE SHAPE (pre--O3): a side-table parameter (or return) with
     refkind exclusive-ref / readonly-ref / rvalue-ref must appear in the IR
     as a POINTER-typed parameter (resp. return) — the original T& interface
     survives as a pointer before curated -O3 (architecture §4.2). `value`
     params carry no shape assertion (ABI lowering is type-dependent).

  ABI EXCEPTION (measured 2026-12-25, T-301b): EMPTY-CLASS value parameters
  — currently only inet::IoToken (effect_token class, value refkind) — are
  DROPPED from the IR define's parameter list by the Itanium ABI (e.g.
  io_print_char(IoToken, uint32_t) mangles with both params but its define
  carries only the i32). The mangled name still encodes them. Such params
  produce a NOTE (not a violation) when they appear in an in-scope record:
  Phase 2 MUST reconstruct effect-token parameters from the side table +
  mangled name, not from IR parameter indices. The 1:1 index mapping in
  rule 2 is verified for all non-empty-class params on the current corpus.

  Records with NO matching DISubprogram at all (consteval functions, unused
  instantiations, deleted special members — nothing was emitted) are reported
  as NOTE, not violations: there is no IR boundary for Phase 2 to transform.
  A matched DISubprogram with no define carrying its linkageName IS a
  violation (an emitted function lost its definition).

Usage:
    python3 scripts/check_ir_binding.py <file.ll> <file.sidetable> [<main-file.cpp>]

Exit 0 = all in-scope records bind (NOTEs allowed); exit 1 = >=1 violation;
exit 2 = usage or parse error.
"""

import re
import sys
from pathlib import Path

REFKINDS_PTR = {"exclusive-ref", "readonly-ref", "rvalue-ref"}

# C++ scalar spelling -> LLVM IR type at -O0 (x86-64, attributes stripped).
CPP_TO_LLVM = {
    "bool": "i1",
    "char": "i8", "signed char": "i8", "unsigned char": "i8",
    "std::int8_t": "i8", "std::uint8_t": "i8",
    "short": "i16", "unsigned short": "i16",
    "std::int16_t": "i16", "std::uint16_t": "i16",
    "int": "i32", "unsigned int": "i32",
    "std::int32_t": "i32", "std::uint32_t": "i32",
    "long": "i64", "unsigned long": "i64",
    "long long": "i64", "unsigned long long": "i64",
    "std::int64_t": "i64", "std::uint64_t": "i64",
    "float": "float", "double": "double",
    "void": "void",
}

ATTR_WORDS = {
    "noundef", "nonnull", "zeroext", "signext", "inalloca", "noalias",
    "nocapture", "readonly", "writeonly", "immarg", "returned", "align",
    "dereferenceable", "dereferenceable_or_null", "byval", "sret", "byref",
    "preallocated", "inreg", "nest", "swiftcc", "alignstack",
}


def parse_sidetable(path: Path):
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    if not lines or lines[0].strip() != "loom-side-table v1":
        raise ValueError(f"{path}: bad header (expected 'loom-side-table v1')")
    records = []
    cur = None
    for ln, line in enumerate(lines[1:], start=2):
        s = line.strip()
        if not s:
            continue
        if s.startswith("function "):
            m = re.match(r'function "((?:[^"\\]|\\.)*)" "((?:[^"\\]|\\.)*)"', s)
            if not m:
                raise ValueError(f"{path}:{ln}: bad function line")
            cur = {
                "name": m.group(1).replace('\\"', '"').replace("\\\\", "\\"),
                "loc": m.group(2),
                "params": [],
                "object": "none",
                "return_refkind": "value",
            }
            records.append(cur)
        elif s == "end":
            cur = None
        elif cur is None:
            raise ValueError(f"{path}:{ln}: content outside function record")
        elif s.startswith("param "):
            m = re.match(
                r'param (\d+) "((?:[^"\\]|\\.)*)" (\S+) (\S+) '
                r'(?:\w+=\d+ )*"((?:[^"\\]|\\.)*)"',
                s,
            )
            if not m:
                raise ValueError(f"{path}:{ln}: bad param line: {s}")
            cur["params"].append(
                {
                    "index": int(m.group(1)),
                    "refkind": m.group(3),
                    "class": m.group(4),
                    "type": m.group(5).replace('\\"', '"').replace("\\\\", "\\"),
                }
            )
        elif s.startswith("object "):
            cur["object"] = s.split()[1]
        elif s.startswith("return "):
            cur["return_refkind"] = s.split()[1]
    return records


def split_loc(loc: str):
    file, line, col, offset = loc.rsplit(":", 3)
    return file, int(line), int(col), int(offset)


def split_top_level(argstr: str):
    """Split a parameter list on commas at paren depth 0."""
    parts, depth, cur = [], 0, ""
    for ch in argstr:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        parts.append(cur)
    return [p for p in (x.strip() for x in parts) if p]


def arg_type(arg: str) -> str:
    """Reduce one IR parameter to its bare type (attributes/name stripped)."""
    a = re.sub(r"\([^()]*\)", " ", arg)          # parenthesized attr groups
    a = re.sub(r"%\w+", " ", a)                   # parameter names
    words = [w for w in a.split() if w not in ATTR_WORDS]
    return " ".join(words)


def parse_ll(path: Path):
    text = path.read_text(encoding="utf-8")
    difiles = {}
    for m in re.finditer(
        r"!(\d+) = !DIFile\(filename: \"([^\"]*)\", directory: \"([^\"]*)\"", text
    ):
        difiles[m.group(1)] = (m.group(2), m.group(3))
    disub = {}
    for m in re.finditer(r"!(\d+) = (?:distinct )?!DISubprogram\(([^\n]*)\)", text):
        node, body = m.group(1), m.group(2)
        name = re.search(r'name: "([^"]*)"', body)
        linkage = re.search(r"linkageName: \"([^\"]*)\"", body)
        file = re.search(r"file: !(\d+)", body)
        line = re.search(r"\bline: (\d+)", body)
        scopeline = re.search(r"scopeLine: (\d+)", body)
        disub[node] = {
            "name": name.group(1) if name else "",
            "linkage": linkage.group(1) if linkage else None,
            "file": file.group(1) if file else None,
            "line": int(line.group(1)) if line else None,
            "scopeline": int(scopeline.group(1)) if scopeline else None,
        }
    defines = []
    for m in re.finditer(r"^define\b(.*)$", text, re.M):
        line = m.group(1)
        at = line.find("@")
        if at < 0:
            continue
        prefix = line[:at].strip()
        i = at + 1
        j = i
        while j < len(line) and (line[j].isalnum() or line[j] in "._$"):
            j += 1
        mangled = line[i:j]
        if j >= len(line) or line[j] != "(":
            continue
        depth, k = 0, j
        while k < len(line):
            if line[k] == "(":
                depth += 1
            elif line[k] == ")":
                depth -= 1
                if depth == 0:
                    break
            k += 1
        argstr = line[j + 1 : k]
        rest = line[k + 1 :]
        dbg = re.search(r"!dbg !(\d+)", rest)
        ret_type = prefix.split()[-1] if prefix.split() else ""
        defines.append(
            {
                "mangled": mangled,
                "arg_types": [arg_type(a) for a in split_top_level(argstr)],
                "dbg": dbg.group(1) if dbg else None,
                "ret_type": ret_type,
            }
        )
    return defines, disub, difiles


def is_ptr(ty: str) -> bool:
    return ty.endswith("*") or ty == "ptr" or ty.startswith("ptr ")


def norm_name(n: str) -> str:
    return re.sub(r"<.*>$", "", n)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    ll_path, st_path = Path(sys.argv[1]), Path(sys.argv[2])
    main_file = Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else None

    try:
        records = parse_sidetable(st_path)
        defines, disub, difiles = parse_ll(ll_path)
    except (ValueError, OSError) as e:
        print(f"parse error: {e}", file=sys.stderr)
        return 2

    def file_basename(node_id):
        if node_id not in difiles:
            return None
        return Path(difiles[node_id][0]).name

    if main_file is None:
        candidates = {split_loc(r["loc"])[0] for r in records}
        mains = [c for c in candidates if "/include/" not in c]
        if len(mains) != 1:
            print("cannot infer main file; pass it explicitly", file=sys.stderr)
            return 2
        main_file = Path(mains[0]).resolve()
    main_name = main_file.name

    violations, notes = [], []
    bound = in_scope = 0

    for rec in records:
        loc_file, loc_line, _, _ = split_loc(rec["loc"])
        if Path(loc_file).name != main_name:
            continue  # header record: out of binding scope
        in_scope += 1
        last = norm_name(rec["name"].rsplit("::", 1)[-1])
        obj_offset = 1 if rec["object"] != "none" else 0
        expected = len(rec["params"]) + obj_offset

        # ABI exception: empty-class value params (inet::IoToken) are dropped
        # from IR signatures — surface as NOTE when present in scope.
        for p in rec["params"]:
            if p["class"] == "effect_token" and p["refkind"] == "value":
                notes.append(
                    f"{rec['name']}: param {p['index']} is an empty-class "
                    f"effect-token value param — ABI-dropped from the IR "
                    f"signature; Phase 2 must reconstruct it from the side "
                    f"table + mangled name (T-301b measured exception)"
                )

        # (a) DISubprogram candidates by name/file/line (definition or not).
        sub_cands = []
        for node, d in disub.items():
            if norm_name(d["name"]) != last:
                continue
            if file_basename(d["file"]) != main_name:
                continue
            if d["line"] != loc_line and d["scopeline"] != loc_line:
                continue
            sub_cands.append((node, d))
        if not sub_cands:
            notes.append(
                f"{rec['name']} ({main_name}:{loc_line}): no IR entity emitted "
                f"(consteval/unused/deleted) — nothing for Phase 2 to bind"
            )
            continue

        # (b) Defines whose !dbg resolves to a candidate DISubprogram.
        cand_subs = {node for node, _ in sub_cands}
        def_cands = [
            d for d in defines if d["dbg"] in cand_subs
        ]
        # Disambiguate multiple defines (template instantiations sharing
        # name+line) by param count, then scalar param type spellings.
        if len(def_cands) > 1:
            by_count = [d for d in def_cands if len(d["arg_types"]) == expected]
            if len(by_count) == 1:
                def_cands = by_count
            elif len(by_count) > 1:
                def score(d):
                    s = 0
                    for p in rec["params"]:
                        if p["refkind"] != "value" or p["class"] != "scalar":
                            continue
                        idx = p["index"] + obj_offset
                        if idx >= len(d["arg_types"]):
                            return -1
                        want = CPP_TO_LLVM.get(p["type"].strip())
                        if want is None:
                            continue
                        if d["arg_types"][idx] != want:
                            return -1
                        s += 1
                    return s

                scored = [(score(d), d) for d in by_count]
                best = max(s for s, _ in scored)
                tops = [d for s, d in scored if s == best and best >= 0]
                if len(tops) == 1:
                    def_cands = tops

        if len(def_cands) != 1:
            violations.append(
                f"{rec['name']} ({main_name}:{loc_line}): expected exactly 1 "
                f"emitted define, found {len(def_cands)}"
            )
            continue
        dfn = def_cands[0]
        sub = disub[dfn["dbg"]]

        # (c) Mangled-name consistency: define name == DISubprogram linkageName.
        if sub["linkage"] and dfn["mangled"] != sub["linkage"]:
            violations.append(
                f"{rec['name']}: define mangled '{dfn['mangled']}' != "
                f"DISubprogram linkageName '{sub['linkage']}'"
            )
            continue

        # (d) Parameter count + index mapping.
        if len(dfn["arg_types"]) != expected:
            violations.append(
                f"{rec['name']}: IR param count {len(dfn['arg_types'])} != "
                f"side-table params {len(rec['params'])} + object {obj_offset}"
            )
            continue
        ok = True
        for p in rec["params"]:
            ir_index = p["index"] + obj_offset
            if ir_index >= len(dfn["arg_types"]):
                violations.append(
                    f"{rec['name']}: param index {p['index']} maps outside IR "
                    f"param list (size {len(dfn['arg_types'])})"
                )
                ok = False
                break
            if p["refkind"] in REFKINDS_PTR and not is_ptr(dfn["arg_types"][ir_index]):
                violations.append(
                    f"{rec['name']}: param {p['index']} refkind '{p['refkind']}' "
                    f"but IR type '{dfn['arg_types'][ir_index]}' is not a pointer "
                    f"(reference interface must survive pre--O3)"
                )
                ok = False
        if not ok:
            continue

        # (e) Return shape for reference returns.
        if rec["return_refkind"] in REFKINDS_PTR and not is_ptr(dfn["ret_type"]):
            violations.append(
                f"{rec['name']}: return refkind '{rec['return_refkind']}' but IR "
                f"return type '{dfn['ret_type']}' is not a pointer"
            )
            continue

        bound += 1

    print(f"binding check: {in_scope} in-scope records, {bound} bound, "
          f"{len(notes)} notes, {len(violations)} violations")
    for n in notes:
        print(f"  NOTE: {n}")
    for v in violations:
        print(f"  VIOLATION: {v}")
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main())

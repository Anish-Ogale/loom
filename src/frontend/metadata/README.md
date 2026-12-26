# `src/frontend/metadata/` — frontend IR metadata hook (T-203, Lane C)

Phase 1 deliverable: "Clang IR generation with original reference and type
metadata" (roadmap), implemented as the **frontend output side table** required
by `docs/01_ARCHITECTURE.md` §4.2:

> "The frontend output consists of Clang's valid AST/IR plus a side table
> containing source locations, original reference interfaces, type classes, and
> effect summaries. … The original `T&` interface must be recorded even if
> `-O3` later removes the reference through inlining or scalar replacement."

PD-1 (2026-12-25): pure interaction nets only. Nothing in this directory
relates to native-code regions, outlining, `runtime_ffi`, or extrinsics.

## Files

| File | Role |
|---|---|
| `SideTable.h` / `SideTable.cpp` | Pure-C++20 (no Clang/LLVM includes) data model + deterministic `loom-side-table v1` text format with strict parser. Phase 2 middle-end passes can read the table without Clang AST headers. |
| `MetadataBuilder.h` / `MetadataBuilder.cpp` | LibTooling side: `MetadataBuilder` (AST walk), `MetadataConsumer` (ASTConsumer plug-in), `MetadataFrontendAction` (ClangTool plug-in for the driver). Contains **no classifier of its own** (see seams below). |
| `AllowlistEffectOracle.h` / `.cpp` | Integration adapter (fix attempt 1, review finding 7): wires the `EffectOracleFn` seam to Lane A's (T-201) OD-3 allowlist purity metadata, plus the reverse adapter to Lane A's `ExternalSummaryProvider`. The only file here with cross-module includes. |
| `README.md` | This contract. |

## What is recorded (per function definition)

- Qualified name and source location (spelling location: file, line, column,
  file offset) — preserved through every pass (architecture §9).
- **Original reference interfaces**: for every parameter and the return type,
  the reference kind (`value` / `exclusive-ref` (`T&`) / `readonly-ref`
  (`const T&`) / `rvalue-ref` / `unsupported-ref`), the source-written
  spelling (e.g. `int &`, `const std::unique_ptr<int> &`), and the type class
  of the referred-to type. For methods, the implicit object parameter
  (`this`): exclusive borrow for non-const, read-only for const (spec §5.1).
- **Type classes** (spec §1/§3.1): `scalar` / `aggregate` / `array`
  (`std::array`) / `variant` (`std::variant`) / `unique_ptr`
  (`std::unique_ptr` with default deleter) / `effect_token` / `unsupported`,
  each with `copyable`, `linear`, `erasable`, `net` flags.
- **Effect summaries** (architecture §4.1): `pure` / `readonly` / `effectful` /
  `unknown`, computed bottom-up over recorded callees with a monotone
  fixpoint, plus a human-readable `detail` reason.

Only definitions in non-system headers are recorded. Template *patterns* are
skipped; their instantiations are separate `FunctionDecl`s and are recorded
(spec §2.3: templates are checked after instantiation).

## Format `loom-side-table v1`

Deterministic: records sorted by (file, offset, qualified name), parameters by
index; identical inputs produce byte-identical output (architecture §9).
Quoted strings escape `\`, `"`, and newline as `\\`, `\"`, `\n`. A location is
one quoted token `file:line:col:offset`, split from the right so file names
may contain `:`.

```text
loom-side-table v1
function "<qualified-name>" "<file>:<line>:<col>:<offset>"
  return <refkind> <class> copyable=<0|1> linear=<0|1> erasable=<0|1> net=<0|1> "<type-spelling>" "<original-spelling>"
  object none
  object <refkind> <class> copyable=<0|1> linear=<0|1> erasable=<0|1> net=<0|1> "<spelling>"
  param <index> "<name>" <refkind> <class> copyable=<0|1> linear=<0|1> erasable=<0|1> net=<0|1> "<type-spelling>" "<original-spelling>" "<file>:<line>:<col>:<offset>"
  effect <pure|readonly|effectful|unknown> "<detail>"
end
```

`refkind` ∈ `value`, `exclusive-ref`, `readonly-ref`, `rvalue-ref`,
`unsupported-ref`. `class` ∈ `scalar`, `aggregate`, `array`, `variant`,
`unique_ptr`, `effect_token`, `unsupported`. For reference kinds, the type
info describes the **referred-to** type and `original-spelling` preserves the
source-written reference interface. `parse()` is strict: any deviation fails
with a line-numbered error. Round-trip guarantee: `parse(serialize(t))`
re-serializes byte-identically.

## Phase 2 consumption contract

- **`RefToWirePair`** (architecture §5.3): for each surviving function
  boundary, look up the record (match on source location from debug info
  and/or qualified name) and replace every `exclusive-ref` parameter with an
  (in, out) value pair; every normal return must define every reference
  output. `readonly-ref` parameters stay borrows and gain no output wire.
  Where inlining or scalar replacement already removed a reference, **no
  residual transformation is needed, but the record remains mandatory** — it
  is the audit trail that optimization did not change the documented source
  contract or hide an alias error (architecture §4.2, §5.3).
- **`LinearizeSSA`** (architecture §5.5): the `copyable` / `erasable` / `net`
  flags drive the δ/ε table (0 uses erasable → ε; 0 uses non-erasable →
  diagnostic; ≥2 uses copyable → balanced δ tree; ≥2 uses linear-only →
  diagnostic). `effect_token` records are never erasable and never
  duplicable (spec §4.2.6).
- The side table is keyed by **source location**, not IR shape, so it survives
  the curated `-O3` cleanup unchanged.

## Injection seams (owned by the consolidated ticket)

- **`ClassifyFn`** (`MetadataBuilder.h`): type classification. **This directory
  deliberately contains no classifier** — a previous provisional copy was
  removed on review (phase-1 combined review, finding 10: three divergent
  classifiers) because it could diverge from Lane B's reference. **Production
  wiring is required**: the consolidated driver must inject the single shared
  frontend classifier — the shared `src/frontend/TypeClassification.h` (hoisted by T-301a)
  (T-202), which the consolidated ticket hoists to a shared `src/frontend/`
  location. **Status:** Lane B's template-argument (Pack) fix is still in
  progress (review finding 1: their classifier currently aborts on
  instantiated `std::variant`), so the seam is documented but not yet wired
  here. Until a classifier is injected, `MetadataConsumer` falls back to a
  conservative all-`unsupported` classifier — safe (Phase 2 rejects rather
  than mis-lowers) but not a production configuration. The side-table
  `TypeClass` vocabulary mirrors Lane B's `LoomTypeClass` (enums fold into
  `scalar`) so the hoisted classifier's results map directly onto the wire
  format; the effect-token heuristic to replicate in the shared classifier is:
  record in namespace `inet` whose name ends with `Token` (current approved
  token: `inet::IoToken` from `include/inet/intrinsics.hpp`, confirmed by user
  decision 2026-12-25).
- **`EffectOracleFn`** (`MetadataBuilder.h`): callee effect metadata, keyed by
  the callee `FunctionDecl`. **Wired** (fix attempt 1, review finding 7):
  `makeAllowlistEffectOracle()` in `AllowlistEffectOracle.h` backs the seam
  with Lane A's (T-201) OD-3 allowlist purity metadata
  (`OpaqueAllowlist::matchOperation` → `BoundaryPurity`), following the
  `ExternalSummaryProvider` integration contract Lane A documents in
  `../effects/EffectAnalyzer.h`. Allowlisted-pure std operations
  (`std::move`, `std::visit`, `std::get`, approved
  `std::unique_ptr`/`std::variant`/`std::array` operations) now record their
  allowlist purity instead of `unknown`; approved `inet::io_*` intrinsics
  record `effectful`; everything unresolved records `unknown` (missing
  summaries are NOT proof of purity, spec §6.2; no blanket standard-library
  exemption, spec §2.1). `makeExternalSummaryProvider()` is the reverse
  adapter so one oracle wiring can also feed Lane A's
  `EffectAnalyzer::setExternalSummaryProvider(...)`. The built-in default
  (`defaultEffectOracle`) remains the conservative no-allowlist fallback.

## v1 limitations (documented, not silent)

1. Functions declared in **system headers are not recorded**; calls to them
   resolve through the effect oracle. With the allowlist oracle wired
   (`makeAllowlistEffectOracle`), allowlisted std operations contribute their
   recorded purity; with the built-in default oracle they record `unknown`.
   Operations missing from Lane A's inventory (e.g. `std::make_unique` until
   Lane A applies the user's approval decision) still record `unknown`.
2. **Mutual recursion** leaves both functions `unknown` (no progress in the
   fixpoint). Self-recursion is fine (self-edges are ignored for purity).
3. **Generic-lambda bodies are dependent at scan time**: calls inside a
   generic lambda (e.g. the visitor in `inet::depth`) cannot be resolved to a
   direct callee, so the enclosing function records an `indirect call`
   `unknown` reason even when every resolved callee is pure. The lambda's
   instantiations are recorded as separate functions (spec §2.3); capturing
   the caller→lambda-instantiation edge is deferred.
4. `readonly` is never emitted in v1: no approved read-only-but-impure
   operation exists yet.
5. Only direct `CallExpr` callees are scanned; construction expressions,
   member-call edge cases, and volatile accesses are Lane A's subset checks,
   not this hook's summaries.
6. **No LLVM IR `!inet` metadata node attachment in v1** (deferred
   deliberately): function-level IR metadata does not survive inlining, so
   the source-keyed side table is the authoritative record (architecture
   §4.2). A Phase 2 ticket may add IR metadata nodes as a convenience.
7. Dependent/template-pattern types classify `unsupported`; instantiations
   are recorded with concrete types. Types reaching the classifier as
   canonical `RecordType` only (template-argument sugar lost) classify
   conservatively as `unsupported` for the approved std templates.

## Driver integration (consolidated ticket)

`MetadataFrontendAction` is not default-constructible (it takes the
destination `SideTable&`), so the driver uses a small
`clang::tooling::FrontendActionFactory` subclass holding the table — the
exact pattern verified end-to-end in `artifacts/phase-1/T-203/smoke/metadata_smoke.cpp`:

```cpp
loom::metadata::SideTable Table;
clang::tooling::ClangTool Tool(Compilations, {SourcePath});

class Factory : public clang::tooling::FrontendActionFactory {
public:
  explicit Factory(loom::metadata::SideTable &T) : Table_(T) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<loom::metadata::MetadataFrontendAction>(Table_);
  }
private:
  loom::metadata::SideTable &Table_;
};

Factory FactoryInstance(Table);
int Result = Tool.run(&FactoryInstance);   // 0 on success
if (Result == 0) {
  std::string Text = Table.serialize();    // write next to output artifacts
}
```

**Production wiring (both seams)** — the consolidated driver injects the
shared classifier and the allowlist-backed oracle:

```cpp
// Classifier: the single shared frontend classifier (Lane B's
// TypeClassification, post-hoist). Until then the consumer falls back to a
// conservative all-unsupported classifier (see seams above).
loom::metadata::ClassifyFn Classify = [&](clang::QualType QT) {
  return loom::classifyLoomType(QT, Ctx, Tokens); // shared classifier API
};

// Oracle: Lane A's OD-3 allowlist purity metadata (fix attempt 1).
loom::frontend::opaque::OpaqueAllowlist Allowlist;   // Phase 1 inventory
loom::metadata::EffectOracleFn Oracle =
    loom::metadata::makeAllowlistEffectOracle(Allowlist);

// Same oracle also feeds Lane A's analyzer (reverse adapter):
auto Provider = loom::metadata::makeExternalSummaryProvider(Oracle);
// analyzer.setExternalSummaryProvider(std::move(Provider));

// MetadataFrontendAction / MetadataConsumer accept (Classify, Oracle, ...).
```

Single-translation-unit slice only (spec §2.2); multi-TU linking is deferred.

## Known-good LibTooling invocation args (host-specific, discovered in T-203)

The T-102 smoke test noted that `ClangTool` could not find system headers.
The working argument set on this host (Clang 23.1.5) is the target's normal
search list, passed explicitly, e.g. via `FixedCompilationDatabase`:

```text
-std=c++20
-I <repo>/include
-resource-dir /usr/lib/clang/23   (== `clang++ -print-resource-dir`; the flag
                                    takes the resource ROOT, clang appends
                                    /include itself)
-isystem /usr/include/c++/16
-isystem /usr/include/c++/16/x86_64-pc-linux-gnu
-isystem /usr/include/c++/16/backward
-isystem /usr/local/include
-isystem /usr/include
```

The driver ticket should own this configuration (derive it from the pinned
toolchain rather than hard-coding). Raw smoke logs: `artifacts/phase-1/T-203/`.

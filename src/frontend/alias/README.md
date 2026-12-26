# Lane B — Alias Analysis (T-202, `src/frontend/alias/`)

Call-site alias checker for the Loom C++20 subset, on Clang LibTooling.
Citations: `docs/00_LANGUAGE_SPEC.md` §5.1, §5.2, §8.1;
`docs/01_ARCHITECTURE.md` §4.1. Lease: `src/frontend/alias/` +
`src/frontend/ownership/` (ticket T-202). **Fix attempt 1** (T-205 finding 9
+ review finding 4) is incorporated; see the ownership README for the full
executed-evidence log.

## Files

- `AccessPath.h/.cpp` — conservative access-path construction and
  comparison. Roots: value locals/parameters, `*this`, fresh prvalue
  temporaries (keyed by expression node). Segments: direct fields,
  constant/dynamic array indices, `std::variant` alternatives
  (`std::get<T>`/`std::get<I>`, with Integral/Expression template-arg kinds
  handled and unidentified alternatives comparing Unknown), approved
  `std::unique_ptr` dereferences. Reference-typed locals resolve through
  their initializer; reference parameters are unreliable roots (binding
  unknown at the call site). Explicit casts and obscuring calls produce
  invalid paths. Qualified-name matching ignores inline namespaces
  (review finding 11).
- `AliasChecker.h/.cpp` — enforces the spec §5.2 matrix at every call site
  over all reference arguments AND member object expressions (non-const
  member function object = exclusive borrow, const = read-only borrow,
  spec §5.1); declaration-level §5.1 checks (read-only refs / const member
  functions on linear-only types — special-member params skipped, they are
  the native expression of linear-only, not borrows); intraprocedural
  escape checks (returns, field/global stores, by-reference lambda
  captures).
- `AliasDiagnosticCodes.h` — stable codes aligned with Lane D's catalog.

## Alias matrix mapping (spec §5.2)

| Matrix row | Code | Notes |
|---|---|---|
| two exclusive refs, same/overlapping | `LOOM-ALIAS-001` | Identical/MayOverlap + both exclusive |
| exclusive + read-only, same/overlapping | `LOOM-ALIAS-002` | Identical/MayOverlap + mixed |
| two read-only, overlapping copyable | allowed | each borrow gets independent duplication |
| exclusive refs to proven-disjoint direct fields | allowed | distinct `FieldDecl` segments |
| whole object + any field, exclusive participant | `LOOM-ALIAS-003` | prefix relation (MayOverlap) |
| array elements, distinct constant indices | allowed | distinct `ArrayConstantIndex` |
| array elements, dynamic indices | `LOOM-ALIAS-004` | no disjointness proof attempted (deferred) |
| variant alternatives that may denote the same active object | `LOOM-ALIAS-005` | same alternative, or distinct without active-alternative proof (deferred) |
| escaping / unidentifiable object | `LOOM-ALIAS-006` / `LOOM-REF-007` | invalid path / unreliable root / intraprocedural escape |
| read-only ref / const member function on linear-only type | `LOOM-REF-005` / `LOOM-REF-006` | spec §5.1 |

Location convention (aligned with Lane D's manifest in fix attempt 1):
PRIMARY at the EARLIER participant in argument order (the member object
expression participates as argument 0); SECONDARY note with the same code
at the LATER participant (spec §8.1).

## Fix attempt 1 highlights

- **Finding 9:** the escape scanner no longer aborts RAV traversal at the
  first lambda — `TraverseLambdaExpr` override checks captures, skips the
  body (a separate function), and returns true so later escape sites in the
  same function are found. Executed: all 5 sites in the verifier's
  `finding9_lambda_escape.cpp` detected (previously 2 missed).
- **Finding 4:** `LOOM-ALIAS-004`/`005` swapped to match Lane D's catalog
  (004 = dynamic indices, 005 = variant overlap); read-only-ref and escape
  codes moved to `LOOM-REF-005/006/007`; primary/secondary convention
  flipped to earlier-participant primary. Executed: 9 alias/REF manifest
  spot-tests match exactly on code + primary + secondary locations.
- Special-member params (copy/move ctor/assignment) skipped in the
  read-only-ref check — deleted copy ops are the native expression of
  linear-only (Lane C's `IoToken`), not borrow declarations; user-provided
  special members are Lane A's subset rule (spec §3.2).

## Deferred (deliberate)

- Interprocedural escape (needs callee summaries); reference
  fields/returns/globals are banned by Lane A per spec §3.2.
- Active-alternative proof for variants; dynamic-index disjointness proofs.
- Full opaque-boundary wiring for Loom header bodies (consolidated ticket;
  review finding 7).

Shared utilities (`LoomDiagnostic.h`, `TypeClassification.h`) live in
`src/frontend/ownership/` provisionally — both Lane B modules ship in the
T-202 patch; the consolidated ticket should hoist them to a common
`src/frontend/` home. PD-1: pure interaction nets only.

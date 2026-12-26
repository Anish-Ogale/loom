# Lane B — Path-Sensitive Ownership Checker (T-202, `src/frontend/ownership/`)

Ownership analysis for the Loom C++20 subset, on Clang LibTooling
(RecursiveASTVisitor + clang::CFG dataflow). Citations:
`docs/00_LANGUAGE_SPEC.md` §4.1–§4.4, §8.1; `docs/01_ARCHITECTURE.md` §4.1,
§5.5. Lease: `src/frontend/ownership/` + `src/frontend/alias/` (ticket
T-202). **Fix attempt 1** (T-205 verifier-confirmed findings 1/2/9 + review
findings 4, 10–14) is incorporated; see "Fix attempt 1" below.

## Files

- `OwnershipChecker.h/.cpp` — per-function path-sensitive dataflow over the
  Clang CFG (built with `AddLifetime` + `AddImplicitDtors` so scope exits
  are visible for every tracked local). Enforces spec §4.1: exactly one
  owning use on every execution path — moves (`std::move`, move
  construction/assignment), copies (copy construction/assignment, by-value
  lvalue arguments, capture-by-copy), scope exits (lifetime ends,
  implicit dtors, returns), variant access (`std::get`/`std::visit`
  borrows), `std::unique_ptr` linearity, loop-carried values (worklist
  fixpoint), multi-return paths, and exclusive `T&` output definedness on
  every normal return. A static SSA use count is deliberately NOT used.
- `OwnershipState.h/.cpp` — **possibilistic** dataflow state: per value a
  bitmask of statuses possible on SOME path (`OwnedBit`/`ConsumedBit`);
  joins OR the bits; violations are diagnosed at uses/scope-exits/returns
  on any path ("exists a violating path" = "MUST hold on every path").
  Joins themselves are never violations.
- `TypeClassification.h/.cpp` — provisional copyable / linear-only /
  erasable classification (spec §1, §3.1, §4.2) with the recursive
  owned-tree coinductive convention. **Reference classifier** per review
  finding 10. Pack-safe template-argument iteration (finding 1);
  inline-namespace-safe qualified-name matching via
  `loomQualifiedNameEquals` (finding 11); explicit effect-token registry
  pre-registering `inet::IoToken` (finding 14).
- `LoomDiagnostic.h` — shared stable-code diagnostic emission: primary
  error `[CODE] message` plus secondary notes carrying the same code
  (spec §8.1).
- `OwnershipDiagnosticCodes.h` — stable codes aligned with Lane D's
  proposed catalog (fix attempt 1).

## Diagnostic codes (spec §4; aligned with Lane D's catalog in fix attempt 1)

- `LOOM-OWN-001` second owning (consuming) use of a linear-only value on some path (§4.1, §4.2.5)
- `LOOM-OWN-003` owned non-erasable value reaches scope exit / path end, or is overwritten unconsumed (§4.2.6, §4.4)
- `LOOM-OWN-005` use-after-move: any use (read or second consume) of a consumed value on some path (§4.3)
- `LOOM-OWN-006` exclusive `T&` output consumed on some normal return path (§4.1, §5.1); primary at the consuming use
- `LOOM-OWN-007` copy of a linear-only type, incl. `unique_ptr` copy and capture-by-copy (§4.2.4)
- `LOOM-OWN-008` Lane B extension: dataflow non-convergence fallback (no Lane D entry yet; flagged for the consolidated catalog)

## Method notes

- The CFG contains statement/full-expression elements, so transfer runs on
  "statement roots" (elements with no same-block ancestor element or
  terminator), each processed with full recursive pattern context; the
  terminator is processed separately.
- **Cross-block guard (fix attempt 1):** a terminator's/root's subtree can
  span several CFG blocks (an if-branch's `ReturnStmt` lives in the branch
  block). Each node has a computed *home block*; recursion never processes
  nodes whose home block differs from the block being transferred. Foreign
  nodes are processed as roots of their own block or via their own block's
  terminator, in that block's state.
- `parentStmt` walks through Decl ancestors (an initializer's AST parent is
  its VarDecl, not a Stmt) — without this, init expressions are misclassified
  as roots and processed twice (double consumes).
- `markSubtreeHandled` uses a separate Visited set for traversal control:
  processStmt inserts the dispatched node into Handled before calling
  handlers, so a Handled-based traversal guard would skip child expansion
  entirely (fixed in attempt 1 — previously caused read-after-consume false
  positives on `make_unique<T>(std::move(x))` patterns).
- Consuming patterns mark operand subtrees handled; non-consuming uses are
  idempotent and de-duplicated at emission by (code, location, anchor).
- Scalars are tracked (review finding 12; spec §4.3 applies to them).
- System-header bodies are skipped (Opaque-Builtin Boundary, spec §2.1);
  template patterns skipped, instantiations checked (spec §2.3).
- Qualified-name matching ignores inline namespaces (review finding 11:
  libc++ `std::__1`) and non-identifier decl names (operators).
- `*p = v` / `s.field = v` are borrow-writes of the root, not
  reinitialization; only plain `x = ...` reinitializes (spec §4.3).

## Fix attempt 1 (T-205) — executed evidence

Raw logs: `artifacts/phase-1/T-202/runs/` (driver build log:
`artifacts/phase-1/T-202/build-log.txt`; driver source:
`artifacts/phase-1/T-202/driver.cpp`, gitignored scratch linking only Lane B
TUs; every link wrapped in `flock /tmp/loom-link-semaphore.lock`).

- **Finding 1 (Pack-kind template arg crash):** `classify` / `ownership` on
  the verifier's `finding1_variant.cpp` / `finding1_ownership_variant.cpp`
  → exit 0 (was SIGABRT 134 / SIGSEGV 139); `std::variant<int,float>` now
  classifies `class=Variant copyable=1 linear=0 erasable=1`. Control
  `finding1_control_nonvariadic.cpp` → exit 0.
- **Finding 2 (move-assign call-RHS false positive):** `ownership` on
  `finding2_io_pattern.cpp` (real `inet::IoToken` pattern) → exit 0, zero
  diagnostics (was false `LOOM-OWN-004` at the pattern line);
  `ownership-reg finding2_min.cpp inet::CounterToken` → exit 0, silent
  (test + control). Additional root causes found and fixed while verifying:
  the cross-block terminator recursion (false positives in header bodies on
  early-return patterns), the `markSubtreeHandled` traversal bug, and the
  `parentStmt` Decl-ancestor walk (false positives on
  `make_unique<T>(std::move(x))` and reinit-after-move patterns).
- **Finding 9 (lambda abort):** `alias` on `finding9_lambda_escape.cpp` →
  all 5 escape sites detected (lines 13, 21, 30, 33, 40) as `LOOM-REF-007`
  (previously lines 21 and 33 were missed).
- **Catalog alignment (finding 4):** 12 Lane D manifest spot-tests match
  exactly on code + primary location (OWN-005@17:11, OWN-001@16:19,
  OWN-006@16:13, ALIAS-001@13:5 and @15:5, ALIAS-002@13:5, ALIAS-003@18:5,
  ALIAS-004@14:5, ALIAS-005@14:5, ALIAS-006@14:5, REF-005@11:8,
  REF-006@14:3); secondaries match where listed.
- **No false positives:** all 25 `tests/ir_lowering/` positive files ×
  {ownership, alias} → zero Loom diagnostics, zero crashes.
- **No crashes (spec §8.2):** all 71 `tests/frontend_reject/` files ×
  {ownership, alias} = 142 runs → 0 crashes (no exit code ≥ 128).
- Also fixed while verifying: `loomQualifiedNameEquals` asserted on
  non-identifier decl names (operators, e.g. `unique_ptr::operator*`) — now
  bails via `getIdentifier()`; duplicate diagnostics from double-recording
  in the `operator*`/`operator[]` branches.

## Deferred (deliberate, not silent)

- A single shared frontend type classifier: this module hosts the
  provisional reference one; the consolidated ticket should hoist
  `TypeClassification.h` and `LoomDiagnostic.h` to a common
  `src/frontend/` home and reconcile with any classifier Lane A (T-201)
  ships. Do not let two classifiers diverge silently.
- Effect-token registry beyond the pre-registered `inet::IoToken`:
  explicit `registerEffectToken` API exists; the consolidated allowlist
  inventory (spec §2.1/§7) extends it. Skipping allowlisted Loom-header
  *bodies* wholesale is wired only for system headers; full opaque-boundary
  wiring is the consolidated ticket's (review finding 7).
- Effect-token intrinsic consumption contracts: Lane A effect analysis.
- Conditional-operator (`?:`) argument contexts and interprocedural
  summaries: known conservative gaps, documented for the re-review.
- Execution/link verification beyond the scratch driver above (the
  consolidated CMake ticket owns the real build).

PD-1: pure interaction nets only — no `[[inet::extrinsic]]`, no
native-code regions, no `runtime_ffi`, no outlining-related code.

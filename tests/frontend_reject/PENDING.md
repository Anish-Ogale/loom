# PENDING — frontend_reject scenarios blocked on missing specifications

> **Resolution update (2026-12-25, consolidated tickets T-301a/T-301b/T-302/T-303):** the items below marked provisional/skip at fix attempt 2 have since been resolved — the spec §8.3 catalog landed (Blocker 2), `aggregate_bitfield.cpp` (LOOM-TYPE-050) and `escaping_reference_capture.cpp` (LOOM-REF-007 pinned at 10:12) are implemented and `proposed`, and `effect_token_zero_use.cpp` is implemented via the ownership lane's narrow discarded-temporary scanner (LOOM-OWN-003; general CFG/dtor tracking still deferred to Phase 2). New open item: `io_double_start.cpp` (provisional-skip — no lane detects double-start; spec decision needed). Sections below are kept as the historical fix-attempt-2 record.

Ticket T-204 (fix attempt 1, 2026-12-25). Per the test_author role card,
missing specifications are reported as blockers rather than guessed.

## RESOLVED (fix attempt 1) — Effect-token / I/O intrinsics API

`include/inet/intrinsics.hpp` was delivered by Lane C (T-203) with
`inet::IoToken` and 7 I/O operations. The previously blocked scenarios are
now authored as concrete tests against the actual API:

| Scenario (was Blocker 1) | Code (reconciled, fix attempt 2) | Test file |
|---|---|---|
| Multiple uses of an effect token | `LOOM-OWN-001` (was reserved `LOOM-OWN-002`; Lane B emitter is ground truth) | `effect_token_multiple_uses.cpp` |
| Zero-use non-erasable value (discarded token temporary) | **provisional-skip** — no lane emits; known v1 limitation (below) | `effect_token_zero_use.cpp` |
| Unconsumed effect token at scope exit | `LOOM-OWN-003` (was reserved `LOOM-OWN-004`; primary pinned at scope exit) | `effect_token_unconsumed.cpp` |
| Effect token stored in a general aggregate | `LOOM-EFF-001` | `effect_token_in_aggregate.cpp` |
| Effect token consumed outside the approved intrinsic contract | `LOOM-EFF-002` | `effect_token_outside_contract.cpp` |
| Observable side effect bypassing the token contract (`inet::detail::*`) | `LOOM-EFF-003` | `effect_token_bypass.cpp` |

## Known v1 limitation — discarded-temporary zero-use detection

`effect_token_zero_use.cpp` (discarded `inet::io_start();` temporary) produces
**no diagnostic from any lane**: temporaries are untracked by all checkers, so
spec §4.2.6 is currently **unenforced for discarded temporaries**. Verified
against Lane B's current emitter (exit 0 in ownership and alias modes;
`artifacts/phase-1/T-204/laneB-ground-truth-fix2.log`). Per orchestrator
decision (fix attempt 2, 2026-12-25): do NOT implement CFG-dtor-based
temporary tracking now; the test is marked `provisional-skip` in
`manifest.json` (with `skip_reason`) and kept for future use. Detection is
deferred to a consolidated ticket requiring CFG-dtor-based tracking; when it
lands, the catalog should assign a dedicated code for the discarded-temporary
case (currently the file marks `LOOM-OWN-003` as the intended future
assertion, which may be re-coded).

Positive counterparts (explicit I/O ordering, read ops, guarded effect arms,
effectful summaries) are in `tests/ir_lowering/io_*.cpp` — see
`tests/ir_lowering/PENDING.md`.

### Remaining catalog decisions (effect tokens)

1. **~~OWN-003 vs OWN-004 merge~~ RESOLVED** (orchestrator decision, fix
   attempt 2, 2026-12-25): `LOOM-OWN-003` = non-erasable value reaching scope
   exit with zero remaining owning uses (primary pinned at the scope exit,
   secondary at the declaration); `LOOM-OWN-002` and `LOOM-OWN-004` are
   reserved/unassigned. Lane B's emitter is the ground truth
   (`artifacts/phase-1/T-202/runs/effect-token-confirmation.log`;
   independently re-confirmed in
   `artifacts/phase-1/T-204/laneB-ground-truth-fix2.log`).
2. **User-function token passing**: whether user functions may pass/return
   effect tokens at all. Current corpus takes the conservative reading:
   `effect_token_outside_contract.cpp` rejects a token dropped inside a user
   function, and the positive corpus never passes tokens to user functions.
   If the catalog permits token ownership transfer through user code, a
   positive test (token returned under contract) should be added to
   `tests/ir_lowering/`.
3. **`io_start()` called twice / cross-chain effects**: two independent
   effect chains make ordering unrepresentable (spec §6.3). No test yet —
   needs a catalog decision on the diagnostic code and location.
4. **Primary-location pinning** for `LOOM-OWN-006` (consuming move vs
   affected return path) — see the `undefined_reference_output.cpp` manifest
   note. (`LOOM-OWN-003` pinning is RESOLVED: primary at the scope exit per
   Lane B's emitter; `LOOM-OWN-004` pinning is moot — code reserved.)
5. **Dedicated code for non-allowlisted `inet::detail::*` symbols**
   (currently `LOOM-EFF-003` with `LOOM-STD-001` as accepted alternative).

## Blocker 2 — Official diagnostic catalog (spec §8.3)

The Phase 1 diagnostic catalog must be appended to
`docs/00_LANGUAGE_SPEC.md` via the consolidated serialized-file ticket. Until
then: (a) the codes in `README.md` are proposals; (b) two tests are marked
`status: provisional` and MUST be skipped by runners until the catalog
confirms the interpretation:

- `aggregate_bitfield.cpp` (`LOOM-TYPE-050`): spec §3.1 says no bit-field
  layout dependence may affect semantics — unclear whether all bit-fields are
  rejected or only layout-dependent uses.
- `escaping_reference_capture.cpp` (`LOOM-REF-007`): spec §5.1 lists captures
  as a forbidden escape vector for reference parameters — unclear whether an
  immediately-invoked, non-escaping capture must be rejected (conservative
  reading) or is permitted.

Catalog decisions also needed for (no test authored, to avoid inventing
semantics):

- User-visible `new` / `delete` expressions (spec §3.2 bans allocation
  *functions* and §6.6 says allocation lowers through approved construction,
  but user `new` is not explicitly listed).
- Primary-location pinning for `LOOM-OWN-006` (at the consuming move vs. at
  the affected return path) — see `undefined_reference_output.cpp` notes.
- Whether `LOOM-TYPE-001` and the specific codes (e.g. `LOOM-TYPE-004`,
  `LOOM-TYPE-025`) co-fire or the specific code supersedes the generic one.

## Blocker 3 — Range-based for / iterator protocol

No positive or negative test uses range-based `for`: whether the iterator
protocol of allowlisted containers (e.g. `std::array::begin/end`) is
allowlisted is unrecorded. Indexed loops are used throughout the positive
corpus instead. Add tests once the §7 allowlist records the decision.

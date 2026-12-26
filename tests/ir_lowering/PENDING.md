# PENDING — ir_lowering scenarios blocked on missing specifications

Ticket T-204 (fix attempt 1, 2026-12-25). Per the test_author role card,
missing specifications are reported as blockers rather than guessed.

## RESOLVED (fix attempt 1) — Effect-token / I/O intrinsics API

`include/inet/intrinsics.hpp` was delivered by Lane C (T-203) with
`inet::IoToken` and 7 I/O operations. The previously blocked positive
scenarios are now authored against the actual API:

| Scenario (was Blocker 1) | Test file |
|---|---|
| 1. Explicit I/O ordering via the token chain | `io_ordering.cpp` |
| 2. Effect-token creation and exactly-once consumption | `io_ordering.cpp` (chain), `io_read_ops.cpp` |
| 4. Guarded arms containing effect tokens (spec §6.8 / arch §5.8) | `io_guarded_arms.cpp` |
| 5. Effectful summaries propagate bottom-up | `io_effect_summary.cpp` |
| Read ops via exclusive out-parameters (spec §5.1) | `io_read_ops.cpp` |

Negative counterparts are in `tests/frontend_reject/effect_token_*.cpp` —
codes reconciled with Lane B's emitter (ground truth, fix attempt 2):
`LOOM-OWN-001` (multiple uses), `LOOM-OWN-003` (unconsumed at scope exit),
`LOOM-EFF-001/002/003`; `LOOM-OWN-002/004` reserved/unassigned;
`effect_token_zero_use.cpp` is provisional-skip (discarded temporaries
untracked — known v1 limitation). See `tests/frontend_reject/PENDING.md`.

### Still pending (effect tokens)

- **Scenario 3 — effect token returned under its contract**: whether user
  functions may pass/return effect tokens is a catalog decision
  (`tests/frontend_reject/PENDING.md` item 2). The current corpus takes the
  conservative reading (no user-function token passing anywhere); a positive
  return-contract test will be added if the catalog permits it.
- **Cross-chain effects** (`io_start()` called twice): catalog decision
  needed (frontend_reject PENDING item 3).

## Blocker 2 — Public headers (spec §7; Lane C T-203; serialized core.hpp)

`include/inet/intrinsics.hpp` **and `include/inet/tree.hpp` are now
delivered** (Lane C, T-203); `inet/core.hpp` is still missing (serialized
file). Status of the header scenarios:

6. **Header inclusion tests**: the `io_*.cpp` tests already `#include
   <inet/intrinsics.hpp>` and must be accepted by Loom and parse as clean
   C++20 under clangd (testing doc §3.1 last bullet, §3.4). Dedicated
   per-header inclusion tests for `tree.hpp` (and `core.hpp` when it lands)
   are **not yet authored** — follow-up ticket suggested.
7. **`inet/tree.hpp` conveniences** (spec §3.1): tree conveniences expressed
   solely with approved aggregates, variants, and owned nodes, used in a
   recursive-tree program. **Not yet authored** — follow-up ticket suggested
   (`recursive_tree.cpp` covers the no-convenience baseline). Note: review
   finding 7 flags `tree.hpp:100-131` constructs (make_unique — now APPROVED
   per user decision 2026-12-25; `variant::index()`, `decay_t`/`is_same_v`)
   whose allowlist status must be recorded before tree.hpp tests can be
   authored.
8. **`inet/core.hpp` common value-type facilities**: blocked until the
   serialized `core.hpp` ticket lands.

## Blocker 3 — Allowlist decisions (spec §2.1/§7 inventory)

9. **Range-based `for`** over an allowlisted container (iterator protocol
   allowlist status unrecorded) — positive test once decided; indexed loops
   are used throughout the current corpus instead.
10. **`unique_ptr` null state** after `reset()` — flagged in
    `unique_ptr_ops.cpp` notes; confirm when the §7 inventory lands.
    ~~Construction spelling~~ — **RESOLVED**: `std::make_unique` APPROVED
    (user decision 2026-12-25).
11. **Visitor parameter binding semantics** for `std::visit` — flagged in
    `recursive_tree.cpp` notes.

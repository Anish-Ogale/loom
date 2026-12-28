# Phase 0 record — scalar widths, encodings, and accepted clarifications

- **Accepted:** 2026-12-25 (user Phase 0 review, **with the clarifications in §3–§5 below**). Raw evidence: `artifacts/phase-0/T-002/scalar-verification.md`, `subagent-scalar-study.md`, logs `10-spotcheck.log`, `12-scalar-clarification-checks.log`; pinned source `artifacts/phase-0/T-002/vine` @ `cf0c325834d5bf4c8d43aa36f7fb76faf2496988`.
- **Status under PD-1 (2026-12-25):** this mapping **remains in force** — pure nets still emit Ivy using the IVM's built-in primitives, and the f64 `vi:f64:fork`/`vi:f64:drop` copy rules, n32 wrap/masking rules, and u64/i64 rejection all apply unchanged.
- **Fold-in:** these clarifications must be written into `docs/00_LANGUAGE_SPEC.md` §3.1 at Phase 1 via the consolidated serialized-file ticket (spec edits are never silent).

## 1. Verified facts at the pinned commit

- Ivy `.iv` text has **no literal expression syntax**: values are unsigned arbitrary-precision `Nat` payloads on node paths (dec/hex/oct/bin); no float/negative/string/char literals (ivy/src/text/lexer.rs:9-28, :82-110; util/src/nat.rs:7).
- The IVM encoder recognizes exactly `ivm:n32`, `ivm:f32` (IEEE bits as integer payload), `ivm:nil`, `ivm:branch` (ivm/src/program.rs:247-266).
- Machine word is 64-bit; inline `ExtVal` payload max **45 bits** (ivm/src/runtime/word.rs:19-22; port.rs:15-28; ext.rs:87-98).
- `vi:n32:add/sub/mul` are **wrapping** (mod 2³²) (util/src/arithmetic.rs:79-81); `vi:n32:div/rem` are **checked** (error path on divide-by-zero) (:82-83); signed interpretation happens at op level via `as i32` casts (`vi:i32:lt/le/shr/div/rem`, :132-140; `vi:i32:shr` is `wrapping_shr`, :138).
- Runtime `f64` ExtVal is **heap-boxed, non-COPY** (ivm/src/host/ext/common.rs:349-361); the runtime provides explicit dup/erase extrinsics **`vi:f64:fork`** (arithmetic.rs:143) and **`vi:f64:drop`** (:144), and bit conversions **`vi:f64:to_bits`** (:169, with deterministic NaN canonicalization to `(0, 0x7FF80000)`) and **`vi:f64:from_bits`** (:173). Upstream encodes f64 *constants* as two `ivm:n32` halves + a `vi:f64:from_bits` merge (ivm/src/system.rs:74-88, `construct_f64s`).
- No 8/16-bit types, no native n64/i64 (only Vine stdlib software `struct N64(pub (N32, N32))`, root/numeric/N64.vi:16); booleans are n32 0/1.

## 2. Approved Loom scalar mapping

| C++ type | Encoding at pin `cf0c325` | Status |
|---|---|---|
| `uint32_t` | `ivm:n32` node; inline copyable u32 ExtVal; `vi:n32:*` ops | approved |
| `int32_t` | bit-pattern in `ivm:n32`; signedness at op level via `vi:i32:*` | approved (rules in §4) |
| `float` | `ivm:f32` node, IEEE-754 bits as integer payload; inline copyable | approved |
| `bool` | `ivm:n32` 0/1 (nonzero = true); **mandatory `i1`→n32 legalization** in the post-cleanup IR contract | approved |
| `char`, `int8_t`/`uint8_t`, `int16_t`/`uint16_t` | widen to `ivm:n32` with explicit legalization (rules in §4) | approved with rules |
| `double` | boxed f64 ExtVal as linear net value; literal encoding via two n32 halves + `vi:f64:from_bits` (rules in §3) | approved with rules |
| `uint64_t`/`int64_t` | **rejected as native scalars**; software (n32,n32) pair only if separately approved later (note in §5) | rejected (native) |
| odd widths, `i128`, `long double`, vectors, unlegalized `undef`/`poison`/`freeze` | no corresponding construct | rejected |

## 3. Clarification A — `f64`/`double` representation and copyability (accepted)

- **Net-resident representation:** the **boxed f64 ExtVal flows as a linear net value** (heap pair, non-COPY at runtime). Raw `(n32, n32)` halves appear **only in the `.iv` literal encoding** of f64 constants (two `ivm:n32` nodes + `vi:f64:from_bits` merge, mirroring upstream `construct_f64s`) — forced by the absence of float literal syntax in `.iv` text.
- **Copy semantics:** C++ `double` is copyable, so every duplication lowers to an explicit **`vi:f64:fork`** extrinsic call (the runtime-provided dup for non-COPY values) and every erasure (scope exit, dead code) to **`vi:f64:drop`**. The runtime's non-COPY restriction is satisfied by construction — no `ext_copy`/`ext_erase` error flags.
- **Arithmetic** runs directly on boxed values via `vi:f64:*` ops — **no per-op box/unbox round trips**. The alternative (raw halves net-resident, boxing at every extrinsic call) was considered and **rejected**: it adds a heap allocation plus extrinsic call per f64 operation.
- **NaN caveat (recorded):** `vi:f64:to_bits` canonicalizes NaN to a unique deterministic bit pattern `(0, 0x7FF80000)`; Loom must not depend on NaN payload bits surviving bit-round-trips.

## 4. Clarification B — wrap-around, masking, and sign-extension on `n32` (accepted)

- **Storage:** all integers up to 32 bits live in `n32`; **unsigned types zero-extended, signed types sign-extended** to 32 bits.
- **Wrap-around:** `n32` arithmetic wraps mod 2³² (verified `wrapping_*` ops). For `u8`/`i8`/`u16`/`i16`, C++ wraps mod 2⁸/2¹⁶, so **Loom must insert explicit masking** (and-with `0xFF`/`0xFFFF`) or sign-extension legalization after operations whose result must wrap at the narrower width — unmasked n32 wrap is not sufficient for narrow types.
- **Signed `i32`:** arithmetic via `vi:i32:*` ops (signed interpretation at op level); comparisons via `vi:i32:lt/le`. C++ signed overflow is UB; **Loom defines `i32` overflow as wrap mod 2³²** (matching the wrapping ops) and records this in the spec.
- **`char`:** plain-`char` signedness is implementation-defined; on the pinned host (x86-64 Linux) `char` is **signed** — Loom records `char` as signed 8-bit, sign-extended to n32, with the i8 masking rule; the spec recommends fixed-width types (`int8_t`/`uint8_t`) over plain `char`.
- **Division/remainder:** `vi:n32:div/rem` are checked and route to the extrinsic error path; divide-by-zero in untaken arms must remain guarded per the guarded-evaluation contract (C++ `INT_MIN / -1` overflow is UB and must be guarded or defined at Phase 2).
- **Shifts:** `vi:i32:shr` is `wrapping_shr`; C++ shift-by-≥-width is UB — Loom defines the behavior at Phase 2 and records it in the spec.

## 5. Clarification C — `u64`/`i64` software-pair performance note for Phase 4 (accepted)

- 64-bit integers are **not native** at the pin; the only upstream model is the Vine stdlib software pair `N64(N32, N32)` with `(lo, hi)` conversions (`vi:n64:to_f64` etc., util/src/arithmetic.rs:167-168).
- **Recorded for Phase 4 (updated for PD-1):** if 64-bit integer support is added, it lowers to `(n32, n32)` software pairs; every 64-bit operation costs multiple n32 ops plus possible built-in extrinsic calls and pair heap cells. Phase 4 benchmarks must measure the cost of net-lowered 64-bit arithmetic against native Clang `-O3` and idiomatic Vine before any 64-bit support is approved. Until then `u64`/`i64` remain rejected per the approved mapping.

## 6. Addendum — canonical zero-extended narrow-integer storage (user-approved 2026-12-28, Stage A closeout)

- **Decision:** the §4 letter ("unsigned types zero-extended, signed types sign-extended") is superseded by the implemented invariant: **all integer values up to 32 bits are stored zero-extended in `n32`, regardless of signedness**. Sign-extension is applied mandatorily at consumption by signed operations (signed comparisons, `sdiv`/`srem`, `ashr`, `sext` casts — the `(x ^ signbit) - signbit` chain), and results are masked back to the narrow width after sign-extension to narrow targets. Backed by the `signed_narrow.cpp` differential test and the Watchdog F-1 wrong-code fix (unmasked sext-to-narrow).
- **Rationale:** semantically identical to the §4 letter (differentially verified byte-exact vs native `clang++ -O3 -ffp-contract=off` across the signed-narrow adversarial suite), but it matches the implementation and removes the spec-vs-code drift recorded as feasibility-map item X.
- **Spec fold-in:** `docs/00_LANGUAGE_SPEC.md` §3.1 records this letter in the same 2026-12-28 edit.

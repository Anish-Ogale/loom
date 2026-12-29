# Loom Language Specification

**Baseline:** 0.1 (planning)  
**Scope:** the initial value-semantic, alias-free C++20 subset  
**Status:** normative contract. The Phase 1 C++20 frontend (checkers, public headers, consolidated driver, diagnostic catalog §8.3) is implemented as of 2026-12-25 — uncommitted, pending user review and personal commit; Phases 2–5 are not started. Section 10 governs any change to this document.

## 1. Conformance and terminology

The keywords **MUST**, **MUST NOT**, **SHALL**, **SHOULD**, and **MAY** describe requirements for compilers and programs claiming conformance to this baseline. “Initial” means Phases 1–4; “deferred” means a feature requires a specification change and a roadmap entry before implementation.

- A **value** is an owned scalar, aggregate, tagged alternative, owned tree node, or explicit effect token.
- A **net-resident value** is represented by interaction-net structure. All values are net-resident: Loom lowers programs to pure interaction nets only (decision PD-1, 2026-12-25); no native-code regions exist. (**PD-1 amendment, user-approved 2026-12-28:** the campaign stages A–C remain strictly pure interaction nets on the pinned IVM; starting with the Phase 5 AOT stage (campaign Stage D), compiling verified net IR directly to native code is authorized, subject to a separate design record and spec/roadmap amendment reviewed at that stage's gate. Until that stage is reached and reviewed, the pure-nets letter above remains fully in force.)
- An **owned local** has exactly one current owner. Ownership can move, but cannot be implicitly shared.
- A **copyable type** has a specified, type-aware duplication operation. A **linear-only type** has no duplication operation.
- An **erasable type** is a supported scalar or enumeration, an aggregate/array/variant whose fields and alternatives are all erasable, or an approved owned-node type whose pointee is erasable. A type containing a non-erasable field is non-erasable. Effect tokens are not erasable. Erasability is orthogonal to copyability: `std::unique_ptr<T>` is linear-only but erasable through approved destruction.
- An **exclusive reference** is a non-const lvalue reference parameter with read/write access. A **read-only reference** is a reference-to-const parameter.
- A **pure function** has no observable side effect, does not read mutable external state, and returns the same outputs for the same inputs.
- **Defined Loom behavior** requires both conformance to this subset and defined behavior in the corresponding native C++20 execution.

Loom is not a full C++ compiler. Unsupported constructs MUST produce a source-located diagnostic; they MUST NOT be silently accepted with different semantics.

## 2. Source and compilation model

1. Input is standard C++20 source translated with Clang using `-std=c++20 -fno-exceptions -fno-rtti`.
2. The initial vertical slice compiles one translation unit plus its headers. Multi-translation-unit linking is deferred; it must not be implied by acceptance of a single translation unit.
3. User-written templates, concepts, `constexpr`, and `consteval` are checked after Clang instantiation and constant evaluation. Only the resulting specialized constructs must conform. Allowlisted opaque facilities follow the boundary in Section 2.1 rather than recursively exposing standard-library implementation bodies to user-code rules.
4. Approved headers must remain valid C++20 for Clang and `clangd`. Loom-specific diagnostics are produced by the Loom driver; custom `clangd` diagnostic integration is not assumed in the initial phases.
5. The compiler may assume that defined native C++20 executions do not invoke undefined behavior. It MUST NOT enable fast-math or otherwise strengthen floating-point assumptions without a specification change. **Floating-point contraction is off (normative from 2026-12-28, Stage A closeout):** the consolidated driver, the IR-emission script (`scripts/emit_ir.py`), and the native `clang++ -O3` differential oracle all pass `-ffp-contract=off`, so no `llvm.fmuladd` is ever formed from separate multiply/add operations. An explicit `std::fma` call remains cleanly rejected at the IR level (LOOM-MID-027, `llvm.fma.*` intrinsic — the pinned IVM provides no fma primitive; Watchdog-verified 2026-12-28).
6. Loom does not prove termination. A nonterminating source computation may produce a net that never reaches normal form.
7. Approved standard-library facilities are a semantic boundary defined by the Opaque-Builtin Boundary below. This exemption does not approve additional user-facing operations or user-written specializations.

### 2.1 Opaque-Builtin Boundary

The frontend uses an explicit, versioned allowlist for approved `std::` symbols and Loom public-header symbols from `core.hpp`, `tree.hpp`, and `intrinsics.hpp`. Each allowlist entry MUST record the operation's type contract, ownership class, aliasing behavior, approved template arguments, copyable/linear-only/erasable classification, purity and effects, native C++20 reference behavior, and lowering contract.

- **Boundary checking:** Validate allowlisted types and operations at the call-site and type-contract boundary. Do not recursively diagnose raw pointers, placement `new`, unions, exceptions, user-provided special members, or other banned implementation details inside an allowlisted standard-library or Loom header body. Valid `std::unique_ptr`, `std::variant`, and `std::array` use must therefore not fail merely because the host libstdc++ or libc++ implementation uses those constructs internally.
- **User code remains checked:** Recursively check user-supplied template arguments, struct fields, lambdas and captures, callbacks, call expressions, and user-written specializations passed into or used with an allowlisted facility. Examples include the `T` and default deleter of `std::unique_ptr<T>`, every `std::variant` alternative and visitor callable, and the element type and extent of `std::array`. Invalid user arguments or uses MUST fail cleanly at the user source location.
- **No blanket standard-library exemption:** Non-allowlisted standard-library symbols remain rejected even when their headers parse successfully. Parsing a header is not evidence that its operations are approved.
- **Public-header inventory:** Phase 1 MUST append the exact standard-library and Loom public-symbol allowlist to Section 7 before implementing the corresponding checkers. The allowlist is narrower than the set of declarations visible to Clang or `clangd`.

**Decision OD-3 (approved 2026-12-25):** This boundary is implemented purely through LibTooling symbol allowlisting and semantic metadata; thin Loom wrapper headers are not used for std facilities. The decision is recorded in the roadmap's OD decision record. The checker MUST NOT silently treat every standard-library or public-header body as opaque.

## 3. Type system

### 3.1 Initial types

| Category | Initial contract |
|---|---|
| Scalars | `bool`, `char`, and fixed-width signed/unsigned integer and IEEE floating-point types, but only in the widths and encodings approved by the Phase 0 scalar record (accepted 2026-12-25, `docs/evidence/phase-0/scalar-mapping.md`): `i8/u8/i16/u16/i32/u32` (ivm:n32 with widening; **canonical storage is zero-extended for all narrow integer types regardless of signedness** — sign-extension is mandatory before signed operations and results are masked back to the narrow width after sign-extension to narrow targets, per the scalar-mapping addendum of 2026-12-28; 8/16-bit types require explicit masking/sign-extension legalization after wrapping operations; `i32` arithmetic wraps mod 2³²), `f32` (ivm:f32), and `f64` (see below). `bool` is n32 0/1. Unsupported widths are rejected (LOOM-SCALAR-001): `u64`/`i64` as native scalars (a software `(n32,n32)` pair only if separately approved later), `__int128`, `long double`, and any odd width. Conversions follow C++20 and must have a defined Ivy lowering. |
| Enumerations | Scoped and unscoped enums whose underlying type is an approved representable scalar width from the Phase 0 scalar record above; enum underlying-type widths outside the approved widths are rejected (LOOM-SCALAR-001). No reflective or RTTI use. |
| Aggregates | Structs and classes whose fields are supported value types. No reference fields, mutable static fields, bit-field layout dependence, or uninitialized padding may affect semantics. |
| Fixed arrays | `std::array` of a supported type. Bounds and indexing follow C++20; invalid access is outside defined Loom behavior. |
| Tagged unions | `std::variant` whose alternatives are supported value types. Reference, pointer, and unsupported alternatives are forbidden. |
| Owned nodes | `std::unique_ptr<T>` with the default deleter for a single supported `T`; approved construction, move, reset, destruction, and exclusive dereference only. |
| Effect tokens | Only tokens declared by approved `inet/intrinsics.hpp` operations. They are linear-only and cannot be stored in general aggregates. |

**`f64` is copyable-via-primitive, not linear-only.** `double` is heap-boxed in the IVM: every duplication lowers to an explicit `vi:f64:fork` primitive and every erasure to `vi:f64:drop` (pinned upstream `arithmetic.rs:143-144`, VineLang/vine @ `cf0c325`). Because a defined duplication primitive exists, `f64` is a **copyable** type under Section 1: `const double&` parameters and multiple uses of a `double` value remain valid, with copies made explicit per Section 4.2.

Recursive trees MUST be expressible from aggregates, `std::variant`, and `std::unique_ptr`. `inet/tree.hpp` may provide conveniences only when those conveniences preserve these rules and have native C++20 reference behavior.

### 3.2 Deferred or forbidden types and operations

The following are rejected in the initial subset:

- Raw pointer types, pointer arithmetic, `nullptr` as a user value, `void*`, `reinterpret_cast`, `const_cast`, `malloc`, `calloc`, `realloc`, and `free`.
- `std::unique_ptr` custom deleters, array form, `get`, and `release`; these expose unowned pointers or unspecified deletion behavior.
- References as fields, container elements, or return values; rvalue-reference parameters other than the approved implementation of move operations; read-only reference parameters whose referred-to type is linear-only; const member functions on linear-only classes.
- Unions, volatile accesses, inline assembly, atomics, `thread_local`, and mutable global or namespace-scope variables.
- `static` local variables and mutable `static` data members. Immutable `constexpr`/`const` globals and stateless `static` member functions are allowed when all other rules hold.
- Virtual functions, virtual inheritance, RTTI, exceptions, `goto`, and user-defined destructors.
- User-provided copy/move constructors and copy/move assignment operators. Approved library types have the explicit semantics below; general user-defined special members are deferred.
- Unapproved standard-library containers, smart pointers, concurrency facilities, streams, and allocation APIs.
- `std::tuple` and `std::pair`; their field-wise ownership, copy, and erase rules are deferred until explicitly added to this specification.

A user-provided ordinary constructor or member function is allowed only if its body and calls conform, it is pure unless it uses an approved effect intrinsic, and it does not evade the special-member restrictions.

## 4. Ownership, copy, move, and destruction

### 4.1 Ownership invariant

Every net-resident value MUST have exactly one owning use on every execution path:

- Initialization creates one owned value.
- A move transfers that ownership to exactly one destination.
- A call consumes each by-value argument once and produces at most one ordinary return value plus each declared reference output on every normal return path.
- Scope exit consumes the value by moving it, storing it, returning it, or erasing it exactly once.
- No backend node may implicitly duplicate or discard an owned value.

For control flow, ownership is path-sensitive. A static SSA use count alone is not sufficient: each branch, loop iteration, phi input, and early return must preserve the invariant dynamically.

### 4.2 Copy semantics

Copying is a source-level value operation, not permission to alias.

1. Before net lowering, every implicit or explicit copy MUST be made explicit.
2. Scalar copies lower to approved scalar duplication operations.
3. Compiler-generated aggregate, array, and variant copies duplicate each field or active alternative according to its type. Padding and inactive alternatives own no value.
4. Linear-only fields make the containing type non-copyable, matching the deleted-copy behavior of types such as `std::unique_ptr`.
5. `LinearizeSSA` may use `@inet.dup` (`δ`) only where the type's duplication semantics have already been established. A multiple use of a linear-only value is a compile-time error, not an implicit `δ`.
6. Erasure similarly follows the type: scalar erase, recursive aggregate erase, and owned-node destruction are distinct operations. A zero-use value whose type is not erasable MUST be rejected. In particular, an effect token MUST be consumed by an approved intrinsic or returned under its contract; it MUST NOT be connected to `ε`.

### 4.3 Move semantics

`std::move` is an ownership-transfer expression and SHOULD lower to a wire transfer without a `δ` node.

After a move, the source local is **consumed** in the Loom subset. It MUST NOT be read; it MAY be reinitialized before any read or left for trivial scope cleanup. This is intentionally stricter than inspecting every moved-from C++ library state. Moving a `std::unique_ptr` transfers the owned node and does not leave a second owner.

### 4.4 RAII and scope exit

Approved non-trivial library types have compiler-specified destruction. Owned net structure that is not transferred MUST be erased recursively at scope exit. Effect tokens MUST follow their intrinsic contract rather than being treated as ordinary deletable data.

User-defined destructors and arbitrary RAII side effects are deferred. Loom MUST NOT hide native heap allocation, reference counting, locks, or callbacks inside an approved type.

## 5. References and alias freedom

### 5.1 Parameter mapping

- An exclusive `T&` parameter is an initialized input and an output on every normal return. Its lowering is a pure `(in, out)` wire pair, whether or not the function changes the value.
- A `const T&` parameter is a read-only input borrow for the duration of the call. In the initial subset, `T` MUST be copyable. The caller retains ownership through explicit type-directed duplication under Section 4.2. The callee consumes or erases its independent input and has no output wire. Read-only references to linear-only types and zero-copy borrow lowering are deferred.
- Reference parameters may not escape through returns, fields, captures, or globals.
- For a non-const member function, `this` is an exclusive borrow; for a const member function, it is read-only. The same overlap rules apply to the object expression. The copyable-only restriction also applies to the implicit object parameter: const member functions on linear-only classes are rejected and deferred, while non-const member functions may use an exclusive borrow of a supported linear-only class.

### 5.2 Alias rules at each call site

| Arguments | Result |
|---|---|
| Two exclusive references to the same object or overlapping subobjects | Reject |
| An exclusive and a read-only reference to the same object or overlapping subobjects | Reject |
| Two read-only references to overlapping copyable objects | Allow; each borrow receives independent explicit duplication |
| Exclusive references to compiler-proven disjoint direct fields | Allow |
| Whole object plus any field of that object, with any exclusive participant | Reject |
| Array elements with distinct constant indices | Allow |
| Array elements with dynamic indices | Allow only with a proof of disjointness; otherwise reject |
| Any reference that may escape or whose object cannot be identified conservatively | Reject |

Overlap includes identical access paths, a whole object and its subobject, and alternative accesses that may denote the same active variant object. The checker MUST be conservative when C++ evaluation order, casts, templates, or member calls obscure the access path.

**Row-7 allow-side deferral (closeout decision, 2026-12-25):** the allow side of the dynamic-indices row — accepting dynamic indices *with* a disjointness proof — is **explicitly deferred**. The Phase 1 alias checker attempts no disjointness proofs (conservative rejection only, LOOM-ALIAS-004), so no passing positive test for the allow side is authorable yet. Implementing a proof mechanism requires a specification change per Section 10; conservative rejection remains sound for v1 and is the enforced behavior until then.

Mutation is permitted only through an owned local or an exclusive borrow. Read-only sharing does not permit mutation through another path during the call.

## 6. Functions, effects, and control flow

1. Functions may use value parameters, approved reference parameters, and value returns. Multiple returns are merged into explicit output wires.
2. Purity is computed from the function body and callee summaries. Missing summaries MUST NOT be treated as proof of purity.
3. Observable I/O is available only through approved intrinsics. I/O uses an explicit linear effect token so ordering is represented in the net rather than left to thread scheduling. **Single entry-token rule (normative from 2026-12-25, closeout T-304; unevaluated-context clarification from the closeout Watchdog re-audit):** `inet::io_start()` creates the entry token of the effect chain; a function body MUST contain at most one **evaluated** `io_start()` call, and no **evaluated** `io_start()` call MAY appear inside a loop body (each iteration would create a fresh entry token). Unevaluated mentions — `noexcept` operator operands, `decltype` operands, `sizeof`/`alignof` expression arguments, and requires-expressions — create no effect token and are not counted. (`typeid` is moot: RTTI is independently banned.) Violations are diagnosed LOOM-EFF-005. The rule is enforced per function body in Phase 1; distinct functions may each create their own entry token. Dynamic single-IO-root enforcement across function calls (entry-path/call-graph analysis) is deferred to Phase 2/3 verification and MUST be treated as a mandatory check there. **Pure-function interface rule (normative from 2026-12-28, Stage B Core 1):** a function that performs no I/O directly and calls no I/O-performing function (transitive IO-effect marking over the module call graph, computed by the middle-end IO-effect analysis and recorded in NetIR as the `hasio` field) emits NO `io_in`/`io_out` interface ports in the emitted Ivy net; an I/O-bearing function carries exactly one `(io_in, io_out)` pair; the designated entry function always keeps the IO-root entry pair required by the runtime contract. Call sites mirror the callee's emitted interface shape exactly: pure non-entry callees receive value slots only, a pure designated entry called as a callee receives an isolated inert pass-through pair, and I/O-bearing callees thread the token strictly through. The serialized marking is independently re-verified from the NetIR alone (LOOM-VER-121/122; LOOM-VER-123 additionally forbids effect-token wires on Call nodes).
4. Structured `if`, `switch`, `for`, `while`, `do`, `return`, `break`, and `continue` are allowed when all values conform. Loops lower to explicit loop-carried input/output state and recursive or cyclic net structure.
5. `std::variant` access lowers to tagged case structure. `std::visit` requires supported pure callables and a consistent result type. Accessing an inactive alternative with `std::get` is outside defined Loom behavior; no exception is implied.
6. Approved `std::unique_ptr` dereference is an exclusive borrow of the pointee. Alias rules apply to the pointee and all other arguments. Allocation through approved construction lowers to net structure, not user-visible `malloc`.
7. Recursion is allowed but not guaranteed to terminate. All code lowers to interaction nets; cleanup must not change recursion, floating-point, or observable-effect semantics.
8. Conditional expressions, `if`/`else`, `switch`, `std::visit`, `&&`, and `||` preserve C++20 guarded evaluation: unselected arms and unused right-hand operands are not evaluated. Potentially divergent, trapping, or effectful computation in an untaken arm must remain guarded and must not be speculated, hoisted across the condition, or folded into eager `select`. An inactive arm containing an effect token or another non-erasable value must never be constructed or connected to an active evaluation path; it must not be created only to erase later. Section 5.8 of the architecture specification defines the lowering and verification contract.

## 7. Approved headers and intrinsics

The planned public headers have strict roles:

- `inet/core.hpp`: common approved value-type facilities and compile-time declarations.
- `inet/tree.hpp`: value-semantic tree conveniences expressed solely with approved aggregates, variants, and owned nodes.
- `inet/intrinsics.hpp`: explicit compiler operations and effectful I/O, including their ownership and ordering contracts.

No public operation is conformant until this specification records its signature, purity, ownership behavior, native C++20 reference behavior, and lowering. In particular, `@inet.erase` and `@inet.dup` are compiler-level operations, not permission for user code to duplicate linear-only values. Phase 1 MUST add the initial public API inventory and the exact Opaque-Builtin Boundary allowlist from Section 2.1 to this section before implementing those headers or checkers.

**Process note (retroactive recording, 2026-12-25):** the Phase 1 lanes implemented `include/inet/tree.hpp`, `include/inet/intrinsics.hpp`, the `core.hpp` draft, and the checkers *before* this inventory was recorded here, reversing the order this section mandates. Sections 7.1–7.2 below record that inventory retroactively for user review; the deviation is acknowledged explicitly rather than disguised, and this inventory is normative from this edit forward.

### 7.1 Initial public API inventory (Phase 1)

- **`inet/core.hpp`** (promoted from the reviewed Lane C draft, `artifacts/proposals/core-hpp-draft.hpp`): compile-time API version constants (`inet::kApiVersionMajor`, `inet::kApiVersionMinor`) and the approved scalar aliases `inet::i8/u8/i16/u16/i32/u32/f32/f64` with the Section 3.1 encoding notes. Deliberately excluded: user-callable `@inet.dup`/`@inet.erase` (compiler-level operations only), thin wrappers around `std::` facilities (OD-3), and type-classification traits (frontend's job; would expand the Section 2.1 boundary surface).
- **`inet/tree.hpp`**: `inet::Tree<T>` (value-semantic node: one `std::variant<T, inet::Branch<T>>` member), `inet::Branch<T>` (aggregate with two `std::unique_ptr<inet::Tree<T>>` children), `inet::make_leaf<T>(T value) -> Tree<T>` (pure, by-value), `inet::make_branch<T>(Tree<T>, Tree<T>) -> Tree<T>` (pure), `inet::is_leaf<T>(Tree<T>&) -> bool` (pure, exclusive borrow), `inet::depth<T>(Tree<T>&) -> std::uint32_t` (pure, recursive, exclusive borrow).
- **`inet/intrinsics.hpp`**: `inet::IoToken` (linear-only, non-erasable I/O effect token; native representation is move-only with an opaque `std::uint32_t` payload — closeout T-304, 2026-12-25 — because an empty class loses its value parameters and return type in Clang CodeGen under the Itanium ABI, which would hide the token from the IR binding contract) and the approved I/O intrinsics: `io_start() -> IoToken`, `io_print_char(IoToken, std::uint32_t) -> IoToken`, `io_print_byte(IoToken, std::uint8_t) -> IoToken`, `io_flush(IoToken) -> IoToken`, `io_read_byte(IoToken, std::uint32_t&) -> IoToken`, `io_read_char(IoToken, std::uint32_t&) -> IoToken`, `io_finish(IoToken) -> void`. Each token-passing intrinsic consumes its input token and produces its output token under the linear contract (Sections 4.2.6 and 6.3); `io_finish` consumes the token at program end.

### 7.2 Opaque-Builtin Boundary allowlist (Section 2.1, exact Phase 1 inventory)

- **Approved `std::` symbols:** `std::unique_ptr<T>` (default deleter, single supported `T`; array form, custom deleters, `get`, `release` forbidden), `std::make_unique`, `std::variant` (supported value-type alternatives only), `std::array<T, N>` (supported element type, integral-constant-expression extent), `std::move` (ownership-transfer expression, Section 4.3), `std::get` (array/variant access), `std::visit` (supported pure callables, consistent result type).
- **Approved `inet::` symbols:** the Section 7.1 inventory above.
- Each entry's type contract, ownership class, aliasing behavior, approved template arguments, copyable/linear-only/erasable classification, purity and effects, native C++20 reference behavior, and lowering contract are recorded in the frontend allowlist (`src/frontend/opaque/OpaqueAllowlist.cpp`) and validated at call sites per Section 2.1. User-supplied template arguments, fields, lambdas, callbacks, and specializations remain fully checked; invalid user arguments fail cleanly at the user source location. Non-allowlisted `std::` symbols remain rejected (LOOM-STD-001); parsing a header is not evidence of approval. **Inventory status (resolved 2026-12-25, closeout T-304):** all Section 7.1 symbols — including the `inet/core.hpp` scalar aliases and API-version constants — are recorded in `OpaqueAllowlist.cpp`; the 10× LOOM-STD-012 false positives on `core.hpp`-including translation units under `-I` (T-301a `-I`/`-isystem` diff record) are eliminated, and `-I` remains the driver default (the `-isystem` switch was evaluated and not needed; `LOOM_INET_ISYSTEM=1` remains available for A/B re-verification). The drift check (`scripts/check_inet_drift.py`) verifies both directions: hardcoded `inet::` names in `src/` against header declarations, and every top-level header declaration against allowlist coverage.
- **Opacity trust gating (normative from 2026-12-25, closeout T-304; closes the Watchdog phase-1 rule-3c finding):** opaque trust is gated on the canonical `include/inet/` path AND symbol identity — never on symbol identity alone. Declarations inside the canonical Loom public-header directory (`<LOOM_INCLUDE_DIR>/inet/`, `isInLoomPublicHeader`) are opaque header internals, pruned like system headers; their *use* is validated at the call site. A user file that declares an allowlisted `inet::` root inside `namespace inet` gains **no** opacity: every user-written declaration in `namespace std`/`inet` in a user file is diagnosed LOOM-STD-012 by the opaque lane, and the subset and effects lanes check such files fully (they prune only system headers, the canonical Loom headers, and library machinery — implicit instantiations, their members, and implicit compiler-generated declarations). Regression test: `tests/frontend_reject/opaque_user_inet_root.cpp` (an allowlisted-root redeclaration plus a banned raw pointer in the same user-file `namespace inet` fails both the namespace-violation and banned-feature checks).

## 8. Diagnostics and tooling

1. Every rejection MUST include a stable machine-readable diagnostic code, primary source location, and a concise explanation. Relevant secondary locations SHOULD identify both sides of an alias or ownership conflict.
2. Invalid input MUST NOT crash the compiler, emit partial output presented as successful, or produce only a generic LLVM failure.
3. The Phase 1 diagnostic catalog MUST be appended here and used by `tests/frontend_reject/`.
4. Valid programs SHOULD produce no Loom diagnostic. Standard Clang warnings remain distinct from subset errors.
5. A generated compilation database must allow `clangd` to parse valid sources and public headers as C++20. Lack of custom Loom diagnostics inside `clangd` must be documented rather than represented as full custom integration.

### 8.3 Phase 1 diagnostic catalog (normative from 2026-12-25)

**Format.** `LOOM-<CAT>-NNN`, emitted with the code in fixed position as `[LOOM-<CAT>-NNN]`. Categories: `TYPE` (subset type/operation rules), `REF` (reference rules), `OWN` (ownership), `ALIAS` (call-site alias rules), `EFF` (effects), `STD` (opaque-boundary / standard-library boundary), `CTRL` (control flow), `SCALAR` (scalar widths).

**Primary/secondary location rules.** Every rejection carries a primary source location (Section 8.1); a diagnostic emitted without one is a compiler bug and does not satisfy Section 8.1. Pinning per family: statement-level rejections pin the **first token of the enclosing statement** (e.g. LOOM-STD-001); participant-pair rejections (ALIAS, OWN) pin the **first participant**, with the other participant as a secondary note; escape rejections (LOOM-REF-007) pin the **escaping entity** — for a by-reference lambda capture, the captured id-expression. Normative pin for `tests/frontend_reject/escaping_reference_capture.cpp`: `LOOM-REF-007` primary **10:12** (the captured `r` in `[&r]`); this resolves the previously provisional 10:10 expectation and the test's manifest status moves from `provisional` to `proposed`. Listed secondary locations MUST be present (error or note, same code family).

**Codes and emitting lane** (executed 2026-12-25; evidence `artifacts/phase-1/T-205-verify/FINAL-CORPUS-REPORT.md`):

| Lane | Codes |
|---|---|
| `subset` | LOOM-TYPE-001 raw pointers (incl. member pointers, address-of, this-captures) · 002 pointer arithmetic · 003 `nullptr` value · 004 `void*` · 005 `reinterpret_cast` · 006 `const_cast` · 007 allocation functions · 008 unions · 009 (ext) C-style arrays · 016 (ext) `new` · 017 (ext) `delete` · 020 mutable globals · 021 `static` locals · 022 mutable static members · 023 `thread_local` · 024 volatile · 025 atomics · 026 inline assembly · 030 virtual functions · 031 virtual inheritance · 032 RTTI (`typeid`/`dynamic_cast`) · 033 exceptions · 034 user destructors · 035–038 user copy/move constructors and assignments · LOOM-REF-001 reference fields · 003 reference returns · 004 rvalue-ref parameters · LOOM-CTRL-001 `goto` · 002 (ext) structured bindings · LOOM-STD-002 `std::tuple`/`std::pair` · LOOM-SCALAR-001 unsupported scalar width · LOOM-EFF-001 effect token in aggregate |
| `opaque` | LOOM-STD-001 non-allowlisted symbol · 003 unapproved smart pointer · 004 (ext) banned operation of an allowlisted symbol · 005 (ext) `std::get` target not array/variant · 006 (ext) `std::visit` argument not a variant · 010 invalid boundary argument (template-argument contract) · 011 invalid boundary callable (impure visitor) · 012 user declaration in an opaque namespace · LOOM-TYPE-010 `unique_ptr` custom deleter · 011 array form · 012 `get` · 013 `release` · 014 variant forbidden alternative · 015 unsupported pointee · LOOM-REF-002 reference-semantics container element |
| `effects` | LOOM-EFF-002 token used outside its intrinsic contract · 003 unapproved external call (driver flag `RejectUnapprovedExternalCalls`; **default ON** in the consolidated driver since T-302, 2026-12-25 — `LOOM_EFF003=0` restores the opt-in default; corpus-verified clean) · 004 (ext) analysis did not converge · 005 multiple/loop `io_start()` entry tokens (single entry-token rule, §6.3 item 3; implemented T-304, 2026-12-25) |
| `ownership` | LOOM-OWN-001 multiple uses of a linear-only value · 003 zero-use non-erasable value · 005 use-after-move · 006 exclusive-ref output undefined · 007 copy of a linear-only type (natively pre-empted under the mandated flags) · 008 (ext) ownership dataflow did not converge |
| `alias` | LOOM-ALIAS-001 exclusive/exclusive overlap · 002 exclusive/read-only overlap · 003 whole object plus subobject · 004 dynamic indices without disjointness proof · 005 variant-alternative overlap · 006 unidentifiable object · LOOM-REF-005 read-only reference to linear-only type · 006 const member function on linear-only class · 007 reference parameter escape (return, field/global store, by-reference capture) |
| `metadata` | emits no diagnostic codes (side-table builder) |

**Extension codes.** Codes marked `(ext)` originate as lane extensions beyond the original test-author catalog; they are recorded here as canonical and MUST NOT be renumbered. New codes require a specification change per Section 10.

**Reserved / assigned-pending.** LOOM-OWN-002 and LOOM-OWN-004 are reserved (effect-token scenarios; unassigned after the fix-attempt-2 catalog decision). LOOM-TYPE-050 (aggregate bit-field layout dependence, Section 3.1) is **implemented** (subset lane, conservative rejection of all bit-fields, T-302 2026-12-25; general layout-dependence analysis deferred).

## 9. Source-to-net semantic contract

| C++20 construct | Required initial lowering |
|---|---|
| By-value movement / `std::move` | Transfer the unique wire; no duplication |
| Zero remaining uses of an erasable value | Explicit `@inet.erase` (`ε`) or type-specific recursive erasure |
| Multiple uses of a copyable net value | Explicit balanced `@inet.dup` (`δ`) tree after copy semantics are made explicit |
| Multiple uses of a linear-only value | Diagnostic; never implicit duplication |
| Exclusive `T&` | `(in, out)` value wires with exactly one output on each return path |
| `const T&` | Read-only input borrow of copyable `T`; Section 4.2 duplication preserves caller ownership, and no output wire is added |
| Scope exit for approved owned types | Type-directed erasure/destruction |
| `std::variant` | Tagged constructor and case interaction structure; `std::visit` evaluates only the active alternative's callable |
| `std::unique_ptr<T>` | Unique owned net node; move transfers it and destruction erases it |
| Structured control flow | Explicit guarded branch selection, non-evaluation of untaken arms, no construction of inactive non-erasable content, and path-correct ownership |
| All code regions | Net lowering only — pure interaction nets (PD-1); no native-code regions exist (see the PD-1 amendment note in §1) |

The architecture specification defines the verification of these contracts. A successful C++ parse alone is never evidence of conformance.

## 10. Extensions

A language extension requires a change to this specification that defines its type rules, ownership and copy behavior, alias interactions, effect behavior, diagnostic behavior, lowering contract, and tests. Roadmap presence alone does not make a deferred feature accepted.

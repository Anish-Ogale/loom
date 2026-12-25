# Loom Language Specification

**Baseline:** 0.1 (planning)  
**Scope:** the initial value-semantic, alias-free C++20 subset  
**Status:** normative planning contract; no implementation exists yet

## 1. Conformance and terminology

The keywords **MUST**, **MUST NOT**, **SHALL**, **SHOULD**, and **MAY** describe requirements for compilers and programs claiming conformance to this baseline. “Initial” means Phases 1–4; “deferred” means a feature requires a specification change and a roadmap entry before implementation.

- A **value** is an owned scalar, aggregate, tagged alternative, owned tree node, or explicit effect token.
- A **net-resident value** is represented by interaction-net structure. A **native-internal value** is ordinary LLVM SSA wholly inside an outlined native region.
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
5. The compiler may assume that defined native C++20 executions do not invoke undefined behavior. It MUST NOT enable fast-math or otherwise strengthen floating-point assumptions without a specification change.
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
| Scalars | `bool`, `char`, fixed-width signed and unsigned integers, and IEEE floating-point types, but only in widths and encodings supported by the pinned Clang/IVM combination. Phase 0 records that mapping; unsupported widths are rejected. Conversions follow C++20 and must have a defined Ivy lowering. |
| Enumerations | Scoped and unscoped enums with fixed, representable underlying values; no reflective or RTTI use. |
| Aggregates | Structs and classes whose fields are supported value types. No reference fields, mutable static fields, bit-field layout dependence, or uninitialized padding may affect semantics. |
| Fixed arrays | `std::array` of a supported type. Bounds and indexing follow C++20; invalid access is outside defined Loom behavior. |
| Tagged unions | `std::variant` whose alternatives are supported value types. Reference, pointer, and unsupported alternatives are forbidden. |
| Owned nodes | `std::unique_ptr<T>` with the default deleter for a single supported `T`; approved construction, move, reset, destruction, and exclusive dereference only. |
| Effect tokens | Only tokens declared by approved `inet/intrinsics.hpp` operations. They are linear-only and cannot be stored in general aggregates. |

Recursive trees MUST be expressible from aggregates, `std::variant`, and `std::unique_ptr`. `inet/tree.hpp` may provide conveniences only when those conveniences preserve these rules and have native C++20 reference behavior.

### 3.2 Deferred or forbidden types and operations

The following are rejected in the initial subset:

- Raw pointer types, pointer arithmetic, `nullptr` as a user value, `void*`, `reinterpret_cast`, `const_cast`, `malloc`, `calloc`, `realloc`, and `free`. Typed internal FFI wrappers are exempt only inside `src/runtime_ffi/` and are not source-level capabilities.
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
- A `const T&` parameter is a read-only input borrow for the duration of the call. In the initial subset, `T` MUST be copyable. The caller retains ownership through explicit type-directed duplication under Section 4.2. At approved native-candidate boundaries only, Architecture Section 5.4 requires field-sensitive scalarization when applicable rather than automatic whole-struct materialization; ordinary net borrows follow Section 4.2. The callee consumes or erases its independent input and has no output wire. Read-only references to linear-only types and zero-copy borrow lowering are deferred.
- Reference parameters may not escape through returns, fields, captures, globals, or native calls.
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

Mutation is permitted only through an owned local or an exclusive borrow. Read-only sharing does not permit mutation through another path during the call.

## 6. Functions, effects, and control flow

1. Functions may use value parameters, approved reference parameters, and value returns. Multiple returns are merged into explicit output wires.
2. Purity is computed from the function body and callee summaries. Missing summaries MUST NOT be treated as proof of purity.
3. Observable I/O is available only through approved intrinsics. I/O uses an explicit linear effect token so ordering is represented in the net rather than left to thread scheduling.
4. Structured `if`, `switch`, `for`, `while`, `do`, `return`, `break`, and `continue` are allowed when all values conform. Loops lower to explicit loop-carried input/output state and recursive or cyclic net structure.
5. `std::variant` access lowers to tagged case structure. `std::visit` requires supported pure callables and a consistent result type. Accessing an inactive alternative with `std::get` is outside defined Loom behavior; no exception is implied.
6. Approved `std::unique_ptr` dereference is an exclusive borrow of the pointee. Alias rules apply to the pointee and all other arguments. Allocation through approved construction lowers to net structure, not user-visible `malloc`.
7. Recursion is allowed but not guaranteed to terminate. Native outlining must not change recursion, floating-point, or observable-effect semantics.
8. Conditional expressions, `if`/`else`, `switch`, `std::visit`, `&&`, and `||` preserve C++20 guarded evaluation: unselected arms and unused right-hand operands are not evaluated. Potentially divergent, trapping, or effectful computation in an untaken arm must remain guarded and must not be speculated, hoisted across the condition, or folded into eager `select`. An inactive arm containing an effect token or another non-erasable value must never be constructed or connected to an active evaluation path; it must not be created only to erase later. Section 5.8 of the architecture specification defines the lowering and verification contract.

## 7. Approved headers and intrinsics

The planned public headers have strict roles:

- `inet/core.hpp`: common approved value-type facilities and compile-time declarations.
- `inet/tree.hpp`: value-semantic tree conveniences expressed solely with approved aggregates, variants, and owned nodes.
- `inet/intrinsics.hpp`: explicit compiler operations and effectful I/O, including their ownership and ordering contracts.

No public operation is conformant until this specification records its signature, purity, ownership behavior, native C++20 reference behavior, and lowering. In particular, `@inet.erase` and `@inet.dup` are compiler-level operations, not permission for user code to duplicate linear-only values. Phase 1 MUST add the initial public API inventory and the exact Opaque-Builtin Boundary allowlist from Section 2.1 to this section before implementing those headers or checkers.

## 8. Diagnostics and tooling

1. Every rejection MUST include a stable machine-readable diagnostic code, primary source location, and a concise explanation. Relevant secondary locations SHOULD identify both sides of an alias or ownership conflict.
2. Invalid input MUST NOT crash the compiler, emit partial output presented as successful, or produce only a generic LLVM failure.
3. The Phase 1 diagnostic catalog MUST be appended here and used by `tests/frontend_reject/`.
4. Valid programs SHOULD produce no Loom diagnostic. Standard Clang warnings remain distinct from subset errors.
5. A generated compilation database must allow `clangd` to parse valid sources and public headers as C++20. Lack of custom Loom diagnostics inside `clangd` must be documented rather than represented as full custom integration.

## 9. Source-to-net semantic contract

| C++20 construct | Required initial lowering |
|---|---|
| By-value movement / `std::move` | Transfer the unique wire; no duplication |
| Zero remaining uses of an erasable value | Explicit `@inet.erase` (`ε`) or type-specific recursive erasure |
| Multiple uses of a copyable net value | Explicit balanced `@inet.dup` (`δ`) tree after copy semantics are made explicit |
| Multiple uses of a linear-only value | Diagnostic; never implicit duplication |
| Exclusive `T&` | `(in, out)` value wires with exactly one output on each return path |
| `const T&` | Read-only input borrow of copyable `T`; Section 4.2 duplication preserves caller ownership, with mandatory field-sensitive scalarization at approved native boundaries when applicable, and no output wire is added |
| Scope exit for approved owned types | Type-directed erasure/destruction |
| `std::variant` | Tagged constructor and case interaction structure; `std::visit` evaluates only the active alternative's callable |
| `std::unique_ptr<T>` | Unique owned net node; move transfers it and destruction erases it |
| Structured control flow | Explicit guarded branch selection, non-evaluation of untaken arms, no construction of inactive non-erasable content, and path-correct ownership |
| Eligible pure scalar region | Native extrinsic with explicit linear inputs/outputs; otherwise net lowering |

The architecture specification defines the verification of these contracts. A successful C++ parse alone is never evidence of conformance.

## 10. Extensions

A language extension requires a change to this specification that defines its type rules, ownership and copy behavior, alias interactions, effect behavior, diagnostic behavior, lowering contract, and tests. Roadmap presence alone does not make a deferred feature accepted.

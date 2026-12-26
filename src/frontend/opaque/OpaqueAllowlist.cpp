// Loom Phase 1 — Lane A (T-201): Opaque-Builtin Boundary allowlist
// implementation and Phase 1 default inventory. Fix attempt 1 (2026-12-25).
// See OpaqueAllowlist.h.

#include "OpaqueAllowlist.h"

#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>

using namespace clang;

namespace loom {
namespace frontend {
namespace opaque {

// ---------------------------------------------------------------------------
// Opaque-root extraction helpers
//
// isInStdNamespace / isInInetNamespace / isImplicitOpaqueInstantiation /
// isInImplicitOpaqueInstantiation are NOT defined here anymore: the single
// shared implementations live in ../LoomNamespaceUtils.h (consolidated
// ticket T-301a ODR dedup; isImplicitOpaqueInstantiation hoisted there in
// closeout T-304 so the subset/effects lanes share the same
// library-internal pruning). opaqueRootName below is opaque-lane-specific
// (std AND inet roots) and remains here.
// ---------------------------------------------------------------------------

std::string opaqueRootName(const NamedDecl *D) {
  if (!D)
    return "";
  // Walk up the declaration-context chain. The entity directly below the
  // opaque namespace (std or inet) is the last non-inline namespace or
  // record seen before reaching it; inline namespaces (libc++ std::__1,
  // libstdc++ std::__cxx11) are skipped so both standard libraries resolve
  // to the same logical root name.
  const NamedDecl *Child = nullptr;
  llvm::StringRef Ns;
  for (const DeclContext *DC = D->getDeclContext(); DC; DC = DC->getParent()) {
    if (DC->isTranslationUnit())
      break;
    if (const auto *ND = dyn_cast<NamespaceDecl>(DC)) {
      if (ND->getName() == "std" || ND->getName() == "inet") {
        Ns = ND->getName();
        if (Child)
          return (Ns + "::" + Child->getName()).str();
        return (Ns + "::" + D->getName()).str();
      }
      if (!ND->isInlineNamespace())
        Child = ND;
    } else if (const auto *RD = dyn_cast<RecordDecl>(DC)) {
      if (const auto *Spec = dyn_cast<ClassTemplateSpecializationDecl>(RD))
        Child = Spec->getSpecializedTemplate();
      else
        Child = RD;
    }
    // Function DeclContexts are intentionally skipped: for member functions
    // the enclosing record is the opaque-namespace child; for namespace-scope
    // functions the function itself is the child (D->getName() fallback).
  }
  return "";
}

// ---------------------------------------------------------------------------
// Operation resolution
// ---------------------------------------------------------------------------

std::optional<OperationMatch>
OpaqueAllowlist::matchOperation(const FunctionDecl *Callee) const {
  if (!Callee)
    return std::nullopt;
  std::string Root = opaqueRootName(Callee);
  if (Root.empty())
    return std::nullopt;
  const AllowlistEntry *Entry = findRoot(Root);
  if (!Entry)
    return std::nullopt;

  OperationMatch M;
  M.Entry = Entry;
  if (const auto *CD = dyn_cast<CXXConstructorDecl>(Callee)) {
    M.Operation = CD->isMoveConstructor() ? "move-ctor" : "ctor";
  } else if (isa<CXXDestructorDecl>(Callee)) {
    M.Operation = "dtor";
  } else if (const auto *MD = dyn_cast<CXXMethodDecl>(Callee)) {
    if (MD->isMoveAssignmentOperator())
      M.Operation = "move-assign";
    else if (MD->isCopyAssignmentOperator())
      M.Operation = "copy-assign";
    else
      M.Operation = MD->getNameAsString();
  } else {
    // Namespace-scope function: the symbol itself is the operation.
    M.Operation = "*";
  }
  for (const std::string &Op : Entry->ApprovedOperations)
    if (Op == M.Operation) {
      M.OperationApproved = true;
      break;
    }
  return M;
}

// ---------------------------------------------------------------------------
// Effect-summary provider adapter (fix attempt 1: connects the
// ExternalSummaryProvider seam in ../effects/ to this allowlist's purity
// metadata).
// ---------------------------------------------------------------------------

std::function<std::optional<effects::EffectSummary>(const FunctionDecl *)>
makeEffectSummaryProvider(const OpaqueAllowlist &Allowlist) {
  return [&Allowlist](const FunctionDecl *Callee)
             -> std::optional<effects::EffectSummary> {
    std::optional<OperationMatch> M = Allowlist.matchOperation(Callee);
    if (!M || !M->OperationApproved)
      return std::nullopt;
    switch (M->Entry->Purity) {
    case BoundaryPurity::Pure:
      return effects::EffectSummary::Pure;
    case BoundaryPurity::ReadOnly:
      return effects::EffectSummary::ReadOnly;
    case BoundaryPurity::Effectful:
      return effects::EffectSummary::Effectful;
    }
    return std::nullopt;
  };
}

// ---------------------------------------------------------------------------
// Phase 1 default inventory (spec §2.1, §3.1, §4.3, §6.3, §6.5, §6.6, §9;
// architecture §4.3; user decision 2026-12-25 approving std::make_unique).
// Deliberately narrow: iterators (begin/end expose raw pointers), std::swap,
// std::forward, std::default_delete as a standalone symbol, inet::detail::*
// and every other std::/inet:: facility are NOT on the list and are therefore
// rejected. Extensions require the consolidated spec §7 inventory ticket.
// ---------------------------------------------------------------------------

OpaqueAllowlist::OpaqueAllowlist() {
  {
    AllowlistEntry E;
    E.RootName = "std::unique_ptr";
    E.Kind = "class-template";
    E.TypeContract =
        "std::unique_ptr<T> with the default deleter for a single supported "
        "T; approved construction (including std::make_unique), move, reset, "
        "destruction and exclusive dereference only (spec §3.1)";
    E.Ownership = OwnershipClass::OwnedNode;
    E.AliasingBehavior =
        "Exclusive dereference borrow of the pointee; no shared ownership "
        "and no escaping pointers (spec §5, §6.6)";
    E.ApprovedTemplateArguments =
        "Exactly one type argument T (supported value type, recursively "
        "checked); an optional second argument only if it is "
        "std::default_delete<T> for the same T; the array form T[] is "
        "forbidden (spec §3.2)";
    E.CopyLinear = CopyLinearClass::LinearOnly;
    E.Erasability = ErasabilityClass::Erasable; // through approved destruction
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native C++20 std::unique_ptr semantics with the default deleter";
    E.LoweringContract =
        "Unique owned net node; move transfers the wire without a δ node; "
        "scope-exit destruction erases the node (spec §4.3, §9)";
    E.ApprovedOperations = {"ctor", "move-ctor", "move-assign", "dtor",
                            "reset", "operator*", "operator->"};
    Entries.push_back(std::move(E));
  }
  {
    // APPROVED construction path (user decision 2026-12-25; review
    // finding 3): std::make_unique<T>(args...) for a single supported T.
    AllowlistEntry E;
    E.RootName = "std::make_unique";
    E.Kind = "function-template";
    E.TypeContract =
        "std::make_unique<T>(args...) — the approved std::unique_ptr "
        "construction path (user decision 2026-12-25; spec §3.1 'approved "
        "construction', §6.6)";
    E.Ownership = OwnershipClass::OwnedNode;
    E.AliasingBehavior =
        "Produces a unique owned node; no aliasing (spec §4.1, §6.6)";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked at "
        "the call site); the array form make_unique<T[]> is forbidden";
    E.CopyLinear = CopyLinearClass::LinearOnly;
    E.Erasability = ErasabilityClass::Erasable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native C++20 std::make_unique semantics (single-object form)";
    E.LoweringContract =
        "Allocation lowers to net structure, not user-visible malloc; the "
        "result is a unique owned net node (spec §6.6, §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "std::variant";
    E.Kind = "class-template";
    E.TypeContract =
        "std::variant whose alternatives are supported value types; "
        "reference, pointer and unsupported alternatives are forbidden "
        "(spec §3.1)";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior =
        "Tagged value; std::get / std::visit access the active alternative "
        "only, under the alias rules of spec §5.2 (spec §6.5)";
    E.ApprovedTemplateArguments =
        "Every alternative a supported value type, recursively checked "
        "(spec §2.1, §3.1)";
    E.CopyLinear = CopyLinearClass::Conditional; // iff all alternatives copyable
    E.Erasability = ErasabilityClass::Conditional;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native C++20 std::variant semantics";
    E.LoweringContract =
        "Tagged constructor and case interaction structure; std::visit "
        "evaluates only the active alternative's callable (spec §9)";
    E.ApprovedOperations = {"ctor", "move-ctor", "move-assign", "copy-assign",
                            "dtor", "operator="};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "std::array";
    E.Kind = "class-template";
    E.TypeContract =
        "std::array<T, N> of a supported element type T with constant "
        "extent N (spec §3.1)";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior =
        "Value aggregate; element access under the alias rules of spec §5.2";
    E.ApprovedTemplateArguments =
        "Element type a supported value type (recursively checked); extent "
        "an integral constant expression (spec §2.1, §3.1)";
    E.CopyLinear = CopyLinearClass::Conditional; // iff element type copyable
    E.Erasability = ErasabilityClass::Conditional;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native C++20 std::array semantics";
    E.LoweringContract =
        "Fixed-array net structure with explicit bounds (spec §3.1, §9)";
    // begin()/end() are deliberately NOT approved: libstdc++/libc++ "
    // iterators expose raw pointers at the boundary. Deferred to the
    // consolidated spec §7 inventory ticket.
    E.ApprovedOperations = {"ctor", "move-ctor", "move-assign", "copy-assign",
                            "dtor", "operator[]", "size"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "std::move";
    E.Kind = "function-template";
    E.TypeContract =
        "std::move<T>(T&&) ownership-transfer expression (spec §4.3)";
    E.Ownership = OwnershipClass::NotApplicable;
    E.AliasingBehavior = "Transfers the unique wire; no duplication";
    E.ApprovedTemplateArguments = "Deduced from the argument";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native C++20 std::move";
    E.LoweringContract = "Wire transfer without a δ node (spec §4.3, §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "std::get";
    E.Kind = "function-template";
    E.TypeContract =
        "std::get<I>(std::array<T, N>&) and std::get<I or T>(std::variant<...>&) "
        "element / alternative access (spec §6.5)";
    E.Ownership = OwnershipClass::ExclusiveBorrow;
    E.AliasingBehavior =
        "Exclusive borrow of the accessed element or alternative; the alias "
        "rules of spec §5.2 apply to the object argument";
    E.ApprovedTemplateArguments =
        "Index or alternative type as written; the object argument must be "
        "an allowlisted std::array or std::variant";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native C++20 std::get; accessing an inactive alternative is outside "
        "defined Loom behavior and implies no exception (spec §6.5)";
    E.LoweringContract = "Tagged case structure access (spec §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "std::visit";
    E.Kind = "function-template";
    E.TypeContract =
        "std::visit(visitor, variant...) applying the visitor to the active "
        "alternative (spec §6.5)";
    E.Ownership = OwnershipClass::NotApplicable;
    E.AliasingBehavior =
        "Visitor callables receive borrows of the active alternative under "
        "the alias rules of spec §5.2";
    E.ApprovedTemplateArguments =
        "The visitor must be a supported pure callable; every variant "
        "argument must be an allowlisted std::variant (spec §6.5)";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure; // when the callable is pure
    E.NativeReferenceBehavior =
        "Native C++20 std::visit; only the active alternative's callable is "
        "evaluated";
    E.LoweringContract =
        "Only the active alternative's callable receives an active "
        "evaluation path; inactive arms are never constructed on an active "
        "path (architecture §5.8, spec §6.8)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }

  // --- Loom public-header symbols (namespace inet) — fix attempt 1,
  // review finding 7; core.hpp symbols added in closeout T-304
  // (2026-12-25). Inventory transcribed from Lane C's delivered
  // include/inet/core.hpp, intrinsics.hpp and tree.hpp header blocks and
  // spec §7.1. Under -I the core.hpp symbols previously false-fired
  // 10× LOOM-STD-012 on core.hpp-including TUs because they had no
  // inventory entries (artifacts/phase-1/T-301a/ISYSTEM-DIFF.md); with
  // these entries plus the canonical-path opacity gate
  // (isInLoomPublicHeader, T-304) the false positives are eliminated
  // without switching to -isystem.

  // inet/core.hpp: compile-time API version constants (spec §7.1).
  for (const char *Root : {"inet::kApiVersionMajor", "inet::kApiVersionMinor"}) {
    AllowlistEntry E;
    E.RootName = Root;
    E.Kind = "constant";
    E.TypeContract =
        "inet::kApiVersionMajor/Minor — inline constexpr unsigned, the "
        "compile-time API version of the approved Loom public surface "
        "(include/inet/core.hpp; spec §7.1)";
    E.Ownership = OwnershipClass::NotApplicable;
    E.AliasingBehavior = "Compile-time constant; no ownership or aliasing";
    E.ApprovedTemplateArguments = "None (non-template constant)";
    E.CopyLinear = CopyLinearClass::Copyable;
    E.Erasability = ErasabilityClass::Erasable; // unsigned scalar constant
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native C++20 constexpr unsigned constant";
    E.LoweringContract =
        "Compile-time constant; no net structure at run time (spec §9)";
    E.ApprovedOperations = {};
    Entries.push_back(std::move(E));
  }

  // inet/core.hpp: approved scalar aliases (spec §3.1, §7.1; accepted
  // Phase 0 record docs/evidence/phase-0/scalar-mapping.md §2).
  for (const char *Root : {"inet::i8", "inet::u8", "inet::i16", "inet::u16",
                           "inet::i32", "inet::u32", "inet::f32",
                           "inet::f64"}) {
    AllowlistEntry E;
    E.RootName = Root;
    E.Kind = "alias";
    E.TypeContract =
        "inet:: scalar alias (i8/u8/i16/u16/i32/u32/f32/f64) for the "
        "corresponding approved fixed-width type (include/inet/core.hpp; "
        "spec §3.1, §7.1; scalar-mapping §2)";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior = "Value scalar; no aliasing (spec §5)";
    E.ApprovedTemplateArguments = "None (non-template alias)";
    E.CopyLinear = CopyLinearClass::Copyable;
    E.Erasability = ErasabilityClass::Erasable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native C++20 fixed-width scalar semantics with the approved n32 "
        "widening/masking rules (f64: copyable-via-primitive, "
        "vi:f64:fork/vi:f64:drop)";
    E.LoweringContract =
        "Approved scalar encoding per spec §3.1 and scalar-mapping §2-4 "
        "(ivm:n32 / ivm:f32 / boxed f64)";
    E.ApprovedOperations = {};
    Entries.push_back(std::move(E));
  }

  {
    AllowlistEntry E;
    E.RootName = "inet::IoToken";
    E.Kind = "class";
    E.TypeContract =
        "inet::IoToken — the linear-only I/O effect token "
        "(include/inet/intrinsics.hpp:73; spec §3.1 'Effect tokens')";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Linear-only: exactly one owner at all times; cannot be stored in "
        "general aggregates, copied, or erased (spec §3.1, §4.2.6)";
    E.ApprovedTemplateArguments = "None (non-template class)";
    E.CopyLinear = CopyLinearClass::LinearOnly;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Pure; // the type itself performs no effect
    E.NativeReferenceBehavior =
        "Move-only native type with an opaque std::uint32_t payload "
        "(closeout T-304: an empty class loses its value parameters and "
        "return type in Clang CodeGen — Itanium ABI drops empty-class "
        "parameters; the payload keeps the token visible in IR signatures); "
        "deleted copy operations express 'no duplication operation'";
    E.LoweringContract =
        "The pinned IVM IO value; ordering is represented by the token "
        "chain in the net (spec §6.3)";
    E.ApprovedOperations = {"move-ctor", "move-assign", "dtor"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_start";
    E.Kind = "function";
    E.TypeContract = "inet::io_start() -> inet::IoToken — creates the entry "
                     "token (call exactly once at program entry)";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior = "Creates the first token of the effect chain";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Native no-op returning a default IoToken";
    E.LoweringContract =
        "The IO value the pinned IVM boots ::main with (spec §6.3)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_print_char";
    E.Kind = "function";
    E.TypeContract =
        "inet::io_print_char(inet::IoToken, std::uint32_t) -> inet::IoToken";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Consumes the input token, produces the next token (linear chain)";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Host stdio putchar equivalent (differential "
                                "reference behavior)";
    E.LoweringContract = "Pinned IVM built-in root:io:print_char (IO, u32) -> IO";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_print_byte";
    E.Kind = "function";
    E.TypeContract =
        "inet::io_print_byte(inet::IoToken, std::uint8_t) -> inet::IoToken";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Consumes the input token, produces the next token (linear chain)";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Host stdio fputc equivalent";
    E.LoweringContract = "Pinned IVM built-in root:io:print_byte (IO, u32) -> IO";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_flush";
    E.Kind = "function";
    E.TypeContract = "inet::io_flush(inet::IoToken) -> inet::IoToken";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Consumes the input token, produces the next token (linear chain)";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Host stdio fflush equivalent";
    E.LoweringContract = "Pinned IVM built-in root:io:flush IO -> IO";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_read_byte";
    E.Kind = "function";
    E.TypeContract =
        "inet::io_read_byte(inet::IoToken, std::uint32_t&) -> inet::IoToken "
        "(exclusive-reference out-parameter; EOF = 0xFFFFFFFF)";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Consumes the input token, produces the next token; the read value "
        "returns through an exclusive (in, out) wire pair (spec §5.1)";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Host stdio fgetc equivalent";
    E.LoweringContract = "Pinned IVM built-in root:io:read_byte IO -> (u32, IO)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_read_char";
    E.Kind = "function";
    E.TypeContract =
        "inet::io_read_char(inet::IoToken, std::uint32_t&) -> inet::IoToken "
        "(exclusive-reference out-parameter; EOF = 0xFFFFFFFF, malformed "
        "UTF-8 = 0xFFFD)";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior =
        "Consumes the input token, produces the next token; the read value "
        "returns through an exclusive (in, out) wire pair (spec §5.1)";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Host UTF-8 decoding stdio equivalent";
    E.LoweringContract = "Pinned IVM built-in root:io:read_char IO -> (u32, IO)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::io_finish";
    E.Kind = "function";
    E.TypeContract =
        "inet::io_finish(inet::IoToken) -> void — approved program-end "
        "consumer of the final token (never ε-erasure)";
    E.Ownership = OwnershipClass::EffectToken;
    E.AliasingBehavior = "Consumes the final token of the effect chain";
    E.ApprovedTemplateArguments = "None";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NonErasable;
    E.Purity = BoundaryPurity::Effectful;
    E.NativeReferenceBehavior = "Native no-op consuming the token";
    E.LoweringContract =
        "Emitter-defined end contract; the token is consumed, never "
        "connected to ε (spec §4.2.6)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::Tree";
    E.Kind = "class-template";
    E.TypeContract =
        "inet::Tree<T> — value-semantic tree node: one member "
        "std::variant<T, inet::Branch<T>> (include/inet/tree.hpp)";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior =
        "Linear-only for every T (Branch holds std::unique_ptr members); "
        "queries take an exclusive Tree<T>& borrow (spec §5.1)";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::LinearOnly;
    E.Erasability = ErasabilityClass::Erasable; // recursive approved erasure
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Ordinary aggregate / std::variant / std::unique_ptr semantics";
    E.LoweringContract =
        "Aggregate + tagged variant + owned nodes; recursive erasure at "
        "scope exit (spec §3.1, §4.4, §9)";
    E.ApprovedOperations = {"ctor", "move-ctor", "move-assign", "dtor"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::Branch";
    E.Kind = "class-template";
    E.TypeContract =
        "inet::Branch<T> — aggregate with two std::unique_ptr<inet::Tree<T>> "
        "members left/right (include/inet/tree.hpp)";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior = "Owns its two children through approved owned nodes";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::LinearOnly;
    E.Erasability = ErasabilityClass::Erasable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Ordinary aggregate semantics";
    E.LoweringContract =
        "Aggregate of two owned nodes; recursive erasure (spec §4.4, §9)";
    E.ApprovedOperations = {"ctor", "move-ctor", "move-assign", "dtor"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::make_leaf";
    E.Kind = "function-template";
    E.TypeContract =
        "inet::make_leaf<T>(T value) -> inet::Tree<T> — pure; by-value "
        "parameter consumes the caller's value";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior = "Ownership of the leaf value moves into the tree";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native aggregate construction";
    E.LoweringContract = "Tagged constructor net structure (spec §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::make_branch";
    E.Kind = "function-template";
    E.TypeContract =
        "inet::make_branch<T>(inet::Tree<T>, inet::Tree<T>) -> inet::Tree<T> "
        "— pure; by-value parameters consume the caller's subtrees";
    E.Ownership = OwnershipClass::Value;
    E.AliasingBehavior =
        "Ownership of both subtrees moves into the returned tree";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native construction via std::make_unique (approved path)";
    E.LoweringContract =
        "Owned-node construction lowers to net structure (spec §6.6, §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::is_leaf";
    E.Kind = "function-template";
    E.TypeContract =
        "inet::is_leaf<T>(inet::Tree<T>&) -> bool — pure; EXCLUSIVE borrow "
        "(in, out) wire pair (spec §5.1)";
    E.Ownership = OwnershipClass::ExclusiveBorrow;
    E.AliasingBehavior =
        "Exclusive borrow of the tree; alias rules of spec §5.2 apply";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior = "Native variant index query";
    E.LoweringContract = "Tagged case query on the active alternative (spec §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
  {
    AllowlistEntry E;
    E.RootName = "inet::depth";
    E.Kind = "function-template";
    E.TypeContract =
        "inet::depth<T>(inet::Tree<T>&) -> std::uint32_t — pure, recursive; "
        "EXCLUSIVE borrow (spec §5.1)";
    E.Ownership = OwnershipClass::ExclusiveBorrow;
    E.AliasingBehavior =
        "Exclusive borrow of the tree and, through approved unique_ptr "
        "dereference, of each child (spec §6.6)";
    E.ApprovedTemplateArguments =
        "One type argument T (supported value type, recursively checked)";
    E.CopyLinear = CopyLinearClass::NotApplicable;
    E.Erasability = ErasabilityClass::NotApplicable;
    E.Purity = BoundaryPurity::Pure;
    E.NativeReferenceBehavior =
        "Native recursive std::visit over the active alternative";
    E.LoweringContract =
        "Recursive net structure; std::visit evaluates only the active "
        "alternative's callable (spec §6.5, §9)";
    E.ApprovedOperations = {"*"};
    Entries.push_back(std::move(E));
  }
}

} // namespace opaque
} // namespace frontend
} // namespace loom

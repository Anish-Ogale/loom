//===- SideTable.h - Loom frontend metadata side table ---------*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203). Frontend output side table required by
// docs/01_ARCHITECTURE.md section 4.2:
//
//   "The frontend output consists of Clang's valid AST/IR plus a side table
//    containing source locations, original reference interfaces, type classes,
//    and effect summaries. ... The original T& interface must be recorded even
//    if -O3 later removes the reference through inlining or scalar
//    replacement."
//
// This header is deliberately pure C++20 (no Clang/LLVM includes) so that
// Phase 2 middle-end passes (RefToWirePair, LinearizeSSA) can read the table
// without depending on Clang AST headers, and so the serialization round-trip
// is unit-testable on its own.
//
// See README.md in this directory for the format specification and the
// Phase 2 consumption contract.
//
// PD-1 note: pure interaction nets only. Nothing here relates to native-code
// regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_METADATA_SIDETABLE_H
#define LOOM_FRONTEND_METADATA_SIDETABLE_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace loom::metadata {

/// Coarse Loom type categories (spec section 3.1). The vocabulary mirrors
/// Lane B's reference classifier (src/frontend/TypeClassification.h,
/// T-202) so the consolidated ticket can hoist ONE shared classifier; enums
/// are folded into Scalar there and here.
enum class TypeClass {
  Scalar,      ///< bool, char, fixed-width integers, IEEE floats, enums
  Aggregate,   ///< struct/class of supported value fields
  Array,       ///< std::array<T, N>
  Variant,     ///< std::variant<Alts...>
  UniquePtr,   ///< std::unique_ptr<T> with default deleter
  EffectToken, ///< linear-only token declared by approved inet intrinsics
  Unsupported  ///< anything else; conservative not-copyable/not-erasable
};

/// Reference-parameter kind (spec section 5.1). Records the ORIGINAL source
/// interface so Phase 2 can reconstruct it after optimization removes it.
enum class RefKind {
  None,           ///< by-value parameter / return
  Exclusive,      ///< T& (non-const lvalue reference): (in, out) wire pair
  ReadOnly,       ///< const T& : read-only input borrow, no output wire
  RvalueRef,      ///< T&& : rejected by the subset except approved move impls
  UnsupportedRef  ///< any other reference form
};

/// Effect summary (architecture section 4.1). Unknown is NOT proof of purity
/// (spec section 6.2: "Missing summaries MUST NOT be treated as proof of
/// purity").
///
/// Ordering aligns with Lane A's lattice (../effects/EffectSummary.h,
/// T-201) — Pure < ReadOnly < Unknown < Effectful by severity — per the
/// phase-1 combined review (finding 10: the two enums previously had
/// different orderings). The serialized format uses string tokens, so wire
/// compatibility is unaffected by enumerator values.
enum class EffectSummary : unsigned {
  Pure = 0,
  ReadOnly = 1,
  Unknown = 2,
  Effectful = 3,
};

/// Classification result for one type (spec section 1 definitions).
struct TypeInfo {
  TypeClass Class = TypeClass::Unsupported;
  bool Copyable = false;    ///< has a type-aware duplication operation
  bool LinearOnly = false;  ///< no duplication operation
  bool Erasable = false;    ///< may be erased at zero uses
  bool NetResident = false; ///< all Loom values are net-resident (PD-1);
                            ///< false only for Unsupported classes
  std::string Spelling;     ///< canonical classified spelling of the type
};

/// A source location preserved through every pass (architecture section 9).
struct SourceLocation {
  std::string File;
  std::uint32_t Line = 0;
  std::uint32_t Column = 0;
  std::uint32_t Offset = 0;
};

/// One parameter record. For reference kinds, Type describes the REFERRED-TO
/// type and OriginalSpelling preserves the source-written reference interface
/// (e.g. "int &", "const std::unique_ptr<int> &").
struct ParamRecord {
  std::uint32_t Index = 0;
  std::string Name;
  RefKind Kind = RefKind::None;
  TypeInfo Type;
  std::string OriginalSpelling;
  SourceLocation Loc;
};

/// One function record: the original interface plus type classes and the
/// effect summary, keyed by source location so it survives curated -O3.
struct FunctionRecord {
  std::string QualifiedName;
  SourceLocation Loc;
  RefKind ReturnKind = RefKind::None;
  TypeInfo ReturnType;
  std::string ReturnSpelling; ///< source-written return type spelling
  bool HasObjectParam = false;///< CXXMethodDecl: implicit object parameter
  RefKind ObjectKind = RefKind::None; ///< Exclusive (non-const) / ReadOnly (const)
  TypeInfo ObjectType;
  std::vector<ParamRecord> Params;
  EffectSummary Effect = EffectSummary::Unknown;
  std::string EffectDetail;   ///< human-readable reason for Effectful/Unknown
};

/// The side table. Serialization is deterministic: records are ordered by
/// (file, offset, qualified name) and parameters by index, so identical
/// inputs produce byte-identical output (architecture section 9).
class SideTable {
public:
  void addFunction(FunctionRecord Record);

  /// Finds a record by qualified name; nullptr if absent. If several records
  /// share a name (e.g. overloads), the first in insertion order wins;
  /// Phase 2 consumers should match on source location as well.
  const FunctionRecord *findFunction(std::string_view QualifiedName) const;

  const std::vector<FunctionRecord> &functions() const { return Functions_; }

  /// Serializes to the deterministic "loom-side-table v1" text format
  /// (see README.md). Round-trip: parse(serialize(t)) == t.
  std::string serialize() const;

  /// Parses the v1 format. Returns false and sets Error on any deviation.
  static bool parse(std::string_view Text, SideTable &Out, std::string &Error);

private:
  std::vector<FunctionRecord> Functions_;
};

/// Stable token strings used by the v1 format (also handy for tools/tests).
const char *toString(TypeClass C);
const char *toString(RefKind K);
const char *toString(EffectSummary S);

} // namespace loom::metadata

#endif // LOOM_FRONTEND_METADATA_SIDETABLE_H

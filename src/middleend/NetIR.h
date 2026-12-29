//===- NetIR.h - Loom backend-independent linear net IR ---------*- C++ -*-===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
//
// Defines the backend-independent Linear Net IR shared by the middle-end
// (RefToWirePair, LinearizeSSA) and the backends (Phase 3 IvyEmitter,
// future Phase 5 AOT emitter). Normative invariants from
// docs/01_ARCHITECTURE.md section 6:
//
//   1. Every non-free port has exactly one wire endpoint and every internal
//      wire connects exactly two ports. Each net declares its free-port
//      interface.
//   2. Every agent has a declared label, principal port, auxiliary-port
//      arity, and type signature.
//   3. Every net-resident value has one owner on every path; duplication and
//      erasure are explicit net agents (@inet.dup / @inet.erase), or the
//      pinned runtime's built-in value operations where the approved scalar
//      mapping requires them (vi:f64:fork / vi:f64:drop for boxed f64).
//   4. Control flow and effect ordering are explicit in the graph.
//   5. Source locations and deterministic names are retained.
//
// PD-1 (2026-12-25): pure interaction nets only. Nothing in this file
// relates to native-code regions, outlining, runtime_ffi, or extrinsics.
// Only the pinned IVM's built-in primitives (vi:n32:*, vi:f32:*, vi:f64:*,
// vi:i32:*, I/O) appear as primitive operation labels.
//
// The IR is deliberately pure C++20 (no Clang/LLVM includes) so that the
// independent verifier (Lane C, T-404) and the Phase 3 emitter can consume
// it without depending on LLVM headers, and so the serialization round-trip
// is unit-testable on its own — mirroring the SideTable.h design pattern
// from Phase 1 (src/frontend/metadata/SideTable.h).
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_MIDDLEEND_NETIR_H
#define LOOM_MIDDLEEND_NETIR_H

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace loom::middleend {

//===----------------------------------------------------------------------===//
// Net types (architecture section 6, spec section 3.1, scalar-mapping.md)
//===----------------------------------------------------------------------===//

/// Net-level type kinds. All Loom values are net-resident (PD-1).
enum class NetTypeKind : unsigned {
  N32,         ///< 32-bit integer cell (ivm:n32). Signedness is an op-level
               ///< interpretation (vi:i32:* vs vi:n32:*); storage is identical.
  F32,         ///< IEEE-754 32-bit float (ivm:f32, bits as integer payload).
  F64,         ///< Boxed 64-bit float ExtVal. Linear net value; copy via
               ///< vi:f64:fork, erase via vi:f64:drop (scalar-mapping.md §3).
  Bool,        ///< n32 0/1. Legalized from LLVM i1 before net construction.
  Aggregate,   ///< Fixed tuple of field types (struct / std::array element
               ///< sequence after SROA field-level read sets).
  Variant,     ///< Tagged union (std::variant) with typed alternatives.
  UniquePtr,   ///< Owned net node (std::unique_ptr<T>, default deleter).
  EffectToken, ///< inet::IoToken — linear-only, non-erasable, strictly
               ///< ordered. Carries an opaque uint32 payload end-to-end.
};

/// A net-level type. Immutable after construction; equality is structural.
class NetType {
public:
  /// Default constructor creates an invalid/unspecified type (N32 width 0).
  /// Used only as a placeholder before assignment; all production paths
  /// use the factory constructors below.
  NetType() : Kind_(NetTypeKind::N32), BitWidth_(0) {}

  NetTypeKind kind() const { return Kind_; }

  /// For N32: the C++ source width (8/16/32) whose wrap/masking semantics
  /// must be preserved. Storage is always a 32-bit n32 cell; narrower widths
  /// require explicit masking/sign-extension legalization (scalar-mapping §4).
  std::uint32_t bitWidth() const { return BitWidth_; }

  /// For N32: true if the source type is signed (char/int8_t/int16_t/int32_t).
  bool isSigned() const { return IsSigned_; }

  /// For Aggregate: the field types in declaration order.
  const std::vector<NetType> &fields() const { return Fields_; }

  /// For Variant: the alternative types in declaration order.
  const std::vector<NetType> &alternatives() const { return Fields_; }

  /// For UniquePtr: the pointee type.
  const NetType *pointee() const { return Pointee_.get(); }

  // --- Factory constructors (deterministic; no implicit conversions) ---

  static NetType n32(std::uint32_t BitWidth, bool IsSigned) {
    NetType T(NetTypeKind::N32);
    T.BitWidth_ = BitWidth;
    T.IsSigned_ = IsSigned;
    return T;
  }
  static NetType f32() { return NetType(NetTypeKind::F32); }
  static NetType f64() { return NetType(NetTypeKind::F64); }
  static NetType boolean() { return NetType(NetTypeKind::Bool); }
  static NetType aggregate(std::vector<NetType> Fields) {
    NetType T(NetTypeKind::Aggregate);
    T.Fields_ = std::move(Fields);
    return T;
  }
  static NetType variant(std::vector<NetType> Alternatives) {
    NetType T(NetTypeKind::Variant);
    T.Fields_ = std::move(Alternatives);
    return T;
  }
  static NetType uniquePtr(NetType Pointee) {
    NetType T(NetTypeKind::UniquePtr);
    T.Pointee_ = std::make_shared<NetType>(std::move(Pointee));
    return T;
  }
  static NetType effectToken() { return NetType(NetTypeKind::EffectToken); }

  // --- Classification (spec section 1 definitions) ---

  /// Copyable: has a specified type-aware duplication operation. Scalars
  /// (incl. f64 via vi:f64:fork) and aggregates/variants of copyable fields
  /// are copyable. UniquePtr and EffectToken are linear-only.
  bool isCopyable() const;

  /// Linear-only: no duplication operation. Multiple uses are a compile
  /// error, never an implicit δ (spec §4.2.5).
  bool isLinearOnly() const { return !isCopyable(); }

  /// Erasable: may be consumed by ε at zero uses. Effect tokens are NOT
  /// erasable (spec §4.2.6). UniquePtr is erasable through approved
  /// destruction when the pointee is erasable.
  bool isErasable() const;

  /// Structural equality.
  bool operator==(const NetType &Other) const;
  bool operator!=(const NetType &Other) const { return !(*this == Other); }

  /// Deterministic string form for serialization and diagnostics.
  std::string str() const;

private:
  explicit NetType(NetTypeKind K) : Kind_(K) {}
  NetTypeKind Kind_;
  std::uint32_t BitWidth_ = 32; // N32 source width (8/16/32)
  bool IsSigned_ = false;
  std::vector<NetType> Fields_; // Aggregate fields / Variant alternatives
  std::shared_ptr<NetType> Pointee_;
};

//===----------------------------------------------------------------------===//
// Primitive operation labels (pinned IVM built-ins only, PD-1)
//===----------------------------------------------------------------------===//

/// Approved primitive scalar operations. Every label maps to a built-in IVM
/// primitive at the pinned VineLang/vine commit cf0c325 (scalar-mapping.md
/// §1). No Loom-defined native operations exist (PD-1).
enum class PrimOp : unsigned {
  // n32 wrapping arithmetic (mod 2^32) — vi:n32:*
  N32Add,
  N32Sub,
  N32Mul,
  N32Div, // checked: divide-by-zero routes to error path
  N32Rem, // checked
  // i32 signed interpretation at op level — vi:i32:*
  I32Lt,
  I32Le,
  I32Shr, // wrapping_shr
  I32Div, // checked
  I32Rem, // checked
  // n32 comparisons (unsigned) — vi:n32:*
  N32Lt,
  N32Le,
  N32Eq,
  N32Neq,
  // f32 operations — vi:f32:*
  F32Add,
  F32Sub,
  F32Mul,
  F32Div,
  F32Lt,
  F32Le,
  F32Eq,
  // f64 operations on boxed values — vi:f64:* (no box/unbox round trips)
  F64Add,
  F64Sub,
  F64Mul,
  F64Div,
  F64Lt,
  F64Le,
  F64Eq,
  // f64 bit conversions (deterministic NaN canonicalization on to_bits)
  F64ToBits,
  F64FromBits,
  // Narrow-width legalization helpers (scalar-mapping §4): explicit
  // masking / sign-extension after wrapping operations on i8/u8/i16/u16.
  Mask8,  // and-with 0xFF
  Mask16, // and-with 0xFFFF
  SignExt8,
  SignExt16,
  ZeroExt8,
  ZeroExt16,
  // Boolean legalization: i1 -> n32 0/1 (mandatory per scalar-mapping §2)
  BoolFromI1,
  I1FromBool,
  // Bitwise and shift operations — pinned built-ins vi:n32:and/or/xor/shl/shr
  // and vi:i32:shr (util/src/arithmetic.rs at cf0c325). Phase 2A clean-rejected
  // these claiming no exact primitive existed; the pinned runtime provides
  // them, so they are now lowered exactly (32-bit operands only).
  N32And,
  N32Or,
  N32Xor,
  N32Shl,
  N32Shr,
  // Swapped-operand comparisons: source-level a > b / a >= b lower to the
  // pinned lt/le primitives with operands swapped (exact, single primitive).
  // Declared as Loom-level labels; the emitter performs the swap.
  N32Gt,
  N32Ge,
  I32Gt,
  I32Ge,
  F32Gt,
  F32Ge,
  F64Gt,
  F64Ge,
  // f32 bit conversions (bitcast i32 <-> f32) — pinned vi:f32:to_bits /
  // vi:f32:from_bits (1 in, 1 out).
  F32ToBits,
  F32FromBits,
  // Float<->float and float<->int conversions — pinned built-ins
  // (util/src/arithmetic.rs at cf0c325). All 1 in, 1 out. Out-of-range
  // float->int saturates (Rust `as` semantics) where C++20 is UB.
  F32ToF64,
  F64ToF32,
  F32ToN32,
  F32ToI32,
  F64ToN32,
  F64ToI32,
  N32ToF32,
  I32ToF32,
  N32ToF64,
  I32ToF64,
};

/// Stable string label for each PrimOp (used in serialization and FileCheck).
const char *toString(PrimOp Op);
/// Parse a label back; returns false on unknown label.
bool parsePrimOp(std::string_view Label, PrimOp &Out);

//===----------------------------------------------------------------------===//
// Net node (agent) kinds
//===----------------------------------------------------------------------===//

/// Agent kinds in the linear net IR. Each kind has a fixed port signature:
/// a principal port plus zero or more auxiliary ports. The port arity and
/// type signature are declared per node instance.
enum class NetNodeKind : unsigned {
  // --- Linearity agents (architecture §6 invariant 3) ---
  /// @inet.dup (δ): 1 principal input, 2 auxiliary outputs. Binary tree node;
  /// n>2 uses lower to a deterministic balanced tree (architecture §5.5).
  /// Only on copyable types. Tagged vi:f64:fork for F64.
  Dup,
  /// @inet.erase (ε): 1 principal input, 0 outputs. Only on erasable types.
  /// Tagged vi:f64:drop for F64. Effect tokens are never erasable.
  Erase,

  // --- Value sources ---
  /// Constant scalar value: 0 inputs, 1 output.
  Const,
  /// Function argument (free port of the net): 0 inputs, 1 output.
  Argument,

  // --- Scalar operations ---
  /// Primitive binary/unary scalar operation: N inputs, 1 output. The
  /// specific operation is the node's PrimOp label.
  PrimOpNode,

  // --- Aggregate operations ---
  /// Construct an aggregate from its field values: N inputs, 1 output.
  MakeAggregate,
  /// Extract one field from an aggregate: 1 input, 1 output.
  ProjectField,
  /// Construct a variant value with a tagged alternative: N inputs, 1 output.
  MakeVariant,
  /// Case analysis on a variant tag (guarded; only the active alternative's
  /// continuation is connected — architecture §5.8).
  MatchVariant,

  // --- Owned node operations (std::unique_ptr) ---
  /// Allocate an owned node: 1 input (pointee value), 1 output (UniquePtr).
  MakeUnique,
  /// Exclusive borrow of the pointee: 1 input (UniquePtr), 1 output (pointee
  /// value) + 1 output (updated UniquePtr) — the borrow is an (in, out) pair.
  DerefUnique,

  // --- Control flow (architecture §5.8 guarded evaluation) ---
  /// Guarded conditional branch: 1 condition input (Bool), then two arm
  /// sub-nets. Only the selected arm receives an active evaluation path.
  /// Potentially diverging/trapping/effectful arms are NEVER folded into
  /// eager select (spec §6.8, architecture §5.8).
  Branch,
  /// Loop with explicit loop-carried state: carried-input values enter, the
  /// body net executes, carried-output values feed the next iteration.
  Loop,

  // --- Function boundary ---
  /// Call to another net function: N inputs, M outputs.
  Call,
  /// Return from the current function: N inputs (one per return value /
  /// reference output), 0 outputs.
  Return,

  // --- Effect operations (inet/intrinsics.hpp contract, spec §7.1) ---
  /// io_start() -> IoToken. Creates the entry token of the effect chain.
  /// At most one evaluated io_start per dynamic execution root (spec §6.3).
  IOStart,
  /// io_print_char(IoToken, u32) -> IoToken. Consumes input token, produces
  /// output token. Strictly ordered — no reordering, CSE, or DCE.
  IOPrintChar,
  IOPrintByte,
  IOFlush,
  IOReadByte, // io_read_byte(IoToken, u32&) -> IoToken (ref output)
  IOReadChar, // io_read_char(IoToken, u32&) -> IoToken (ref output)
  /// io_finish(IoToken) -> void. Consumes the token at program end.
  IOFinish,
};

/// Stable string label for each NetNodeKind.
const char *toString(NetNodeKind K);
/// Parse a label back; returns false on unknown label.
bool parseNodeKind(std::string_view Label, NetNodeKind &Out);

//===----------------------------------------------------------------------===//
// Source location (preserved through every pass, architecture §9)
//===----------------------------------------------------------------------===//

struct NetSourceLoc {
  std::string File;
  std::uint32_t Line = 0;
  std::uint32_t Column = 0;
  bool valid() const { return Line != 0; }
  std::string str() const;
};

//===----------------------------------------------------------------------===//
// Net nodes and wires
//===----------------------------------------------------------------------===//

/// A wire endpoint: (node id, port index). Port 0 is the principal port;
/// ports 1..n are auxiliary ports. For value-producing nodes, port 0 is the
/// primary output; for value-consuming nodes, port 0 is the primary input.
struct NetPort {
  std::uint32_t NodeId = 0;
  std::uint32_t PortIndex = 0;
  bool operator==(const NetPort &O) const {
    return NodeId == O.NodeId && PortIndex == O.PortIndex;
  }
  bool operator<(const NetPort &O) const {
    return NodeId < O.NodeId ||
           (NodeId == O.NodeId && PortIndex < O.PortIndex);
  }
};

/// One node (agent) in the net graph.
struct NetNode {
  std::uint32_t Id = 0; // deterministic: assigned in creation order
  NetNodeKind Kind = NetNodeKind::Const;
  NetType Type;            ///< type of the primary value port
  PrimOp Op = PrimOp::N32Add; ///< valid when Kind == PrimOpNode
  std::uint32_t FieldIndex = 0; ///< valid for ProjectField / MakeVariant tag
  std::string CalleeName;  ///< valid for Call: qualified callee name
  /// Constant value bits (valid when Kind == Const). For integers: the
  /// zero-extended value. For f32: IEEE-754 bits. For f64: the low 32 bits
  /// of the IEEE-754 representation (high bits in ConstValueHigh).
  std::uint64_t ConstValue = 0;
  std::uint32_t ConstValueHigh = 0; ///< f64 high 32 bits
  std::vector<std::uint32_t> InputWires;  ///< wire ids feeding input ports
  std::vector<std::uint32_t> OutputWires; ///< wire ids from output ports
  NetSourceLoc Loc;
  /// For Branch: the two arm sub-net qualified names [else, then] (Vine swap order).
  /// For Loop: the body sub-net qualified name.
  std::vector<std::string> SubNets;
};

/// One wire connecting exactly two ports (architecture §6 invariant 1).
/// A wire has exactly one producer port and one consumer port. Free ports
/// (net interface) are declared separately on the function.
struct NetWire {
  std::uint32_t Id = 0; // deterministic: assigned in creation order
  NetType Type;
  NetPort Producer; ///< (node, port) that produces this value
  NetPort Consumer; ///< (node, port) that consumes this value
};

//===----------------------------------------------------------------------===//
// Net function and module
//===----------------------------------------------------------------------===//

/// A net function: a typed signature plus a graph of nodes and wires.
/// The free-port interface is the function signature (arguments in, returns
/// out). Every internal wire connects exactly two ports.
struct NetFunction {
  std::string QualifiedName;
  std::vector<NetType> ParamTypes;  ///< free input ports (arguments)
  std::vector<NetType> ReturnTypes; ///< free output ports (returns + ref outs)
  std::vector<NetNode> Nodes;
  std::vector<NetWire> Wires;
  NetSourceLoc Loc;
  /// Effect summary from the frontend side table (spec §6.2).
  std::string EffectSummary; // "pure" | "readonly" | "effectful" | "unknown"
  /// Transitive IO-effect marking (Stage B CORE-1): true if this function
  /// performs I/O directly (contains an IO node kind) or calls a function
  /// that does. Computed by the middle-end IOEffectAnalysis pass over the
  /// module call graph; the single normative source for the emitter's
  /// implicit IO-pair threading. The independent verifier recomputes the
  /// same fixpoint from NetIR alone and rejects any mismatch
  /// (LOOM-VER-121/122).
  bool HasIO = false;

  const NetNode *findNode(std::uint32_t Id) const;
  NetNode *findNode(std::uint32_t Id);
  const NetWire *findWire(std::uint32_t Id) const;
};

/// A net module: the complete backend-independent IR for one translation
/// unit. Serialization is deterministic (architecture §9): functions sorted
/// by qualified name, nodes by id, wires by id.
struct NetModule {
  std::vector<NetFunction> Functions;

  const NetFunction *findFunction(std::string_view QualifiedName) const;

  /// Serializes to the deterministic "loom-net-ir v1" text format.
  /// Round-trip: parse(serialize(m)) re-serializes byte-identically.
  std::string serialize() const;

  /// Parses the v1 format. Returns false and sets Error on any deviation.
  static bool parse(std::string_view Text, NetModule &Out, std::string &Error);
};

} // namespace loom::middleend

#endif // LOOM_MIDDLEEND_NETIR_H

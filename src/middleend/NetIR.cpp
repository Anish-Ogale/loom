//===- NetIR.cpp - Loom backend-independent linear net IR ----------------===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
// Implements NetType classification, deterministic "loom-net-ir v1"
// serialization, and the strict parser. See NetIR.h for the contract.
//
//===----------------------------------------------------------------------===//

#include "NetIR.h"

#include <algorithm>
#include <charconv>
#include <sstream>

namespace loom::middleend {

//===----------------------------------------------------------------------===//
// NetType classification (spec section 1, scalar-mapping.md)
//===----------------------------------------------------------------------===//

bool NetType::isCopyable() const {
  switch (Kind_) {
  case NetTypeKind::N32:
  case NetTypeKind::F32:
  case NetTypeKind::Bool:
    return true;
  case NetTypeKind::F64:
    // f64 is copyable-via-primitive: every duplication lowers to an explicit
    // vi:f64:fork (scalar-mapping.md §3, spec §3.1). NOT linear-only.
    return true;
  case NetTypeKind::Aggregate:
  case NetTypeKind::Variant:
    // Copyable iff every field/alternative is copyable (spec §4.2.4:
    // linear-only fields make the containing type non-copyable).
    for (const NetType &F : Fields_)
      if (!F.isCopyable())
        return false;
    return true;
  case NetTypeKind::UniquePtr:
  case NetTypeKind::EffectToken:
    return false; // linear-only
  }
  return false;
}

bool NetType::isErasable() const {
  switch (Kind_) {
  case NetTypeKind::N32:
  case NetTypeKind::F32:
  case NetTypeKind::F64:
  case NetTypeKind::Bool:
    return true; // scalars are erasable (f64 via vi:f64:drop)
  case NetTypeKind::Aggregate:
  case NetTypeKind::Variant:
    for (const NetType &F : Fields_)
      if (!F.isErasable())
        return false;
    return true;
  case NetTypeKind::UniquePtr:
    // Erasable through approved destruction when the pointee is erasable
    // (spec §1: "std::unique_ptr<T> is linear-only but erasable through
    // approved destruction").
    return Pointee_ && Pointee_->isErasable();
  case NetTypeKind::EffectToken:
    return false; // spec §4.2.6: effect tokens are NOT erasable
  }
  return false;
}

bool NetType::operator==(const NetType &Other) const {
  if (Kind_ != Other.Kind_)
    return false;
  switch (Kind_) {
  case NetTypeKind::N32:
    return BitWidth_ == Other.BitWidth_ && IsSigned_ == Other.IsSigned_;
  case NetTypeKind::Aggregate:
  case NetTypeKind::Variant:
    return Fields_ == Other.Fields_;
  case NetTypeKind::UniquePtr:
    return Pointee_ && Other.Pointee_ && *Pointee_ == *Other.Pointee_;
  default:
    return true;
  }
}

std::string NetType::str() const {
  switch (Kind_) {
  case NetTypeKind::N32: {
    std::string S = IsSigned_ ? "i" : "u";
    S += std::to_string(BitWidth_);
    return S;
  }
  case NetTypeKind::F32:
    return "f32";
  case NetTypeKind::F64:
    return "f64";
  case NetTypeKind::Bool:
    return "bool";
  case NetTypeKind::Aggregate: {
    std::string S = "{";
    for (size_t I = 0; I < Fields_.size(); ++I) {
      if (I)
        S += ",";
      S += Fields_[I].str();
    }
    S += "}";
    return S;
  }
  case NetTypeKind::Variant: {
    std::string S = "<";
    for (size_t I = 0; I < Fields_.size(); ++I) {
      if (I)
        S += "|";
      S += Fields_[I].str();
    }
    S += ">";
    return S;
  }
  case NetTypeKind::UniquePtr:
    return "unique_ptr<" + (Pointee_ ? Pointee_->str() : std::string("?")) + ">";
  case NetTypeKind::EffectToken:
    return "IoToken";
  }
  return "?";
}

//===----------------------------------------------------------------------===//
// PrimOp labels
//===----------------------------------------------------------------------===//

const char *toString(PrimOp Op) {
  switch (Op) {
  case PrimOp::N32Add: return "vi:n32:add";
  case PrimOp::N32Sub: return "vi:n32:sub";
  case PrimOp::N32Mul: return "vi:n32:mul";
  case PrimOp::N32Div: return "vi:n32:div";
  case PrimOp::N32Rem: return "vi:n32:rem";
  case PrimOp::I32Lt: return "vi:i32:lt";
  case PrimOp::I32Le: return "vi:i32:le";
  case PrimOp::I32Shr: return "vi:i32:shr";
  case PrimOp::I32Div: return "vi:i32:div";
  case PrimOp::I32Rem: return "vi:i32:rem";
  case PrimOp::N32Lt: return "vi:n32:lt";
  case PrimOp::N32Le: return "vi:n32:le";
  case PrimOp::N32Eq: return "vi:n32:eq";
  case PrimOp::N32Neq: return "vi:n32:ne";
  case PrimOp::F32Add: return "vi:f32:add";
  case PrimOp::F32Sub: return "vi:f32:sub";
  case PrimOp::F32Mul: return "vi:f32:mul";
  case PrimOp::F32Div: return "vi:f32:div";
  case PrimOp::F32Lt: return "vi:f32:lt";
  case PrimOp::F32Le: return "vi:f32:le";
  case PrimOp::F32Eq: return "vi:f32:eq";
  case PrimOp::F64Add: return "vi:f64:add";
  case PrimOp::F64Sub: return "vi:f64:sub";
  case PrimOp::F64Mul: return "vi:f64:mul";
  case PrimOp::F64Div: return "vi:f64:div";
  case PrimOp::F64Lt: return "vi:f64:lt";
  case PrimOp::F64Le: return "vi:f64:le";
  case PrimOp::F64Eq: return "vi:f64:eq";
  case PrimOp::F64ToBits: return "vi:f64:to_bits";
  case PrimOp::F64FromBits: return "vi:f64:from_bits";
  case PrimOp::Mask8: return "@inet.mask8";
  case PrimOp::Mask16: return "@inet.mask16";
  case PrimOp::SignExt8: return "@inet.sext8";
  case PrimOp::SignExt16: return "@inet.sext16";
  case PrimOp::ZeroExt8: return "@inet.zext8";
  case PrimOp::ZeroExt16: return "@inet.zext16";
  case PrimOp::BoolFromI1: return "@inet.bool_from_i1";
  case PrimOp::I1FromBool: return "@inet.i1_from_bool";
  case PrimOp::N32And: return "vi:n32:and";
  case PrimOp::N32Or: return "vi:n32:or";
  case PrimOp::N32Xor: return "vi:n32:xor";
  case PrimOp::N32Shl: return "vi:n32:shl";
  case PrimOp::N32Shr: return "vi:n32:shr";
  case PrimOp::N32Gt: return "@inet.n32.gt";
  case PrimOp::N32Ge: return "@inet.n32.ge";
  case PrimOp::I32Gt: return "@inet.i32.gt";
  case PrimOp::I32Ge: return "@inet.i32.ge";
  case PrimOp::F32Gt: return "@inet.f32.gt";
  case PrimOp::F32Ge: return "@inet.f32.ge";
  case PrimOp::F64Gt: return "@inet.f64.gt";
  case PrimOp::F64Ge: return "@inet.f64.ge";
  case PrimOp::F32ToBits: return "vi:f32:to_bits";
  case PrimOp::F32FromBits: return "vi:f32:from_bits";
  case PrimOp::F32ToF64: return "vi:f32:to_f64";
  case PrimOp::F64ToF32: return "vi:f64:to_f32";
  case PrimOp::F32ToN32: return "vi:f32:to_n32";
  case PrimOp::F32ToI32: return "vi:f32:to_i32";
  case PrimOp::F64ToN32: return "vi:f64:to_n32";
  case PrimOp::F64ToI32: return "vi:f64:to_i32";
  case PrimOp::N32ToF32: return "vi:n32:to_f32";
  case PrimOp::I32ToF32: return "vi:i32:to_f32";
  case PrimOp::N32ToF64: return "vi:n32:to_f64";
  case PrimOp::I32ToF64: return "vi:i32:to_f64";
  }
  return "?";
}

bool parsePrimOp(std::string_view Label, PrimOp &Out) {
  static const std::pair<const char *, PrimOp> Map[] = {
      {"vi:n32:add", PrimOp::N32Add}, {"vi:n32:sub", PrimOp::N32Sub},
      {"vi:n32:mul", PrimOp::N32Mul}, {"vi:n32:div", PrimOp::N32Div},
      {"vi:n32:rem", PrimOp::N32Rem}, {"vi:i32:lt", PrimOp::I32Lt},
      {"vi:i32:le", PrimOp::I32Le}, {"vi:i32:shr", PrimOp::I32Shr},
      {"vi:i32:div", PrimOp::I32Div}, {"vi:i32:rem", PrimOp::I32Rem},
      {"vi:n32:lt", PrimOp::N32Lt}, {"vi:n32:le", PrimOp::N32Le},
      {"vi:n32:eq", PrimOp::N32Eq}, {"vi:n32:ne", PrimOp::N32Neq},
      {"vi:f32:add", PrimOp::F32Add}, {"vi:f32:sub", PrimOp::F32Sub},
      {"vi:f32:mul", PrimOp::F32Mul}, {"vi:f32:div", PrimOp::F32Div},
      {"vi:f32:lt", PrimOp::F32Lt}, {"vi:f32:le", PrimOp::F32Le},
      {"vi:f32:eq", PrimOp::F32Eq}, {"vi:f64:add", PrimOp::F64Add},
      {"vi:f64:sub", PrimOp::F64Sub}, {"vi:f64:mul", PrimOp::F64Mul},
      {"vi:f64:div", PrimOp::F64Div}, {"vi:f64:lt", PrimOp::F64Lt},
      {"vi:f64:le", PrimOp::F64Le}, {"vi:f64:eq", PrimOp::F64Eq},
      {"vi:f64:to_bits", PrimOp::F64ToBits},
      {"vi:f64:from_bits", PrimOp::F64FromBits},
      {"@inet.mask8", PrimOp::Mask8}, {"@inet.mask16", PrimOp::Mask16},
      {"@inet.sext8", PrimOp::SignExt8}, {"@inet.sext16", PrimOp::SignExt16},
      {"@inet.zext8", PrimOp::ZeroExt8}, {"@inet.zext16", PrimOp::ZeroExt16},
      {"@inet.bool_from_i1", PrimOp::BoolFromI1},
      {"@inet.i1_from_bool", PrimOp::I1FromBool},
      {"vi:n32:and", PrimOp::N32And}, {"vi:n32:or", PrimOp::N32Or},
      {"vi:n32:xor", PrimOp::N32Xor}, {"vi:n32:shl", PrimOp::N32Shl},
      {"vi:n32:shr", PrimOp::N32Shr},
      {"@inet.n32.gt", PrimOp::N32Gt}, {"@inet.n32.ge", PrimOp::N32Ge},
      {"@inet.i32.gt", PrimOp::I32Gt}, {"@inet.i32.ge", PrimOp::I32Ge},
      {"@inet.f32.gt", PrimOp::F32Gt}, {"@inet.f32.ge", PrimOp::F32Ge},
      {"@inet.f64.gt", PrimOp::F64Gt}, {"@inet.f64.ge", PrimOp::F64Ge},
      {"vi:f32:to_bits", PrimOp::F32ToBits},
      {"vi:f32:from_bits", PrimOp::F32FromBits},
      {"vi:f32:to_f64", PrimOp::F32ToF64},
      {"vi:f64:to_f32", PrimOp::F64ToF32},
      {"vi:f32:to_n32", PrimOp::F32ToN32},
      {"vi:f32:to_i32", PrimOp::F32ToI32},
      {"vi:f64:to_n32", PrimOp::F64ToN32},
      {"vi:f64:to_i32", PrimOp::F64ToI32},
      {"vi:n32:to_f32", PrimOp::N32ToF32},
      {"vi:i32:to_f32", PrimOp::I32ToF32},
      {"vi:n32:to_f64", PrimOp::N32ToF64},
      {"vi:i32:to_f64", PrimOp::I32ToF64},
  };
  for (const auto &Entry : Map) {
    if (Label == Entry.first) {
      Out = Entry.second;
      return true;
    }
  }
  return false;
}

//===----------------------------------------------------------------------===//
// NetNodeKind labels
//===----------------------------------------------------------------------===//

const char *toString(NetNodeKind K) {
  switch (K) {
  case NetNodeKind::Dup: return "@inet.dup";
  case NetNodeKind::Erase: return "@inet.erase";
  case NetNodeKind::Const: return "@inet.const";
  case NetNodeKind::Argument: return "@inet.arg";
  case NetNodeKind::PrimOpNode: return "@inet.op";
  case NetNodeKind::MakeAggregate: return "@inet.make_aggregate";
  case NetNodeKind::ProjectField: return "@inet.project";
  case NetNodeKind::MakeVariant: return "@inet.make_variant";
  case NetNodeKind::MatchVariant: return "@inet.match_variant";
  case NetNodeKind::MakeUnique: return "@inet.make_unique";
  case NetNodeKind::DerefUnique: return "@inet.deref_unique";
  case NetNodeKind::Branch: return "@inet.branch";
  case NetNodeKind::Loop: return "@inet.loop";
  case NetNodeKind::Call: return "@inet.call";
  case NetNodeKind::Return: return "@inet.ret";
  case NetNodeKind::IOStart: return "@inet.io_start";
  case NetNodeKind::IOPrintChar: return "@inet.io_print_char";
  case NetNodeKind::IOPrintByte: return "@inet.io_print_byte";
  case NetNodeKind::IOFlush: return "@inet.io_flush";
  case NetNodeKind::IOReadByte: return "@inet.io_read_byte";
  case NetNodeKind::IOReadChar: return "@inet.io_read_char";
  case NetNodeKind::IOFinish: return "@inet.io_finish";
  }
  return "?";
}

bool parseNodeKind(std::string_view Label, NetNodeKind &Out) {
  static const std::pair<const char *, NetNodeKind> Map[] = {
      {"@inet.dup", NetNodeKind::Dup},
      {"@inet.erase", NetNodeKind::Erase},
      {"@inet.const", NetNodeKind::Const},
      {"@inet.arg", NetNodeKind::Argument},
      {"@inet.op", NetNodeKind::PrimOpNode},
      {"@inet.make_aggregate", NetNodeKind::MakeAggregate},
      {"@inet.project", NetNodeKind::ProjectField},
      {"@inet.make_variant", NetNodeKind::MakeVariant},
      {"@inet.match_variant", NetNodeKind::MatchVariant},
      {"@inet.make_unique", NetNodeKind::MakeUnique},
      {"@inet.deref_unique", NetNodeKind::DerefUnique},
      {"@inet.branch", NetNodeKind::Branch},
      {"@inet.loop", NetNodeKind::Loop},
      {"@inet.call", NetNodeKind::Call},
      {"@inet.ret", NetNodeKind::Return},
      {"@inet.io_start", NetNodeKind::IOStart},
      {"@inet.io_print_char", NetNodeKind::IOPrintChar},
      {"@inet.io_print_byte", NetNodeKind::IOPrintByte},
      {"@inet.io_flush", NetNodeKind::IOFlush},
      {"@inet.io_read_byte", NetNodeKind::IOReadByte},
      {"@inet.io_read_char", NetNodeKind::IOReadChar},
      {"@inet.io_finish", NetNodeKind::IOFinish},
  };
  for (const auto &Entry : Map) {
    if (Label == Entry.first) {
      Out = Entry.second;
      return true;
    }
  }
  return false;
}

//===----------------------------------------------------------------------===//
// NetSourceLoc
//===----------------------------------------------------------------------===//

std::string NetSourceLoc::str() const {
  if (!valid())
    return "-";
  return File + ":" + std::to_string(Line) + ":" + std::to_string(Column);
}

//===----------------------------------------------------------------------===//
// NetFunction helpers
//===----------------------------------------------------------------------===//

const NetNode *NetFunction::findNode(std::uint32_t Id) const {
  for (const NetNode &N : Nodes)
    if (N.Id == Id)
      return &N;
  return nullptr;
}

NetNode *NetFunction::findNode(std::uint32_t Id) {
  for (NetNode &N : Nodes)
    if (N.Id == Id)
      return &N;
  return nullptr;
}

const NetWire *NetFunction::findWire(std::uint32_t Id) const {
  for (const NetWire &W : Wires)
    if (W.Id == Id)
      return &W;
  return nullptr;
}

const NetFunction *NetModule::findFunction(std::string_view QualifiedName) const {
  for (const NetFunction &F : Functions)
    if (F.QualifiedName == QualifiedName)
      return &F;
  return nullptr;
}

//===----------------------------------------------------------------------===//
// Serialization: "loom-net-ir v1" (deterministic, round-trip safe)
//===----------------------------------------------------------------------===//

namespace {

/// Escape a string for the quoted-token format (same rules as side-table v1:
/// backslash, double-quote, newline).
std::string escape(std::string_view S) {
  std::string Out;
  for (char C : S) {
    switch (C) {
    case '\\': Out += "\\\\"; break;
    case '"': Out += "\\\""; break;
    case '\n': Out += "\\n"; break;
    default: Out += C; break;
    }
  }
  return Out;
}

void serializeType(std::ostringstream &OS, const NetType &T) {
  OS << T.str();
}

void serializeLoc(std::ostringstream &OS, const NetSourceLoc &Loc) {
  if (!Loc.valid()) {
    OS << "\"-\"";
    return;
  }
  OS << "\"" << escape(Loc.File) << ":" << Loc.Line << ":" << Loc.Column << "\"";
}

} // namespace

std::string NetModule::serialize() const {
  std::ostringstream OS;
  OS << "loom-net-ir v1\n";

  // Functions sorted by qualified name for determinism.
  std::vector<const NetFunction *> Sorted;
  for (const NetFunction &F : Functions)
    Sorted.push_back(&F);
  std::sort(Sorted.begin(), Sorted.end(),
            [](const NetFunction *A, const NetFunction *B) {
              return A->QualifiedName < B->QualifiedName;
            });

  for (const NetFunction *F : Sorted) {
    OS << "function \"" << escape(F->QualifiedName) << "\" ";
    serializeLoc(OS, F->Loc);
    OS << " effect \"" << escape(F->EffectSummary) << "\"";
    OS << " hasio " << (F->HasIO ? "true" : "false") << "\n";

    OS << "  params ";
    for (size_t I = 0; I < F->ParamTypes.size(); ++I) {
      if (I)
        OS << " ";
      serializeType(OS, F->ParamTypes[I]);
    }
    OS << "\n";

    OS << "  returns ";
    for (size_t I = 0; I < F->ReturnTypes.size(); ++I) {
      if (I)
        OS << " ";
      serializeType(OS, F->ReturnTypes[I]);
    }
    OS << "\n";

    // Nodes sorted by id.
    std::vector<const NetNode *> SortedNodes;
    for (const NetNode &N : F->Nodes)
      SortedNodes.push_back(&N);
    std::sort(SortedNodes.begin(), SortedNodes.end(),
              [](const NetNode *A, const NetNode *B) { return A->Id < B->Id; });

    for (const NetNode *N : SortedNodes) {
      OS << "  node " << N->Id << " " << toString(N->Kind);
      OS << " : " << N->Type.str();
      if (N->Kind == NetNodeKind::Const) {
        OS << " value " << N->ConstValue;
        if (N->ConstValueHigh != 0)
          OS << " valuehi " << N->ConstValueHigh;
      }
      if (N->Kind == NetNodeKind::PrimOpNode)
        OS << " op " << toString(N->Op);
      if (N->Kind == NetNodeKind::ProjectField ||
          N->Kind == NetNodeKind::MakeVariant)
        OS << " index " << N->FieldIndex;
      if (N->Kind == NetNodeKind::Call)
        OS << " callee \"" << escape(N->CalleeName) << "\"";
      OS << " in [";
      for (size_t I = 0; I < N->InputWires.size(); ++I) {
        if (I)
          OS << ",";
        OS << N->InputWires[I];
      }
      OS << "] out [";
      for (size_t I = 0; I < N->OutputWires.size(); ++I) {
        if (I)
          OS << ",";
        OS << N->OutputWires[I];
      }
      OS << "]";
      if (!N->SubNets.empty()) {
        OS << " subnets [";
        for (size_t I = 0; I < N->SubNets.size(); ++I) {
          if (I)
            OS << ",";
          OS << "\"" << escape(N->SubNets[I]) << "\"";
        }
        OS << "]";
      }
      OS << " loc ";
      serializeLoc(OS, N->Loc);
      OS << "\n";
    }

    // Wires sorted by id.
    std::vector<const NetWire *> SortedWires;
    for (const NetWire &W : F->Wires)
      SortedWires.push_back(&W);
    std::sort(SortedWires.begin(), SortedWires.end(),
              [](const NetWire *A, const NetWire *B) { return A->Id < B->Id; });

    for (const NetWire *W : SortedWires) {
      OS << "  wire " << W->Id << " : " << W->Type.str();
      OS << " from " << W->Producer.NodeId << ":" << W->Producer.PortIndex;
      OS << " to " << W->Consumer.NodeId << ":" << W->Consumer.PortIndex;
      OS << "\n";
    }
    OS << "end\n";
  }
  return OS.str();
}

//===----------------------------------------------------------------------===//
// Parser for "loom-net-ir v1" (strict: any deviation fails with an error)
//===----------------------------------------------------------------------===//

namespace {

bool parseQuoted(std::string_view &Text, std::string &Out) {
  // Skip leading whitespace.
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  if (Text.empty() || Text.front() != '"')
    return false;
  Text.remove_prefix(1);
  Out.clear();
  while (!Text.empty() && Text.front() != '"') {
    if (Text.front() == '\\') {
      Text.remove_prefix(1);
      if (Text.empty())
        return false;
      switch (Text.front()) {
      case '\\': Out += '\\'; break;
      case '"': Out += '"'; break;
      case 'n': Out += '\n'; break;
      default: return false;
      }
      Text.remove_prefix(1);
    } else {
      Out += Text.front();
      Text.remove_prefix(1);
    }
  }
  if (Text.empty())
    return false;
  Text.remove_prefix(1); // closing quote
  return true;
}

bool parseUint(std::string_view &Text, std::uint32_t &Out) {
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  std::uint32_t Val = 0;
  bool Any = false;
  while (!Text.empty() && Text.front() >= '0' && Text.front() <= '9') {
    Val = Val * 10 + static_cast<std::uint32_t>(Text.front() - '0');
    Text.remove_prefix(1);
    Any = true;
  }
  if (!Any)
    return false;
  Out = Val;
  return true;
}

bool parseToken(std::string_view &Text, std::string &Out) {
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  size_t End = 0;
  while (End < Text.size() && Text[End] != ' ' && Text[End] != '\t' &&
         Text[End] != '\n' && Text[End] != '\r')
    ++End;
  if (End == 0)
    return false;
  Out = std::string(Text.substr(0, End));
  Text.remove_prefix(End);
  return true;
}

bool parseType(std::string_view Tok, NetType &Out) {
  if (Tok == "f32") { Out = NetType::f32(); return true; }
  if (Tok == "f64") { Out = NetType::f64(); return true; }
  if (Tok == "bool") { Out = NetType::boolean(); return true; }
  if (Tok == "IoToken") { Out = NetType::effectToken(); return true; }
  if (Tok.size() >= 2 && (Tok[0] == 'i' || Tok[0] == 'u')) {
    bool Signed = Tok[0] == 'i';
    std::uint32_t W = 0;
    const char *Begin = Tok.data() + 1;
    const char *End = Tok.data() + Tok.size();
    auto Result = std::from_chars(Begin, End, W);
    if (Result.ec == std::errc() && Result.ptr == End &&
        (W == 8 || W == 16 || W == 32)) {
      Out = NetType::n32(W, Signed);
      return true;
    }
    return false;
  }
  if (Tok.front() == '{') {
    // Aggregate: {t1,t2,...}
    std::vector<NetType> Fields;
    std::string Inner = std::string(Tok.substr(1, Tok.size() - 2));
    std::istringstream ISS(Inner);
    std::string Field;
    while (std::getline(ISS, Field, ',')) {
      NetType FT;
      if (!parseType(Field, FT))
        return false;
      Fields.push_back(FT);
    }
    Out = NetType::aggregate(std::move(Fields));
    return true;
  }
  if (Tok.front() == '<' && Tok.find("unique_ptr<") == 0) {
    std::string Inner = std::string(Tok.substr(11, Tok.size() - 12));
    NetType Pointee;
    if (!parseType(Inner, Pointee))
      return false;
    Out = NetType::uniquePtr(Pointee);
    return true;
  }
  if (Tok.front() == '<') {
    // Variant: <t1|t2|...>
    std::vector<NetType> Alts;
    std::string Inner = std::string(Tok.substr(1, Tok.size() - 2));
    std::istringstream ISS(Inner);
    std::string Alt;
    while (std::getline(ISS, Alt, '|')) {
      NetType AT;
      if (!parseType(Alt, AT))
        return false;
      Alts.push_back(AT);
    }
    Out = NetType::variant(std::move(Alts));
    return true;
  }
  return false;
}

bool parseLoc(std::string_view Tok, NetSourceLoc &Out) {
  if (Tok == "-")
    return true; // invalid loc
  // Format: file:line:col (split from the right so file may contain ':')
  size_t LastColon = Tok.rfind(':');
  if (LastColon == std::string_view::npos)
    return false;
  size_t SecondLast = Tok.rfind(':', LastColon - 1);
  if (SecondLast == std::string_view::npos)
    return false;
  Out.File = std::string(Tok.substr(0, SecondLast));
  {
    const char *LB = Tok.data() + SecondLast + 1;
    const char *LE = Tok.data() + LastColon;
    auto R1 = std::from_chars(LB, LE, Out.Line);
    if (R1.ec != std::errc() || R1.ptr != LE)
      return false;
    const char *CB = Tok.data() + LastColon + 1;
    const char *CE = Tok.data() + Tok.size();
    auto R2 = std::from_chars(CB, CE, Out.Column);
    if (R2.ec != std::errc() || R2.ptr != CE)
      return false;
  }
  return true;
}

bool parseWireList(std::string_view &Text, std::vector<std::uint32_t> &Out) {
  // Format: [1,2,3] or []
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  if (Text.empty() || Text.front() != '[')
    return false;
  Text.remove_prefix(1);
  Out.clear();
  while (!Text.empty() && Text.front() != ']') {
    std::uint32_t Id;
    if (!parseUint(Text, Id))
      return false;
    Out.push_back(Id);
    if (!Text.empty() && Text.front() == ',')
      Text.remove_prefix(1);
  }
  if (Text.empty())
    return false;
  Text.remove_prefix(1); // ']'
  return true;
}

bool parseStringList(std::string_view &Text, std::vector<std::string> &Out) {
  // Format: ["nameA","nameB"] or [] — strict: commas required between
  // elements, no trailing comma (Watchdog F7).
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  if (Text.empty() || Text.front() != '[')
    return false;
  Text.remove_prefix(1);
  Out.clear();
  // Skip whitespace after '['.
  while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
    Text.remove_prefix(1);
  // Empty list: []
  if (!Text.empty() && Text.front() == ']') {
    Text.remove_prefix(1);
    return true;
  }
  // Parse first element (must be a quoted string).
  while (true) {
    std::string S;
    if (!parseQuoted(Text, S))
      return false;
    Out.push_back(std::move(S));
    // Skip whitespace after the quoted string.
    while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
      Text.remove_prefix(1);
    if (Text.empty())
      return false;
    if (Text.front() == ']') {
      Text.remove_prefix(1);
      return true;
    }
    if (Text.front() != ',')
      return false; // strict: comma required between elements
    Text.remove_prefix(1); // consume ','
    // Skip whitespace after ','.
    while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
      Text.remove_prefix(1);
    // After a comma, another quoted string must follow (no trailing comma).
    if (Text.empty() || Text.front() == ']')
      return false; // strict: no trailing comma
  }
}

} // namespace

bool NetModule::parse(std::string_view Text, NetModule &Out, std::string &Error) {
  Out = NetModule();
  size_t LineNo = 0;

  auto Fail = [&](const std::string &Msg) {
    Error = "line " + std::to_string(LineNo) + ": " + Msg;
    return false;
  };

  // Header.
  {
    size_t NL = Text.find('\n');
    std::string_view Header = Text.substr(0, NL);
    ++LineNo;
    if (Header != "loom-net-ir v1")
      return Fail("expected 'loom-net-ir v1' header");
    Text.remove_prefix(NL == std::string_view::npos ? Text.size() : NL + 1);
  }

  NetFunction Current;
  bool InFunction = false;

  while (!Text.empty()) {
    size_t NL = Text.find('\n');
    std::string_view Line = Text.substr(0, NL);
    ++LineNo;
    Text.remove_prefix(NL == std::string_view::npos ? Text.size() : NL + 1);

    // Strip trailing \r.
    if (!Line.empty() && Line.back() == '\r')
      Line.remove_suffix(1);
    if (Line.empty())
      continue;

    std::string_view Rest = Line;
    std::string Tok;
    if (!parseToken(Rest, Tok))
      continue;

    if (Tok == "function") {
      if (InFunction)
        return Fail("nested 'function' before 'end'");
      InFunction = true;
      Current = NetFunction();
      std::string Name;
      if (!parseQuoted(Rest, Name))
        return Fail("expected quoted function name");
      Current.QualifiedName = Name;
      std::string LocTok;
      if (!parseQuoted(Rest, LocTok))
        return Fail("expected quoted location");
      if (!parseLoc(LocTok, Current.Loc))
        return Fail("bad location: " + LocTok);
      // effect "..."
      if (!parseToken(Rest, Tok) || Tok != "effect")
        return Fail("expected 'effect'");
      std::string Eff;
      if (!parseQuoted(Rest, Eff))
        return Fail("expected quoted effect summary");
      Current.EffectSummary = Eff;
      // hasio true|false (Stage B CORE-1: transitive IO-effect marking;
      // mandatory — a header without it is corrupted/old-format IR).
      if (!parseToken(Rest, Tok) || Tok != "hasio")
        return Fail("expected 'hasio'");
      std::string HasIOTok;
      if (!parseToken(Rest, HasIOTok))
        return Fail("expected 'true' or 'false' after 'hasio'");
      if (HasIOTok == "true") {
        Current.HasIO = true;
      } else if (HasIOTok == "false") {
        Current.HasIO = false;
      } else {
        return Fail("bad hasio value: " + HasIOTok);
      }
      continue;
    }

    if (Tok == "end") {
      if (!InFunction)
        return Fail("'end' without 'function'");
      Out.Functions.push_back(std::move(Current));
      InFunction = false;
      continue;
    }

    if (!InFunction)
      return Fail("record outside function: " + Tok);

    if (Tok == "params") {
      Current.ParamTypes.clear();
      while (!Rest.empty()) {
        while (!Rest.empty() && (Rest.front() == ' ' || Rest.front() == '\t'))
          Rest.remove_prefix(1);
        if (Rest.empty())
          break;
        std::string TTok;
        if (!parseToken(Rest, TTok))
          break;
        NetType T;
        if (!parseType(TTok, T))
          return Fail("bad param type: " + TTok);
        Current.ParamTypes.push_back(T);
      }
      continue;
    }

    if (Tok == "returns") {
      Current.ReturnTypes.clear();
      while (!Rest.empty()) {
        while (!Rest.empty() && (Rest.front() == ' ' || Rest.front() == '\t'))
          Rest.remove_prefix(1);
        if (Rest.empty())
          break;
        std::string TTok;
        if (!parseToken(Rest, TTok))
          break;
        NetType T;
        if (!parseType(TTok, T))
          return Fail("bad return type: " + TTok);
        Current.ReturnTypes.push_back(T);
      }
      continue;
    }

    if (Tok == "node") {
      NetNode N;
      if (!parseUint(Rest, N.Id))
        return Fail("expected node id");
      std::string KindTok;
      if (!parseToken(Rest, KindTok))
        return Fail("expected node kind");
      if (!parseNodeKind(KindTok, N.Kind))
        return Fail("unknown node kind: " + KindTok);
      // : type
      if (!parseToken(Rest, Tok) || Tok != ":")
        return Fail("expected ':'");
      std::string TypeTok;
      if (!parseToken(Rest, TypeTok))
        return Fail("expected node type");
      if (!parseType(TypeTok, N.Type))
        return Fail("bad node type: " + TypeTok);
      // Optional fields.
      while (!Rest.empty()) {
        while (!Rest.empty() && (Rest.front() == ' ' || Rest.front() == '\t'))
          Rest.remove_prefix(1);
        if (Rest.empty())
          break;
        std::string Key;
        if (!parseToken(Rest, Key))
          break;
        if (Key == "op") {
          std::string OpTok;
          if (!parseToken(Rest, OpTok))
            return Fail("expected op label");
          if (!parsePrimOp(OpTok, N.Op))
            return Fail("unknown primop: " + OpTok);
        } else if (Key == "value") {
          std::uint64_t Val = 0;
          while (!Rest.empty() && (Rest.front() == ' ' || Rest.front() == '\t'))
            Rest.remove_prefix(1);
          const char *VB = Rest.data();
          const char *VE = Rest.data() + Rest.size();
          auto VR = std::from_chars(VB, VE, Val);
          if (VR.ec != std::errc())
            return Fail("bad const value");
          Rest.remove_prefix(VR.ptr - VB);
          N.ConstValue = Val;
        } else if (Key == "valuehi") {
          while (!Rest.empty() && (Rest.front() == ' ' || Rest.front() == '\t'))
            Rest.remove_prefix(1);
          const char *VB = Rest.data();
          const char *VE = Rest.data() + Rest.size();
          auto VR = std::from_chars(VB, VE, N.ConstValueHigh);
          if (VR.ec != std::errc())
            return Fail("bad const valuehi");
          Rest.remove_prefix(VR.ptr - VB);
        } else if (Key == "index") {
          if (!parseUint(Rest, N.FieldIndex))
            return Fail("expected field index");
        } else if (Key == "callee") {
          if (!parseQuoted(Rest, N.CalleeName))
            return Fail("expected quoted callee");
        } else if (Key == "in") {
          if (!parseWireList(Rest, N.InputWires))
            return Fail("bad input wire list");
        } else if (Key == "out") {
          if (!parseWireList(Rest, N.OutputWires))
            return Fail("bad output wire list");
        } else if (Key == "subnets") {
          if (!parseStringList(Rest, N.SubNets))
            return Fail("bad subnets list");
        } else if (Key == "loc") {
          std::string LocTok;
          if (!parseQuoted(Rest, LocTok))
            return Fail("expected quoted loc");
          if (!parseLoc(LocTok, N.Loc))
            return Fail("bad loc: " + LocTok);
        } else {
          return Fail("unknown node key: " + Key);
        }
      }
      Current.Nodes.push_back(std::move(N));
      continue;
    }

    if (Tok == "wire") {
      NetWire W;
      if (!parseUint(Rest, W.Id))
        return Fail("expected wire id");
      if (!parseToken(Rest, Tok) || Tok != ":")
        return Fail("expected ':'");
      std::string TypeTok;
      if (!parseToken(Rest, TypeTok))
        return Fail("expected wire type");
      if (!parseType(TypeTok, W.Type))
        return Fail("bad wire type: " + TypeTok);
      if (!parseToken(Rest, Tok) || Tok != "from")
        return Fail("expected 'from'");
      std::string ProdTok;
      if (!parseToken(Rest, ProdTok))
        return Fail("expected producer port");
      size_t Colon = ProdTok.find(':');
      if (Colon == std::string::npos)
        return Fail("bad producer port: " + ProdTok);
      {
        const char *NB = ProdTok.data();
        const char *NE = ProdTok.data() + Colon;
        auto R1 = std::from_chars(NB, NE, W.Producer.NodeId);
        if (R1.ec != std::errc() || R1.ptr != NE)
          return Fail("bad producer port: " + ProdTok);
        const char *PB = ProdTok.data() + Colon + 1;
        const char *PE = ProdTok.data() + ProdTok.size();
        auto R2 = std::from_chars(PB, PE, W.Producer.PortIndex);
        if (R2.ec != std::errc() || R2.ptr != PE)
          return Fail("bad producer port: " + ProdTok);
      }
      if (!parseToken(Rest, Tok) || Tok != "to")
        return Fail("expected 'to'");
      std::string ConsTok;
      if (!parseToken(Rest, ConsTok))
        return Fail("expected consumer port");
      Colon = ConsTok.find(':');
      if (Colon == std::string::npos)
        return Fail("bad consumer port: " + ConsTok);
      {
        const char *NB = ConsTok.data();
        const char *NE = ConsTok.data() + Colon;
        auto R1 = std::from_chars(NB, NE, W.Consumer.NodeId);
        if (R1.ec != std::errc() || R1.ptr != NE)
          return Fail("bad consumer port: " + ConsTok);
        const char *PB = ConsTok.data() + Colon + 1;
        const char *PE = ConsTok.data() + ConsTok.size();
        auto R2 = std::from_chars(PB, PE, W.Consumer.PortIndex);
        if (R2.ec != std::errc() || R2.ptr != PE)
          return Fail("bad consumer port: " + ConsTok);
      }
      Current.Wires.push_back(std::move(W));
      continue;
    }

    return Fail("unknown record: " + Tok);
  }

  if (InFunction)
    return Fail("unterminated function (missing 'end')");
  return true;
}

} // namespace loom::middleend

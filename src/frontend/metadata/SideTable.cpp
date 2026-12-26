//===- SideTable.cpp - Loom frontend metadata side table ---------*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203). Implementation of the deterministic
// "loom-side-table v1" text format declared in SideTable.h. See README.md in
// this directory for the format specification.
//
//===----------------------------------------------------------------------===//

#include "SideTable.h"

#include <algorithm>
#include <sstream>
#include <utility>

namespace loom::metadata {

const char *toString(TypeClass C) {
  switch (C) {
  case TypeClass::Scalar:
    return "scalar";
  case TypeClass::Aggregate:
    return "aggregate";
  case TypeClass::Array:
    return "array";
  case TypeClass::Variant:
    return "variant";
  case TypeClass::UniquePtr:
    return "unique_ptr";
  case TypeClass::EffectToken:
    return "effect_token";
  case TypeClass::Unsupported:
    return "unsupported";
  }
  return "unsupported";
}

const char *toString(RefKind K) {
  switch (K) {
  case RefKind::None:
    return "value";
  case RefKind::Exclusive:
    return "exclusive-ref";
  case RefKind::ReadOnly:
    return "readonly-ref";
  case RefKind::RvalueRef:
    return "rvalue-ref";
  case RefKind::UnsupportedRef:
    return "unsupported-ref";
  }
  return "unsupported-ref";
}

const char *toString(EffectSummary S) {
  switch (S) {
  case EffectSummary::Pure:
    return "pure";
  case EffectSummary::ReadOnly:
    return "readonly";
  case EffectSummary::Effectful:
    return "effectful";
  case EffectSummary::Unknown:
    return "unknown";
  }
  return "unknown";
}

void SideTable::addFunction(FunctionRecord Record) {
  Functions_.push_back(std::move(Record));
}

const FunctionRecord *SideTable::findFunction(std::string_view QualifiedName) const {
  for (const FunctionRecord &F : Functions_) {
    if (F.QualifiedName == QualifiedName)
      return &F;
  }
  return nullptr;
}

namespace {

std::string quote(const std::string &S) {
  std::string Out = "\"";
  for (const char C : S) {
    switch (C) {
    case '\\':
      Out += "\\\\";
      break;
    case '"':
      Out += "\\\"";
      break;
    case '\n':
      Out += "\\n";
      break;
    default:
      Out += C;
    }
  }
  Out += "\"";
  return Out;
}

std::string locString(const SourceLocation &L) {
  std::string Out = L.File;
  Out += ":";
  Out += std::to_string(L.Line);
  Out += ":";
  Out += std::to_string(L.Column);
  Out += ":";
  Out += std::to_string(L.Offset);
  return Out;
}

std::string flagsString(const TypeInfo &T) {
  std::string Out;
  Out += "copyable=";
  Out += (T.Copyable ? "1" : "0");
  Out += " linear=";
  Out += (T.LinearOnly ? "1" : "0");
  Out += " erasable=";
  Out += (T.Erasable ? "1" : "0");
  Out += " net=";
  Out += (T.NetResident ? "1" : "0");
  return Out;
}

/// "<class> <flags> \"<spelling>\"" - 6 tokens when tokenized.
std::string typeInfoTokens(const TypeInfo &T) {
  std::string Out = toString(T.Class);
  Out += " ";
  Out += flagsString(T);
  Out += " ";
  Out += quote(T.Spelling);
  return Out;
}

// ------------------------------- parsing -------------------------------

bool tokenize(const std::string &Line, std::vector<std::string> &Tokens,
              std::string &Error) {
  Tokens.clear();
  size_t I = 0;
  while (I < Line.size()) {
    while (I < Line.size() && (Line[I] == ' ' || Line[I] == '\t'))
      ++I;
    if (I >= Line.size())
      break;
    if (Line[I] == '"') {
      ++I;
      std::string Tok;
      bool Closed = false;
      while (I < Line.size()) {
        const char C = Line[I];
        if (C == '"') {
          Closed = true;
          ++I;
          break;
        }
        if (C == '\\') {
          ++I;
          if (I >= Line.size()) {
            Error = "unterminated escape sequence";
            return false;
          }
          const char E = Line[I];
          switch (E) {
          case '\\':
            Tok += '\\';
            break;
          case '"':
            Tok += '"';
            break;
          case 'n':
            Tok += '\n';
            break;
          default:
            Error = "unknown escape sequence";
            return false;
          }
          ++I;
          continue;
        }
        Tok += C;
        ++I;
      }
      if (!Closed) {
        Error = "unterminated quoted string";
        return false;
      }
      Tokens.push_back(std::move(Tok));
    } else {
      const size_t Start = I;
      while (I < Line.size() && Line[I] != ' ' && Line[I] != '\t')
        ++I;
      Tokens.push_back(Line.substr(Start, I - Start));
    }
  }
  return true;
}

bool parseUint(const std::string &S, std::uint32_t &Out) {
  if (S.empty())
    return false;
  std::uint64_t V = 0;
  for (const char C : S) {
    if (C < '0' || C > '9')
      return false;
    V = V * 10 + static_cast<std::uint64_t>(C - '0');
    if (V > 0xFFFFFFFFull)
      return false;
  }
  Out = static_cast<std::uint32_t>(V);
  return true;
}

/// Parses "file:line:col:offset", splitting from the right so that file
/// names may themselves contain ':'.
bool parseLoc(const std::string &Tok, SourceLocation &Out) {
  const size_t P3 = Tok.rfind(':');
  if (P3 == std::string::npos || P3 == 0)
    return false;
  const size_t P2 = Tok.rfind(':', P3 - 1);
  if (P2 == std::string::npos || P2 == 0)
    return false;
  const size_t P1 = Tok.rfind(':', P2 - 1);
  if (P1 == std::string::npos)
    return false;
  Out.File = Tok.substr(0, P1);
  return parseUint(Tok.substr(P1 + 1, P2 - P1 - 1), Out.Line) &&
         parseUint(Tok.substr(P2 + 1, P3 - P2 - 1), Out.Column) &&
         parseUint(Tok.substr(P3 + 1), Out.Offset);
}

bool parseBoolFlag(const std::string &Tok, const char *Prefix, bool &Out) {
  const std::string P = std::string(Prefix) + "=";
  if (Tok.compare(0, P.size(), P) != 0)
    return false;
  const std::string V = Tok.substr(P.size());
  if (V == "1") {
    Out = true;
    return true;
  }
  if (V == "0") {
    Out = false;
    return true;
  }
  return false;
}

bool parseTypeClass(const std::string &S, TypeClass &Out) {
  if (S == "scalar") Out = TypeClass::Scalar;
  else if (S == "aggregate") Out = TypeClass::Aggregate;
  else if (S == "array") Out = TypeClass::Array;
  else if (S == "variant") Out = TypeClass::Variant;
  else if (S == "unique_ptr") Out = TypeClass::UniquePtr;
  else if (S == "effect_token") Out = TypeClass::EffectToken;
  else if (S == "unsupported") Out = TypeClass::Unsupported;
  else return false;
  return true;
}

bool parseRefKind(const std::string &S, RefKind &Out) {
  if (S == "value") Out = RefKind::None;
  else if (S == "exclusive-ref") Out = RefKind::Exclusive;
  else if (S == "readonly-ref") Out = RefKind::ReadOnly;
  else if (S == "rvalue-ref") Out = RefKind::RvalueRef;
  else if (S == "unsupported-ref") Out = RefKind::UnsupportedRef;
  else return false;
  return true;
}

bool parseEffectSummary(const std::string &S, EffectSummary &Out) {
  if (S == "pure") Out = EffectSummary::Pure;
  else if (S == "readonly") Out = EffectSummary::ReadOnly;
  else if (S == "effectful") Out = EffectSummary::Effectful;
  else if (S == "unknown") Out = EffectSummary::Unknown;
  else return false;
  return true;
}

/// Consumes 6 tokens starting at Start: class, 4 flags, spelling.
bool parseTypeInfo(const std::vector<std::string> &Tok, size_t Start,
                   TypeInfo &Out) {
  if (Start + 6 > Tok.size())
    return false;
  if (!parseTypeClass(Tok[Start], Out.Class))
    return false;
  if (!parseBoolFlag(Tok[Start + 1], "copyable", Out.Copyable))
    return false;
  if (!parseBoolFlag(Tok[Start + 2], "linear", Out.LinearOnly))
    return false;
  if (!parseBoolFlag(Tok[Start + 3], "erasable", Out.Erasable))
    return false;
  if (!parseBoolFlag(Tok[Start + 4], "net", Out.NetResident))
    return false;
  Out.Spelling = Tok[Start + 5];
  return true;
}

} // namespace

std::string SideTable::serialize() const {
  std::vector<const FunctionRecord *> Ordered;
  Ordered.reserve(Functions_.size());
  for (const FunctionRecord &F : Functions_)
    Ordered.push_back(&F);
  std::sort(Ordered.begin(), Ordered.end(),
            [](const FunctionRecord *A, const FunctionRecord *B) {
              if (A->Loc.File != B->Loc.File)
                return A->Loc.File < B->Loc.File;
              if (A->Loc.Offset != B->Loc.Offset)
                return A->Loc.Offset < B->Loc.Offset;
              return A->QualifiedName < B->QualifiedName;
            });

  std::string Out;
  Out += "loom-side-table v1\n";
  for (const FunctionRecord *F : Ordered) {
    Out += "function ";
    Out += quote(F->QualifiedName);
    Out += " ";
    Out += quote(locString(F->Loc));
    Out += "\n";
    Out += "  return ";
    Out += toString(F->ReturnKind);
    Out += " ";
    Out += typeInfoTokens(F->ReturnType);
    Out += " ";
    Out += quote(F->ReturnSpelling);
    Out += "\n";
    if (!F->HasObjectParam) {
      Out += "  object none\n";
    } else {
      Out += "  object ";
      Out += toString(F->ObjectKind);
      Out += " ";
      Out += typeInfoTokens(F->ObjectType);
      Out += "\n";
    }
    for (const ParamRecord &P : F->Params) {
      Out += "  param ";
      Out += std::to_string(P.Index);
      Out += " ";
      Out += quote(P.Name);
      Out += " ";
      Out += toString(P.Kind);
      Out += " ";
      Out += typeInfoTokens(P.Type);
      Out += " ";
      Out += quote(P.OriginalSpelling);
      Out += " ";
      Out += quote(locString(P.Loc));
      Out += "\n";
    }
    Out += "  effect ";
    Out += toString(F->Effect);
    Out += " ";
    Out += quote(F->EffectDetail);
    Out += "\n";
    Out += "end\n";
  }
  return Out;
}

bool SideTable::parse(std::string_view Text, SideTable &Out, std::string &Error) {
  Out = SideTable();
  Error.clear();
  std::istringstream Input{std::string(Text)};
  std::string Line;
  size_t LineNo = 0;
  bool Ok = true;
  auto Fail = [&](const std::string &Msg) {
    Error = "line " + std::to_string(LineNo) + ": " + Msg;
    Ok = false;
  };

  if (!std::getline(Input, Line)) {
    Error = "empty input";
    return false;
  }
  ++LineNo;
  if (!Line.empty() && Line.back() == '\r')
    Line.pop_back();
  if (Line != "loom-side-table v1") {
    Error = "line 1: missing or unsupported header (expected "
            "\"loom-side-table v1\")";
    return false;
  }

  FunctionRecord Current;
  bool InFunction = false;
  bool SawEffect = false;
  while (Ok && std::getline(Input, Line)) {
    ++LineNo;
    if (!Line.empty() && Line.back() == '\r')
      Line.pop_back();
    if (Line.empty())
      continue;
    std::vector<std::string> Tok;
    std::string TokError;
    if (!tokenize(Line, Tok, TokError)) {
      Fail(TokError);
      break;
    }
    if (Tok.empty())
      continue;
    const std::string &Head = Tok[0];
    if (Head == "function") {
      if (InFunction) {
        Fail("nested function record");
        break;
      }
      if (Tok.size() != 3) {
        Fail("function record expects 3 tokens");
        break;
      }
      Current = FunctionRecord();
      Current.QualifiedName = Tok[1];
      if (!parseLoc(Tok[2], Current.Loc)) {
        Fail("bad function location");
        break;
      }
      InFunction = true;
      SawEffect = false;
    } else if (Head == "return") {
      if (!InFunction) {
        Fail("return record outside function");
        break;
      }
      if (Tok.size() != 9) {
        Fail("return record expects 9 tokens");
        break;
      }
      if (!parseRefKind(Tok[1], Current.ReturnKind)) {
        Fail("bad return refkind");
        break;
      }
      if (!parseTypeInfo(Tok, 2, Current.ReturnType)) {
        Fail("bad return type info");
        break;
      }
      Current.ReturnSpelling = Tok[8];
    } else if (Head == "object") {
      if (!InFunction) {
        Fail("object record outside function");
        break;
      }
      if (Tok.size() == 2 && Tok[1] == "none") {
        Current.HasObjectParam = false;
        Current.ObjectKind = RefKind::None;
        Current.ObjectType = TypeInfo();
      } else if (Tok.size() == 8) {
        Current.HasObjectParam = true;
        if (!parseRefKind(Tok[1], Current.ObjectKind)) {
          Fail("bad object refkind");
          break;
        }
        if (!parseTypeInfo(Tok, 2, Current.ObjectType)) {
          Fail("bad object type info");
          break;
        }
      } else {
        Fail("object record expects 2 or 8 tokens");
        break;
      }
    } else if (Head == "param") {
      if (!InFunction) {
        Fail("param record outside function");
        break;
      }
      if (Tok.size() != 12) {
        Fail("param record expects 12 tokens");
        break;
      }
      ParamRecord P;
      if (!parseUint(Tok[1], P.Index)) {
        Fail("bad param index");
        break;
      }
      P.Name = Tok[2];
      if (!parseRefKind(Tok[3], P.Kind)) {
        Fail("bad param refkind");
        break;
      }
      if (!parseTypeInfo(Tok, 4, P.Type)) {
        Fail("bad param type info");
        break;
      }
      P.OriginalSpelling = Tok[10];
      if (!parseLoc(Tok[11], P.Loc)) {
        Fail("bad param location");
        break;
      }
      Current.Params.push_back(std::move(P));
    } else if (Head == "effect") {
      if (!InFunction) {
        Fail("effect record outside function");
        break;
      }
      if (Tok.size() != 3) {
        Fail("effect record expects 3 tokens");
        break;
      }
      if (!parseEffectSummary(Tok[1], Current.Effect)) {
        Fail("bad effect summary");
        break;
      }
      Current.EffectDetail = Tok[2];
      SawEffect = true;
    } else if (Head == "end") {
      if (!InFunction) {
        Fail("end record outside function");
        break;
      }
      if (Tok.size() != 1) {
        Fail("end record expects 1 token");
        break;
      }
      if (!SawEffect) {
        Fail("function record missing effect line");
        break;
      }
      Out.addFunction(std::move(Current));
      Current = FunctionRecord();
      InFunction = false;
    } else {
      Fail("unrecognized record type \"" + Head + "\"");
      break;
    }
  }
  if (Ok && InFunction)
    Fail("unterminated function record");
  return Ok;
}

} // namespace loom::metadata

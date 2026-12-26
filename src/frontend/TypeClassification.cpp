//===- TypeClassification.cpp - Shared Loom type classes -----*- C++ -*-===//
//
// Loom Phase 1. See TypeClassification.h for the contract and the
// recursive-tree coinductive convention. Hoisted to the shared
// src/frontend/ location by consolidated ticket T-301a (2026-12-25).
//
//===----------------------------------------------------------------------===//

#include "TypeClassification.h"

#include "clang/AST/DeclTemplate.h"
#include "clang/AST/TemplateBase.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

#include <string>

namespace loom {

namespace {

/// Maximum fixpoint iterations for the recursive-tree convention. The
/// classification lattice per record is three booleans, so a handful of
/// iterations suffices in practice; if the result has not stabilized we
/// return the accumulated conservative (AND-ed) result.
constexpr unsigned kMaxClassificationIterations = 8;

/// Returns the CXXRecordDecl for QT after stripping sugar, or nullptr.
const clang::CXXRecordDecl *recordDeclFor(clang::QualType QT,
                                          clang::ASTContext &Ctx) {
  clang::QualType Canon = Ctx.getCanonicalType(QT);
  if (Canon.isNull())
    return nullptr;
  return Canon->getAsCXXRecordDecl();
}

/// Returns the ClassTemplateSpecializationDecl for RD if it is a
/// specialization of the class template with the given qualified name
/// (e.g. "std::unique_ptr"). Matching ignores inline namespaces (finding 11).
const clang::ClassTemplateSpecializationDecl *
specializationNamed(const clang::CXXRecordDecl *RD, llvm::StringRef QualifiedName) {
  if (!RD)
    return nullptr;
  const auto *CTSD = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(RD);
  if (!CTSD)
    return nullptr;
  if (!loomQualifiedNameEquals(CTSD, QualifiedName))
    return nullptr;
  return CTSD;
}

const clang::ClassTemplateSpecializationDecl *
specializationNamed(clang::QualType QT, clang::ASTContext &Ctx,
                    llvm::StringRef QualifiedName) {
  return specializationNamed(recordDeclFor(QT, Ctx), QualifiedName);
}

/// True if QT names std::default_delete<...>.
bool isDefaultDelete(clang::QualType QT, clang::ASTContext &Ctx) {
  const clang::CXXRecordDecl *RD = recordDeclFor(QT, Ctx);
  if (!RD)
    return false;
  return loomQualifiedNameEquals(RD, "std::default_delete");
}

/// Applies Fn to every TYPE template argument of Args, expanding Pack
/// arguments (review finding 1 / T-205: variadic specializations such as
/// std::variant expose a single Pack-kind argument via getTemplateArgs();
/// calling getAsType() on it asserts/crashes). Non-type arguments
/// (Integral, Expression, ...) are skipped by this type-oriented walk;
/// callers that need them inspect Args directly with kind checks.
template <typename Fn>
void forEachTypeTemplateArg(const clang::TemplateArgumentList &Args, Fn &&F) {
  for (unsigned I = 0; I < Args.size(); ++I) {
    const clang::TemplateArgument &A = Args.get(I);
    switch (A.getKind()) {
    case clang::TemplateArgument::Type:
      F(A.getAsType());
      break;
    case clang::TemplateArgument::Pack:
      for (const clang::TemplateArgument &P : A.getPackAsArray()) {
        if (P.getKind() == clang::TemplateArgument::Type)
          F(P.getAsType());
      }
      break;
    default:
      break; // Integral/Expression/...: not a type argument
    }
  }
}

} // namespace

//===----------------------------------------------------------------------===//
// EffectTokenRegistry (explicit registry only; review finding 14)
//===----------------------------------------------------------------------===//

EffectTokenRegistry::EffectTokenRegistry() {
  // Lane C's intrinsics.hpp declares inet::IoToken as THE effect token of
  // the initial subset; pre-register it so default-constructed registries
  // (driver, frontend actions) classify it correctly. The consolidated
  // allowlist inventory (spec 2.1/7) extends this set.
  registerEffectToken("inet::IoToken");
}

bool EffectTokenRegistry::registerEffectToken(llvm::StringRef QualifiedName) {
  for (const std::string &Name : RegisteredNames) {
    if (Name == QualifiedName)
      return false;
  }
  RegisteredNames.push_back(QualifiedName.str());
  return true;
}

bool EffectTokenRegistry::isEffectToken(const clang::CXXRecordDecl *RD) const {
  if (!RD)
    return false;
  for (const std::string &Name : RegisteredNames) {
    if (loomQualifiedNameEquals(RD, Name))
      return true;
  }
  return false;
}

//===----------------------------------------------------------------------===//
// Qualified-name matching (review finding 11: libc++ inline namespaces)
//===----------------------------------------------------------------------===//

bool loomQualifiedNameEquals(const clang::NamedDecl *ND,
                             llvm::StringRef Expected) {
  if (!ND)
    return false;
  // Split Expected into components, innermost first: "std::move" ->
  // ["move", "std"].
  llvm::SmallVector<llvm::StringRef, 4> Parts;
  llvm::StringRef Rest = Expected;
  while (true) {
    size_t Pos = Rest.rfind("::");
    if (Pos == llvm::StringRef::npos) {
      Parts.push_back(Rest);
      break;
    }
    Parts.push_back(Rest.substr(Pos + 2));
    Rest = Rest.take_front(Pos);
  }
  if (Parts.empty())
    return false;
  // getName() asserts on non-identifier names (operators, constructors,
  // conversion functions); bail out via getIdentifier() instead. This is
  // reachable from isStdMove/std::get checks on any callee, including
  // overloaded operators such as unique_ptr::operator*.
  const clang::IdentifierInfo *II = ND->getIdentifier();
  if (!II || II->getName() != Parts[0])
    return false;
  size_t Idx = 1; // next expected namespace component, innermost first
  for (const clang::DeclContext *DC = ND->getDeclContext(); DC && Idx < Parts.size();
       DC = DC->getParent()) {
    if (const auto *NS = llvm::dyn_cast<clang::NamespaceDecl>(DC)) {
      if (NS->isInline())
        continue; // libc++ std::__1 etc.: skip inline namespaces
      if (NS->getName() != Parts[Idx])
        return false;
      ++Idx;
    } else if (llvm::isa<clang::TranslationUnitDecl>(DC)) {
      break;
    } else if (DC->isTransparentContext()) {
      continue; // linkage specifications etc.
    } else {
      return false; // record/enum context: not a plain qualified name
    }
  }
  return Idx == Parts.size();
}

//===----------------------------------------------------------------------===//
// Classification
//===----------------------------------------------------------------------===//

namespace {

struct ClassificationState {
  ClassificationState(clang::ASTContext &Ctx, const EffectTokenRegistry &Tokens)
      : Ctx(Ctx), Tokens(Tokens) {}

  clang::ASTContext &Ctx;
  const EffectTokenRegistry &Tokens;
  /// Per-record results from the previous fixpoint iteration; used as the
  /// tentative value when a recursive cycle re-enters an in-progress record.
  llvm::DenseMap<const clang::CXXRecordDecl *, LoomTypeInfo> PreviousResults;
  /// Results computed during the current iteration.
  llvm::DenseMap<const clang::CXXRecordDecl *, LoomTypeInfo> CurrentResults;
};

LoomTypeInfo classifyImpl(clang::QualType QT, ClassificationState &State,
                          llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *>
                              &InProgress);

/// Tentative result for a record re-entered while it is still being
/// classified (recursive owned tree). Copyable=false is always safe because
/// C++ recursion is only expressible through std::unique_ptr, which is
/// linear-only; Erasable=true is the coinductive hypothesis that the
/// fixpoint iteration in classifyLoomType confirms or refutes.
LoomTypeInfo tentativeRecursiveResult() {
  LoomTypeInfo Info;
  Info.Class = LoomTypeClass::Aggregate;
  Info.Copyable = false;
  Info.LinearOnly = true;
  Info.Erasable = true;
  Info.NetResident = true;
  return Info;
}

LoomTypeInfo classifyRecord(const clang::CXXRecordDecl *RD,
                            ClassificationState &State,
                            llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *>
                                &InProgress) {
  if (!RD)
    return LoomTypeInfo{};

  // Effect tokens: linear-only and NOT erasable (spec section 1, 4.2.6).
  if (State.Tokens.isEffectToken(RD)) {
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::EffectToken;
    Info.Copyable = false;
    Info.LinearOnly = true;
    Info.Erasable = false;
    Info.NetResident = true;
    return Info;
  }

  // std::unique_ptr<T> with default deleter: linear-only, erasable iff the
  // pointee is erasable (spec section 1, 3.1, 4.4). Template-argument kinds
  // are checked before getAsType() (review finding 1: never call getAsType
  // on a non-Type argument).
  if (const auto *CTSD = specializationNamed(RD, "std::unique_ptr")) {
    const clang::TemplateArgumentList &Args = CTSD->getTemplateArgs();
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::UniquePtr;
    Info.NetResident = true;
    Info.Copyable = false;
    Info.LinearOnly = true;
    if (Args.size() >= 1 &&
        Args.get(0).getKind() == clang::TemplateArgument::Type) {
      clang::QualType Pointee = Args.get(0).getAsType();
      // Array form std::unique_ptr<T[]> is forbidden (spec section 3.2).
      if (!Pointee.isNull() && !Pointee->isArrayType()) {
        LoomTypeInfo PointeeInfo =
            classifyImpl(Pointee, State, InProgress);
        Info.Erasable = PointeeInfo.Erasable;
        if (PointeeInfo.Class == LoomTypeClass::Unsupported)
          Info.Class = LoomTypeClass::Unsupported;
      }
    }
    if (Args.size() >= 2) {
      if (Args.get(1).getKind() != clang::TemplateArgument::Type ||
          !isDefaultDelete(Args.get(1).getAsType(), State.Ctx))
        Info.Class = LoomTypeClass::Unsupported; // custom deleter: Lane A rejects
    }
    State.CurrentResults[RD] = Info;
    return Info;
  }

  // std::array<T, N>: aggregate-like (spec section 3.1). Argument 0 is the
  // element type; argument 1 is the (Integral) extent and is not read here.
  if (const auto *CTSD = specializationNamed(RD, "std::array")) {
    const clang::TemplateArgumentList &Args = CTSD->getTemplateArgs();
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::Array;
    Info.NetResident = true;
    Info.Copyable = true;
    Info.Erasable = true;
    if (Args.size() >= 1 &&
        Args.get(0).getKind() == clang::TemplateArgument::Type) {
      LoomTypeInfo ElemInfo =
          classifyImpl(Args.get(0).getAsType(), State, InProgress);
      Info.Copyable = ElemInfo.Copyable;
      Info.Erasable = ElemInfo.Erasable;
      if (ElemInfo.Class == LoomTypeClass::Unsupported)
        Info.Class = LoomTypeClass::Unsupported;
    }
    Info.LinearOnly = Info.NetResident && !Info.Copyable;
    State.CurrentResults[RD] = Info;
    return Info;
  }

  // std::variant<Alts...>: tagged union (spec section 3.1). Copy duplicates
  // the active alternative; a linear-only alternative makes the variant
  // non-copyable (spec section 4.2.3-4). FIX for review finding 1 / T-205:
  // variadic specializations expose their arguments as a single Pack-kind
  // argument via getTemplateArgs(); iterate the pack elements with
  // forEachTypeTemplateArg instead of calling getAsType() on the Pack.
  if (const auto *CTSD = specializationNamed(RD, "std::variant")) {
    const clang::TemplateArgumentList &Args = CTSD->getTemplateArgs();
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::Variant;
    Info.NetResident = true;
    Info.Copyable = true;
    Info.Erasable = true;
    forEachTypeTemplateArg(Args, [&](clang::QualType Alt) {
      if (Alt.isNull())
        return;
      LoomTypeInfo AltInfo = classifyImpl(Alt, State, InProgress);
      Info.Copyable = Info.Copyable && AltInfo.Copyable;
      Info.Erasable = Info.Erasable && AltInfo.Erasable;
      if (AltInfo.Class == LoomTypeClass::Unsupported)
        Info.Class = LoomTypeClass::Unsupported;
    });
    Info.LinearOnly = Info.NetResident && !Info.Copyable;
    State.CurrentResults[RD] = Info;
    return Info;
  }

  // Ordinary aggregate: struct/class of supported value fields.
  if (RD->isCompleteDefinition()) {
    if (InProgress.count(RD)) {
      // Recursive cycle: use the previous iteration's result if available,
      // else the coinductive tentative value.
      auto It = State.PreviousResults.find(RD);
      if (It != State.PreviousResults.end())
        return It->second;
      return tentativeRecursiveResult();
    }
    InProgress.insert(RD);
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::Aggregate;
    Info.NetResident = true;
    Info.Copyable = true;
    Info.Erasable = true;
    for (const clang::FieldDecl *Field : RD->fields()) {
      LoomTypeInfo FieldInfo =
          classifyImpl(Field->getType(), State, InProgress);
      if (FieldInfo.Class == LoomTypeClass::Unsupported) {
        // Reference fields, raw pointers, etc. are rejected by Lane A
        // (spec section 3.2); mark the containing type Unsupported so Lane B
        // stays out of the way of the subset diagnostic.
        Info.Class = LoomTypeClass::Unsupported;
        Info.Copyable = false;
        Info.Erasable = false;
        Info.LinearOnly = false;
        Info.NetResident = false;
        InProgress.erase(RD);
        State.CurrentResults[RD] = Info;
        return Info;
      }
      Info.Copyable = Info.Copyable && FieldInfo.Copyable;
      Info.Erasable = Info.Erasable && FieldInfo.Erasable;
    }
    Info.LinearOnly = Info.NetResident && !Info.Copyable;
    InProgress.erase(RD);
    State.CurrentResults[RD] = Info;
    return Info;
  }

  return LoomTypeInfo{};
}

LoomTypeInfo classifyImpl(clang::QualType QT, ClassificationState &State,
                          llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *>
                              &InProgress) {
  if (QT.isNull())
    return LoomTypeInfo{};

  clang::QualType Canon = State.Ctx.getCanonicalType(QT);

  // References and pointers are outside the initial subset (spec 3.2);
  // Lane A rejects them. Lane B classifies them Unsupported.
  if (Canon->isReferenceType() || Canon->isPointerType())
    return LoomTypeInfo{};

  // Scalars and enums: copyable and erasable (spec section 1, 3.1). Width
  // approval against the pinned scalar mapping is enforced elsewhere
  // (Phase 0 scalar mapping / Lane A subset validation), not here.
  if (Canon->isBooleanType() || Canon->isCharType() ||
      Canon->isIntegerType() || Canon->isFloatingType() ||
      Canon->isEnumeralType()) {
    LoomTypeInfo Info;
    Info.Class = LoomTypeClass::Scalar;
    Info.Copyable = true;
    Info.LinearOnly = false;
    Info.Erasable = true;
    Info.NetResident = true;
    return Info;
  }

  if (const clang::CXXRecordDecl *RD = Canon->getAsCXXRecordDecl())
    return classifyRecord(RD, State, InProgress);

  return LoomTypeInfo{};
}

} // namespace

LoomTypeInfo classifyLoomType(clang::QualType QT, clang::ASTContext &Ctx,
                              const EffectTokenRegistry &Tokens,
                              llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *>
                                  &InProgress) {
  ClassificationState State{Ctx, Tokens};
  return classifyImpl(QT, State, InProgress);
}

LoomTypeInfo classifyLoomType(clang::QualType QT, clang::ASTContext &Ctx,
                              const EffectTokenRegistry &Tokens) {
  // Fixpoint iteration for the recursive-tree coinductive convention: each
  // iteration feeds the previous iteration's per-record results back in as
  // the tentative values for cycle re-entry. We accumulate the conservative
  // (AND-ed) result across iterations so an unstabilized classification
  // can never become more permissive than any iteration suggested.
  ClassificationState State{Ctx, Tokens};
  LoomTypeInfo Accumulated;
  bool HaveAccumulated = false;
  LoomTypeInfo Previous;
  bool HavePrevious = false;

  for (unsigned Iter = 0; Iter < kMaxClassificationIterations; ++Iter) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> InProgress;
    State.CurrentResults.clear();
    LoomTypeInfo Cur = classifyImpl(QT, State, InProgress);

    if (!HaveAccumulated) {
      Accumulated = Cur;
      HaveAccumulated = true;
    } else {
      Accumulated.Copyable = Accumulated.Copyable && Cur.Copyable;
      Accumulated.LinearOnly = Accumulated.LinearOnly || Cur.LinearOnly;
      Accumulated.Erasable = Accumulated.Erasable && Cur.Erasable;
      if (Cur.Class == LoomTypeClass::Unsupported)
        Accumulated.Class = LoomTypeClass::Unsupported;
      Accumulated.NetResident =
          Accumulated.NetResident && Cur.NetResident;
    }

    if (HavePrevious && Cur.Copyable == Previous.Copyable &&
        Cur.LinearOnly == Previous.LinearOnly &&
        Cur.Erasable == Previous.Erasable &&
        Cur.Class == Previous.Class)
      break; // stabilized
    Previous = Cur;
    HavePrevious = true;
    State.PreviousResults = State.CurrentResults;
  }
  return Accumulated;
}

//===----------------------------------------------------------------------===//
// Predicates
//===----------------------------------------------------------------------===//

bool isApprovedUniquePtr(clang::QualType QT, clang::ASTContext &Ctx) {
  const auto *CTSD = specializationNamed(QT, Ctx, "std::unique_ptr");
  if (!CTSD)
    return false;
  const clang::TemplateArgumentList &Args = CTSD->getTemplateArgs();
  if (Args.size() < 2)
    return false;
  if (Args.get(0).getKind() != clang::TemplateArgument::Type ||
      Args.get(1).getKind() != clang::TemplateArgument::Type)
    return false;
  clang::QualType Pointee = Args.get(0).getAsType();
  if (Pointee.isNull() || Pointee->isArrayType())
    return false; // array form forbidden
  return isDefaultDelete(Args.get(1).getAsType(), Ctx);
}

bool isStdVariant(clang::QualType QT, clang::ASTContext &Ctx) {
  return specializationNamed(QT, Ctx, "std::variant") != nullptr;
}

bool isStdArray(clang::QualType QT, clang::ASTContext &Ctx) {
  return specializationNamed(QT, Ctx, "std::array") != nullptr;
}

clang::QualType uniquePtrPointeeType(clang::QualType QT,
                                     clang::ASTContext &Ctx) {
  const auto *CTSD = specializationNamed(QT, Ctx, "std::unique_ptr");
  if (!CTSD)
    return clang::QualType();
  const clang::TemplateArgumentList &Args = CTSD->getTemplateArgs();
  if (Args.size() < 1 ||
      Args.get(0).getKind() != clang::TemplateArgument::Type)
    return clang::QualType();
  return Args.get(0).getAsType();
}

} // namespace loom

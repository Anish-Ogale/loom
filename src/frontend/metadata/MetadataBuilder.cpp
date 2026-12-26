//===- MetadataBuilder.cpp - Clang AST -> metadata side table hook -*- C++ -*-===//
//
// Loom Phase 1, Lane C (ticket T-203). Implements the hook declared in
// MetadataBuilder.h. See README.md in this directory for the recording
// contract, the v1 limitations, and the Phase 2 consumption contract.
//
//===----------------------------------------------------------------------===//

#include "MetadataBuilder.h"

#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/PrettyPrinter.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/StringRef.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace loom::metadata {

EffectOracleFn defaultEffectOracle() {
  return [](const clang::FunctionDecl *Callee) -> EffectSummary {
    // Current approved intrinsic inventory (include/inet/intrinsics.hpp,
    // T-203): every inet::io_* operation is effectful. Everything unresolved
    // is Unknown: missing summaries are NOT proof of purity (spec 6.2).
    // Production wiring should use makeAllowlistEffectOracle() instead
    // (AllowlistEffectOracle.h), which also resolves allowlisted std
    // operations (std::move, std::visit, ...) through Lane A's OD-3
    // allowlist purity metadata.
    if (Callee == nullptr)
      return EffectSummary::Unknown;
    const std::string QName = Callee->getQualifiedNameAsString();
    if (llvm::StringRef(QName).starts_with("inet::io_"))
      return EffectSummary::Effectful;
    return EffectSummary::Unknown;
  };
}

namespace {

std::string spell(clang::QualType QT, const clang::ASTContext &Ctx) {
  clang::PrintingPolicy Policy(Ctx.getLangOpts());
  return QT.getAsString(Policy);
}

SourceLocation convertLoc(clang::SourceLocation Loc,
                          const clang::SourceManager &SM) {
  SourceLocation Out;
  if (Loc.isInvalid())
    return Out;
  const clang::SourceLocation SpellingLoc = SM.getSpellingLoc(Loc);
  Out.File = SM.getFilename(SpellingLoc).str();
  Out.Line = SM.getSpellingLineNumber(SpellingLoc);
  Out.Column = SM.getSpellingColumnNumber(SpellingLoc);
  Out.Offset = SM.getFileOffset(SpellingLoc);
  return Out;
}

struct FunctionScan {
  const clang::FunctionDecl *Decl = nullptr;
  std::string QualifiedName;
  bool OracleDecided = false;
  bool HasDirectEffect = false;
  std::vector<std::string> DirectEffectReasons;
  std::vector<std::string> UnknownCalleeReasons;
  std::vector<const clang::FunctionDecl *> CalleeEdges;
};

/// Collects the function definitions to record. Template patterns are
/// skipped but their instantiations ARE recorded (spec section 2.3: only the
/// resulting specialized constructs must conform). Functions whose pattern or
/// parent record lives in a system header are skipped (calls to them resolve
/// through the effect oracle instead), which keeps std-library internals out
/// of the table while keeping inet public-header instantiations in it.
class FunctionCollector
    : public clang::RecursiveASTVisitor<FunctionCollector> {
public:
  explicit FunctionCollector(const clang::SourceManager &SM) : SM_(SM) {}

  bool shouldVisitTemplateInstantiations() const { return true; }

  bool VisitFunctionDecl(clang::FunctionDecl *D) {
    if (D->isImplicit() || !D->isThisDeclarationADefinition())
      return true;
    if (D->getBuiltinID() != 0)
      return true;
    if (D->getDescribedFunctionTemplate() != nullptr)
      return true; // pattern; instantiations are separate decls
    if (inSystemHeader(D))
      return true;
    Functions.push_back(D);
    return true;
  }

  std::vector<clang::FunctionDecl *> Functions;

private:
  bool inSystemHeader(const clang::FunctionDecl *D) const {
    if (SM_.isInSystemHeader(D->getLocation()))
      return true;
    if (const auto *MD = llvm::dyn_cast<clang::CXXMethodDecl>(D)) {
      // Member of a (possibly specialized) class: the record location is the
      // pattern location, which identifies std-library classes.
      if (SM_.isInSystemHeader(MD->getParent()->getLocation()))
        return true;
    }
    if (const auto *Info = D->getTemplateSpecializationInfo()) {
      if (const auto *Pattern = Info->getTemplate()) {
        if (SM_.isInSystemHeader(Pattern->getLocation()))
          return true;
      }
    }
    return false;
  }

  const clang::SourceManager &SM_;
};

/// Scans one function body for direct effects, unresolved callees, and edges
/// to other recorded functions.
class BodyScanner : public clang::RecursiveASTVisitor<BodyScanner> {
public:
  BodyScanner(const std::set<const clang::FunctionDecl *> &Recorded,
              const EffectOracleFn &Oracle)
      : Recorded_(Recorded), Oracle_(Oracle) {}

  bool VisitCallExpr(clang::CallExpr *CE) {
    if (Current_ == nullptr)
      return true;
    const clang::FunctionDecl *Callee = CE->getDirectCallee();
    if (Callee == nullptr) {
      Current_->UnknownCalleeReasons.push_back("indirect call");
      return true;
    }
    if (Recorded_.count(Callee) != 0) {
      // Self-recursion does not block purity; mutual recursion stays Unknown
      // (documented v1 limitation, README.md).
      if (Callee != Current_->Decl)
        Current_->CalleeEdges.push_back(Callee);
      return true;
    }
    const std::string QName = Callee->getQualifiedNameAsString();
    switch (Oracle_(Callee)) {
    case EffectSummary::Effectful:
      Current_->HasDirectEffect = true;
      Current_->DirectEffectReasons.push_back("calls " + QName);
      break;
    case EffectSummary::Pure:
      break; // allowlisted pure external (oracle-injected)
    case EffectSummary::ReadOnly:
    case EffectSummary::Unknown:
      Current_->UnknownCalleeReasons.push_back("unresolved callee " + QName);
      break;
    }
    return true;
  }

  FunctionScan *Current_ = nullptr;

private:
  const std::set<const clang::FunctionDecl *> &Recorded_;
  const EffectOracleFn &Oracle_;
};

std::string joinReasons(std::vector<std::string> Reasons) {
  std::sort(Reasons.begin(), Reasons.end());
  Reasons.erase(std::unique(Reasons.begin(), Reasons.end()), Reasons.end());
  std::string Out;
  for (const std::string &R : Reasons) {
    if (!Out.empty())
      Out += "; ";
    Out += R;
  }
  if (Out.size() > 240) {
    Out.resize(240);
    Out += "...";
  }
  return Out;
}

} // namespace

MetadataBuilder::MetadataBuilder(clang::ASTContext &Ctx, ClassifyFn Classify,
                                 EffectOracleFn Oracle)
    : Ctx_(Ctx), Classify_(std::move(Classify)), Oracle_(std::move(Oracle)) {}

void MetadataBuilder::fillInterface(clang::QualType QT, RefKind &Kind,
                                    TypeInfo &Info) {
  // Walk typedef/elaborated sugar down to the genuine reference node so the
  // pointee keeps its template-argument sugar: the classifier dispatches the
  // approved std templates from the sugared TemplateSpecializationType.
  clang::QualType S = QT;
  for (unsigned I = 0; I < 64; ++I) {
    const bool IsRefNode = S->isReferenceType();
    clang::QualType Next = S.getSingleStepDesugaredType(Ctx_);
    if (Next.isNull() || Next == S)
      break; // genuine node (reference or not): stop
    if (IsRefNode)
      break; // sugar that already reads as a reference: stop
    S = Next;
  }
  if (S->isLValueReferenceType()) {
    const clang::QualType Pointee = S->getPointeeType();
    Kind = Pointee.isConstQualified() ? RefKind::ReadOnly : RefKind::Exclusive;
    Info = Classify_(Pointee);
  } else if (S->isRValueReferenceType()) {
    Kind = RefKind::RvalueRef;
    Info = Classify_(S->getPointeeType());
  } else if (S->isReferenceType()) {
    Kind = RefKind::UnsupportedRef;
    Info = Classify_(S->getPointeeType());
  } else {
    Kind = RefKind::None;
    Info = Classify_(QT);
  }
}

void MetadataBuilder::build(const clang::TranslationUnitDecl &TU) {
  const clang::SourceManager &SM = Ctx_.getSourceManager();

  FunctionCollector Collector(SM);
  Collector.TraverseDecl(const_cast<clang::TranslationUnitDecl *>(&TU));

  std::set<const clang::FunctionDecl *> Recorded;
  std::vector<FunctionScan> Scans;
  Scans.reserve(Collector.Functions.size());
  for (const clang::FunctionDecl *D : Collector.Functions) {
    Recorded.insert(D);
    FunctionScan Scan;
    Scan.Decl = D;
    Scan.QualifiedName = D->getQualifiedNameAsString();
    Scans.push_back(std::move(Scan));
  }

  BodyScanner Scanner(Recorded, Oracle_);
  for (FunctionScan &Scan : Scans) {
    Scanner.Current_ = &Scan;
    if (Scan.Decl->hasBody())
      Scanner.TraverseStmt(Scan.Decl->getBody());
    Scanner.Current_ = nullptr;
  }

  // Own-oracle pre-pass: an allowlisted operation's summary comes from the
  // oracle contract, not from its (opaque) body.
  std::map<const clang::FunctionDecl *, EffectSummary> Summary;
  for (FunctionScan &Scan : Scans) {
    const EffectSummary Own = Oracle_(Scan.Decl);
    if (Own == EffectSummary::Effectful) {
      Summary[Scan.Decl] = EffectSummary::Effectful;
      Scan.OracleDecided = true;
      Scan.HasDirectEffect = true;
      Scan.DirectEffectReasons.push_back("approved effect intrinsic");
    } else if (Own == EffectSummary::Pure) {
      Summary[Scan.Decl] = EffectSummary::Pure;
      Scan.OracleDecided = true;
    } else {
      Summary[Scan.Decl] = EffectSummary::Unknown;
    }
  }

  // Bottom-up fixpoint over recorded callees. Monotone (summaries only move
  // Unknown -> Pure or Unknown -> Effectful), so it terminates within
  // |Scans| + 1 rounds.
  bool Changed = true;
  size_t Rounds = 0;
  while (Changed && Rounds <= Scans.size() + 1) {
    Changed = false;
    ++Rounds;
    for (FunctionScan &Scan : Scans) {
      if (Scan.OracleDecided)
        continue;
      EffectSummary New = EffectSummary::Pure;
      if (Scan.HasDirectEffect) {
        New = EffectSummary::Effectful;
      } else {
        bool AnyEffectful = false;
        bool AnyUnknown = !Scan.UnknownCalleeReasons.empty();
        for (const clang::FunctionDecl *Callee : Scan.CalleeEdges) {
          switch (Summary[Callee]) {
          case EffectSummary::Effectful:
            AnyEffectful = true;
            break;
          case EffectSummary::Unknown:
            AnyUnknown = true;
            break;
          case EffectSummary::Pure:
          case EffectSummary::ReadOnly:
            break;
          }
        }
        if (AnyEffectful)
          New = EffectSummary::Effectful;
        else if (AnyUnknown)
          New = EffectSummary::Unknown;
        else
          New = EffectSummary::Pure;
      }
      if (New != Summary[Scan.Decl]) {
        Summary[Scan.Decl] = New;
        Changed = true;
      }
    }
  }

  // Emit records.
  for (const FunctionScan &Scan : Scans) {
    const clang::FunctionDecl *D = Scan.Decl;
    FunctionRecord R;
    R.QualifiedName = Scan.QualifiedName;
    R.Loc = convertLoc(D->getBeginLoc(), SM);

    // Return interface; the original spelling is preserved even when the
    // return type is a reference (rejected by the subset, but recorded so
    // diagnostics and Phase 2 never lose the source contract).
    const clang::QualType ReturnQT = D->getReturnType();
    R.ReturnSpelling = spell(ReturnQT, Ctx_);
    fillInterface(ReturnQT, R.ReturnKind, R.ReturnType);

    // Implicit object parameter of methods (spec 5.1: non-const this is an
    // exclusive borrow; const this is read-only). The object type is the
    // class type behind `this` (top-level const is stripped by the
    // classifier). Static member functions have NO implicit object parameter
    // (no `this` exists; the IR define carries no object argument) — found by
    // the T-301b IR binding contract on tests/ir_lowering/member_functions.cpp
    // (Util::answer) and fixed here so Phase 2 does not expect a wire pair
    // for a nonexistent object parameter.
    if (const auto *MD = llvm::dyn_cast<clang::CXXMethodDecl>(D)) {
      if (!MD->isStatic()) {
        R.HasObjectParam = true;
        R.ObjectKind = MD->isConst() ? RefKind::ReadOnly : RefKind::Exclusive;
        const clang::QualType ThisQT = MD->getThisType();
        if (!ThisQT.isNull())
          R.ObjectType = Classify_(ThisQT->getPointeeType());
      }
    }

    std::uint32_t Index = 0;
    for (const clang::ParmVarDecl *P : D->parameters()) {
      ParamRecord PR;
      PR.Index = Index++;
      PR.Name = P->getNameAsString();
      PR.Loc = convertLoc(P->getBeginLoc(), SM);
      const clang::QualType QT = P->getType();
      PR.OriginalSpelling = spell(QT, Ctx_);
      fillInterface(QT, PR.Kind, PR.Type);
      R.Params.push_back(std::move(PR));
    }

    R.Effect = Summary[D];
    switch (R.Effect) {
    case EffectSummary::Effectful: {
      std::vector<std::string> Reasons = Scan.DirectEffectReasons;
      if (Reasons.empty()) {
        // Effect propagated through recorded callees: name them.
        for (const clang::FunctionDecl *Callee : Scan.CalleeEdges) {
          if (Summary[Callee] == EffectSummary::Effectful)
            Reasons.push_back("calls " +
                              Callee->getQualifiedNameAsString());
        }
      }
      R.EffectDetail = joinReasons(std::move(Reasons));
      break;
    }
    case EffectSummary::Unknown: {
      std::vector<std::string> Reasons = Scan.UnknownCalleeReasons;
      if (Reasons.empty()) {
        for (const clang::FunctionDecl *Callee : Scan.CalleeEdges) {
          if (Summary[Callee] == EffectSummary::Unknown)
            Reasons.push_back("callee summary unknown: " +
                              Callee->getQualifiedNameAsString());
        }
      }
      R.EffectDetail =
          Reasons.empty()
              ? "summary did not resolve (recursion cycle or oracle gap)"
              : joinReasons(std::move(Reasons));
      break;
    }
    case EffectSummary::Pure:
    case EffectSummary::ReadOnly:
      break;
    }
    Table_.addFunction(std::move(R));
  }
}

MetadataConsumer::MetadataConsumer(ClassifyFn Classify, EffectOracleFn Oracle,
                                   SideTable *Out)
    : Classify_(std::move(Classify)), Oracle_(std::move(Oracle)), Out_(Out) {}

void MetadataConsumer::HandleTranslationUnit(clang::ASTContext &Ctx) {
  ClassifyFn Classify = Classify_;
  if (!Classify) {
    // No classifier injected: conservative fallback — every type
    // classifies Unsupported (spelling preserved). Safe because Phase 2
    // rejects Unsupported values rather than mis-lowering them, but this is
    // NOT the production configuration: the driver must inject the single
    // shared frontend classifier (Lane B's TypeClassification, post-hoist;
    // see MetadataBuilder.h banner and README.md).
    Classify = [&Ctx](clang::QualType QT) {
      TypeInfo T;
      T.Class = TypeClass::Unsupported;
      clang::PrintingPolicy Policy(Ctx.getLangOpts());
      T.Spelling = QT.getAsString(Policy);
      return T;
    };
  }
  EffectOracleFn Oracle = Oracle_;
  if (!Oracle)
    Oracle = defaultEffectOracle();
  MetadataBuilder Builder(Ctx, std::move(Classify), std::move(Oracle));
  Builder.build(*Ctx.getTranslationUnitDecl());
  Table_ = Builder.table();
  if (Out_ != nullptr)
    *Out_ = Table_;
}

MetadataFrontendAction::MetadataFrontendAction(SideTable &Out,
                                               ClassifyFn Classify,
                                               EffectOracleFn Oracle)
    : Out_(Out), Classify_(std::move(Classify)), Oracle_(std::move(Oracle)) {}

std::unique_ptr<clang::ASTConsumer>
MetadataFrontendAction::CreateASTConsumer(clang::CompilerInstance &CI,
                                          llvm::StringRef InFile) {
  (void)CI;
  (void)InFile;
  return std::make_unique<MetadataConsumer>(Classify_, Oracle_, &Out_);
}

} // namespace loom::metadata

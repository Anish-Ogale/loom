//===- LoomNamespaceUtils.h - Shared namespace-identity helpers -*- C++ -*-===//
//
// Loom Phase 1, consolidated integration ticket T-301a (2026-12-25).
//
// Single shared implementation of the namespace-identity helpers that lanes
// A (subset, effects, opaque) previously triplicated as file-local statics /
// member functions ("kept in sync with the copies in ..." comments). Hoisted
// here per the T-301a ODR-dedup scope: ONE implementation, inline linkage,
// so a monolithic link can never duplicate or drift these symbols.
//
// Semantics:
//   - Namespace MEMBERSHIP is keyed on SYMBOL IDENTITY (decl-context chain),
//     never on file paths (OD-3 symbol-keyed opacity, re-review fix attempt 2).
//   - OPACITY TRUST is additionally gated on the canonical Loom public-header
//     path (closeout ticket T-304, 2026-12-25): isInLoomPublicHeader below is
//     the ONLY path consult, and it grants trust exclusively to the real
//     include/inet/*.hpp files reached through the driver's LOOM_INCLUDE_DIR.
//     Symbol identity alone never grants opacity: a user file that declares
//     an allowlisted inet:: root inside namespace inet gets NO opacity and
//     is fully checked (rule-3c residual closed).
//   - Inline namespaces (libc++ std::__1, libstdc++ std::__cxx11) are
//     skipped by stdRootName so both host standard libraries resolve to the
//     same logical root name (re-review LOW item R2-8c).
//
// PD-1 note: pure interaction nets only. Nothing here relates to
// native-code regions, outlining, runtime_ffi, or extrinsics.
//
//===----------------------------------------------------------------------===//

#ifndef LOOM_FRONTEND_LOOMNAMESPACEUTILS_H
#define LOOM_FRONTEND_LOOMNAMESPACEUTILS_H

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/Basic/SourceManager.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"

#include <string>
#include <system_error>

#ifndef LOOM_INCLUDE_DIR
#define LOOM_INCLUDE_DIR "include"
#endif

namespace loom {

/// True if D sits inside the namespace named Name (including inline
/// namespaces) or is that namespace's declaration itself.
inline bool isInNamespace(const clang::Decl *D, llvm::StringRef Name) {
  if (const auto *ND = clang::dyn_cast<clang::NamespaceDecl>(D))
    if (ND->getName() == Name)
      return true;
  for (const clang::DeclContext *DC = D->getDeclContext(); DC;
       DC = DC->getParent()) {
    if (const auto *ND = clang::dyn_cast<clang::NamespaceDecl>(DC))
      if (ND->getName() == Name)
        return true;
  }
  return false;
}

/// True if D sits inside namespace std (including inline namespaces such as
/// std::__1 / std::__cxx11) or is the std namespace declaration itself.
inline bool isInStdNamespace(const clang::Decl *D) {
  return isInNamespace(D, "std");
}

/// True if D sits inside namespace inet (the Loom public namespace) or is
/// the inet namespace declaration itself. Symbol identity only — never
/// file paths.
inline bool isInInetNamespace(const clang::Decl *D) {
  return isInNamespace(D, "inet");
}

/// True if D is an implicit instantiation of a std/inet template (as
/// opposed to a user-written declaration or specialization in those
/// namespaces). Hoisted from opaque/OpaqueAllowlist.cpp (closeout T-304) so
/// every lane shares ONE implementation: the subset and effects lanes need
/// the same library-internal pruning the opaque lane performs.
inline bool isImplicitOpaqueInstantiation(const clang::Decl *D) {
  using namespace clang;
  if (const auto *Spec = dyn_cast<ClassTemplateSpecializationDecl>(D)) {
    TemplateSpecializationKind K = Spec->getSpecializationKind();
    return K == TSK_ImplicitInstantiation || K == TSK_Undeclared;
  }
  if (const auto *Spec = dyn_cast<VarTemplateSpecializationDecl>(D)) {
    TemplateSpecializationKind K = Spec->getSpecializationKind();
    return K == TSK_ImplicitInstantiation || K == TSK_Undeclared;
  }
  if (const auto *FD = dyn_cast<FunctionDecl>(D)) {
    // NB: TSK_Undeclared is NOT included here — it is also the kind of
    // ordinary non-template functions, which must not be mistaken for
    // library instantiations (a user-written function in namespace std/inet
    // must still be diagnosed). Members of implicitly instantiated class
    // templates are additionally protected by isInImplicitOpaqueInstantiation
    // below and by their header location.
    return FD->getTemplateSpecializationKind() == TSK_ImplicitInstantiation;
  }
  return false;
}

/// True if D belongs to an implicit instantiation of a class template:
/// D itself is one (isImplicitOpaqueInstantiation) or its decl-context
/// chain contains an implicitly instantiated ClassTemplateSpecializationDecl.
/// Members of implicit instantiations can carry USER-FILE locations (the
/// point of instantiation), so header-location checks alone do not prune
/// them; this guard does. Callers must already have established that D is
/// under namespace std/inet — user templates' own instantiations must stay
/// fully checked (spec §2.3), so this guard is only sound inside the opaque
/// namespaces. (Closeout T-304, 2026-12-25.)
inline bool isInImplicitOpaqueInstantiation(const clang::Decl *D) {
  using namespace clang;
  if (isImplicitOpaqueInstantiation(D))
    return true;
  for (const DeclContext *DC = D->getDeclContext(); DC; DC = DC->getParent()) {
    if (const auto *Spec = dyn_cast<ClassTemplateSpecializationDecl>(DC)) {
      TemplateSpecializationKind K = Spec->getSpecializationKind();
      if (K == TSK_ImplicitInstantiation || K == TSK_Undeclared)
        return true;
    }
  }
  return false;
}

/// True if the declaration's location is inside a system header.
inline bool isInSystemHeader(const clang::Decl *D,
                             const clang::ASTContext &Ctx) {
  clang::SourceLocation Loc = D->getLocation();
  if (Loc.isInvalid())
    return false;
  const clang::SourceManager &SM = Ctx.getSourceManager();
  return SM.isInSystemHeader(SM.getFileLoc(Loc));
}

/// True if D's expansion location lives inside the canonical Loom
/// public-header directory (<LOOM_INCLUDE_DIR>/inet/), i.e. the real
/// include/inet/core.hpp, tree.hpp, intrinsics.hpp reached through the
/// driver's include path (closeout T-304, 2026-12-25).
///
/// This is the ONLY file-path consult in the frontend, and it grants opacity
/// trust exclusively to those canonical headers: a user file that merely
/// declares allowlisted inet:: symbols inside namespace inet is NOT in this
/// directory and gets no opacity (rule-3c residual closed). Paths are
/// canonicalized with real_path (symlinks resolved) and compared as a
/// directory prefix, so a sibling directory named e.g. "inet-old" or a user
/// file named "inet/core.hpp" elsewhere does not match.
inline bool isInLoomPublicHeader(const clang::Decl *D,
                                 const clang::ASTContext &Ctx) {
  namespace fs = llvm::sys::fs;
  namespace path = llvm::sys::path;
  clang::SourceLocation Loc = D->getLocation();
  if (Loc.isInvalid())
    return false;
  const clang::SourceManager &SM = Ctx.getSourceManager();
  clang::SourceLocation ExpLoc = SM.getExpansionLoc(Loc);
  if (ExpLoc.isInvalid())
    return false;
  llvm::StringRef Name = SM.getFilename(ExpLoc);
  if (Name.empty())
    return false;
  llvm::SmallString<256> FilePath(Name);
  llvm::SmallString<256> InetDir(LOOM_INCLUDE_DIR);
  path::append(InetDir, "inet");
  llvm::SmallString<256> RealFile, RealDir;
  std::error_code FileEC = fs::real_path(FilePath, RealFile);
  std::error_code DirEC = fs::real_path(InetDir, RealDir);
  // Fall back to the as-given paths (made absolute, dots removed) when
  // real_path fails; LOOM_INCLUDE_DIR is absolute in the CMake build.
  llvm::SmallString<256> AbsFile(FileEC ? FilePath : RealFile);
  llvm::SmallString<256> AbsDir(DirEC ? InetDir : RealDir);
  if (FileEC)
    fs::make_absolute(AbsFile);
  if (DirEC)
    fs::make_absolute(AbsDir);
  path::remove_dots(AbsFile, /*remove_dot_dot=*/true);
  path::remove_dots(AbsDir, /*remove_dot_dot=*/true);
  llvm::StringRef FileS(AbsFile);
  llvm::StringRef DirS(AbsDir);
  if (!FileS.starts_with(DirS))
    return false;
  llvm::StringRef Rest = FileS.drop_front(DirS.size());
  return Rest.starts_with("/") && Rest.size() > 1;
}

/// Extracts the std root name ("std::unique_ptr", "std::chrono", ...) of a
/// declaration, or "" if it is not under namespace std. Inline namespaces
/// are skipped so libc++ std::__1 and libstdc++ std::__cxx11 both resolve
/// to their logical std root. Function DeclContexts are intentionally
/// skipped: for member functions the enclosing record is the std child; for
/// namespace-scope std functions the function itself is the child
/// (D->getName() fallback).
inline std::string stdRootName(const clang::NamedDecl *D) {
  using namespace clang;
  if (!D)
    return "";
  const NamedDecl *Child = nullptr;
  for (const DeclContext *DC = D->getDeclContext(); DC; DC = DC->getParent()) {
    if (DC->isTranslationUnit())
      break;
    if (const auto *ND = dyn_cast<NamespaceDecl>(DC)) {
      if (ND->getName() == "std") {
        if (Child)
          return std::string("std::") + Child->getName().str();
        return std::string("std::") + D->getName().str();
      }
      if (!ND->isInlineNamespace())
        Child = ND;
    } else if (const auto *RD = dyn_cast<RecordDecl>(DC)) {
      if (const auto *Spec = dyn_cast<ClassTemplateSpecializationDecl>(RD))
        Child = Spec->getSpecializedTemplate();
      else
        Child = RD;
    }
  }
  return "";
}

} // namespace loom

#endif // LOOM_FRONTEND_LOOMNAMESPACEUTILS_H

#ifndef LOOM_FRONTEND_EFFECTS_EFFECTSUMMARY_H
#define LOOM_FRONTEND_EFFECTS_EFFECTSUMMARY_H

// Loom Phase 1 — Lane A (T-201): effect summary lattice and side table.
//
// Implements the pure / read-only / effectful summary model of
// docs/00_LANGUAGE_SPEC.md §1 and §6.2 and the frontend side-table output of
// docs/01_ARCHITECTURE.md §4.1/§4.2 ("Effect analysis: compute
// pure/read-only/effectful summaries bottom-up. Unknown callees are not
// pure.").
//
// PD-1 constraint: pure interaction nets only; nothing in this file relates
// to native-code regions, outlining, runtime_ffi or extrinsics.

#include <llvm/ADT/DenseMap.h>
#include <optional>
#include <utility>
#include <vector>

namespace clang {
class FunctionDecl;
} // namespace clang

namespace loom {
namespace frontend {
namespace effects {

/// Effect summary lattice (spec §1, §6.2).
///
/// Ordering is by severity: Pure < ReadOnly < Unknown < Effectful.
/// `join` is the maximum, so a caller is never marked purer than any of its
/// callees. Unknown ranks above ReadOnly deliberately: a callee with no
/// recorded summary is conservatively less known than a callee proven to
/// only read, and "missing summaries MUST NOT be treated as proof of
/// purity" (spec §6.2).
enum class EffectSummary : unsigned {
  /// No observable side effect, does not read mutable external state, same
  /// outputs for the same inputs (spec §1).
  Pure = 0,
  /// Reads mutable external state but performs no writes and no I/O.
  ReadOnly = 1,
  /// Calls at least one callee with no recorded summary. NOT pure; callers
  /// must not treat it as pure (spec §6.2).
  Unknown = 2,
  /// Writes external state or performs observable I/O.
  Effectful = 3,
};

inline EffectSummary joinSummaries(EffectSummary A, EffectSummary B) {
  return static_cast<unsigned>(A) >= static_cast<unsigned>(B) ? A : B;
}

inline const char *toString(EffectSummary S) {
  switch (S) {
  case EffectSummary::Pure:
    return "pure";
  case EffectSummary::ReadOnly:
    return "read-only";
  case EffectSummary::Unknown:
    return "unknown";
  case EffectSummary::Effectful:
    return "effectful";
  }
  return "unknown";
}

/// Frontend side table mapping user functions to their computed effect
/// summaries (architecture §4.2). Iteration order is the deterministic
/// recording order (translation-unit traversal order).
class EffectSummaryTable {
public:
  void record(const clang::FunctionDecl *FD, EffectSummary S) {
    auto It = Index.find(FD);
    if (It != Index.end()) {
      Entries[It->second].second = S;
      return;
    }
    Index[FD] = Entries.size();
    Entries.emplace_back(FD, S);
  }

  std::optional<EffectSummary> lookup(const clang::FunctionDecl *FD) const {
    auto It = Index.find(FD);
    if (It == Index.end())
      return std::nullopt;
    return Entries[It->second].second;
  }

  using Entry = std::pair<const clang::FunctionDecl *, EffectSummary>;
  using const_iterator = std::vector<Entry>::const_iterator;
  const_iterator begin() const { return Entries.begin(); }
  const_iterator end() const { return Entries.end(); }
  size_t size() const { return Entries.size(); }

private:
  llvm::DenseMap<const clang::FunctionDecl *, unsigned> Index;
  std::vector<Entry> Entries;
};

} // namespace effects
} // namespace frontend
} // namespace loom

#endif // LOOM_FRONTEND_EFFECTS_EFFECTSUMMARY_H

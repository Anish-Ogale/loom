//===- OwnershipState.cpp - Path-sensitive ownership state -------*- C++ -*-===//
//
// Loom Phase 1, Lane B (ticket T-202, fix attempt 1). See OwnershipState.h
// for the possibilistic-status contract.
//
//===----------------------------------------------------------------------===//

#include "OwnershipState.h"

namespace loom {
namespace ownership {

MergeResult mergeStates(const OwnershipState &A, const OwnershipState &B) {
  MergeResult Result;

  if (!A.Reachable) {
    Result.State = B;
    return Result;
  }
  if (!B.Reachable) {
    Result.State = A;
    return Result;
  }

  Result.State.Reachable = true;

  for (const auto &KV : A.Values) {
    const clang::VarDecl *VD = KV.first;
    auto ItB = B.Values.find(VD);
    if (ItB == B.Values.end()) {
      Result.State.Values[VD] = KV.second;
      continue;
    }
    // Union of possible statuses (bitwise OR). A join is never itself a
    // violation; uses diagnose the bad case on the path where it occurs.
    Result.State.Values[VD] = KV.second | ItB->second;
  }
  for (const auto &KV : B.Values) {
    if (A.Values.find(KV.first) == A.Values.end())
      Result.State.Values[KV.first] = KV.second;
  }

  return Result;
}

MergeResult mergeStates(llvm::ArrayRef<OwnershipState> States) {
  MergeResult Accum;
  bool First = true;
  for (const OwnershipState &S : States) {
    if (!S.Reachable)
      continue;
    if (First) {
      Accum.State = S;
      First = false;
      continue;
    }
    Accum.State = mergeStates(Accum.State, S).State;
  }
  return Accum;
}

} // namespace ownership
} // namespace loom

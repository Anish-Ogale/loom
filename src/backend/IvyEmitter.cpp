//===- IvyEmitter.cpp - Loom Net IR -> Ivy text emitter -------------------===//
//
// Loom Phase 3 (Stage B), 2026-12-27. See IvyEmitter.h for the emission
// contract and the pinned-commit references.
//
//===----------------------------------------------------------------------===//

#include "IvyEmitter.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

using loom::middleend::NetFunction;
using loom::middleend::NetModule;
using loom::middleend::NetNode;
using loom::middleend::NetNodeKind;
using loom::middleend::NetType;
using loom::middleend::NetTypeKind;
using loom::middleend::NetWire;
using loom::middleend::PrimOp;

namespace loom::backend {
namespace {

/// Per-net emission state.
struct NetEmitter {
  const NetFunction &F;
  const NetModule &M;
  /// Qualified name of the designated entry function (empty when no
  /// iv:main wrapper is emitted). Selected exactly as emitMainWrapper
  /// selects the grafted entry net: qualified-name match against
  /// IvyEmitterOptions::EntryFunction.
  std::string EntryName;
  /// True when this net keeps the implicit (io_in, io_out) interface pair:
  /// IO-bearing functions (HasIO) and the entry function (which always
  /// keeps the IO-root pair regardless of HasIO, per the pinned-runner
  /// contract in IvyEmitter.h). Pure non-entry functions emit no IO pair
  /// slot, no IO portal wires, and no pass-through rewrite (Stage B
  /// CORE-1).
  bool KeepIO = false;
  std::ostringstream Out;
  std::string Err;
  std::uint32_t FreshCounter = 0;

  /// Current implicit IO-context wire name (see IvyEmitter.h contract).
  /// Only meaningful when KeepIO is true.
  std::string CurIO;
  /// IO-chain continuation redirects (Stage B Core 2 Inc 3, mixed IO).
  /// NetIR cannot route effect-token wires through Branch nodes (the
  /// verifier's LOOM-VER-131 fixes Branch arity to condition + arm
  /// params/returns), so the middle-end chains the token wire ACROSS an
  /// IO-arm Branch directly: the pre-branch token wire is consumed by the
  /// post-branch IO op. The emitter, which models the through-arm flow
  /// implicitly, maps the pre-branch wire name to the post-branch context
  /// name (NextIO) here; resolveIOChain follows the map transitively
  /// (sequential IO-arm Branches with no intervening IO op).
  std::map<std::string, std::string> IOContinuation;
  /// Resolves a NetIR token wire name through the IO-continuation
  /// redirects to the emitter's actual current-context name (identity
  /// when no IO-arm Branch precedes — existing chains are unaffected).
  std::string resolveIOChain(std::string Name) const {
    auto It = IOContinuation.find(Name);
    while (It != IOContinuation.end()) {
      Name = It->second;
      It = IOContinuation.find(Name);
    }
    return Name;
  }
  /// io_in / io_out portal wire names (only when KeepIO).
  std::string IOIn, IOOut;
  /// Collected portal wires.
  std::vector<std::string> ParamWires;
  std::vector<std::string> ReturnWires;

  explicit NetEmitter(const NetFunction &Fn, const NetModule &Mod,
                      std::string Entry)
      : F(Fn), M(Mod), EntryName(std::move(Entry)),
        KeepIO(Fn.HasIO ||
               (!EntryName.empty() && Fn.QualifiedName == EntryName)) {}

  bool fail(const std::string &Code, const std::string &Msg) {
    if (Err.empty())
      Err = "[" + Code + "] " + F.QualifiedName + ": " + Msg;
    return false;
  }

  std::string fresh() { return "f" + std::to_string(FreshCounter++); }

  static std::string wireName(std::uint32_t Id) {
    return "w" + std::to_string(Id);
  }

  const NetNode *findNode(std::uint32_t Id) const { return F.findNode(Id); }

  /// Right-nested x-chain over slot tree texts (interface/mirror shapes).
  static std::string chainSlots(const std::vector<std::string> &Slots,
                                std::size_t Index = 0) {
    if (Index + 1 >= Slots.size())
      return Slots[Index];
    return "ivm:x(" + Slots[Index] + " " + chainSlots(Slots, Index + 1) + ")";
  }

  /// Tree over an ordered wire list: empty -> eraser, 1 -> bare wire,
  /// >=2 -> right-nested x-chain ending bare (upstream tuple convention).
  static std::string buildTree(const std::vector<std::string> &Wires,
                                std::size_t Index = 0) {
    if (Wires.empty())
      return "ivm:eraser";
    if (Index + 1 >= Wires.size())
      return Wires[Index];
    return "ivm:x(" + Wires[Index] + " " + buildTree(Wires, Index + 1) + ")";
  }

  /// Maps a PrimOp to its pinned extrinsic label and operand order.
  /// Returns false for ops with no exact pinned primitive.
  struct OpMapping {
    std::string Label;
    bool Swapped = false; ///< pri takes input 1, aux0 takes input 0
  };
  static bool mapPrimOp(PrimOp Op, OpMapping &Out) {
    switch (Op) {
    // Swapped-operand comparisons: a > b === b < a (exact).
    case PrimOp::N32Gt: Out = {"vi:n32:lt", true}; return true;
    case PrimOp::N32Ge: Out = {"vi:n32:le", true}; return true;
    case PrimOp::I32Gt: Out = {"vi:i32:lt", true}; return true;
    case PrimOp::I32Ge: Out = {"vi:i32:le", true}; return true;
    case PrimOp::F32Gt: Out = {"vi:f32:lt", true}; return true;
    case PrimOp::F32Ge: Out = {"vi:f32:le", true}; return true;
    case PrimOp::F64Gt: Out = {"vi:f64:lt", true}; return true;
    case PrimOp::F64Ge: Out = {"vi:f64:le", true}; return true;
    // Legacy legalization ops (no longer produced by the middle-end, which
    // decomposes them into primitive chains; mapped here defensively).
    case PrimOp::Mask8: Out = {"vi:n32:and", false}; return true;
    case PrimOp::Mask16: Out = {"vi:n32:and", false}; return true;
    case PrimOp::ZeroExt8: Out = {"vi:n32:and", false}; return true;
    case PrimOp::ZeroExt16: Out = {"vi:n32:and", false}; return true;
    default: break;
    }
    const char *Label = loom::middleend::toString(Op);
    if (Label[0] == '@')
      return false; // Loom-level label without a direct pinned primitive
    Out = {Label, false};
    return true;
  }

  /// Emits a balanced binary δ tree over the ordered output wires.
  /// kind: ivm:y for copyable scalars, vi:f64:fork split for f64.
  bool emitDupTree(const std::string &Input, const NetType &T,
                   const std::vector<std::string> &Outputs, std::size_t Begin,
                   std::size_t End) {
    const std::size_t N = End - Begin;
    if (N == 0)
      return fail("LOOM-BE-010", "dup node with zero outputs");
    if (N == 1) {
      // Defensive: single-output dup degrades to a wire link.
      Out << Input << " = " << Outputs[Begin] << "\n";
      return true;
    }
    const bool IsF64 = T.kind() == NetTypeKind::F64;
    if (N == 2) {
      if (IsF64)
        Out << Input << " = ivm:ext:split[vi:f64:fork](" << Outputs[Begin]
            << " " << Outputs[Begin + 1] << ")\n";
      else
        Out << Input << " = ivm:y(" << Outputs[Begin] << " "
            << Outputs[Begin + 1] << ")\n";
      return true;
    }
    // Balanced split: ceil(n/2) / floor(n/2) (architecture §5.5).
    const std::size_t Left = (N + 1) / 2;
    const std::string FL = fresh();
    const std::string FR = fresh();
    if (IsF64)
      Out << Input << " = ivm:ext:split[vi:f64:fork](" << FL << " " << FR
          << ")\n";
    else
      Out << Input << " = ivm:y(" << FL << " " << FR << ")\n";
    return emitDupTree(FL, T, Outputs, Begin, Begin + Left) &&
           emitDupTree(FR, T, Outputs, Begin + Left, End);
  }

  /// Emits one node. Returns false on clean-reject (Err set).
  bool emitNode(const NetNode &N) {
    auto W = [&](std::uint32_t Id) { return wireName(Id); };
    switch (N.Kind) {
    case NetNodeKind::Const: {
      if (N.OutputWires.size() != 1)
        return fail("LOOM-BE-011", "const node must have exactly 1 output");
      const std::string OutW = W(N.OutputWires[0]);
      switch (N.Type.kind()) {
      case NetTypeKind::N32:
      case NetTypeKind::Bool:
        Out << OutW << " = ivm:n32#" << N.ConstValue << "\n";
        return true;
      case NetTypeKind::F32:
        Out << OutW << " = ivm:f32#" << N.ConstValue << "\n";
        return true;
      case NetTypeKind::F64: {
        // Boxed f64 literal: two n32 halves + vi:f64:from_bits merge
        // (mirrors upstream construct_f64s, ivm/src/system.rs).
        const std::string Lo = fresh();
        Out << Lo << " = ivm:n32#" << N.ConstValue << "\n";
        Out << Lo << " = ivm:ext:merge[vi:f64:from_bits](ivm:n32#"
            << N.ConstValueHigh << " " << OutW << ")\n";
        return true;
      }
      default:
        return fail("LOOM-BE-012", "const of non-scalar type " +
                                       N.Type.str() + " not emit table");
      }
    }
    case NetNodeKind::Argument:
      return true; // interface portal; no statement
    case NetNodeKind::Return:
      return true; // interface portal; no statement
    case NetNodeKind::IOStart:
    case NetNodeKind::IOFinish:
      return true; // interface boundary; verified by the IO-chain walk
    case NetNodeKind::PrimOpNode: {
      OpMapping Map;
      if (!mapPrimOp(N.Op, Map))
        return fail("LOOM-BE-013", "primop " +
                                       std::string(loom::middleend::toString(
                                           N.Op)) +
                                       " has no exact pinned primitive");
      // Legacy @inet legalization ops mapped to primitive compositions.
      if (N.Op == PrimOp::Mask8 || N.Op == PrimOp::ZeroExt8 ||
          N.Op == PrimOp::Mask16 || N.Op == PrimOp::ZeroExt16) {
        if (N.InputWires.size() != 1 || N.OutputWires.size() != 1)
          return fail("LOOM-BE-011", "mask op arity mismatch");
        const std::uint64_t Mask =
            (N.Op == PrimOp::Mask8 || N.Op == PrimOp::ZeroExt8) ? 0xFF : 0xFFFF;
        Out << W(N.InputWires[0])
            << " = ivm:ext:merge[vi:n32:and](ivm:n32#" << Mask << " "
            << W(N.OutputWires[0]) << ")\n";
        return true;
      }
      if (N.Op == PrimOp::SignExt8 || N.Op == PrimOp::SignExt16) {
        if (N.InputWires.size() != 1 || N.OutputWires.size() != 1)
          return fail("LOOM-BE-011", "sext op arity mismatch");
        const std::uint64_t SignBit =
            (N.Op == PrimOp::SignExt8) ? 0x80 : 0x8000;
        const std::string Mid = fresh();
        Out << W(N.InputWires[0])
            << " = ivm:ext:merge[vi:n32:xor](ivm:n32#" << SignBit << " "
            << Mid << ")\n";
        Out << Mid << " = ivm:ext:merge[vi:n32:sub](ivm:n32#" << SignBit
            << " " << W(N.OutputWires[0]) << ")\n";
        return true;
      }
      if (N.Op == PrimOp::BoolFromI1 || N.Op == PrimOp::I1FromBool) {
        if (N.InputWires.size() != 1 || N.OutputWires.size() != 1)
          return fail("LOOM-BE-011", "bool legalization op arity mismatch");
        Out << W(N.InputWires[0]) << " = " << W(N.OutputWires[0]) << "\n";
        return true;
      }
      // Arity-dispatched emission (pinned runtime arities).
      const std::size_t NI = N.InputWires.size();
      const std::size_t NO = N.OutputWires.size();
      if (NI == 2 && NO == 1) {
        // merge: pri <- first input (or second when swapped), aux0 <- other,
        // aux1 -> output.
        const std::string Pri =
            Map.Swapped ? W(N.InputWires[1]) : W(N.InputWires[0]);
        const std::string Aux =
            Map.Swapped ? W(N.InputWires[0]) : W(N.InputWires[1]);
        Out << Pri << " = ivm:ext:merge[" << Map.Label << "](" << Aux << " "
            << W(N.OutputWires[0]) << ")\n";
        return true;
      }
      if (NI == 1 && NO == 1) {
        // 1-in-1-out: split form with eraser-padded second output (verified
        // against upstream root:io:flush emission).
        Out << W(N.InputWires[0]) << " = ivm:ext:split[" << Map.Label << "]("
            << W(N.OutputWires[0]) << " ivm:eraser)\n";
        return true;
      }
      if (NI == 1 && NO == 2) {
        Out << W(N.InputWires[0]) << " = ivm:ext:split[" << Map.Label << "]("
            << W(N.OutputWires[0]) << " " << W(N.OutputWires[1]) << ")\n";
        return true;
      }
      return fail("LOOM-BE-011", "primop arity " + std::to_string(NI) + "in/" +
                                     std::to_string(NO) +
                                     "out has no pinned encoding");
    }
    case NetNodeKind::Dup: {
      if (N.InputWires.size() != 1 || N.OutputWires.size() < 2)
        return fail("LOOM-BE-010", "dup node must have 1 input and >=2 outputs");
      if (N.Type.kind() == NetTypeKind::EffectToken)
        return fail("LOOM-BE-010", "δ on IoToken (verifier must reject)");
      std::vector<std::string> Outs;
      for (std::uint32_t Ow : N.OutputWires)
        Outs.push_back(W(Ow));
      return emitDupTree(W(N.InputWires[0]), N.Type, Outs, 0, Outs.size());
    }
    case NetNodeKind::Erase: {
      if (N.InputWires.size() != 1)
        return fail("LOOM-BE-010", "erase node must have exactly 1 input");
      const std::string In = W(N.InputWires[0]);
      if (N.Type.kind() == NetTypeKind::F64)
        Out << In
            << " = ivm:ext:split[vi:f64:drop](ivm:eraser ivm:eraser)\n";
      else if (N.Type.isErasable())
        Out << In << " = ivm:eraser\n";
      else
        return fail("LOOM-BE-010", "ε on non-erasable type " + N.Type.str());
      return true;
    }
    case NetNodeKind::IOPrintChar:
    case NetNodeKind::IOPrintByte: {
      if (N.InputWires.size() != 2 || N.OutputWires.size() != 1)
        return fail("LOOM-BE-020", "io_print_* arity mismatch");
      // Mixed-IO continuation: the NetIR token wire may name the pre-branch
      // wire of a preceding IO-arm Branch; resolve it through the
      // IO-continuation redirects (identity for ordinary chains).
      if (resolveIOChain(W(N.InputWires[0])) != CurIO)
        return fail("LOOM-BE-021", "IoToken chain discontinuity at "
                                        "io_print_* (token input is not the "
                                        "current IO context wire)");
      const char *Fn = N.Kind == NetNodeKind::IOPrintChar
                           ? "root:io:print_char"
                           : "root:io:print_byte";
      Out << CurIO << " = ivm:ext:merge[" << Fn << "](" << W(N.InputWires[1])
          << " " << W(N.OutputWires[0]) << ")\n";
      CurIO = W(N.OutputWires[0]);
      return true;
    }
    case NetNodeKind::IOFlush: {
      if (N.InputWires.size() != 1 || N.OutputWires.size() != 1)
        return fail("LOOM-BE-020", "io_flush arity mismatch");
      if (resolveIOChain(W(N.InputWires[0])) != CurIO)
        return fail("LOOM-BE-021", "IoToken chain discontinuity at io_flush");
      // root:io:flush is 1-in-1-out: split form, eraser-padded (verified
      // against upstream :root::IO::flush emission).
      Out << CurIO << " = ivm:ext:split[root:io:flush]("
          << W(N.OutputWires[0]) << " ivm:eraser)\n";
      CurIO = W(N.OutputWires[0]);
      return true;
    }
    case NetNodeKind::IOReadByte:
    case NetNodeKind::IOReadChar:
      return fail("LOOM-BE-022",
                  "io_read_* emission not yet supported: the out-param "
                  "(u32&) lowering is blocked at the middle-end "
                  "RefToWirePair gap (LOOM-MID-021); see phase-3 summary "
                  "blocked-scope record");
    case NetNodeKind::Call: {
      const NetFunction *Callee = M.findFunction(N.CalleeName);
      if (!Callee)
        return fail("LOOM-BE-030", "call to unknown callee '" +
                                       N.CalleeName + "'");
      if (N.CalleeName.empty())
        return fail("LOOM-BE-031", "callee name is empty");
      if (N.InputWires.size() != Callee->ParamTypes.size())
        return fail("LOOM-BE-032", "call arg count " +
                                       std::to_string(N.InputWires.size()) +
                                       " != callee param count " +
                                       std::to_string(Callee->ParamTypes.size()));
      for (const NetType &T : Callee->ParamTypes)
        if (T.kind() == NetTypeKind::EffectToken)
          return fail("LOOM-BE-033",
                      "IoToken-typed call args are not yet supported "
                      "(explicit token flow across call boundaries); see "
                      "phase-3 summary blocked-scope record");
      if (Callee->ReturnTypes.size() != N.OutputWires.size())
        return fail("LOOM-BE-034",
                    "call result wire count " +
                        std::to_string(N.OutputWires.size()) +
                        " != callee return count " +
                        std::to_string(Callee->ReturnTypes.size()) +
                        (Callee->ReturnTypes.size() > 1
                             ? " (multi-result calls carry one output wire "
                               "per return — loop sub-net calls)"
                             : ""));
      for (const NetType &T : Callee->ReturnTypes)
        if (T.kind() == NetTypeKind::EffectToken)
          return fail("LOOM-BE-033", "IoToken-typed call results are not yet "
                                         "supported");
      // Mirror tree: callee interface shape with caller wires. INVARIANT
      // (Watchdog round 1, finding 1): every graft's mirror tree shape must
      // EXACTLY equal the callee's EMITTED interface shape. The interface
      // keeps the IO pair slot when CalleeKeepIO = HasIO || (callee is the
      // designated entry) — the same KeepIO condition the callee's own
      // emission used — so the graft decision keys on CalleeKeepIO, not on
      // HasIO alone (keying on HasIO alone mis-shaped grafts to a pure
      // designated entry: value slots against a pair-carrying interface).
      const bool CalleeKeepIO =
          Callee->HasIO ||
          (!EntryName.empty() && N.CalleeName == EntryName);
      if (Callee->HasIO && !KeepIO)
        return fail("LOOM-BE-081",
                    "pure function (hasio false, non-entry) calls a callee "
                    "whose emitted interface keeps the IO pair ('" +
                        N.CalleeName +
                        "', hasio true); IO-effect marking inconsistency — "
                        "the verifier's LOOM-VER-122 must reject this module");
      std::vector<std::string> Slots;
      std::string NextIO;
      if (Callee->HasIO) {
        // IO-bearing callee (caller KeepIO guaranteed by LOOM-BE-081
        // above): thread the implicit IO context through the leading pair
        // slot — the established IO-callee path. (Callers whose own
        // explicit token chain continues past the call clean-reject with
        // LOOM-BE-021: NetIR cannot route token wires through calls —
        // pre-existing limitation, unchanged from baseline.)
        NextIO = fresh();
        Slots.push_back("ivm:x(" + CurIO + " " + NextIO + ")");
      } else if (CalleeKeepIO) {
        // Pure designated entry as callee: its emitted interface keeps the
        // IO pair slot (entry default) but the callee performs no IO, so
        // the slot is INERT — mirror it with an isolated pass-through pair
        // (fresh wires + link) and do NOT advance the caller's context.
        // Advancing CurIO here would break LOOM-BE-021 chain continuity
        // for any caller whose own explicit token chain continues past the
        // call (NetIR cannot route token wires through calls — VER-123);
        // the isolated pair matches the interface shape while leaving the
        // caller's chain undisturbed (this is the pre-CORE-1 baseline
        // shape for pure callees, restored for exactly this case).
        const std::string FA = fresh();
        const std::string FB = fresh();
        Slots.push_back("ivm:x(" + FA + " " + FB + ")");
        Out << FA << " = " << FB << "\n";
      }
      // else (!CalleeKeepIO): pure non-entry callee — value slots only.
      for (std::uint32_t ArgW : N.InputWires)
        Slots.push_back(W(ArgW));
      std::vector<std::string> ResultWires;
      for (std::uint32_t RW : N.OutputWires)
        ResultWires.push_back(W(RW));
      Slots.push_back(buildTree(ResultWires));
      Out << "ivm:graft[:loom:" << ivySafeName(N.CalleeName) << "] = "
          << chainSlots(Slots) << "\n";
      if (Callee->HasIO) {
        // Mixed-IO continuation (Stage B Core 2 Inc 3 Step 2.1, loop calls):
        // the NetIR token chain skips this Call (Call nodes carry no token
        // wires — LOOM-VER-123), so a post-call IO op names the PRE-call
        // wire as its token input. Redirect that name to the post-call
        // context so the LOOM-BE-021 chain checks accept the continuation;
        // the emitted wiring itself is unchanged (the graft mirror pair
        // already links CurIO -> callee io_in and NextIO <- callee io_out).
        // Mirrors the Branch path's redirect exactly.
        IOContinuation[CurIO] = NextIO;
        CurIO = NextIO;
      }
      return true;
    }
    case NetNodeKind::Branch: {
      // Stage B Core 2: if/else diamond via ivm:branch.
      // Emission pattern (pinned Vine ifexpr.iv reference):
      //   condWire = ivm:ext:merge[ivm:branch](ivm:branch[:loom:ELSE,:loom:THEN] CTX_TREE)
      // Where:
      // - condWire = W(N.InputWires[0]) — the condition, connects to pri port (index)
      // - SubNets[0] = else arm, SubNets[1] = then arm (Vine swap order: index=0→else, 1→then)
      // - CTX_TREE = chainSlots over [IO pair? (if ArmKeepIO)] + live-in wires
      //   (N.InputWires[1..]) + buildTree(live-out wires = N.OutputWires)
      // - CTX_TREE shape must EXACTLY match each arm sub-net's emitted interface
      //   (^ = chainSlots(...)) — same invariant as Call graft mirror trees.
      //   The IO slot keys on ArmKeepIO = HasIO || is-entry (NOT HasIO alone),
      //   mirroring the Call path's CalleeKeepIO (Watchdog F1).
      if (N.SubNets.size() != 2)
        return fail("LOOM-BE-091",
                    "Branch must have exactly 2 subnets [else, then], got " +
                        std::to_string(N.SubNets.size()));
      const NetFunction *ElseArm = M.findFunction(N.SubNets[0]);
      const NetFunction *ThenArm = M.findFunction(N.SubNets[1]);
      if (!ElseArm)
        return fail("LOOM-BE-090",
                    "branch else subnet '" + N.SubNets[0] + "' not found in module");
      if (!ThenArm)
        return fail("LOOM-BE-090",
                    "branch then subnet '" + N.SubNets[1] + "' not found in module");
      // Shape equality (R3): both arms must have identical interface shapes.
      if (ElseArm->ParamTypes != ThenArm->ParamTypes ||
          ElseArm->ReturnTypes != ThenArm->ReturnTypes)
        return fail("LOOM-BE-092",
                    "branch arms '" + N.SubNets[0] + "' and '" + N.SubNets[1] +
                        "' have mismatched interface shapes (ParamTypes or "
                        "ReturnTypes differ)");
      // HasIO equality (Watchdog N1): defense-in-depth on the emitter-only
      // path (bypassing the verifier). ArmHasIO keys on ElseArm->HasIO below;
      // if HasIO differs between arms while KeepIO matches (e.g. pure entry
      // else-arm + IO non-entry then-arm, both KeepIO=true), the CTX_TREE
      // shape would be wrong for one arm → runtime vicious circle. The
      // verifier's VER-134 catches this on the verified path; this check
      // independently rejects on the emitter-only path. Order-independent:
      // both (else=pure,then=IO) and (else=IO,then=pure) are rejected.
      if (ElseArm->HasIO != ThenArm->HasIO)
        return fail("LOOM-BE-092",
                    "branch arms '" + N.SubNets[0] + "' and '" + N.SubNets[1] +
                        "' have mismatched HasIO markings: else=" +
                        std::string(ElseArm->HasIO ? "true" : "false") +
                        ", then=" +
                        std::string(ThenArm->HasIO ? "true" : "false"));
      // KeepIO equality (Watchdog F1): the CTX_TREE IO slot keys on
      // ArmKeepIO = HasIO || is-entry — the same condition that shaped each
      // arm's own emitted interface. Both arms must agree on KeepIO, not
      // just HasIO (a pure designated entry arm keeps the IO pair slot while
      // a pure non-entry arm does not).
      const bool ElseKeepIO =
          ElseArm->HasIO ||
          (!EntryName.empty() && N.SubNets[0] == EntryName);
      const bool ThenKeepIO =
          ThenArm->HasIO ||
          (!EntryName.empty() && N.SubNets[1] == EntryName);
      if (ElseKeepIO != ThenKeepIO)
        return fail("LOOM-BE-092",
                    "branch arms '" + N.SubNets[0] + "' and '" + N.SubNets[1] +
                        "' have mismatched KeepIO (HasIO || is-entry): else=" +
                        std::string(ElseKeepIO ? "true" : "false") + ", then=" +
                        std::string(ThenKeepIO ? "true" : "false"));
      const bool ArmKeepIO = ElseKeepIO;
      const bool ArmHasIO = ElseArm->HasIO;
      // Arity checks.
      const size_t ExpectedInputs = 1 + ElseArm->ParamTypes.size();
      if (N.InputWires.size() != ExpectedInputs)
        return fail("LOOM-BE-091",
                    "Branch InputWires count " +
                        std::to_string(N.InputWires.size()) +
                        " != 1 (condition) + " +
                        std::to_string(ElseArm->ParamTypes.size()) +
                        " (arm params) = " + std::to_string(ExpectedInputs));
      if (N.OutputWires.size() != ElseArm->ReturnTypes.size())
        return fail("LOOM-BE-091",
                    "Branch OutputWires count " +
                        std::to_string(N.OutputWires.size()) +
                        " != arm ReturnTypes count " +
                        std::to_string(ElseArm->ReturnTypes.size()));
      // IoToken-typed arm params/returns are not supported (same restriction
      // as Call nodes — token threading is an emitter convention).
      for (const NetType &T : ElseArm->ParamTypes)
        if (T.kind() == NetTypeKind::EffectToken)
          return fail("LOOM-BE-033",
                      "IoToken-typed branch arm params are not yet supported");
      for (const NetType &T : ElseArm->ReturnTypes)
        if (T.kind() == NetTypeKind::EffectToken)
          return fail("LOOM-BE-033",
                      "IoToken-typed branch arm returns are not yet supported");
      // Build CTX_TREE matching the arm sub-net emitted interface shape.
      // The IO slot decision mirrors the Call path exactly (Watchdog F1):
      //   - ArmHasIO: thread the implicit IO context (caller KeepIO guaranteed
      //     by LOOM-BE-081 below)
      //   - ArmKeepIO && !ArmHasIO (pure designated entry as arm): mirror the
      //     pair slot with an ISOLATED INERT pass-through pair (fresh wires +
      //     link), do NOT advance CurIO — same as the Call path
      //   - !ArmKeepIO: value slots only
      std::vector<std::string> Slots;
      std::string NextIO;
      if (ArmHasIO) {
        if (!KeepIO)
          return fail("LOOM-BE-081",
                      "pure function (hasio false, non-entry) has a Branch "
                      "with IO-bearing arms ('" +
                          N.SubNets[0] + "', '" + N.SubNets[1] +
                          "'); IO-effect marking inconsistency — the "
                          "verifier's LOOM-VER-122 must reject this module");
        NextIO = fresh();
        Slots.push_back("ivm:x(" + CurIO + " " + NextIO + ")");
      } else if (ArmKeepIO) {
        // Pure designated entry as arm: its emitted interface keeps the IO
        // pair slot (entry default) but the arm performs no IO, so the slot
        // is INERT — mirror it with an isolated pass-through pair (fresh
        // wires + link) and do NOT advance the caller's context. Same
        // pattern as the Call path's CalleeKeepIO && !HasIO case.
        const std::string FA = fresh();
        const std::string FB = fresh();
        Slots.push_back("ivm:x(" + FA + " " + FB + ")");
        Out << FA << " = " << FB << "\n";
      }
      // else (!ArmKeepIO): pure non-entry arm — value slots only.
      // Live-in wires (skip condition at index 0).
      for (size_t I = 1; I < N.InputWires.size(); ++I)
        Slots.push_back(W(N.InputWires[I]));
      // Live-out wires as the returns tree.
      std::vector<std::string> ResultWires;
      for (std::uint32_t RW : N.OutputWires)
        ResultWires.push_back(W(RW));
      Slots.push_back(buildTree(ResultWires));
      const std::string CtxTree = chainSlots(Slots);
      // Emit: condWire = ivm:ext:merge[ivm:branch](ivm:branch[:ELSE,:THEN] CTX_TREE)
      // The condition wire connects to the pri port (index); the nilary
      // ivm:branch node with name-children [else, then] applied to CTX_TREE
      // forms the Branches value on aux0. The selected arm's graft links the
      // CTX_TREE wires to the arm net's interface (Vine swap: index=0→else,
      // index=1→then).
      Out << W(N.InputWires[0]) << " = ivm:ext:merge[ivm:branch](ivm:branch[:loom:"
          << ivySafeName(N.SubNets[0]) << ",:loom:"
          << ivySafeName(N.SubNets[1]) << "] " << CtxTree << ")\n";
      if (ArmHasIO) {
        // Mixed-IO continuation (Stage B Core 2 Inc 3): the NetIR token
        // chain skips this Branch (Branch nodes carry no token wires —
        // LOOM-VER-131), so a post-branch IO op names the PRE-branch wire
        // (the current CurIO name) as its token input. Redirect that name
        // to the post-branch context so the LOOM-BE-021 chain checks
        // accept the continuation; the emitted wiring itself is unchanged
        // (the CTX_TREE pair already links CurIO -> arm io_in and NextIO
        // <- arm io_out, and post-branch ops emit on the CurIO name).
        IOContinuation[CurIO] = NextIO;
        CurIO = NextIO;
      }
      return true;
    }
    case NetNodeKind::Loop:
    case NetNodeKind::MakeAggregate:
    case NetNodeKind::ProjectField:
    case NetNodeKind::MakeVariant:
    case NetNodeKind::MatchVariant:
    case NetNodeKind::MakeUnique:
    case NetNodeKind::DerefUnique:
      return fail("LOOM-BE-040",
                  std::string("node kind ") +
                      loom::middleend::toString(N.Kind) +
                      " has no emitter lowering yet (control-flow and "
                      "aggregate lowering are Phase 2B blockers; see "
                      "phase-3 summary blocked-scope record)");
    }
    return fail("LOOM-BE-041", "unknown node kind");
  }

  /// Maps a mangled LLVM name to its Ivy text emission name (Watchdog
  /// Stage A closeout 2026-12-28, BE-031). The pinned Ivy lexer
  /// (ivy/src/text/lexer.rs:68-80 @ cf0c325) accepts names made of
  /// ':'-separated XID_continue segments — ASCII subset [A-Za-z0-9_:] —
  /// and REJECTS other punctuation such as '.' (LLVM ".llvm.<hash>"
  /// suffixes), '$', etc. Names inside the alphabet pass through
  /// unchanged; any other name is deterministically byte-encoded (_xHH_
  /// per byte) so the emitted text stays lexable. The encoding is
  /// injective across both classes (as-is names never contain an _xHH_
  /// token, and the byte encoding is uniquely parseable), so distinct
  /// mangled names can never collide in the emitted .iv.
  static std::string ivySafeName(const std::string &Name) {
    static const char Hex[] = "0123456789ABCDEF";
    auto IsHex = [](char C) {
      return (C >= '0' && C <= '9') || (C >= 'A' && C <= 'F') ||
             (C >= 'a' && C <= 'f');
    };
    bool AsIs = !Name.empty();
    for (char C : Name) {
      const bool Ok = (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') ||
                      (C >= '0' && C <= '9') || C == '_' || C == ':';
      if (!Ok) {
        AsIs = false;
        break;
      }
    }
    if (AsIs) {
      // An as-is name must not contain an escape token (_xHH_), or it
      // could collide with the byte-encoding of a different name.
      for (std::size_t I = 0; I + 5 <= Name.size(); ++I) {
        if (Name[I] == '_' && Name[I + 1] == 'x' && IsHex(Name[I + 2]) &&
            IsHex(Name[I + 3]) && Name[I + 4] == '_') {
          AsIs = false;
          break;
        }
      }
    }
    if (AsIs)
      return Name;
    std::string Out;
    Out.reserve(Name.size() * 5);
    for (unsigned char C : Name) {
      Out += "_x";
      Out += Hex[C >> 4];
      Out += Hex[C & 0xF];
      Out += '_';
    }
    return Out;
  }

  /// Emits the full net text (body first into a side buffer, then the
  /// interface statement, so fresh-wire numbering is single-pass and
  /// deterministic).
  bool emit() {
    if (F.QualifiedName.empty())
      return fail("LOOM-BE-031", "function name is empty");
    // Fail-closed (Stage B CORE-1): a function marked hasio false must not
    // contain IO node kinds (entry or not — Watchdog round 2 hardening: key
    // on HasIO, not KeepIO, so a mis-marked entry is also rejected here).
    // The middle-end marking plus verifier rules LOOM-VER-121/122 guarantee
    // this on verified input; reaching an IO node here means corrupted
    // input, so reject rather than mis-emit.
    if (!F.HasIO) {
      for (const NetNode &N : F.Nodes) {
        switch (N.Kind) {
        case NetNodeKind::IOStart:
        case NetNodeKind::IOPrintChar:
        case NetNodeKind::IOPrintByte:
        case NetNodeKind::IOFlush:
        case NetNodeKind::IOReadByte:
        case NetNodeKind::IOReadChar:
        case NetNodeKind::IOFinish:
          return fail("LOOM-BE-080",
                      "IO node kind " +
                          std::string(loom::middleend::toString(N.Kind)) +
                          " in a function marked hasio false; "
                          "IO-effect marking invariant violated");
        default:
          break;
        }
      }
    }
    // --- Pre-scan: portals and IO boundary nodes (no fresh allocs) ---
    const NetNode *IOStart = nullptr;
    const NetNode *IOFinish = nullptr;
    const NetNode *Return = nullptr;
    std::vector<const NetNode *> Args;
    for (const NetNode &N : F.Nodes) {
      switch (N.Kind) {
      case NetNodeKind::Argument: Args.push_back(&N); break;
      case NetNodeKind::Return:
        if (Return)
          return fail("LOOM-BE-050", "multiple @inet.ret nodes");
        Return = &N;
        break;
      case NetNodeKind::IOStart:
        if (IOStart)
          return fail("LOOM-BE-051", "multiple io_start nodes");
        IOStart = &N;
        break;
      case NetNodeKind::IOFinish:
        if (IOFinish)
          return fail("LOOM-BE-051", "multiple io_finish nodes");
        IOFinish = &N;
        break;
      default: break;
      }
    }
    if (Args.size() != F.ParamTypes.size())
      return fail("LOOM-BE-052", "argument node count != param type count");
    for (const NetType &T : F.ParamTypes)
      if (T.kind() == NetTypeKind::EffectToken)
        return fail("LOOM-BE-033", "IoToken-typed params are not yet supported");
    for (const NetType &T : F.ReturnTypes)
      if (T.kind() == NetTypeKind::EffectToken)
        return fail("LOOM-BE-033", "IoToken-typed returns are not yet supported");
    for (const NetNode *A : Args) {
      if (A->OutputWires.size() != 1)
        return fail("LOOM-BE-052", "argument node must have exactly 1 output");
      ParamWires.push_back(wireName(A->OutputWires[0]));
    }
    if (!F.ReturnTypes.empty()) {
      if (!Return)
        return fail("LOOM-BE-052", "returns declared but no @inet.ret node");
      if (Return->InputWires.size() != F.ReturnTypes.size())
        return fail("LOOM-BE-052", "return wire count != return type count");
      for (std::uint32_t RW : Return->InputWires)
        ReturnWires.push_back(wireName(RW));
    }

    // --- Single-pass body emission with IO-chain tracking ---
    bool SawFinish = false;
    if (KeepIO) {
      if (IOStart) {
        if (IOStart->OutputWires.size() != 1)
          return fail("LOOM-BE-051", "io_start must have exactly 1 output");
        IOIn = wireName(IOStart->OutputWires[0]);
      } else {
        IOIn = fresh();
      }
      CurIO = IOIn;
    }
    // Member Out accumulates BODY text during the node loop; the interface
    // statement is prepended afterwards.
    for (const NetNode &N : F.Nodes) {
      if (KeepIO && N.Kind == NetNodeKind::IOStart) {
        if (wireName(N.OutputWires[0]) != CurIO)
          return fail("LOOM-BE-021", "io_start output is not the IO entry wire");
        continue; // interface boundary; no statement
      }
      if (KeepIO && N.Kind == NetNodeKind::IOFinish) {
        if (N.InputWires.size() != 1)
          return fail("LOOM-BE-021", "io_finish must have exactly 1 input");
        // Mixed-IO continuation: the NetIR token wire may name the
        // pre-branch wire of a preceding IO-arm Branch; resolve it through
        // the IO-continuation redirects (identity for ordinary chains).
        if (resolveIOChain(wireName(N.InputWires[0])) != CurIO)
          return fail("LOOM-BE-021", "IoToken chain discontinuity at io_finish");
        // IOOut is the emitter's actual current context name: for ordinary
        // chains it equals the input wire name (enforced above); directly
        // after an IO-arm Branch it is the Branch's NextIO — where the
        // token genuinely exits the net (the NetIR input wire still names
        // the pre-branch wire, which the Branch's CTX_TREE pair already
        // links to the arm's io_in portal).
        IOOut = CurIO;
        SawFinish = true;
        continue; // interface boundary; no statement
      }
      if (!emitNode(N))
        return false;
    }
    const std::string BodyText = Out.str();
    Out.str("");
    std::string PassThrough;
    if (KeepIO) {
      if (!SawFinish)
        IOOut = CurIO;
      // Validate the io_finish chain BEFORE any pass-through rewrite of IOOut
      // (the rewrite below changes IOOut, so this check must see the original).
      if (SawFinish && CurIO != IOOut)
        return fail("LOOM-BE-021", "IO context advanced past io_finish");
      if (IOOut == IOIn) {
        // Untouched IO context (no IO ops, no calls), or io_start flowing
        // directly to io_finish with no intervening IO ops: emit two distinct
        // portals with an explicit pass-through link instead of the degenerate
        // ivm:x(W W) interface shape (Watchdog F-7 — empirically benign at the
        // pin but an undocumented shape relying on parser leniency).
        const std::string NewOut = fresh();
        PassThrough = IOIn + " = " + NewOut + "\n";
        IOOut = NewOut;
      }
    }

    // --- Interface statement, then pass-through, then body ---
    // Pure non-entry functions (Stage B CORE-1) emit no IO pair slot: the
    // interface chain is the param portals plus the returns tree only.
    std::vector<std::string> Slots;
    if (KeepIO)
      Slots.push_back("ivm:x(" + IOIn + " " + IOOut + ")");
    for (const std::string &P : ParamWires)
      Slots.push_back(P);
    Slots.push_back(buildTree(ReturnWires));
    Out << "^ = " << chainSlots(Slots) << "\n";
    Out << PassThrough;
    Out << BodyText;
    return true;
  }
};

/// Emits the iv:main wrapper for the entry function (mirrors upstream
/// insert_main_net). Returns false on clean-reject.
bool emitMainWrapper(const NetModule &M, const IvyEmitterOptions &Opts,
                     std::ostringstream &Out, std::string &Err) {
  const NetFunction *Entry = M.findFunction(Opts.EntryFunction);
  if (!Entry) {
    Err = "[LOOM-BE-060] entry function '" + Opts.EntryFunction +
          "' not found in module";
    return false;
  }
  if (Entry->ParamTypes.size() != Opts.EntryArgs.size()) {
    Err = "[LOOM-BE-061] entry arg count " +
          std::to_string(Opts.EntryArgs.size()) + " != param count " +
          std::to_string(Entry->ParamTypes.size());
    return false;
  }
  for (const NetType &T : Entry->ParamTypes)
    if (T.kind() == NetTypeKind::EffectToken) {
      Err = "[LOOM-BE-062] entry function has IoToken-typed params (not "
            "supported)";
      return false;
    }
  for (const NetType &T : Entry->ReturnTypes)
    if (T.kind() == NetTypeKind::EffectToken) {
      Err = "[LOOM-BE-062] entry function has IoToken-typed returns (not "
            "supported)";
      return false;
    }

  // Portal wires of the entry net must match what the net emitter used.
  // Re-derive them exactly as NetEmitter does: Argument output wires in
  // node order, Return input wires, io_start output / io_finish input.
  const NetNode *IOStart = nullptr;
  const NetNode *IOFinish = nullptr;
  const NetNode *Return = nullptr;
  std::vector<const NetNode *> Args;
  for (const NetNode &N : Entry->Nodes) {
    switch (N.Kind) {
    case NetNodeKind::Argument: Args.push_back(&N); break;
    case NetNodeKind::Return: Return = &N; break;
    case NetNodeKind::IOStart: IOStart = &N; break;
    case NetNodeKind::IOFinish: IOFinish = &N; break;
    default: break;
    }
  }
  // The wrapper does not need the entry's IO portal names: it supplies its
  // own wires (fA/fB) at the IO-pair slot; annihilation routes them to the
  // entry's portals. It DOES need the param portal count and returns shape,
  // which come from the signature.

  std::uint32_t Fresh = 0;
  auto FreshW = [&]() { return "m" + std::to_string(Fresh++); };

  const std::string FA = FreshW();
  const std::string FB = FreshW();

  // Mirror slots: IO pair, entry args (as constant trees), returns mirror.
  std::vector<std::string> Slots;
  std::ostringstream Prologue; // in-iv:main statements materializing args
  Slots.push_back("ivm:x(" + FA + " " + FB + ")");
  for (std::size_t I = 0; I < Entry->ParamTypes.size(); ++I) {
    const NetType &T = Entry->ParamTypes[I];
    const std::uint64_t V = Opts.EntryArgs[I];
    switch (T.kind()) {
    case NetTypeKind::N32: {
      // Watchdog F-9: range-check against the param width. An out-of-range
      // value would violate the zero-extended storage invariant at the
      // boundary (narrow params would silently carry garbage high bits;
      // >u32 values panic the IVM encoder loudly). Reject, never mask.
      const std::uint32_t W = T.bitWidth();
      if (W == 0 || W > 32 || V >= (1ULL << W)) {
        Err = "[LOOM-BE-065] entry arg " + std::to_string(I) + " value " +
              std::to_string(V) + " out of range for param width " +
              std::to_string(W);
        return false;
      }
      Slots.push_back("ivm:n32#" + std::to_string(V));
      break;
    }
    case NetTypeKind::Bool:
      if (V > 1) {
        Err = "[LOOM-BE-065] entry arg " + std::to_string(I) + " value " +
              std::to_string(V) + " out of range for bool (expected 0/1)";
        return false;
      }
      Slots.push_back("ivm:n32#" + std::to_string(V));
      break;
    case NetTypeKind::F32:
      if (V > 0xFFFFFFFFULL) {
        Err = "[LOOM-BE-065] entry arg " + std::to_string(I) +
              " f32 bit pattern out of 32-bit range";
        return false;
      }
      Slots.push_back("ivm:f32#" + std::to_string(V));
      break;
    case NetTypeKind::F64: {
      // Stage B bounded item LOOM-BE-014 (feasibility map class (a)): f64
      // entry args. The wrapper materializes the boxed f64 from its 64-bit
      // IEEE pattern with the same from_bits(lo, hi) merge tree the
      // Const-F64 emission uses (mirrors upstream construct_f64s,
      // ivm/src/system.rs; order verified differentially). Any 64-bit
      // pattern is a valid f64, so no range check applies (unlike narrow
      // n32 params, which must stay zero-extended).
      const std::string LoW = FreshW();
      const std::string ArgW = FreshW();
      Prologue << "  " << LoW << " = ivm:n32#" << (V & 0xFFFFFFFFULL) << "\n";
      Prologue << "  " << LoW << " = ivm:ext:merge[vi:f64:from_bits](ivm:n32#"
               << (V >> 32) << " " << ArgW << ")\n";
      Slots.push_back(ArgW);
      break;
    }
    default:
      Err = "[LOOM-BE-063] entry param of non-scalar type " + T.str();
      return false;
    }
  }
  // Returns mirror: fresh wires in the entry's returns-tree shape, each
  // linked to a type-correct erasure (the IVM has no return-value channel;
  // documented vertical-slice limitation LOOM-BE-064).
  std::vector<std::string> RetMirrorWires;
  std::vector<std::pair<std::string, NetType>> RetErasures;
  for (const NetType &T : Entry->ReturnTypes) {
    const std::string W = FreshW();
    RetMirrorWires.push_back(W);
    RetErasures.push_back({W, T});
  }
  Slots.push_back(NetEmitter::buildTree(RetMirrorWires));

  Out << "iv:main {\n";
  Out << "  ^ = ivm:x(" << FA << " " << FB << ")\n";
  Out << Prologue.str();
  Out << "  ivm:graft[:loom:" << NetEmitter::ivySafeName(Opts.EntryFunction)
      << "] = " << NetEmitter::chainSlots(Slots) << "\n";
  for (const auto &[W, T] : RetErasures) {
    if (T.kind() == NetTypeKind::F64)
      Out << "  " << W
          << " = ivm:ext:split[vi:f64:drop](ivm:eraser ivm:eraser)\n";
    else if (T.isErasable())
      Out << "  " << W << " = ivm:eraser\n";
    else {
      Err = "[LOOM-BE-064] entry return of non-erasable type " + T.str() +
            " cannot be discarded at the iv:main boundary";
      return false;
    }
  }
  Out << "}\n";
  return true;
}

} // namespace

IvyEmitterResult emitIvyModule(const NetModule &M,
                               const IvyEmitterOptions &Opts) {
  IvyEmitterResult R;
  if (M.Functions.empty()) {
    R.Error = "[LOOM-BE-070] empty module";
    return R;
  }
  // Entry function names are matched raw against the module (findFunction)
  // and sanitized for Ivy text at emission (NetEmitter::ivySafeName), so
  // names outside the plain [A-Za-z0-9_] alphabet (e.g. LLVM ".llvm.<hash>"
  // suffixes) are accepted here (Stage A closeout, BE-031).

  // Deterministic function order: sorted by qualified name.
  std::vector<const NetFunction *> Funcs;
  for (const NetFunction &F : M.Functions)
    Funcs.push_back(&F);
  std::sort(Funcs.begin(), Funcs.end(),
            [](const NetFunction *A, const NetFunction *B) {
              return A->QualifiedName < B->QualifiedName;
            });

  // The transitive IO-effect marking is NOT recomputed here (Stage B
  // CORE-1): NetFunction::HasIO — produced by the middle-end
  // IOEffectAnalysis pass and independently verified (LOOM-VER-121/122) —
  // is the single normative source. It drives both the interface shape
  // (pure non-entry functions emit no IO pair slot) and the call-site
  // threading (NetEmitter::emitNode).

  std::ostringstream Out;
  if (!Opts.EntryFunction.empty()) {
    std::string Err;
    if (!emitMainWrapper(M, Opts, Out, Err)) {
      R.Error = Err;
      return R;
    }
    Out << "\n";
  }

  for (const NetFunction *F : Funcs) {
    // The entry name is passed through so both this net's interface shape
    // (KeepIO) and every graft mirroring it (CalleeKeepIO in emitNode) key
    // on the same entry selection emitMainWrapper uses.
    NetEmitter E(*F, M, Opts.EntryFunction);
    std::ostringstream Body;
    // NetEmitter writes into its own stream; swap to indent-free text.
    if (!E.emit()) {
      R.Error = E.Err;
      return R;
    }
    Out << ":loom:" << NetEmitter::ivySafeName(F->QualifiedName) << " {\n";
    std::string Text = E.Out.str();
    // Indent body lines by two spaces for readability (deterministic).
    std::istringstream Lines(Text);
    std::string Line;
    while (std::getline(Lines, Line))
      Out << "  " << Line << "\n";
    Out << "}\n\n";
  }

  R.Success = true;
  R.Ivy = Out.str();
  return R;
}

} // namespace loom::backend

//===- NetIRVerifier.cpp - Independent linear net IR verifier ------------===//
//
// Loom Phase 2, ticket T-404 (Lane C, 2026-12-25). See NetIRVerifier.h.
//
// This verifier is DELIBERATELY decoupled from LinearizeSSA: it re-parses
// the serialized net IR text and independently checks every invariant. It
// shares only the NetIR.h data model (types, node kinds, wire structure) —
// zero lowering logic.
//
//===----------------------------------------------------------------------===//

#include "NetIRVerifier.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace loom::middleend {

std::string VerifierDiagnostic::str() const {
  std::string S = "[" + Code + "] " + Message;
  if (!Context.empty())
    S += " (" + Context + ")";
  return S;
}

namespace {

struct Verifier {
  VerifierResult Result;

  void error(const std::string &Code, const std::string &Msg,
             const std::string &Ctx = "") {
    Result.Diags.push_back({Code, Msg, Ctx});
  }

  // --- Rule: every wire connects exactly two valid ports (arch §6.1) ---
  void checkWires(const NetFunction &F) {
    std::set<std::uint32_t> NodeIds;
    for (const NetNode &N : F.Nodes)
      NodeIds.insert(N.Id);

    std::map<std::uint32_t, int> WireEndpointCount;
    for (const NetWire &W : F.Wires) {
      // Producer must reference a valid node.
      if (!NodeIds.count(W.Producer.NodeId)) {
        error("LOOM-VER-001",
              "wire " + std::to_string(W.Id) + " producer references "
              "nonexistent node " + std::to_string(W.Producer.NodeId),
              F.QualifiedName);
      }
      // Consumer must reference a valid node (or be a free port).
      if (W.Consumer.NodeId != UINT32_MAX &&
          !NodeIds.count(W.Consumer.NodeId)) {
        error("LOOM-VER-002",
              "wire " + std::to_string(W.Id) + " consumer references "
              "nonexistent node " + std::to_string(W.Consumer.NodeId),
              F.QualifiedName);
      }
      // Each wire must have exactly one producer and one consumer.
      WireEndpointCount[W.Id] += 2;
    }

    // Check for duplicate wire ids.
    std::set<std::uint32_t> SeenWireIds;
    for (const NetWire &W : F.Wires) {
      if (!SeenWireIds.insert(W.Id).second) {
        error("LOOM-VER-003",
              "duplicate wire id " + std::to_string(W.Id),
              F.QualifiedName);
      }
    }

    // Check for duplicate node ids.
    std::set<std::uint32_t> SeenNodeIds;
    for (const NetNode &N : F.Nodes) {
      if (!SeenNodeIds.insert(N.Id).second) {
        error("LOOM-VER-004",
              "duplicate node id " + std::to_string(N.Id),
              F.QualifiedName);
      }
    }
  }

  // --- Rule: every non-free port has exactly one wire endpoint ---
  void checkPortLinearity(const NetFunction &F) {
    // Count how many times each (node, port) appears as a consumer.
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> ConsumerCount;
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> ProducerCount;

    for (const NetWire &W : F.Wires) {
      ProducerCount[{W.Producer.NodeId, W.Producer.PortIndex}]++;
      if (W.Consumer.NodeId != UINT32_MAX)
        ConsumerCount[{W.Consumer.NodeId, W.Consumer.PortIndex}]++;
    }

    // Each producer port must have exactly one wire.
    for (const auto &[Port, Count] : ProducerCount) {
      if (Count > 1) {
        error("LOOM-VER-010",
              "producer port " + std::to_string(Port.first) + ":" +
              std::to_string(Port.second) + " has " +
              std::to_string(Count) + " wires (must be exactly 1)",
              F.QualifiedName);
      }
    }

    // Each consumer port must have exactly one wire (linearity).
    for (const auto &[Port, Count] : ConsumerCount) {
      if (Count > 1) {
        error("LOOM-VER-011",
              "consumer port " + std::to_string(Port.first) + ":" +
              std::to_string(Port.second) + " has " +
              std::to_string(Count) + " wires (linearity violation: must "
              "be exactly 1)",
              F.QualifiedName);
      }
    }
  }

  // --- Rule: node InputWires/OutputWires agree with the wire Producer/
  // Consumer annotations (Watchdog N-4, Stage A closeout 2026-12-28) ---
  // The emitter re-derives connectivity from the node input/output lists,
  // so a .netir whose wire annotations disagree with the node lists is
  // corrupted IR that the previous rules accepted as VALID (empirically
  // demonstrated with a discontinuity probe: a wire annotated as consumed
  // by node 1 while node 3 also listed it as input). Cross-check at
  // node-id level: port-index conventions differ per node kind (e.g. Dup
  // output ports start at 1), so port indices are deliberately not compared.
  void checkWireNodeConsistency(const NetFunction &F) {
    std::map<std::uint32_t, const NetWire *> Wires;
    for (const NetWire &W : F.Wires)
      Wires[W.Id] = &W;
    std::map<std::uint32_t, const NetNode *> Nodes;
    for (const NetNode &N : F.Nodes)
      Nodes[N.Id] = &N;

    for (const NetNode &N : F.Nodes) {
      for (std::uint32_t Wid : N.InputWires) {
        auto It = Wires.find(Wid);
        if (It == Wires.end()) {
          error("LOOM-VER-070",
                "node " + std::to_string(N.Id) + " lists nonexistent wire " +
                    std::to_string(Wid) + " as input",
                F.QualifiedName);
          continue;
        }
        if (It->second->Consumer.NodeId != N.Id) {
          error("LOOM-VER-071",
                "node " + std::to_string(N.Id) + " lists wire " +
                    std::to_string(Wid) +
                    " as input, but the wire's consumer annotation is node " +
                    std::to_string(It->second->Consumer.NodeId) +
                    " (node inputs and wire annotations disagree)",
                F.QualifiedName);
        }
      }
      for (std::uint32_t Wid : N.OutputWires) {
        auto It = Wires.find(Wid);
        if (It == Wires.end()) {
          error("LOOM-VER-072",
                "node " + std::to_string(N.Id) + " lists nonexistent wire " +
                    std::to_string(Wid) + " as output",
                F.QualifiedName);
          continue;
        }
        if (It->second->Producer.NodeId != N.Id) {
          error("LOOM-VER-073",
                "node " + std::to_string(N.Id) + " lists wire " +
                    std::to_string(Wid) +
                    " as output, but the wire's producer annotation is node " +
                    std::to_string(It->second->Producer.NodeId) +
                    " (node outputs and wire annotations disagree)",
                F.QualifiedName);
        }
      }
    }
    for (const NetWire &W : F.Wires) {
      if (W.Consumer.NodeId != UINT32_MAX) {
        auto It = Nodes.find(W.Consumer.NodeId);
        if (It != Nodes.end() &&
            std::find(It->second->InputWires.begin(),
                      It->second->InputWires.end(),
                      W.Id) == It->second->InputWires.end()) {
          error("LOOM-VER-074",
                "wire " + std::to_string(W.Id) +
                    " is annotated as consumed by node " +
                    std::to_string(W.Consumer.NodeId) +
                    ", but that node does not list the wire as input",
                F.QualifiedName);
        }
      }
      if (W.Producer.NodeId != UINT32_MAX) {
        auto It = Nodes.find(W.Producer.NodeId);
        if (It != Nodes.end() &&
            std::find(It->second->OutputWires.begin(),
                      It->second->OutputWires.end(),
                      W.Id) == It->second->OutputWires.end()) {
          error("LOOM-VER-075",
                "wire " + std::to_string(W.Id) +
                    " is annotated as produced by node " +
                    std::to_string(W.Producer.NodeId) +
                    ", but that node does not list the wire as output",
                F.QualifiedName);
        }
      }
    }
  }

  // --- Rule: δ only on copyable types; ε only on erasable types ---
  void checkDupEraseTypes(const NetFunction &F) {
    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::Dup) {
        if (!N.Type.isCopyable()) {
          error("LOOM-VER-020",
                "@inet.dup on non-copyable (linear-only) type " +
                N.Type.str() + " (spec §4.2.5: never insert δ for "
                "linear-only types)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.Type.kind() == NetTypeKind::EffectToken) {
          error("LOOM-VER-021",
                "@inet.dup on IoToken effect token (AIR-IOTOK-002: "
                "non-duplicable)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        // δ must have exactly 1 input and >=2 outputs.
        if (N.InputWires.size() != 1) {
          error("LOOM-VER-022",
                "@inet.dup must have exactly 1 input wire, has " +
                std::to_string(N.InputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.OutputWires.size() < 2) {
          error("LOOM-VER-023",
                "@inet.dup must have >=2 output wires, has " +
                std::to_string(N.OutputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }
      if (N.Kind == NetNodeKind::Erase) {
        if (!N.Type.isErasable()) {
          error("LOOM-VER-024",
                "@inet.erase on non-erasable type " + N.Type.str() +
                " (spec §4.2.6)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.Type.kind() == NetTypeKind::EffectToken) {
          error("LOOM-VER-025",
                "@inet.erase on IoToken effect token (AIR-IOTOK-003: "
                "non-erasable; zero-use IoToken is a diagnostic, not an "
                "erase)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        // ε must have exactly 1 input and 0 outputs.
        if (N.InputWires.size() != 1) {
          error("LOOM-VER-026",
                "@inet.erase must have exactly 1 input wire, has " +
                std::to_string(N.InputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (!N.OutputWires.empty()) {
          error("LOOM-VER-027",
                "@inet.erase must have 0 output wires, has " +
                std::to_string(N.OutputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }
    }
  }

  // --- Rule: no zero-use non-erasable values (spec §4.2.6) ---
  void checkZeroUseValues(const NetFunction &F) {
    // Count uses of each node's output wires from the node input lists
    // (the authoritative connectivity the emitter re-derives from).
    std::map<std::uint32_t, int> OutputWireUseCount;
    for (const NetNode &N : F.Nodes) {
      for (std::uint32_t Wid : N.InputWires)
        OutputWireUseCount[Wid]++;
    }
    // Wire-level consumer annotations that NO node input reflects still
    // count as a use (conservative; the LOOM-VER-070..075 consistency rule
    // reports the disagreement itself). Consistent annotations are not
    // double-counted (Watchdog N-4: the old code counted both sources and
    // double-counted every consistent use).
    for (const NetWire &W : F.Wires) {
      if (W.Consumer.NodeId == UINT32_MAX)
        continue;
      bool ListedByConsumer = false;
      for (const NetNode &N : F.Nodes) {
        if (N.Id != W.Consumer.NodeId)
          continue;
        for (std::uint32_t Wid : N.InputWires)
          if (Wid == W.Id) {
            ListedByConsumer = true;
            break;
          }
        break;
      }
      if (!ListedByConsumer)
        OutputWireUseCount[W.Id]++;
    }

    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::Erase || N.Kind == NetNodeKind::Return ||
          N.Kind == NetNodeKind::IOFinish)
        continue; // consumers, not producers
      if (N.OutputWires.empty())
        continue;
      for (std::uint32_t Wid : N.OutputWires) {
        int Uses = OutputWireUseCount[Wid];
        if (Uses == 0 && !N.Type.isErasable()) {
          error("LOOM-VER-030",
                "zero-use non-erasable value of type " + N.Type.str() +
                " (spec §4.2.6: must be consumed or returned, never "
                "silently dropped)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }
    }
  }

  // --- Rule: IoToken wires are strictly ordered and singular ---
  void checkIoTokenLinearity(const NetFunction &F) {
    int IOStartCount = 0;
    int IOFinishCount = 0;
    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::IOStart)
        ++IOStartCount;
      if (N.Kind == NetNodeKind::IOFinish)
        ++IOFinishCount;
      // IoToken-typed nodes must not be Dup or Erase (checked above).
      if (N.Type.kind() == NetTypeKind::EffectToken &&
          N.Kind != NetNodeKind::IOStart &&
          N.Kind != NetNodeKind::IOPrintChar &&
          N.Kind != NetNodeKind::IOPrintByte &&
          N.Kind != NetNodeKind::IOFlush &&
          N.Kind != NetNodeKind::IOReadByte &&
          N.Kind != NetNodeKind::IOReadChar &&
          N.Kind != NetNodeKind::IOFinish &&
          N.Kind != NetNodeKind::Argument &&
          N.Kind != NetNodeKind::Call) {
        error("LOOM-VER-040",
              "IoToken-typed node with unexpected kind " +
              std::string(toString(N.Kind)),
              F.QualifiedName + " node " + std::to_string(N.Id));
      }
    }
    // Per-function: at most one io_start (spec §6.3 item 3, Phase 1
    // LOOM-EFF-005). The dynamic cross-function check is the
    // SingleIORootCheck's job; this verifier checks the net IR
    // representation is consistent.
    if (IOStartCount > 1) {
      error("LOOM-VER-041",
            "multiple @inet.io_start nodes in one function (" +
            std::to_string(IOStartCount) + ") — single entry-token rule "
            "(spec §6.3 item 3)",
            F.QualifiedName);
    }
  }

  // --- Rule: allowed scalar widths only (arch §5.2) ---
  void checkScalarWidths(const NetFunction &F) {
    std::function<void(const NetType &, const std::string &)> CheckType =
        [&](const NetType &T, const std::string &Ctx) {
      if (T.kind() == NetTypeKind::N32) {
        std::uint32_t W = T.bitWidth();
        if (W != 8 && W != 16 && W != 32) {
          error("LOOM-VER-050",
                "unapproved integer width " + std::to_string(W) +
                " (approved: 8/16/32; u64/i64/i128/odd rejected per "
                "AIR-SCALAR-002/003/004)",
                Ctx);
        }
      }
      // Recursively check aggregate/variant fields.
      for (const NetType &F2 : T.fields())
        CheckType(F2, Ctx);
      if (T.pointee())
        CheckType(*T.pointee(), Ctx);
    };
    for (const NetType &T : F.ParamTypes)
      CheckType(T, F.QualifiedName + " param");
    for (const NetType &T : F.ReturnTypes)
      CheckType(T, F.QualifiedName + " return");
    for (const NetNode &N : F.Nodes)
      CheckType(N.Type, F.QualifiedName + " node " + std::to_string(N.Id));
    for (const NetWire &W : F.Wires)
      CheckType(W.Type, F.QualifiedName + " wire " + std::to_string(W.Id));
  }

  // --- Rule: every Return defines every output wire (arch §5.3) ---
  void checkReturnDefinesOutputs(const NetFunction &F) {
    bool HasReturn = false;
    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::Return) {
        HasReturn = true;
        // Return must have exactly as many inputs as the function has
        // return types.
        if (N.InputWires.size() != F.ReturnTypes.size() &&
            !F.ReturnTypes.empty()) {
          error("LOOM-VER-060",
                "@inet.ret has " + std::to_string(N.InputWires.size()) +
                " inputs but function declares " +
                std::to_string(F.ReturnTypes.size()) +
                " return types (architecture §5.3: every normal return "
                "defines every output)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }
    }
    if (!F.ReturnTypes.empty() && !HasReturn) {
      error("LOOM-VER-061",
            "function declares " + std::to_string(F.ReturnTypes.size()) +
            " return types but has no @inet.ret node",
            F.QualifiedName);
    }
  }

  // --- F-B FIX: const-value range checks and node shape validation ---
  void checkConstValues(const NetFunction &F) {
    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::Const) {
        // Const nodes must have 0 inputs and exactly 1 output.
        if (!N.InputWires.empty()) {
          error("LOOM-VER-110",
                "@inet.const must have 0 input wires, has " +
                std::to_string(N.InputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.OutputWires.size() != 1) {
          error("LOOM-VER-111",
                "@inet.const must have exactly 1 output wire, has " +
                std::to_string(N.OutputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        // ConstValue must fit within the type's bit width.
        if (N.Type.kind() == NetTypeKind::N32) {
          std::uint32_t W = N.Type.bitWidth();
          if (W < 64) {
            std::uint64_t MaxVal = (W == 32) ? 0xFFFFFFFFULL
                                             : ((1ULL << W) - 1);
            if (N.ConstValue > MaxVal) {
              error("LOOM-VER-112",
                    "const value " + std::to_string(N.ConstValue) +
                    " exceeds type width u" + std::to_string(W) +
                    " (max " + std::to_string(MaxVal) + ")",
                    F.QualifiedName + " node " + std::to_string(N.Id));
            }
          }
        }
        // Watchdog F6: Bool consts must be 0 or 1. A bool const with value
        // >= 2 used as a branch index hits the ivm:branch out-of-range
        // extrinsic error path at runtime.
        if (N.Type.kind() == NetTypeKind::Bool && N.ConstValue > 1) {
          error("LOOM-VER-112",
                "bool const value " + std::to_string(N.ConstValue) +
                " exceeds bool range (must be 0 or 1)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.Type.kind() == NetTypeKind::F32 && N.ConstValueHigh != 0) {
          error("LOOM-VER-113",
                "f32 const must not have valuehi (high bits)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      } else {
        // Non-Const nodes must not carry a const value.
        // (The parser accepts "value" on any node; the verifier rejects it.
        // We detect this via ConstValue != 0 on non-Const nodes.)
        if (N.ConstValue != 0 || N.ConstValueHigh != 0) {
          error("LOOM-VER-114",
                "non-const node kind " + std::string(toString(N.Kind)) +
                " carries a const value (value keyword only valid on "
                "@inet.const)",
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }

      // F-B + Phase 2B: PrimOp arity check against the pinned runtime
      // (VineLang/vine @ cf0c325, util/src/arithmetic.rs + ivm/src/host/
      // ext/common.rs). Each op has an exact (inputs, outputs) arity;
      // 1-in-1-out ops emit as ivm:ext:split with an eraser-padded second
      // output, 1-in-2-out as ivm:ext:split, 2-in-1-out as ivm:ext:merge.
      if (N.Kind == NetNodeKind::PrimOpNode) {
        auto Arity = [](PrimOp Op) -> std::pair<unsigned, unsigned> {
          switch (Op) {
          // 1 in, 2 out
          case PrimOp::F64ToBits: return {1, 2};
          // 1 in, 1 out
          case PrimOp::Mask8:
          case PrimOp::Mask16:
          case PrimOp::SignExt8:
          case PrimOp::SignExt16:
          case PrimOp::ZeroExt8:
          case PrimOp::ZeroExt16:
          case PrimOp::BoolFromI1:
          case PrimOp::I1FromBool:
          case PrimOp::F32ToBits:
          case PrimOp::F32FromBits:
          case PrimOp::F32ToF64:
          case PrimOp::F64ToF32:
          case PrimOp::F32ToN32:
          case PrimOp::F32ToI32:
          case PrimOp::F64ToN32:
          case PrimOp::F64ToI32:
          case PrimOp::N32ToF32:
          case PrimOp::I32ToF32:
          case PrimOp::N32ToF64:
          case PrimOp::I32ToF64:
            return {1, 1};
          // 2 in, 1 out (everything else: arithmetic, comparisons incl.
          // swapped-operand gt/ge, bitwise, shifts, f64:from_bits)
          default: return {2, 1};
          }
        };
        const auto [WantIn, WantOut] = Arity(N.Op);
        if (N.InputWires.size() != WantIn) {
          error("LOOM-VER-115",
                "primop " + std::string(toString(N.Op)) + " must have exactly " +
                    std::to_string(WantIn) + " inputs, has " +
                    std::to_string(N.InputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
        if (N.OutputWires.size() != WantOut) {
          error("LOOM-VER-116",
                "primop " + std::string(toString(N.Op)) + " must have exactly " +
                    std::to_string(WantOut) + " outputs, has " +
                    std::to_string(N.OutputWires.size()),
                F.QualifiedName + " node " + std::to_string(N.Id));
        }
      }
    }
  }

  // --- Rule: deterministic canonical serialization ---
  void checkDeterminism(const NetModule &M) {
    // Re-serialize and compare. If parse(serialize(m)) != serialize(m),
    // the serialization is not canonical.
    std::string S1 = M.serialize();
    NetModule M2;
    std::string Err;
    if (!NetModule::parse(S1, M2, Err)) {
      error("LOOM-VER-070",
            "canonical serialization failed to re-parse: " + Err,
            "module");
      return;
    }
    std::string S2 = M2.serialize();
    if (S1 != S2) {
      error("LOOM-VER-071",
            "serialization is not canonical: serialize(parse(s)) != s",
            "module");
    }
  }

  // --- Rule: only node kinds the v1 lowering can represent (Watchdog
  // F-11 defense-in-depth: the middle-end clean-rejects control flow and
  // aggregates before net construction, so these kinds must never appear
  // in verified v1 net IR; the emitter rejects them only later).
  // Branch is now supported (Stage B Core 2: if/else diamond lowering);
  // Loop and aggregate kinds remain rejected. ---
  void checkSupportedNodeKinds(const NetFunction &F) {
    for (const NetNode &N : F.Nodes) {
      switch (N.Kind) {
      case NetNodeKind::Loop:
      case NetNodeKind::MakeAggregate:
      case NetNodeKind::ProjectField:
      case NetNodeKind::MakeVariant:
      case NetNodeKind::MatchVariant:
      case NetNodeKind::MakeUnique:
      case NetNodeKind::DerefUnique:
        error("LOOM-VER-120",
              "node kind " + std::string(toString(N.Kind)) +
                  " is not representable in loom-net-ir v1 lowering "
                  "(control-flow/aggregate lowering is a recorded Phase 2B "
                  "blocker; clean-rejected upstream as LOOM-MID-079/011/020)",
              F.QualifiedName + " node " + std::to_string(N.Id));
        break;
      default:
        break;
      }
    }
  }

  // --- Rule: Branch node well-formedness (Stage B Core 2) ---
  // A Branch node represents an if/else diamond with two arm sub-nets.
  // SubNets[0] = else arm, SubNets[1] = then arm (Vine swap order).
  // Checks:
  //   LOOM-VER-130: each SubNets name must resolve to a function in the module
  //   LOOM-VER-131: Branch must have exactly 2 SubNets; InputWires count must
  //                 equal 1 (condition) + arm.ParamTypes.size(); OutputWires
  //                 count must equal arm.ReturnTypes.size()
  //   LOOM-VER-132: both arms must have identical ParamTypes and ReturnTypes
  //                 (shape equality)
  //   LOOM-VER-133: condition input wire (InputWires[0]) type must be Bool
  //   LOOM-VER-134: both arms must have identical HasIO markings (Watchdog F3)
  //   LOOM-VER-135: wire types must match arm signature types (Watchdog F5)
  void checkBranchWellFormedness(const NetModule &M) {
    for (const NetFunction &F : M.Functions) {
      // Build wire id -> type map for this function
      std::map<std::uint32_t, const NetWire *> Wires;
      for (const NetWire &W : F.Wires)
        Wires[W.Id] = &W;

      for (const NetNode &N : F.Nodes) {
        if (N.Kind != NetNodeKind::Branch)
          continue;

        const std::string Ctx = F.QualifiedName + " node " + std::to_string(N.Id);

        // LOOM-VER-131: exactly 2 subnets
        if (N.SubNets.size() != 2) {
          error("LOOM-VER-131",
                "Branch node must have exactly 2 subnets [else, then], got " +
                    std::to_string(N.SubNets.size()),
                Ctx);
          continue;
        }

        // LOOM-VER-130: each subnet name must resolve
        const NetFunction *ElseArm = M.findFunction(N.SubNets[0]);
        const NetFunction *ThenArm = M.findFunction(N.SubNets[1]);
        if (!ElseArm) {
          error("LOOM-VER-130",
                "Branch subnet '" + N.SubNets[0] + "' (else arm) does not "
                "resolve to a function in the module",
                Ctx);
        }
        if (!ThenArm) {
          error("LOOM-VER-130",
                "Branch subnet '" + N.SubNets[1] + "' (then arm) does not "
                "resolve to a function in the module",
                Ctx);
        }
        if (!ElseArm || !ThenArm)
          continue;

        // LOOM-VER-132: shape equality between arms
        if (ElseArm->ParamTypes != ThenArm->ParamTypes) {
          error("LOOM-VER-132",
                "Branch arms have mismatched ParamTypes: else=" +
                    std::to_string(ElseArm->ParamTypes.size()) + " params, then=" +
                    std::to_string(ThenArm->ParamTypes.size()) + " params",
                Ctx);
        }
        if (ElseArm->ReturnTypes != ThenArm->ReturnTypes) {
          error("LOOM-VER-132",
                "Branch arms have mismatched ReturnTypes: else=" +
                    std::to_string(ElseArm->ReturnTypes.size()) + " returns, then=" +
                    std::to_string(ThenArm->ReturnTypes.size()) + " returns",
                Ctx);
        }

        // LOOM-VER-134 (Watchdog F3): arm HasIO equality. The emitter keys
        // the CTX_TREE IO slot on ArmKeepIO = HasIO || is-entry; mismatched
        // HasIO between arms means the emitter's LOOM-BE-092 KeepIO check
        // would fire. Catch it here at verification time.
        if (ElseArm->HasIO != ThenArm->HasIO) {
          error("LOOM-VER-134",
                "Branch arms have mismatched HasIO markings: else('" +
                    N.SubNets[0] + "')=" +
                    std::string(ElseArm->HasIO ? "true" : "false") + ", then('" +
                    N.SubNets[1] + "')=" +
                    std::string(ThenArm->HasIO ? "true" : "false"),
                Ctx);
        }

        // LOOM-VER-131: arity checks
        const size_t ExpectedInputs = 1 + ElseArm->ParamTypes.size();
        if (N.InputWires.size() != ExpectedInputs) {
          error("LOOM-VER-131",
                "Branch InputWires count " + std::to_string(N.InputWires.size()) +
                    " != 1 (condition) + " + std::to_string(ElseArm->ParamTypes.size()) +
                    " (arm params) = " + std::to_string(ExpectedInputs),
                Ctx);
        }
        const size_t ExpectedOutputs = ElseArm->ReturnTypes.size();
        if (N.OutputWires.size() != ExpectedOutputs) {
          error("LOOM-VER-131",
                "Branch OutputWires count " + std::to_string(N.OutputWires.size()) +
                    " != arm ReturnTypes count " + std::to_string(ExpectedOutputs),
                Ctx);
        }

        // LOOM-VER-133: condition wire type must be Bool
        if (!N.InputWires.empty()) {
          auto It = Wires.find(N.InputWires[0]);
          if (It != Wires.end()) {
            if (It->second->Type.kind() != NetTypeKind::Bool) {
              error("LOOM-VER-133",
                    "Branch condition wire " + std::to_string(N.InputWires[0]) +
                        " has type " + It->second->Type.str() + ", expected bool",
                    Ctx);
            }
          }
        }

        // LOOM-VER-135 (Watchdog F5): wire types must match arm signature
        // types. InputWires[1+i] must match ParamTypes[i]; OutputWires[i]
        // must match ReturnTypes[i]. (Counts are checked by VER-131 above;
        // only compare when counts are sufficient to avoid spurious errors.)
        for (size_t I = 0; I < ElseArm->ParamTypes.size() &&
                            I + 1 < N.InputWires.size();
             ++I) {
          auto It = Wires.find(N.InputWires[I + 1]);
          if (It != Wires.end() &&
              It->second->Type != ElseArm->ParamTypes[I]) {
            error("LOOM-VER-135",
                  "Branch live-in wire " + std::to_string(N.InputWires[I + 1]) +
                      " (slot " + std::to_string(I) + ") has type " +
                      It->second->Type.str() + " but arm param " +
                      std::to_string(I) + " has type " +
                      ElseArm->ParamTypes[I].str(),
                  Ctx);
          }
        }
        for (size_t I = 0; I < ElseArm->ReturnTypes.size() &&
                            I < N.OutputWires.size();
             ++I) {
          auto It = Wires.find(N.OutputWires[I]);
          if (It != Wires.end() &&
              It->second->Type != ElseArm->ReturnTypes[I]) {
            error("LOOM-VER-135",
                  "Branch live-out wire " + std::to_string(N.OutputWires[I]) +
                      " (slot " + std::to_string(I) + ") has type " +
                      It->second->Type.str() + " but arm return " +
                      std::to_string(I) + " has type " +
                      ElseArm->ReturnTypes[I].str(),
                  Ctx);
          }
        }
      }
    }
  }

  // --- Rule: Call node well-formedness (Stage B Core 2 Inc 3 Step 2.1) ---
  // Call nodes now include recursive calls (direct/mutual recursion and
  // loop sub-net self-calls via lazy ivm:graft) and multi-result calls
  // (loop sub-nets return one value per live-out slot). Checks:
  //   LOOM-VER-140: the callee name must be non-empty and resolve to a
  //                 function in the module (recursive call validity)
  //   LOOM-VER-141: InputWires count must equal the callee's ParamTypes
  //                 count and OutputWires count must equal its ReturnTypes
  //                 count (loop sub-net arity: params match call args)
  //   LOOM-VER-142: wire types must match the callee signature elementwise
  //                 in STORAGE type (kind + width; signedness is an op-level
  //                 interpretation over identical n32 storage, so it is not
  //                 compared) — loop-carried phi type consistency
  void checkCallWellFormedness(const NetModule &M) {
    auto SameStorage = [](const NetType &A, const NetType &B) {
      // Bool is stored as an n32 0/1 cell (NetIR.h: "Bool: n32 0/1"), so it
      // is storage-compatible with a full-width N32 cell; signedness is an
      // op-level interpretation over identical storage and is not compared.
      auto Class = [](const NetType &T) {
        return T.kind() == NetTypeKind::Bool ? NetTypeKind::N32 : T.kind();
      };
      auto Width = [](const NetType &T) {
        return T.kind() == NetTypeKind::Bool ? 32u : T.bitWidth();
      };
      if (Class(A) != Class(B))
        return false;
      if (Class(A) == NetTypeKind::N32)
        return Width(A) == Width(B);
      return true; // F32/F64/...: kind equality is storage equality
    };
    for (const NetFunction &F : M.Functions) {
      std::map<std::uint32_t, const NetWire *> Wires;
      for (const NetWire &W : F.Wires)
        Wires[W.Id] = &W;
      for (const NetNode &N : F.Nodes) {
        if (N.Kind != NetNodeKind::Call)
          continue;
        const std::string Ctx =
            F.QualifiedName + " node " + std::to_string(N.Id);
        // LOOM-VER-140: callee must resolve (recursive call validity)
        if (N.CalleeName.empty()) {
          error("LOOM-VER-140", "Call node has an empty callee name", Ctx);
          continue;
        }
        const NetFunction *Callee = M.findFunction(N.CalleeName);
        if (!Callee) {
          error("LOOM-VER-140",
                "Call callee '" + N.CalleeName +
                    "' does not resolve to a function in the module",
                Ctx);
          continue;
        }
        // LOOM-VER-141: arity (loop sub-net params match call args)
        if (N.InputWires.size() != Callee->ParamTypes.size()) {
          error("LOOM-VER-141",
                "Call arg count " + std::to_string(N.InputWires.size()) +
                    " != callee '" + N.CalleeName + "' param count " +
                    std::to_string(Callee->ParamTypes.size()),
                Ctx);
        }
        if (N.OutputWires.size() != Callee->ReturnTypes.size()) {
          error("LOOM-VER-141",
                "Call result count " + std::to_string(N.OutputWires.size()) +
                    " != callee '" + N.CalleeName + "' return count " +
                    std::to_string(Callee->ReturnTypes.size()),
                Ctx);
        }
        // LOOM-VER-142: storage-type consistency (loop-carried phi types)
        for (size_t I = 0; I < Callee->ParamTypes.size() &&
                            I < N.InputWires.size();
             ++I) {
          auto It = Wires.find(N.InputWires[I]);
          if (It != Wires.end() &&
              !SameStorage(It->second->Type, Callee->ParamTypes[I])) {
            error("LOOM-VER-142",
                  "Call arg wire " + std::to_string(N.InputWires[I]) +
                      " (slot " + std::to_string(I) + ") has storage type " +
                      It->second->Type.str() + " but callee '" +
                      N.CalleeName + "' param " + std::to_string(I) +
                      " has type " + Callee->ParamTypes[I].str(),
                  Ctx);
          }
        }
        for (size_t I = 0; I < Callee->ReturnTypes.size() &&
                            I < N.OutputWires.size();
             ++I) {
          auto It = Wires.find(N.OutputWires[I]);
          if (It != Wires.end() &&
              !SameStorage(It->second->Type, Callee->ReturnTypes[I])) {
            error("LOOM-VER-142",
                  "Call result wire " + std::to_string(N.OutputWires[I]) +
                      " (slot " + std::to_string(I) + ") has storage type " +
                      It->second->Type.str() + " but callee '" +
                      N.CalleeName + "' return " + std::to_string(I) +
                      " has type " + Callee->ReturnTypes[I].str(),
                  Ctx);
          }
        }
      }
    }
  }

  // --- Rule: no duplicate function names ---
  void checkUniqueFunctionNames(const NetModule &M) {
    std::set<std::string> Names;
    for (const NetFunction &F : M.Functions) {
      if (!Names.insert(F.QualifiedName).second) {
        error("LOOM-VER-080",
              "duplicate function name '" + F.QualifiedName + "'",
              "module");
      }
    }
  }

  // --- Module-level rules: IO-effect marking consistency (Stage B CORE-1)
  // ---
  // The serialized NetFunction::HasIO marking is the single normative
  // source for the emitter's implicit IO-pair threading, so it is verified
  // here independently of the producing pass, recomputed from NetIR alone:
  //   (a) LOOM-VER-121: HasIO == false but the function contains an IO node
  //       kind — an IO primitive inside a pure function.
  //   (b) LOOM-VER-122: the serialized marking must equal the marking
  //       recomputed from the module call graph over NetIR Call nodes plus
  //       direct IO node kinds (backward fixed-point propagation). Any
  //       mismatch, in either direction, is a stray/missing IO interface
  //       marking.
  //   (c) LOOM-VER-123: a Call node must never carry an EffectToken-typed
  //       input or output wire — token threading is an emitter convention,
  //       never a NetIR Call operand (IoToken drop/duplicate around calls).
  void checkIOEffectMarking(const NetModule &M) {
    auto IsIOKind = [](NetNodeKind K) {
      switch (K) {
      case NetNodeKind::IOStart:
      case NetNodeKind::IOPrintChar:
      case NetNodeKind::IOPrintByte:
      case NetNodeKind::IOFlush:
      case NetNodeKind::IOReadByte:
      case NetNodeKind::IOReadChar:
      case NetNodeKind::IOFinish:
        return true;
      default:
        return false;
      }
    };

    std::map<std::string, bool> Expected; // name -> recomputed marking
    std::map<std::string, std::set<std::string>> CallGraph; // caller->callees
    for (const NetFunction &F : M.Functions) {
      bool Direct = false;
      std::map<std::uint32_t, const NetWire *> Wires;
      for (const NetWire &W : F.Wires)
        Wires[W.Id] = &W;
      for (const NetNode &N : F.Nodes) {
        if (IsIOKind(N.Kind)) {
          Direct = true;
          if (!F.HasIO) {
            // (a) IO primitive inside a function marked pure.
            error("LOOM-VER-121",
                  "function is marked hasio false but contains IO node kind " +
                      std::string(toString(N.Kind)) +
                      " (IO primitive inside a pure function)",
                  F.QualifiedName + " node " + std::to_string(N.Id));
          }
        }
        if (N.Kind == NetNodeKind::Call) {
          if (!N.CalleeName.empty())
            CallGraph[F.QualifiedName].insert(N.CalleeName);
          // (c) no EffectToken-typed wire may touch a Call node.
          auto CheckTokWire = [&](std::uint32_t Wid, const char *Dir) {
            auto It = Wires.find(Wid);
            if (It != Wires.end() &&
                It->second->Type.kind() == NetTypeKind::EffectToken) {
              error("LOOM-VER-123",
                    "call node carries an EffectToken-typed " + std::string(Dir) +
                        " wire " + std::to_string(Wid) +
                        " (IoToken drop/duplicate around calls: token "
                        "threading is an emitter convention, never a NetIR "
                        "Call operand)",
                    F.QualifiedName + " node " + std::to_string(N.Id));
            }
          };
          for (std::uint32_t Wid : N.InputWires)
            CheckTokWire(Wid, "input");
          for (std::uint32_t Wid : N.OutputWires)
            CheckTokWire(Wid, "output");
        }
        // Watchdog F2: Branch SubNets edges must be visible to the VER-122
        // fixed-point. A Branch node's arm sub-nets are continuation nets
        // executed conditionally — IO occurring only inside an arm still
        // makes the parent IO-bearing (the selected arm's IO executes).
        // Without these edges: (a) pure parent + IO arms verifies VALID but
        // the emitter rejects LOOM-BE-081; (b) hasio-true parent whose IO
        // occurs only inside arms false-rejects with VER-122.
        if (N.Kind == NetNodeKind::Branch) {
          for (const std::string &SubnetName : N.SubNets) {
            if (!SubnetName.empty())
              CallGraph[F.QualifiedName].insert(SubnetName);
          }
        }
      }
      Expected[F.QualifiedName] = Direct;
    }

    // (b) backward fixed-point propagation over the module call graph.
    // Callees absent from the module cannot be resolved and propagate
    // nothing (mirrors the middle-end analysis, which only adds edges to
    // functions it lowers). Deterministic: std::map sorted-name iteration;
    // the fixpoint itself is order-independent.
    bool Changed = true;
    while (Changed) {
      Changed = false;
      for (auto &[Name, Val] : Expected) {
        if (Val)
          continue;
        auto It = CallGraph.find(Name);
        if (It == CallGraph.end())
          continue;
        for (const std::string &Callee : It->second) {
          auto ExpIt = Expected.find(Callee);
          if (ExpIt != Expected.end() && ExpIt->second) {
            Val = true;
            Changed = true;
            break;
          }
        }
      }
    }
    for (const NetFunction &F : M.Functions) {
      const bool Exp = Expected[F.QualifiedName];
      if (F.HasIO != Exp) {
        error("LOOM-VER-122",
              "hasio marking mismatch: serialized " +
                  std::string(F.HasIO ? "true" : "false") +
                  " but independently recomputed " +
                  std::string(Exp ? "true" : "false") +
                  " from the module call graph and IO node kinds "
                  "(stray/missing IO interface marking)",
              F.QualifiedName);
      }
    }
  }
// --- Rule: guarded-arm ownership / no guard bypass (Stage B Core 2
  // Inc 3 Step 2.5) ---
  // A function that appears in any Branch node's SubNets is an arm
  // sub-net: it is entered ONLY through its guarding Branch (guarded
  // evaluation, spec §6.8). It must never be the callee of a Call node —
  // a call to an arm sub-net would bypass the guard and execute the arm
  // unconditionally. Symmetrically, loop sub-nets (recursive Call
  // callees) are never Branch arms: the back-edge arm OWNS the recursive
  // call edge, never the reverse (loop/back-edge ownership).
  // (Switch arity note: multi-way switches lower to chains of binary
  // Branch nodes — lowerOneSwitch in MiddleEndPipeline.cpp documents the
  // chained-binary vs N+1-arm choice — so switch lowering introduces no
  // new node shapes and the existing LOOM-VER-131 binary-arity rule
  // covers every switch-derived Branch; no new switch arity rules are
  // needed.)
  void checkArmOwnership(const NetModule &M) {
    std::set<std::string> ArmSubNets;
    for (const NetFunction &F : M.Functions)
      for (const NetNode &N : F.Nodes)
        if (N.Kind == NetNodeKind::Branch)
          for (const std::string &S : N.SubNets)
            ArmSubNets.insert(S);
    for (const NetFunction &F : M.Functions)
      for (const NetNode &N : F.Nodes) {
        if (N.Kind != NetNodeKind::Call)
          continue;
        if (ArmSubNets.count(N.CalleeName))
          error("LOOM-VER-151",
                "Call targets Branch arm sub-net '" + N.CalleeName +
                    "' (guard bypass: arm sub-nets are entered only "
                    "through their guarding Branch, spec §6.8)",
                F.QualifiedName + " node " + std::to_string(N.Id));
      }
  }

  // --- Rule: IoToken wire endpoint conservation (Stage B Core 2 Inc 3
  // Step 2.5) ---
  // An EffectToken-typed wire may only connect IO-interface ports:
  //   producer ∈ {io_start, io_print_char, io_print_byte, io_flush,
  //               io_read_byte, io_read_char, arg}
  //   consumer ∈ {io_print_char, io_print_byte, io_flush, io_read_byte,
  //               io_read_char, io_finish}
  // The token is a linear, strictly-ordered capability (spec §4.2.5/6,
  // §6.3): it must never flow into arithmetic, branch, const, dup/erase,
  // or return ports (Call ports are already forbidden by LOOM-VER-123;
  // this rule closes every remaining node kind). IoToken conservation
  // across loop iterations holds because loop back-edges are Call nodes
  // (VER-123) and IO-bearing arms carry the token only through
  // io_start/io_finish marker portals INSIDE the arm sub-nets — never
  // through Branch ports.
  void checkIoTokenWireEndpoints(const NetFunction &F) {
    auto IsTokenProducer = [](NetNodeKind K) {
      switch (K) {
      case NetNodeKind::IOStart:
      case NetNodeKind::IOPrintChar:
      case NetNodeKind::IOPrintByte:
      case NetNodeKind::IOFlush:
      case NetNodeKind::IOReadByte:
      case NetNodeKind::IOReadChar:
      case NetNodeKind::Argument:
        return true;
      default:
        return false;
      }
    };
    auto IsTokenConsumer = [](NetNodeKind K) {
      switch (K) {
      case NetNodeKind::IOPrintChar:
      case NetNodeKind::IOPrintByte:
      case NetNodeKind::IOFlush:
      case NetNodeKind::IOReadByte:
      case NetNodeKind::IOReadChar:
      case NetNodeKind::IOFinish:
        return true;
      default:
        return false;
      }
    };
    std::map<std::uint32_t, const NetNode *> Nodes;
    for (const NetNode &N : F.Nodes)
      Nodes[N.Id] = &N;
    for (const NetWire &W : F.Wires) {
      if (W.Type.kind() != NetTypeKind::EffectToken)
        continue;
      const std::string Ctx =
          F.QualifiedName + " wire " + std::to_string(W.Id);
      auto PIt = Nodes.find(W.Producer.NodeId);
      if (PIt != Nodes.end() && !IsTokenProducer(PIt->second->Kind))
        error("LOOM-VER-150",
              "IoToken wire produced by non-IO node kind " +
                  std::string(toString(PIt->second->Kind)) +
                  " (token conservation: tokens flow only between "
                  "IO-interface ports, spec §6.3)",
              Ctx);
      auto CIt = Nodes.find(W.Consumer.NodeId);
      if (CIt != Nodes.end() && !IsTokenConsumer(CIt->second->Kind))
        error("LOOM-VER-150",
              "IoToken wire consumed by non-IO node kind " +
                  std::string(toString(CIt->second->Kind)) +
                  " (token conservation: tokens flow only between "
                  "IO-interface ports, spec §6.3)",
              Ctx);
    }
  }

  // --- Rule: no IO re-rooting under direct self-recursion (Stage B Core
  // 2 Inc 3 Step 2.5) ---
  // A function that calls ITSELF (direct recursion) is re-entered
  // dynamically, so it must not contain an io_start node: the single
  // dynamic IO root rule (spec §6.3 item 3) would be violated on the
  // second entry. The middle-end enforces the same rule upstream
  // (LOOM-MID-042/043); this is the independent NetIR-level check.
  // IO-bearing loop arms carry io_start/io_finish MARKER portals in
  // separate arm sub-nets, which are not self-calling, so valid loop
  // lowerings are unaffected.
  void checkNoIORerootingUnderSelfRecursion(const NetFunction &F) {
    bool HasSelfCall = false;
    bool HasIOStart = false;
    for (const NetNode &N : F.Nodes) {
      if (N.Kind == NetNodeKind::Call && N.CalleeName == F.QualifiedName)
        HasSelfCall = true;
      if (N.Kind == NetNodeKind::IOStart)
        HasIOStart = true;
    }
    if (HasSelfCall && HasIOStart)
      error("LOOM-VER-152",
            "function contains both a direct self-recursive Call and an "
            "io_start node (single dynamic IO root violated on "
            "re-entry, spec §6.3 item 3)",
            F.QualifiedName);
  }
};

} // namespace

VerifierResult verifyNetModule(const NetModule &M) {
  Verifier V;

  // F7 FIX: reject empty modules — a module with zero functions is not a
  // valid compilation result (spec §8.2: never emit partial success).
  if (M.Functions.empty()) {
    V.error("LOOM-VER-100", "empty module: zero functions (spec §8.2: no "
            "partial success artifacts)", "module");
    V.Result.Valid = false;
    return V.Result;
  }

  V.checkUniqueFunctionNames(M);
  for (const NetFunction &F : M.Functions) {
    // F7 FIX: reject empty functions — a function with zero nodes is a
    // vacuous result, not a valid lowering.
    if (F.Nodes.empty()) {
      V.error("LOOM-VER-101",
              "empty function: zero nodes (vacuous lowering, spec §8.2)",
              F.QualifiedName);
      continue;
    }
    V.checkWires(F);
    V.checkPortLinearity(F);
    V.checkWireNodeConsistency(F);
    V.checkDupEraseTypes(F);
    V.checkZeroUseValues(F);
    V.checkIoTokenLinearity(F);
    V.checkScalarWidths(F);
    V.checkSupportedNodeKinds(F);
    V.checkReturnDefinesOutputs(F);
    V.checkConstValues(F);
    V.checkIoTokenWireEndpoints(F);
    V.checkNoIORerootingUnderSelfRecursion(F);
  }
  V.checkDeterminism(M);
  V.checkIOEffectMarking(M);
  V.checkBranchWellFormedness(M);
  V.checkCallWellFormedness(M);
  V.checkArmOwnership(M);
  V.Result.Valid = V.Result.Diags.empty();
  return V.Result;
}

VerifierResult verifyNetIRText(std::string_view Text) {
  NetModule M;
  std::string Err;
  if (!NetModule::parse(Text, M, Err)) {
    VerifierResult R;
    R.Valid = false;
    R.Diags.push_back({"LOOM-VER-090", "parse error: " + Err, "input"});
    return R;
  }
  return verifyNetModule(M);
}

} // namespace loom::middleend

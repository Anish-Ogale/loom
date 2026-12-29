//===- netir_roundtrip_test.cpp - NetIR serialization round-trip test ----===//
//
// Loom Phase 2, gate ticket T-401 (2026-12-25).
// Verifies: (1) NetType classification (copyable/erasable/linear-only),
// (2) serialize->parse->serialize round-trip is byte-identical,
// (3) parser rejects malformed input with a clean error (no crash).
//
// Exit 0 = all checks pass. Exit 1 = failure (message on stderr).
//
//===----------------------------------------------------------------------===//

#include "NetIR.h"

#include <cassert>
#include <iostream>
#include <string>

using namespace loom::middleend;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "FAIL: " << #cond << " (line " << __LINE__ << ")\n";   \
      return 1;                                                            \
    }                                                                      \
  } while (0)

int main() {
  // --- NetType classification ---
  NetType I32 = NetType::n32(32, true);
  NetType U32 = NetType::n32(32, false);
  NetType I8 = NetType::n32(8, true);
  NetType F64 = NetType::f64();
  NetType Bool = NetType::boolean();
  NetType Tok = NetType::effectToken();
  NetType Ptr = NetType::uniquePtr(I32);
  NetType Agg = NetType::aggregate({I32, F64});
  NetType AggLinear = NetType::aggregate({I32, Tok});

  CHECK(I32.isCopyable() && I32.isErasable() && !I32.isLinearOnly());
  CHECK(F64.isCopyable() && F64.isErasable()); // copyable-via-primitive
  CHECK(Bool.isCopyable() && Bool.isErasable());
  CHECK(!Tok.isCopyable() && !Tok.isErasable() && Tok.isLinearOnly());
  CHECK(!Ptr.isCopyable() && Ptr.isErasable() && Ptr.isLinearOnly());
  CHECK(Agg.isCopyable() && Agg.isErasable());
  CHECK(!AggLinear.isCopyable() && !AggLinear.isErasable());

  // --- Type string round-trip ---
  CHECK(I32.str() == "i32");
  CHECK(U32.str() == "u32");
  CHECK(I8.str() == "i8");
  CHECK(F64.str() == "f64");
  CHECK(Bool.str() == "bool");
  CHECK(Tok.str() == "IoToken");
  CHECK(Ptr.str() == "unique_ptr<i32>");
  CHECK(Agg.str() == "{i32,f64}");

  // --- PrimOp labels ---
  PrimOp Op;
  CHECK(parsePrimOp("vi:n32:add", Op) && Op == PrimOp::N32Add);
  CHECK(parsePrimOp("vi:f64:fork", Op) == false); // not a PrimOp; it's a node tag
  CHECK(parsePrimOp("vi:f64:add", Op) && Op == PrimOp::F64Add);
  CHECK(std::string(toString(PrimOp::N32Add)) == "vi:n32:add");

  // --- Node kind labels ---
  NetNodeKind K;
  CHECK(parseNodeKind("@inet.dup", K) && K == NetNodeKind::Dup);
  CHECK(parseNodeKind("@inet.erase", K) && K == NetNodeKind::Erase);
  CHECK(parseNodeKind("@inet.io_start", K) && K == NetNodeKind::IOStart);
  CHECK(!parseNodeKind("@inet.bogus", K));

  // --- Build a small module and round-trip it ---
  NetModule M;
  NetFunction F;
  F.QualifiedName = "main";
  F.EffectSummary = "effectful";
  F.HasIO = true; // IO-effect marking (Stage B CORE-1): this function
                  // contains io_start/io_print_char/io_finish nodes
  F.Loc = {"test.cpp", 1, 1};
  F.ParamTypes = {};
  F.ReturnTypes = {NetType::n32(32, false)};

  // node 0: io_start -> IoToken
  NetNode N0;
  N0.Id = 0;
  N0.Kind = NetNodeKind::IOStart;
  N0.Type = NetType::effectToken();
  N0.OutputWires = {0};
  N0.Loc = {"test.cpp", 2, 3};
  F.Nodes.push_back(N0);

  // node 1: io_print_char(token, char) -> IoToken
  NetNode N1;
  N1.Id = 1;
  N1.Kind = NetNodeKind::IOPrintChar;
  N1.Type = NetType::effectToken();
  N1.InputWires = {0, 1};
  N1.OutputWires = {2};
  N1.Loc = {"test.cpp", 3, 3};
  F.Nodes.push_back(N1);

  // node 2: const u32 72 ('H')
  NetNode N2;
  N2.Id = 2;
  N2.Kind = NetNodeKind::Const;
  N2.Type = NetType::n32(32, false);
  N2.OutputWires = {1};
  N2.Loc = {"test.cpp", 3, 20};
  F.Nodes.push_back(N2);

  // node 3: io_finish(token)
  NetNode N3;
  N3.Id = 3;
  N3.Kind = NetNodeKind::IOFinish;
  N3.Type = NetType::effectToken();
  N3.InputWires = {2};
  N3.Loc = {"test.cpp", 4, 3};
  F.Nodes.push_back(N3);

  // node 4: const u32 42 (return value)
  NetNode N4;
  N4.Id = 4;
  N4.Kind = NetNodeKind::Const;
  N4.Type = NetType::n32(32, false);
  N4.OutputWires = {3};
  N4.Loc = {"test.cpp", 5, 10};
  F.Nodes.push_back(N4);

  // node 5: return
  NetNode N5;
  N5.Id = 5;
  N5.Kind = NetNodeKind::Return;
  N5.Type = NetType::n32(32, false);
  N5.InputWires = {3};
  N5.Loc = {"test.cpp", 5, 3};
  F.Nodes.push_back(N5);

  // wires
  NetWire W0;
  W0.Id = 0;
  W0.Type = NetType::effectToken();
  W0.Producer = {0, 0};
  W0.Consumer = {1, 0};
  F.Wires.push_back(W0);

  NetWire W1;
  W1.Id = 1;
  W1.Type = NetType::n32(32, false);
  W1.Producer = {2, 0};
  W1.Consumer = {1, 1};
  F.Wires.push_back(W1);

  NetWire W2;
  W2.Id = 2;
  W2.Type = NetType::effectToken();
  W2.Producer = {1, 0};
  W2.Consumer = {3, 0};
  F.Wires.push_back(W2);

  NetWire W3;
  W3.Id = 3;
  W3.Type = NetType::n32(32, false);
  W3.Producer = {4, 0};
  W3.Consumer = {5, 0};
  F.Wires.push_back(W3);

  M.Functions.push_back(F);

  // A second, pure function exercises the HasIO == false serialization.
  NetFunction Pure;
  Pure.QualifiedName = "helper";
  Pure.EffectSummary = "pure";
  Pure.HasIO = false;
  Pure.Loc = {"test.cpp", 10, 1};
  Pure.ReturnTypes = {NetType::n32(32, false)};
  NetNode PC0;
  PC0.Id = 0;
  PC0.Kind = NetNodeKind::Const;
  PC0.Type = NetType::n32(32, false);
  PC0.ConstValue = 7;
  PC0.OutputWires = {0};
  PC0.Loc = {"test.cpp", 11, 3};
  Pure.Nodes.push_back(PC0);
  NetNode PC1;
  PC1.Id = 1;
  PC1.Kind = NetNodeKind::Return;
  PC1.Type = NetType::n32(32, false);
  PC1.InputWires = {0};
  PC1.Loc = {"test.cpp", 12, 3};
  Pure.Nodes.push_back(PC1);
  NetWire PW0;
  PW0.Id = 0;
  PW0.Type = NetType::n32(32, false);
  PW0.Producer = {0, 0};
  PW0.Consumer = {1, 0};
  Pure.Wires.push_back(PW0);
  M.Functions.push_back(Pure);

  // --- Round-trip ---
  std::string S1 = M.serialize();
  // Both HasIO values appear in the function header lines.
  CHECK(S1.find("hasio true") != std::string::npos);
  CHECK(S1.find("hasio false") != std::string::npos);
  NetModule M2;
  std::string Err;
  CHECK(NetModule::parse(S1, M2, Err));
  std::string S2 = M2.serialize();
  CHECK(S1 == S2);
  // The marking survives the round-trip per function.
  bool SawTrue = false, SawFalse = false;
  for (const NetFunction &RF : M2.Functions) {
    if (RF.QualifiedName == "main") {
      CHECK(RF.HasIO);
      SawTrue = true;
    }
    if (RF.QualifiedName == "helper") {
      CHECK(!RF.HasIO);
      SawFalse = true;
    }
  }
  CHECK(SawTrue && SawFalse);

  // --- Branch node with SubNets (quoted string names) round-trip ---
  {
    NetModule BM;

    // Arm sub-nets (referenced by name from the Branch node)
    NetFunction ElseArm;
    ElseArm.QualifiedName = "branch_parent.regionE";
    ElseArm.EffectSummary = "pure";
    ElseArm.HasIO = false;
    ElseArm.Loc = {"test.cpp", 25, 1};
    ElseArm.ParamTypes = {NetType::n32(32, true)};
    ElseArm.ReturnTypes = {NetType::n32(32, true)};
    BM.Functions.push_back(ElseArm);

    NetFunction ThenArm;
    ThenArm.QualifiedName = "branch_parent.regionT";
    ThenArm.EffectSummary = "pure";
    ThenArm.HasIO = false;
    ThenArm.Loc = {"test.cpp", 30, 1};
    ThenArm.ParamTypes = {NetType::n32(32, true)};
    ThenArm.ReturnTypes = {NetType::n32(32, true)};
    BM.Functions.push_back(ThenArm);

    // Parent function with a Branch node
    NetFunction BF;
    BF.QualifiedName = "branch_parent";
    BF.EffectSummary = "pure";
    BF.HasIO = false;
    BF.Loc = {"test.cpp", 20, 1};
    BF.ParamTypes = {NetType::boolean(), NetType::n32(32, true)};
    BF.ReturnTypes = {NetType::n32(32, true)};

    // node 0: Argument (condition, bool)
    NetNode BN0;
    BN0.Id = 0;
    BN0.Kind = NetNodeKind::Argument;
    BN0.Type = NetType::boolean();
    BN0.OutputWires = {0};
    BN0.Loc = {"test.cpp", 20, 1};
    BF.Nodes.push_back(BN0);

    // node 1: Argument (live-in value, i32)
    NetNode BN1;
    BN1.Id = 1;
    BN1.Kind = NetNodeKind::Argument;
    BN1.Type = NetType::n32(32, true);
    BN1.OutputWires = {1};
    BN1.Loc = {"test.cpp", 20, 1};
    BF.Nodes.push_back(BN1);

    // node 2: Branch with condition + one live-in, one live-out
    NetNode BN2;
    BN2.Id = 2;
    BN2.Kind = NetNodeKind::Branch;
    BN2.Type = NetType::n32(32, true);
    BN2.InputWires = {0, 1};  // condition + live-in
    BN2.OutputWires = {2};     // live-out
    BN2.SubNets = {"branch_parent.regionE", "branch_parent.regionT"};
    BN2.Loc = {"test.cpp", 21, 3};
    BF.Nodes.push_back(BN2);

    // node 3: return
    NetNode BN3;
    BN3.Id = 3;
    BN3.Kind = NetNodeKind::Return;
    BN3.Type = NetType::n32(32, true);
    BN3.InputWires = {2};
    BN3.Loc = {"test.cpp", 22, 3};
    BF.Nodes.push_back(BN3);

    NetWire BW0;
    BW0.Id = 0;
    BW0.Type = NetType::boolean();
    BW0.Producer = {0, 0};
    BW0.Consumer = {2, 0};
    BF.Wires.push_back(BW0);

    NetWire BW1;
    BW1.Id = 1;
    BW1.Type = NetType::n32(32, true);
    BW1.Producer = {1, 0};
    BW1.Consumer = {2, 1};
    BF.Wires.push_back(BW1);

    NetWire BW2;
    BW2.Id = 2;
    BW2.Type = NetType::n32(32, true);
    BW2.Producer = {2, 0};
    BW2.Consumer = {3, 0};
    BF.Wires.push_back(BW2);

    BM.Functions.push_back(BF);

    std::string BS1 = BM.serialize();
    // Verify subnets are emitted as quoted strings
    CHECK(BS1.find("subnets [\"branch_parent.regionE\",\"branch_parent.regionT\"]") != std::string::npos);

    NetModule BM2;
    std::string BErr;
    CHECK(NetModule::parse(BS1, BM2, BErr));
    std::string BS2 = BM2.serialize();
    CHECK(BS1 == BS2);

    // Verify SubNets survived the round-trip as strings
    bool FoundBranch = false;
    for (const NetFunction &RF : BM2.Functions) {
      if (RF.QualifiedName == "branch_parent") {
        for (const NetNode &RN : RF.Nodes) {
          if (RN.Kind == NetNodeKind::Branch) {
            CHECK(RN.SubNets.size() == 2);
            CHECK(RN.SubNets[0] == "branch_parent.regionE");
            CHECK(RN.SubNets[1] == "branch_parent.regionT");
            FoundBranch = true;
          }
        }
      }
    }
    CHECK(FoundBranch);

    // Verify the old bare-uint format is now rejected
    NetModule BM3;
    CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio false\n"
                            "  params\n  returns i32\n"
                            "  node 0 @inet.branch : i32 in [0] out [1] subnets [0,1] loc \"-\"\n"
                            "end\n",
                            BM3, BErr));

    // Watchdog F7/N2: strict parseStringList — missing comma must fail.
    NetModule BM4;
    CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio false\n"
                            "  params\n  returns i32\n"
                            "  node 0 @inet.branch : i32 in [0] out [1] subnets [\"a\" \"b\"] loc \"-\"\n"
                            "end\n",
                            BM4, BErr));

    // Watchdog F7/N2: strict parseStringList — trailing comma must fail.
    NetModule BM5;
    CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio false\n"
                            "  params\n  returns i32\n"
                            "  node 0 @inet.branch : i32 in [0] out [1] subnets [\"a\",\"b\",] loc \"-\"\n"
                            "end\n",
                            BM5, BErr));
  }

  // --- Parser rejects malformed input cleanly ---
  NetModule M3;
  CHECK(!NetModule::parse("loom-net-ir v2\n", M3, Err));
  CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio false\n",
                          M3, Err)); // missing end
  CHECK(!NetModule::parse("loom-net-ir v1\nbogus record\n", M3, Err));
  CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio false\n"
                          "  node 0 @inet.bogus : i32 in [] out [] loc \"-\"\n"
                          "end\n",
                          M3, Err)); // unknown node kind
  // Stage B CORE-1: the hasio marking is mandatory and strictly valued.
  CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\"\n"
                          "  params\n  returns\nend\n",
                          M3, Err)); // missing hasio
  CHECK(!NetModule::parse("loom-net-ir v1\nfunction \"x\" \"-\" effect \"pure\" hasio maybe\n"
                          "  params\n  returns\nend\n",
                          M3, Err)); // bad hasio value

  // --- Dup/Erase type rules encoded in the type system ---
  // f64 dup is allowed (copyable via vi:f64:fork); IoToken dup is not.
  CHECK(NetType::f64().isCopyable());
  CHECK(!NetType::effectToken().isCopyable());
  CHECK(!NetType::effectToken().isErasable());

  std::cout << "netir_roundtrip_test: ALL PASS\n";
  return 0;
}

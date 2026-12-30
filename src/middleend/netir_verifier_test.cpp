//===- netir_verifier_test.cpp - Independent verifier tests --------------===//
//
// Loom Phase 2, tickets T-404/T-405 (2026-12-25).
// Tests the independent NetIRVerifier against: (1) a valid module (must
// pass), (2) deliberately corrupted fixtures (must each be rejected with a
// clean diagnostic, non-zero exit, no crash). The verifier is decoupled
// from LinearizeSSA — these fixtures are hand-written net IR text, not
// output of the producing pass.
//
// Stage B CORE-1: every function header carries the mandatory
// `hasio true|false` IO-effect marking; fixtures set it consistently with
// their body unless the fixture specifically targets a marking rule
// (LOOM-VER-121/122/123, tests 18-20).
//
// Exit 0 = all checks pass. Exit 1 = failure.
//
//===----------------------------------------------------------------------===//

#include "NetIRVerifier.h"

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

/// Builds a minimal valid net IR text for testing.
std::string validModule() {
  return R"(loom-net-ir v1
function "main" "test.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "test.cpp:1:1"
  node 1 @inet.const : i32 in [] out [1] loc "test.cpp:2:3"
  node 2 @inet.op : i32 op vi:n32:add in [0,1] out [2] loc "test.cpp:2:3"
  node 3 @inet.ret : i32 in [2] out [] loc "test.cpp:3:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
}

int main() {
  // --- Test 1: valid module passes ---
  {
    VerifierResult R = verifyNetIRText(validModule());
    if (!R.Valid) {
      std::cerr << "FAIL: valid module rejected:\n";
      for (const auto &D : R.Diags)
        std::cerr << "  " << D.str() << "\n";
      return 1;
    }
  }

  // --- Test 2: parse error (malformed text) ---
  {
    VerifierResult R = verifyNetIRText("loom-net-ir v2\n");
    CHECK(!R.Valid);
    CHECK(!R.Diags.empty());
  }

  // --- Test 3: δ on linear-only type (IoToken) ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params IoToken
  returns IoToken
  node 0 @inet.arg : IoToken in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.dup : IoToken in [0] out [1,2] loc "t.cpp:2:3"
  node 2 @inet.io_finish : IoToken in [1] out [] loc "t.cpp:3:3"
  node 3 @inet.io_finish : IoToken in [2] out [] loc "t.cpp:4:3"
  wire 0 : IoToken from 0:0 to 1:0
  wire 1 : IoToken from 1:1 to 2:0
  wire 2 : IoToken from 1:2 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundDupOnToken = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-021" || D.Code == "LOOM-VER-020")
        FoundDupOnToken = true;
    CHECK(FoundDupOnToken);
  }

  // --- Test 4: ε on non-erasable type (IoToken) ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio false
  params IoToken
  returns
  node 0 @inet.arg : IoToken in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.erase : IoToken in [0] out [] loc "t.cpp:2:3"
  wire 0 : IoToken from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundEraseOnToken = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-025" || D.Code == "LOOM-VER-024")
        FoundEraseOnToken = true;
    CHECK(FoundEraseOnToken);
  }

  // --- Test 5: zero-use non-erasable value ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params IoToken
  returns
  node 0 @inet.arg : IoToken in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.io_finish : IoToken in [] out [] loc "t.cpp:2:3"
  wire 0 : IoToken from 0:0 to 4294967295:0
end
)";
    // Wire 0 has consumer UINT32_MAX (dangling). The arg's output wire 0
    // has zero real uses and IoToken is non-erasable.
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
  }

  // --- Test 6: unapproved integer width ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params i64
  returns i64
  node 0 @inet.arg : i64 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i64 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i64 from 0:0 to 1:0
end
)";
    // Note: i64 won't even parse (parseType rejects it), so this tests the
    // parse-level rejection.
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
  }

  // --- Test 7: multiple io_start in one function ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params
  returns
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.io_start : IoToken in [] out [1] loc "t.cpp:3:3"
  node 2 @inet.io_finish : IoToken in [0] out [] loc "t.cpp:4:3"
  node 3 @inet.io_finish : IoToken in [1] out [] loc "t.cpp:5:3"
  wire 0 : IoToken from 0:0 to 2:0
  wire 1 : IoToken from 1:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundMultiStart = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-041")
        FoundMultiStart = true;
    CHECK(FoundMultiStart);
  }

  // --- Test 8: consumer port with multiple wires (linearity violation) ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params i32 i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:1:1"
  node 2 @inet.op : i32 op vi:n32:add in [0,1] out [2] loc "t.cpp:2:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:3:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:0
  wire 2 : i32 from 2:0 to 3:0
end
)";
    // Both wire 0 and wire 1 target consumer port 2:0 — linearity violation.
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundLinearity = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-011")
        FoundLinearity = true;
    CHECK(FoundLinearity);
  }

  // --- Test 9: δ with wrong arity (1 output instead of >=2) ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.dup : i32 in [0] out [1] loc "t.cpp:2:3"
  node 2 @inet.ret : i32 in [1] out [] loc "t.cpp:3:3"
  wire 0 : i32 from 0:0 to 1:0
  wire 1 : i32 from 1:1 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundArity = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-023")
        FoundArity = true;
    CHECK(FoundArity);
  }

  // --- Test 10: return count mismatch ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32 i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i32 from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundRetMismatch = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-060")
        FoundRetMismatch = true;
    CHECK(FoundRetMismatch);
  }

  // --- Test 11: duplicate node id ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 0 @inet.const : i32 in [] out [1] loc "t.cpp:2:3"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:3:3"
  wire 0 : i32 from 0:0 to 1:0
  wire 1 : i32 from 0:0 to 4294967295:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundDup = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-004")
        FoundDup = true;
    CHECK(FoundDup);
  }

  // --- Test 12: determinism — valid module round-trips byte-identically ---
  {
    NetModule M;
    std::string Err;
    CHECK(NetModule::parse(validModule(), M, Err));
    std::string S1 = M.serialize();
    NetModule M2;
    CHECK(NetModule::parse(S1, M2, Err));
    std::string S2 = M2.serialize();
    CHECK(S1 == S2);
  }

  // --- Test 13 (N6): empty module rejected (LOOM-VER-100) ---
  {
    VerifierResult R = verifyNetIRText("loom-net-ir v1\n");
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-100")
        Found = true;
    CHECK(Found);
  }

  // --- Test 14 (N6): empty function rejected (LOOM-VER-101) ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params
  returns
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-101")
        Found = true;
    CHECK(Found);
  }

  // --- Test 15 (N1): constant values preserved in round-trip ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio false
  params
  returns u32
  node 0 @inet.const : u32 value 42 in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
end
)";
    NetModule M;
    std::string Err;
    CHECK(NetModule::parse(Text, M, Err));
    CHECK(M.Functions.size() == 1);
    bool FoundConst = false;
    for (const auto &N : M.Functions[0].Nodes) {
      if (N.Kind == NetNodeKind::Const) {
        CHECK(N.ConstValue == 42);
        FoundConst = true;
      }
    }
    CHECK(FoundConst);
    // Round-trip preserves the value.
    std::string S1 = M.serialize();
    NetModule M2;
    CHECK(NetModule::parse(S1, M2, Err));
    for (const auto &N : M2.Functions[0].Nodes) {
      if (N.Kind == NetNodeKind::Const)
        CHECK(N.ConstValue == 42);
    }
  }

  // --- Test 16 (Watchdog N-5): node kinds not representable in v1 lowering
  // (Loop here; Branch is now supported in Stage B Core 2) are rejected
  // with LOOM-VER-120 ---
  {
    std::string Text = R"(loom-net-ir v1
function "_Z4demov" "repro.cpp:1:1" effect "effectful" hasio true
  params 
  returns 
  node 0 @inet.io_start : IoToken in [] out [0] loc "repro.cpp:2:1"
  node 1 @inet.io_finish : IoToken in [0] out [] loc "repro.cpp:3:1"
  node 2 @inet.loop : bool in [] out [1] loc "repro.cpp:4:1"
  node 3 @inet.ret : bool in [] out [] loc "repro.cpp:5:1"
  wire 0 : IoToken from 0:0 to 1:0
  wire 1 : bool from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found120 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-120")
        Found120 = true;
    CHECK(Found120);
  }

  // --- Test 17 (Watchdog N-4, Stage A closeout 2026-12-28): node
  // InputWires/OutputWires must agree with the wire Producer/Consumer
  // annotations (LOOM-VER-070..075). Both disagreement directions are
  // fixtures: (a) a node lists a wire as input while the wire's consumer
  // annotation names a different node; (b) a wire's consumer annotation
  // names a node that does not list the wire as input. ---
  {
    // (a) node 3 lists wire 0 as an extra input; wire 0's annotation still
    // says consumer node 2 -> LOOM-VER-071.
    std::string Text = R"(loom-net-ir v1
function "main" "test.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "test.cpp:1:1"
  node 1 @inet.const : i32 in [] out [1] loc "test.cpp:2:3"
  node 2 @inet.op : i32 op vi:n32:add in [0,1] out [2] loc "test.cpp:2:3"
  node 3 @inet.ret : i32 in [2,0] out [] loc "test.cpp:3:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found071 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-071")
        Found071 = true;
    CHECK(Found071);
  }
  {
    // (b) wire 2's consumer annotation says node 2, but node 2 does not
    // list wire 2 as input (node 3 does) -> LOOM-VER-074 (and -071).
    std::string Text = R"(loom-net-ir v1
function "main" "test.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "test.cpp:1:1"
  node 1 @inet.const : i32 in [] out [1] loc "test.cpp:2:3"
  node 2 @inet.op : i32 op vi:n32:add in [0,1] out [2] loc "test.cpp:2:3"
  node 3 @inet.ret : i32 in [2] out [] loc "test.cpp:3:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found074 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-074")
        Found074 = true;
    CHECK(Found074);
  }

  // --- Test 18 (CORE-1, rule a): IO primitive inside a pure function ---
  // Function marked hasio false but contains an io_start node kind ->
  // LOOM-VER-121 (the marking mismatch also trips LOOM-VER-122; this
  // fixture targets the specific rule-(a) diagnostic).
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio false
  params
  returns
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.io_finish : IoToken in [0] out [] loc "t.cpp:3:3"
  wire 0 : IoToken from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found121 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-121")
        Found121 = true;
    CHECK(Found121);
  }

  // --- Test 19 (CORE-1, rule b): stray/missing IO interface marking ---
  // Both mismatch directions are fixtures.
  {
    // (a) stray marking: hasio true but the body is pure (no IO node
    // kinds, no IO-reachable callees) -> recomputed false -> LOOM-VER-122.
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "pure" hasio true
  params
  returns u32
  node 0 @inet.const : u32 value 42 in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found122 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-122")
        Found122 = true;
    CHECK(Found122);
  }
  {
    // (b) missing marking: caller marked hasio false but calls an
    // IO-bearing callee (correctly marked true) — backward propagation
    // recomputes the caller as true -> LOOM-VER-122 on the caller only.
    std::string Text = R"(loom-net-ir v1
function "callee" "t.cpp:1:1" effect "effectful" hasio true
  params
  returns
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.io_finish : IoToken in [0] out [] loc "t.cpp:3:3"
  wire 0 : IoToken from 0:0 to 1:0
end
function "caller" "t.cpp:10:1" effect "pure" hasio false
  params
  returns
  node 0 @inet.call : bool callee "callee" in [] out [] loc "t.cpp:11:3"
  node 1 @inet.ret : bool in [] out [] loc "t.cpp:12:3"
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found122 = false;
    bool CalleeClean = true;
    for (const auto &D : R.Diags) {
      if (D.Code == "LOOM-VER-122") {
        Found122 = true;
        if (D.Context.find("caller") == std::string::npos)
          CalleeClean = false;
      }
    }
    CHECK(Found122);
    CHECK(CalleeClean); // the correctly-marked callee must not be flagged
  }

  // --- Test 20 (CORE-1, rule c): EffectToken-typed wire on a Call node ---
  // Token threading is an emitter convention, never a NetIR Call operand:
  // a call node carrying an IoToken input/output wire -> LOOM-VER-123.
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params
  returns
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.call : IoToken callee "g" in [0] out [1] loc "t.cpp:3:3"
  node 2 @inet.io_finish : IoToken in [1] out [] loc "t.cpp:4:3"
  wire 0 : IoToken from 0:0 to 1:0
  wire 1 : IoToken from 1:0 to 2:0
end
function "g" "t.cpp:10:1" effect "effectful" hasio true
  params
  returns
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:11:3"
  node 1 @inet.io_finish : IoToken in [0] out [] loc "t.cpp:12:3"
  wire 0 : IoToken from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found123 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-123")
        Found123 = true;
    CHECK(Found123);
  }

  // --- Test 21 (Stage B Core 2): valid Branch node passes all checks ---
  {
    std::string Text = R"(loom-net-ir v1
function "parent.regionE" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent.regionT" "t.cpp:5:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:5:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:6:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent" "t.cpp:10:1" effect "pure" hasio false
  params bool i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:10:1"
  node 2 @inet.branch : i32 in [0,1] out [2] subnets ["parent.regionE","parent.regionT"] loc "t.cpp:11:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:12:3"
  wire 0 : bool from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    if (!R.Valid) {
      std::cerr << "FAIL: valid Branch module rejected:\n";
      for (const auto &D : R.Diags)
        std::cerr << "  " << D.str() << "\n";
      return 1;
    }
  }

  // --- Test 22 (Stage B Core 2): unresolved subnet name -> LOOM-VER-130 ---
  {
    std::string Text = R"(loom-net-ir v1
function "parent" "t.cpp:10:1" effect "pure" hasio false
  params bool i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:10:1"
  node 2 @inet.branch : i32 in [0,1] out [2] subnets ["nonexistent.else","nonexistent.then"] loc "t.cpp:11:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:12:3"
  wire 0 : bool from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found130 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-130")
        Found130 = true;
    CHECK(Found130);
  }

  // --- Test 23 (Stage B Core 2): arity mismatch -> LOOM-VER-131 ---
  {
    // Branch has 3 input wires but arms only take 1 param (expect 1+1=2)
    std::string Text = R"(loom-net-ir v1
function "parent.regionE" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent.regionT" "t.cpp:5:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:5:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:6:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent" "t.cpp:10:1" effect "pure" hasio false
  params bool i32 i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:10:1"
  node 2 @inet.arg : i32 in [] out [2] loc "t.cpp:10:1"
  node 3 @inet.branch : i32 in [0,1,2] out [3] subnets ["parent.regionE","parent.regionT"] loc "t.cpp:11:3"
  node 4 @inet.ret : i32 in [3] out [] loc "t.cpp:12:3"
  wire 0 : bool from 0:0 to 3:0
  wire 1 : i32 from 1:0 to 3:1
  wire 2 : i32 from 2:0 to 3:2
  wire 3 : i32 from 3:0 to 4:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found131 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-131")
        Found131 = true;
    CHECK(Found131);
  }

  // --- Test 24 (Stage B Core 2): shape mismatch between arms -> LOOM-VER-132 ---
  {
    // else arm takes i32 param, then arm takes i32+i32 params
    std::string Text = R"(loom-net-ir v1
function "parent.regionE" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent.regionT" "t.cpp:5:1" effect "pure" hasio false
  params i32 i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:5:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:5:1"
  node 2 @inet.ret : i32 in [0] out [] loc "t.cpp:6:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 4294967295:0
end
function "parent" "t.cpp:10:1" effect "pure" hasio false
  params bool i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:10:1"
  node 2 @inet.branch : i32 in [0,1] out [2] subnets ["parent.regionE","parent.regionT"] loc "t.cpp:11:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:12:3"
  wire 0 : bool from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found132 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-132")
        Found132 = true;
    CHECK(Found132);
  }

  // --- Test 25 (Stage B Core 2): condition wire not Bool -> LOOM-VER-133 ---
  {
    std::string Text = R"(loom-net-ir v1
function "parent.regionE" "t.cpp:1:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:2:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent.regionT" "t.cpp:5:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:5:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:6:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "parent" "t.cpp:10:1" effect "pure" hasio false
  params i32 i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:10:1"
  node 2 @inet.branch : i32 in [0,1] out [2] subnets ["parent.regionE","parent.regionT"] loc "t.cpp:11:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:12:3"
  wire 0 : i32 from 0:0 to 2:0
  wire 1 : i32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found133 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-133")
        Found133 = true;
    CHECK(Found133);
  }

  // --- Test 26 (Watchdog F3): arm HasIO mismatch -> LOOM-VER-134 ---
  {
    std::string Text = R"(loom-net-ir v1
function "probe_parent" "t.cpp:1:1" effect "effectful" hasio true
  params bool i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:1:1"
  node 2 @inet.io_start : IoToken in [] out [3] loc "t.cpp:2:1"
  node 3 @inet.branch : i32 in [0,1] out [2] subnets ["probe_else","probe_then"] loc "t.cpp:2:3"
  node 4 @inet.io_finish : IoToken in [3] out [] loc "t.cpp:4:1"
  node 5 @inet.ret : i32 in [2] out [] loc "t.cpp:5:3"
  wire 0 : bool from 0:0 to 3:0
  wire 1 : i32 from 1:0 to 3:1
  wire 2 : i32 from 3:0 to 5:0
  wire 3 : IoToken from 2:0 to 4:0
end
function "probe_else" "t.cpp:10:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:11:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "probe_then" "t.cpp:20:1" effect "effectful" hasio true
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:20:1"
  node 1 @inet.io_start : IoToken in [] out [1] loc "t.cpp:21:3"
  node 2 @inet.io_finish : IoToken in [1] out [] loc "t.cpp:22:3"
  node 3 @inet.ret : i32 in [0] out [] loc "t.cpp:23:3"
  wire 0 : i32 from 0:0 to 3:0
  wire 1 : IoToken from 1:0 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found134 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-134")
        Found134 = true;
    CHECK(Found134);
  }

  // --- Test 27 (Watchdog F5): wire type != arm param type -> LOOM-VER-135 ---
  {
    std::string Text = R"(loom-net-ir v1
function "probe_else" "t.cpp:10:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:10:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:11:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "probe_then" "t.cpp:20:1" effect "pure" hasio false
  params i32
  returns i32
  node 0 @inet.arg : i32 in [] out [0] loc "t.cpp:20:1"
  node 1 @inet.ret : i32 in [0] out [] loc "t.cpp:21:3"
  wire 0 : i32 from 0:0 to 1:0
end
function "probe_parent" "t.cpp:1:1" effect "pure" hasio false
  params bool i32
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.arg : i32 in [] out [1] loc "t.cpp:1:1"
  node 2 @inet.branch : i32 in [0,1] out [2] subnets ["probe_else","probe_then"] loc "t.cpp:2:3"
  node 3 @inet.ret : i32 in [2] out [] loc "t.cpp:3:3"
  wire 0 : bool from 0:0 to 2:0
  wire 1 : f32 from 1:0 to 2:1
  wire 2 : i32 from 2:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found135 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-135")
        Found135 = true;
    CHECK(Found135);
  }

  // --- Test 28 (Watchdog F6): bool const with value 2 -> LOOM-VER-112 ---
  {
    std::string Text = R"(loom-net-ir v1
function "probe" "t.cpp:1:1" effect "pure" hasio false
  params
  returns bool
  node 0 @inet.const : bool value 2 in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : bool from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found112 = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-112")
        Found112 = true;
    CHECK(Found112);
  }

  // --- Test 29 (Watchdog F7): strict parseStringList ---
  // Missing comma between elements must fail parse.
  {
    std::string Text = R"(loom-net-ir v1
function "probe" "t.cpp:1:1" effect "pure" hasio false
  params bool
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.branch : i32 in [0] out [1] subnets ["a" "b"] loc "t.cpp:2:3"
  node 2 @inet.ret : i32 in [1] out [] loc "t.cpp:3:3"
  wire 0 : bool from 0:0 to 1:0
  wire 1 : i32 from 1:0 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundParse = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-090")
        FoundParse = true;
    CHECK(FoundParse);
  }
  // Trailing comma must fail parse.
  {
    std::string Text = R"(loom-net-ir v1
function "probe" "t.cpp:1:1" effect "pure" hasio false
  params bool
  returns i32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.branch : i32 in [0] out [1] subnets ["a","b",] loc "t.cpp:2:3"
  node 2 @inet.ret : i32 in [1] out [] loc "t.cpp:3:3"
  wire 0 : bool from 0:0 to 1:0
  wire 1 : i32 from 1:0 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool FoundParse = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-090")
        FoundParse = true;
    CHECK(FoundParse);
  }

  // --- Test 30 (Stage B Core 2 Inc 3 Step 2.1): valid recursive loop
  // sub-net call passes all checks (multi-result Call, self-recursion) ---
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "main.loop0" in [0] out [1,2] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1] out [] loc "t.cpp:3:3"
  node 3 @inet.erase : u32 in [2] out [] loc "t.cpp:2:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
  wire 2 : u32 from 1:1 to 3:0
end
function "main.loop0" "t.cpp:1:1" effect "unknown" hasio false
  params u32
  returns u32 u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "main.loop0" in [0] out [1,2] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1,2] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
  wire 2 : u32 from 1:1 to 2:1
end
)";
    VerifierResult R = verifyNetIRText(Text);
    if (!R.Valid) {
      std::cerr << "FAIL: valid recursive loop module rejected:\n";
      for (const auto &D : R.Diags)
        std::cerr << "  " << D.str() << "\n";
      return 1;
    }
  }

  // --- Test 31 (Step 2.1): call to unknown callee -> LOOM-VER-140 ---
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "nonexistent" in [0] out [1] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-140")
        Found = true;
    CHECK(Found);
  }

  // --- Test 32 (Step 2.1): loop sub-net arity mismatch (mismatched loop
  // phi arity: call args != callee params) -> LOOM-VER-141 ---
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "main.loop0" in [0] out [1] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
end
function "main.loop0" "t.cpp:1:1" effect "unknown" hasio false
  params u32 u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.arg : u32 in [] out [1] loc "t.cpp:1:1"
  node 2 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  node 3 @inet.erase : u32 in [1] out [] loc "t.cpp:2:3"
  wire 0 : u32 from 0:0 to 2:0
  wire 1 : u32 from 1:0 to 3:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-141")
        Found = true;
    CHECK(Found);
  }

  // --- Test 33 (Step 2.1): loop-carried phi type inconsistency (arg wire
  // width != callee param width) -> LOOM-VER-142 ---
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "main.loop0" in [0] out [1] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
end
function "main.loop0" "t.cpp:1:1" effect "unknown" hasio false
  params u8
  returns u32
  node 0 @inet.arg : u8 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u8 from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-142")
        Found = true;
    CHECK(Found);
  }

  // --- Test 34 (Step 2.1): leaked wire on a back edge — wire annotated as
  // consumed by the recursive Call but the Call does not list it (and the
  // producer's output is left dangling) -> LOOM-VER-074/075 ---
  {
    std::string Text = R"(loom-net-ir v1
function "main.loop0" "t.cpp:1:1" effect "unknown" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.call : u32 callee "main.loop0" in [0] out [1] loc "t.cpp:2:3"
  node 2 @inet.ret : bool in [1] out [] loc "t.cpp:3:3"
  node 3 @inet.op : u32 op vi:n32:add in [0,4] out [4] loc "t.cpp:2:3"
  wire 0 : u32 from 0:0 to 1:0
  wire 1 : u32 from 1:0 to 2:0
  wire 4 : u32 from 3:0 to 1:1
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-074" || D.Code == "LOOM-VER-071" ||
          D.Code == "LOOM-VER-075" || D.Code == "LOOM-VER-010")
        Found = true;
    CHECK(Found);
  }

  // --- Test 35 (Step 2.1): irreducible CFG analog at net level — Branch
  // arm sub-net that does not resolve plus a Call whose callee is the
  // Branch arm (corrupted control-flow net) -> LOOM-VER-130/140 ---
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params bool
  returns u32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.const : u32 value 7 in [] out [1] loc "t.cpp:2:3"
  node 2 @inet.branch : u32 in [0,1] out [2] subnets ["main.region0","main.regionMISSING"] loc "t.cpp:2:3"
  node 3 @inet.ret : bool in [2] out [] loc "t.cpp:3:3"
  wire 0 : bool from 0:0 to 2:0
  wire 1 : u32 from 1:0 to 2:1
  wire 2 : u32 from 2:0 to 3:0
end
function "main.region0" "t.cpp:1:1" effect "unknown" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-130")
        Found = true;
    CHECK(Found);
  }

  // --- Test 36 (Step 2.5): IoToken wire consumed by an arithmetic port
  // (token conservation: tokens flow only between IO-interface ports)
  // -> LOOM-VER-150 ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params
  returns u32
  node 0 @inet.io_start : IoToken in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.const : u32 value 1 in [] out [1] loc "t.cpp:2:3"
  node 2 @inet.op : u32 op vi:n32:add in [0,1] out [2] loc "t.cpp:2:3"
  node 3 @inet.io_finish : IoToken in [] out [] loc "t.cpp:3:3"
  node 4 @inet.ret : bool in [2] out [] loc "t.cpp:4:3"
  wire 0 : IoToken from 0:0 to 2:0
  wire 1 : u32 from 1:0 to 2:1
  wire 2 : u32 from 2:0 to 4:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-150")
        Found = true;
    CHECK(Found);
  }

  // --- Test 37 (Step 2.5): IoToken wire produced by a non-IO node (const
  // materializing a token) -> LOOM-VER-150 ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params
  returns
  node 0 @inet.const : IoToken value 0 in [] out [0] loc "t.cpp:2:3"
  node 1 @inet.io_finish : IoToken in [0] out [] loc "t.cpp:3:3"
  wire 0 : IoToken from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-150")
        Found = true;
    CHECK(Found);
  }

  // --- Test 38 (Step 2.5): guard bypass — Call targeting a Branch arm
  // sub-net (arm sub-nets are entered only through their guarding
  // Branch) -> LOOM-VER-151. The fixture is otherwise well-formed:
  // branch arity/shape/types all check out, so VER-151 is the operative
  // rejection.
  {
    std::string Text = R"(loom-net-ir v1
function "main" "t.cpp:1:1" effect "pure" hasio false
  params bool
  returns u32
  node 0 @inet.arg : bool in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.const : u32 value 7 in [] out [1] loc "t.cpp:2:3"
  node 2 @inet.const : u32 value 8 in [] out [2] loc "t.cpp:2:3"
  node 3 @inet.branch : u32 in [0,1] out [3] subnets ["main.region0","main.region1"] loc "t.cpp:2:3"
  node 4 @inet.call : u32 callee "main.region0" in [2] out [4] loc "t.cpp:3:3"
  node 5 @inet.erase : u32 in [4] out [] loc "t.cpp:3:3"
  node 6 @inet.ret : bool in [3] out [] loc "t.cpp:4:3"
  wire 0 : bool from 0:0 to 3:0
  wire 1 : u32 from 1:0 to 3:1
  wire 2 : u32 from 2:0 to 4:0
  wire 3 : u32 from 3:0 to 6:0
  wire 4 : u32 from 4:0 to 5:0
end
function "main.region0" "t.cpp:1:1" effect "unknown" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
end
function "main.region1" "t.cpp:1:1" effect "unknown" hasio false
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.ret : bool in [0] out [] loc "t.cpp:3:3"
  wire 0 : u32 from 0:0 to 1:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-151")
        Found = true;
    CHECK(Found);
  }

  // --- Test 39 (Step 2.5): IO re-rooting under direct self-recursion —
  // function contains both a self-call and an io_start node (single
  // dynamic IO root violated on re-entry) -> LOOM-VER-152 ---
  {
    std::string Text = R"(loom-net-ir v1
function "f" "t.cpp:1:1" effect "effectful" hasio true
  params u32
  returns u32
  node 0 @inet.arg : u32 in [] out [0] loc "t.cpp:1:1"
  node 1 @inet.io_start : IoToken in [] out [1] loc "t.cpp:2:3"
  node 2 @inet.io_finish : IoToken in [1] out [] loc "t.cpp:2:3"
  node 3 @inet.call : u32 callee "f" in [0] out [2] loc "t.cpp:3:3"
  node 4 @inet.ret : bool in [2] out [] loc "t.cpp:4:3"
  wire 0 : u32 from 0:0 to 3:0
  wire 1 : IoToken from 1:0 to 2:0
  wire 2 : u32 from 3:0 to 4:0
end
)";
    VerifierResult R = verifyNetIRText(Text);
    CHECK(!R.Valid);
    bool Found = false;
    for (const auto &D : R.Diags)
      if (D.Code == "LOOM-VER-152")
        Found = true;
    CHECK(Found);
  }

  std::cout << "netir_verifier_test: ALL PASS\n";
  return 0;
}
